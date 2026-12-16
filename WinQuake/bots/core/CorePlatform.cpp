/*
Copyright (C) 2026 the upQuake developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// The UE shim's code: the command line, files and paths, SHA-1, CRC, GUIDs,
// time, logging and JSON.

#include "CoreMinimal.h"
#include <filesystem>
#include <fstream>
#include <random>
#include <ctime>
#include <deque>

#ifdef _WIN32
#include <io.h>
#else
// the C library's 64-bit file offsets and the rest, under POSIX names
#include <unistd.h>
#define _fseeki64	fseeko
#define _ftelli64	ftello
#define _fileno		fileno
#define _commit		fsync
static inline void localtime_s (struct tm* out, const time_t* t) { localtime_r (t, out); }
#endif

namespace fs = std::filesystem;

extern "C" void Con_Printf (const char* fmt, ...);
extern "C" void Con_DPrintf (const char* fmt, ...);

const FVector FVector::ZeroVector (0, 0, 0);
const FVector FVector::OneVector (1, 1, 1);
const FVector FVector::UpVector (0, 0, 1);
const FVector FVector::DownVector (0, 0, -1);
const FVector FVector::ForwardVector (1, 0, 0);
const FVector FVector::BackwardVector (-1, 0, 0);
const FVector FVector::RightVector (0, 1, 0);
const FVector FVector::LeftVector (0, -1, 0);
const FVector2D FVector2D::ZeroVector (0, 0);
const FRotator FRotator::ZeroRotator (0, 0, 0);
const FIntVector FIntVector::ZeroValue (0, 0, 0);

FLogCategoryBase LogTemp = {"LogTemp"};
static FConfigCacheIni ConfigCache;
FConfigCacheIni* GConfig = &ConfigCache;
FString GGameIni = "Game";
FString GEngineIni = "Engine";

static const char* GameDir = ".";
static std::string CommandLine;
static std::thread::id MainThread = std::this_thread::get_id ();

void CoreSetEngine (const char* gamedir, int argc, const char** argv)
{
	GameDir = gamedir;
	MainThread = std::this_thread::get_id ();
	CommandLine.clear ();
	for (int i = 1; i < argc; i++)
	{
		std::string a (argv[i] ? argv[i] : "");
		if (!CommandLine.empty ()) CommandLine += ' ';
		size_t eq = a.find ('=');
		if (a.find (' ') == std::string::npos) CommandLine += a;
		else if (eq != std::string::npos) CommandLine += a.substr (0, eq + 1) + '"' + a.substr (eq + 1) + '"';
		else CommandLine += '"' + a + '"';
	}
}

/*
==============================================================================

LOGGING

==============================================================================
*/

static std::mutex LogMutex;
static std::deque<std::pair<ELogVerbosity::Type, std::string>> LogQueue;
// set with the queue, so a flush with nothing queued takes no lock and makes
// no list: the main thread flushes every bot frame
static std::atomic<bool> LogQueued {false};

static void LogPrint (ELogVerbosity::Type v, const std::string& text)
{
	if (v <= ELogVerbosity::Warning) Con_Printf ("%s\n", text.c_str ());
	else Con_DPrintf ("%s\n", text.c_str ());
}

void CoreLogWrite (const FLogCategoryBase&, ELogVerbosity::Type v, const FString& text)
{
	if (std::this_thread::get_id () != MainThread)
	{
		std::lock_guard<std::mutex> l (LogMutex);
		if (LogQueue.size () < 4096) LogQueue.emplace_back (v, text.S);
		LogQueued = true;
		return;
	}
	CoreLogFlush ();
	LogPrint (v, text.S);
}

void CoreLogFlush ()
{
	if (!LogQueued) return;
	std::deque<std::pair<ELogVerbosity::Type, std::string>> lines;
	{
		std::lock_guard<std::mutex> l (LogMutex);
		lines.swap (LogQueue);
		LogQueued = false;
	}
	for (auto& line : lines) LogPrint (line.first, line.second);
}

/*
==============================================================================

COMMAND LINE

==============================================================================
*/

const TCHAR* FCommandLine::Get () { return CommandLine.c_str (); }

// a case-blind search that steps over quoted text
static const char* Strifind (const char* s, const char* find)
{
	if (!s || !find) return nullptr;
	const size_t n = std::strlen (find);
	bool quoted = false;
	for (; *s; s++)
	{
		if (*s == '"') { quoted = !quoted; continue; }
		if (!quoted && !FCString::Strnicmp (s, find, n)) return s;
	}
	return nullptr;
}

bool FParse::Value (const TCHAR* stream, const TCHAR* match, FString& value, bool stoponseparator)
{
	const char* at = Strifind (stream, match);
	if (!at) return false;
	const char* start = at + std::strlen (match);
	const char* end;
	if (*start == '"')
	{
		start++;
		end = std::strchr (start, '"');
		if (!end) end = start + std::strlen (start);
	}
	else end = start + std::strcspn (start, stoponseparator ? " \r\n\t,|" : " \r\n\t");
	value = FString ((int32)(end - start), start);
	return true;
}

bool FParse::Value (const TCHAR* stream, const TCHAR* match, float& value)
{
	FString s;
	if (!Value (stream, match, s)) return false;
	value = FCString::Atof (*s);
	return true;
}

bool FParse::Value (const TCHAR* stream, const TCHAR* match, double& value)
{
	FString s;
	if (!Value (stream, match, s)) return false;
	value = FCString::Atod (*s);
	return true;
}

bool FParse::Value (const TCHAR* stream, const TCHAR* match, int32& value)
{
	FString s;
	if (!Value (stream, match, s)) return false;
	value = FCString::Atoi (*s);
	return true;
}

bool FParse::Value (const TCHAR* stream, const TCHAR* match, uint32& value)
{
	FString s;
	if (!Value (stream, match, s)) return false;
	value = (uint32)std::strtoul (*s, nullptr, 10);
	return true;
}

bool FParse::Param (const TCHAR* stream, const TCHAR* param)
{
	if (!stream || !*stream) return false;
	const char* start = stream;
	while ((start = Strifind (start + 1, param)) != nullptr)
	{
		if (start > stream && (start[-1] == '-' || start[-1] == '/') && (stream > start - 2 || FChar::IsWhitespace (start[-2])))
		{
			const char* end = start + std::strlen (param);
			if (!*end || FChar::IsWhitespace (*end)) return true;
		}
	}
	return false;
}

bool FParse::Token (const TCHAR*& str, FString& arg, bool useescape)
{
	std::string out;
	while (FChar::IsWhitespace (*str)) str++;
	if (*str == '"')
	{
		str++;
		while (*str && *str != '"')
		{
			char c = *str++;
			if (c == '\\' && useescape)
			{
				c = *str++;
				if (!c) { str--; break; }
			}
			out += c;
		}
		if (*str == '"') str++;
	}
	else for (; *str && !FChar::IsWhitespace (*str); str++) out += *str;
	arg = FString (out);
	return !out.empty ();
}

FString FPlatformMisc::GetEnvironmentVariable (const TCHAR* name)
{
	const char* v = std::getenv (name);
	return FString (v ? v : "");
}

int32 FPlatformMisc::NumberOfCores () { return (int32)std::max (1u, std::thread::hardware_concurrency ()); }

static bool ParseNumber (const FString& text, bool integer, double& out)
{
	const std::string s = text.TrimStartAndEnd ().S;
	if (s.empty ()) return false;
	char* end = nullptr;
	if (integer)
	{
		long long v = std::strtoll (s.c_str (), &end, 0);
		out = (double)v;
	}
	else out = std::strtod (s.c_str (), &end);
	return end && !*end;
}

bool FDefaultValueHelper::ParseInt (const FString& text, int32& out)
{
	double d;
	if (!ParseNumber (text, true, d)) return false;
	out = (int32)d;
	return true;
}

bool FDefaultValueHelper::ParseFloat (const FString& text, float& out)
{
	double d;
	if (!ParseNumber (text, false, d)) return false;
	out = (float)d;
	return true;
}

bool FDefaultValueHelper::ParseDouble (const FString& text, double& out) { return ParseNumber (text, false, out); }

/*
==============================================================================

TIME

==============================================================================
*/

double FPlatformTime::Seconds ()
{
	static const auto start = std::chrono::steady_clock::now ();
	return std::chrono::duration<double> (std::chrono::steady_clock::now () - start).count () + 16777216.0;
}

FDateTime FDateTime::Now ()
{
	FDateTime t;
	t.Seconds = (int64)std::time (nullptr);
	return t;
}

FDateTime FDateTime::UtcNow () { return Now (); }

FString FDateTime::ToString (const TCHAR* format) const
{
	std::time_t t = (std::time_t)Seconds;
	std::tm tm;
	localtime_s (&tm, &t);
	char b[128];
	std::strftime (b, sizeof (b), format, &tm);
	return FString (b);
}

/*
==============================================================================

PATHS AND FILES

==============================================================================
*/

static std::string Slashes (std::string s)
{
	for (char& c : s) if (c == '\\') c = '/';
	return s;
}

FString FPaths::ProjectSavedDir () { return FString (Slashes (std::string (GameDir) + "/bots/")); }
FString FPaths::ProjectDir () { return FString (Slashes (std::string (GameDir) + "/")); }

FString FPaths::ConvertRelativePathToFull (const FString& path)
{
	std::error_code e;
	fs::path p = fs::absolute (fs::path (path.S), e);
	if (e) return path;
	std::string s = Slashes (p.lexically_normal ().string ());
	return FString (s);
}

FString FPaths::ConvertRelativePathToFull (const FString& base, const FString& path)
{
	return IsRelative (path) ? ConvertRelativePathToFull (base / path) : ConvertRelativePathToFull (path);
}

bool FPaths::IsRelative (const FString& path)
{
	const std::string& s = path.S;
	if (s.size () >= 2 && s[1] == ':') return false;
	if (!s.empty () && (s[0] == '/' || s[0] == '\\')) return false;
	return true;
}

FString FPaths::GetPath (const FString& path)
{
	size_t i = path.S.find_last_of ("/\\");
	return i == std::string::npos ? FString () : FString (path.S.substr (0, i));
}

FString FPaths::GetCleanFilename (const FString& path)
{
	size_t i = path.S.find_last_of ("/\\");
	return i == std::string::npos ? path : FString (path.S.substr (i + 1));
}

FString FPaths::GetBaseFilename (const FString& path, bool removepath)
{
	std::string s = removepath ? GetCleanFilename (path).S : path.S;
	size_t dot = s.rfind ('.');
	size_t slash = s.find_last_of ("/\\");
	if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) s.resize (dot);
	return FString (s);
}

FString FPaths::GetExtension (const FString& path, bool includedot)
{
	std::string s = GetCleanFilename (path).S;
	size_t dot = s.rfind ('.');
	if (dot == std::string::npos) return FString ();
	return FString (s.substr (includedot ? dot : dot + 1));
}

bool FPaths::FileExists (const FString& path)
{
	std::error_code e;
	return fs::is_regular_file (fs::path (path.S), e);
}

bool FPaths::DirectoryExists (const FString& path)
{
	std::error_code e;
	return fs::is_directory (fs::path (path.S), e);
}

void FPaths::NormalizeDirectoryName (FString& path)
{
	path.S = Slashes (path.S);
	while (path.S.size () > 1 && path.S.back () == '/' && !(path.S.size () == 3 && path.S[1] == ':')) path.S.pop_back ();
}

void FPaths::NormalizeFilename (FString& path) { path.S = Slashes (path.S); }

bool FPaths::IsSamePath (const FString& a, const FString& b)
{
	FString x = ConvertRelativePathToFull (a), y = ConvertRelativePathToFull (b);
	NormalizeDirectoryName (x);
	NormalizeDirectoryName (y);
	return x.Equals (y, ESearchCase::IgnoreCase);
}

namespace
{
	class FFileReader : public FArchive
	{
		std::FILE* F;
		int64 Size;
	public:
		explicit FFileReader (std::FILE* f) : F (f)
		{
			Loading = true;
			_fseeki64 (F, 0, SEEK_END);
			Size = _ftelli64 (F);
			_fseeki64 (F, 0, SEEK_SET);
		}
		~FFileReader () override { if (F) std::fclose (F); }
		void Serialize (void* data, int64 count) override
		{
			if (count <= 0) return;
			if (!F || std::fread (data, 1, (size_t)count, F) != (size_t)count) Error = true;
		}
		int64 TotalSize () override { return Size; }
		int64 Tell () override { return F ? _ftelli64 (F) : 0; }
		void Seek (int64 o) override { if (F) _fseeki64 (F, o, SEEK_SET); }
		bool Close () override { if (F) { std::fclose (F); F = nullptr; } return !Error; }
	};

	class FFileWriter : public FArchive
	{
		std::FILE* F;
	public:
		explicit FFileWriter (std::FILE* f) : F (f) {}
		~FFileWriter () override { if (F) std::fclose (F); }
		void Serialize (void* data, int64 count) override
		{
			if (count <= 0) return;
			if (!F || std::fwrite (data, 1, (size_t)count, F) != (size_t)count) Error = true;
		}
		int64 Tell () override { return F ? _ftelli64 (F) : 0; }
		void Flush () override { if (F && std::fflush (F)) Error = true; }
		bool Close () override { if (F) { if (std::fclose (F)) Error = true; F = nullptr; } return !Error; }
	};

	class FFileHandle : public IFileHandle
	{
		std::FILE* F;
	public:
		explicit FFileHandle (std::FILE* f) : F (f) {}
		~FFileHandle () override { std::fclose (F); }
		bool Write (const uint8* data, int64 count) override { return std::fwrite (data, 1, (size_t)count, F) == (size_t)count; }
		bool Read (uint8* data, int64 count) override { return std::fread (data, 1, (size_t)count, F) == (size_t)count; }
		bool Flush (bool fully) override
		{
			if (std::fflush (F)) return false;
			if (fully) _commit (_fileno (F));
			return true;
		}
		int64 Size () override
		{
			int64 at = _ftelli64 (F);
			_fseeki64 (F, 0, SEEK_END);
			int64 n = _ftelli64 (F);
			_fseeki64 (F, at, SEEK_SET);
			return n;
		}
	};
}

IFileManager& IFileManager::Get ()
{
	static IFileManager m;
	return m;
}

FArchive* IFileManager::CreateFileReader (const TCHAR* path, uint32)
{
	std::FILE* f = std::fopen (path, "rb");
	return f ? new FFileReader (f) : nullptr;
}

FArchive* IFileManager::CreateFileWriter (const TCHAR* path, uint32 flags)
{
	std::error_code e;
	fs::create_directories (fs::path (path).parent_path (), e);
	std::FILE* f = std::fopen (path, (flags & FILEWRITE_Append) ? "ab" : "wb");
	return f ? new FFileWriter (f) : nullptr;
}

int64 IFileManager::FileSize (const TCHAR* path)
{
	std::error_code e;
	if (!fs::is_regular_file (fs::path (path), e)) return -1;
	auto n = fs::file_size (fs::path (path), e);
	return e ? -1 : (int64)n;
}

bool IFileManager::FileExists (const TCHAR* path) { return FPaths::FileExists (path); }
bool IFileManager::DirectoryExists (const TCHAR* path) { return FPaths::DirectoryExists (path); }

bool IFileManager::Delete (const TCHAR* path, bool requireexists, bool, bool)
{
	std::error_code e;
	if (!fs::exists (fs::path (path), e)) return !requireexists;
	return fs::remove (fs::path (path), e) && !e;
}

bool IFileManager::Move (const TCHAR* dest, const TCHAR* src, bool replace, bool, bool, bool)
{
	std::error_code e;
	if (!replace && fs::exists (fs::path (dest), e)) return false;
	fs::create_directories (fs::path (dest).parent_path (), e);
	return CoreMoveFileReplace (src, dest);
}

bool IFileManager::MakeDirectory (const TCHAR* path, bool tree)
{
	std::error_code e;
	if (tree) fs::create_directories (fs::path (path), e);
	else fs::create_directory (fs::path (path), e);
	return fs::is_directory (fs::path (path), e);
}

bool IFileManager::DeleteDirectory (const TCHAR* path, bool requireexists, bool tree)
{
	std::error_code e;
	if (!fs::is_directory (fs::path (path), e)) return !requireexists;
	if (tree) fs::remove_all (fs::path (path), e);
	else fs::remove (fs::path (path), e);
	return !fs::exists (fs::path (path), e);
}

// a name against a wildcard: * any run of characters, ? any one
static bool WildcardMatches (const char* pattern, const char* name)
{
	for (; *pattern; ++pattern, ++name)
	{
		if (*pattern == '*')
		{
			for (const char* rest = name; ; ++rest)
			{
				if (WildcardMatches (pattern + 1, rest)) return true;
				if (!*rest) return false;
			}
		}
		if (!*name || (*pattern != '?' && *pattern != *name)) return false;
	}
	return !*name;
}

void IFileManager::FindFiles (TArray<FString>& out, const TCHAR* wildcard, bool files, bool directories)
{
	out.Reset ();
	FString w (wildcard);
	FString dir = FPaths::GetPath (w), pattern = FPaths::GetCleanFilename (w);
	std::error_code e;
	for (fs::directory_iterator it (fs::path (dir.IsEmpty () ? "." : dir.S), e), end; !e && it != end; it.increment (e))
	{
		const bool isdir = it->is_directory (e);
		if ((isdir && !directories) || (!isdir && !files)) continue;
		FString name (it->path ().filename ().string ());
		if (!pattern.IsEmpty () && !WildcardMatches (pattern.S.c_str (), name.S.c_str ())) continue;
		out.Add (name);
	}
}

FDateTime IFileManager::GetTimeStamp (const TCHAR*) { return FDateTime::Now (); }

FPlatformFileManager& FPlatformFileManager::Get ()
{
	static FPlatformFileManager m;
	return m;
}

IPlatformFile& FPlatformFileManager::GetPlatformFile ()
{
	static IPlatformFile f;
	return f;
}

bool IPlatformFile::CreateDirectoryTree (const TCHAR* path) { return IFileManager::Get ().MakeDirectory (path, true); }
bool IPlatformFile::CreateDirectory (const TCHAR* path) { return IFileManager::Get ().MakeDirectory (path, false); }
bool IPlatformFile::DeleteFile (const TCHAR* path) { return IFileManager::Get ().Delete (path); }
bool IPlatformFile::FileExists (const TCHAR* path) { return FPaths::FileExists (path); }
bool IPlatformFile::DirectoryExists (const TCHAR* path) { return FPaths::DirectoryExists (path); }
int64 IPlatformFile::FileSize (const TCHAR* path) { return IFileManager::Get ().FileSize (path); }
bool IPlatformFile::MoveFile (const TCHAR* to, const TCHAR* from) { return CoreMoveFileReplace (from, to); }

IFileHandle* IPlatformFile::OpenWrite (const TCHAR* path, bool append, bool allowread)
{
	std::FILE* f = std::fopen (path, append ? (allowread ? "a+b" : "ab") : (allowread ? "w+b" : "wb"));
	return f ? new FFileHandle (f) : nullptr;
}

IFileHandle* IPlatformFile::OpenRead (const TCHAR* path, bool)
{
	std::FILE* f = std::fopen (path, "rb");
	return f ? new FFileHandle (f) : nullptr;
}

bool FFileHelper::LoadFileToArray (TArray<uint8>& out, const TCHAR* path, uint32)
{
	std::FILE* f = std::fopen (path, "rb");
	if (!f) return false;
	_fseeki64 (f, 0, SEEK_END);
	int64 n = _ftelli64 (f);
	_fseeki64 (f, 0, SEEK_SET);
	out.SetNum ((int32)n);
	bool ok = n == 0 || std::fread (out.GetData (), 1, (size_t)n, f) == (size_t)n;
	std::fclose (f);
	return ok;
}

bool FFileHelper::LoadFileToString (FString& out, const TCHAR* path, EHashOptions, uint32)
{
	TArray<uint8> b;
	if (!LoadFileToArray (b, path)) return false;
	int32 skip = b.Num () >= 3 && b[0] == 0xef && b[1] == 0xbb && b[2] == 0xbf ? 3 : 0;
	out = FString (std::string ((const char*)b.GetData () + skip, (size_t)(b.Num () - skip)));
	return true;
}

bool FFileHelper::LoadFileToStringArray (TArray<FString>& out, const TCHAR* path)
{
	FString s;
	if (!LoadFileToString (s, path)) return false;
	s.ParseIntoArrayLines (out, false);
	return true;
}

bool FFileHelper::SaveArrayToFile (TArrayView<const uint8> bytes, const TCHAR* path)
{
	std::error_code e;
	fs::create_directories (fs::path (path).parent_path (), e);
	std::FILE* f = std::fopen (path, "wb");
	if (!f) return false;
	bool ok = bytes.Num () == 0 || std::fwrite (bytes.GetData (), 1, (size_t)bytes.Num (), f) == (size_t)bytes.Num ();
	return std::fclose (f) == 0 && ok;
}

bool FFileHelper::SaveStringToFile (const FString& text, const TCHAR* path, EEncodingOptions)
{
	return SaveArrayToFile (TArrayView<const uint8> ((const uint8*)*text, text.Len ()), path);
}

/*
==============================================================================

SHA-1, CRC, GUIDS

==============================================================================
*/

FSHAHash FSHA1::HashBuffer (const void* data, uint64 count)
{
	FSHAHash h;
	HashBuffer (data, count, h.Hash);
	return h;
}

void FSHA1::HashBuffer (const void* data, uint64 count, uint8* out)
{
	uint32 s[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
	auto rol = [] (uint32 v, int n) { return (v << n) | (v >> (32 - n)); };
	auto block = [&] (const uint8* p)
	{
		uint32 w[80];
		for (int i = 0; i < 16; i++) w[i] = (uint32)p[i * 4] << 24 | (uint32)p[i * 4 + 1] << 16 | (uint32)p[i * 4 + 2] << 8 | p[i * 4 + 3];
		for (int i = 16; i < 80; i++) w[i] = rol (w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
		uint32 a = s[0], b = s[1], c = s[2], d = s[3], e = s[4];
		for (int i = 0; i < 80; i++)
		{
			uint32 f, k;
			if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
			else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
			else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
			else { f = b ^ c ^ d; k = 0xCA62C1D6; }
			uint32 t = rol (a, 5) + f + e + k + w[i];
			e = d; d = c; c = rol (b, 30); b = a; a = t;
		}
		s[0] += a; s[1] += b; s[2] += c; s[3] += d; s[4] += e;
	};
	const uint8* p = (const uint8*)data;
	uint64 left = count;
	while (left >= 64) { block (p); p += 64; left -= 64; }
	uint8 tail[128] = {};
	std::memcpy (tail, p, (size_t)left);
	tail[left] = 0x80;
	const size_t n = left < 56 ? 64 : 128;
	const uint64 bits = count * 8;
	for (int i = 0; i < 8; i++) tail[n - 1 - i] = (uint8)(bits >> (i * 8));
	block (tail);
	if (n == 128) block (tail + 64);
	for (int i = 0; i < 5; i++)
	{
		out[i * 4] = (uint8)(s[i] >> 24);
		out[i * 4 + 1] = (uint8)(s[i] >> 16);
		out[i * 4 + 2] = (uint8)(s[i] >> 8);
		out[i * 4 + 3] = (uint8)s[i];
	}
}

FString FSHAHash::ToString () const
{
	static const char hex[] = "0123456789ABCDEF";
	std::string s;
	for (uint8 b : Hash) { s += hex[b >> 4]; s += hex[b & 15]; }
	return FString (s);
}

void FSHAHash::FromString (const FString& s)
{
	std::memset (Hash, 0, sizeof (Hash));
	auto nib = [] (char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0; };
	for (int i = 0; i < 20 && i * 2 + 1 < s.Len (); i++) Hash[i] = (uint8)(nib (s[i * 2]) << 4 | nib (s[i * 2 + 1]));
}

const uint32* FCrc::GetTable ()
{
	static const struct FCrcTable
	{
		uint32 T[256];
		FCrcTable ()
		{
			for (uint32 i = 0; i < 256; i++)
			{
				uint32 c = i;
				for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
				T[i] = c;
			}
		}
	} table;
	return table.T;
}

FGuid FGuid::NewGuid ()
{
	static std::mt19937_64 rng (std::random_device {} () ^ (uint64)std::chrono::high_resolution_clock::now ().time_since_epoch ().count ());
	static std::mutex m;
	std::lock_guard<std::mutex> l (m);
	FGuid g;
	uint64 a = rng (), b = rng ();
	g.A = (uint32)a; g.B = (uint32)(a >> 32); g.C = (uint32)b; g.D = (uint32)(b >> 32);
	return g;
}

FString FGuid::ToString (EGuidFormats::Type format) const
{
	switch (format)
	{
	case EGuidFormats::DigitsLower: return FString::Printf ("%08x%08x%08x%08x", A, B, C, D);
	case EGuidFormats::DigitsWithHyphens: return FString::Printf ("%08X-%04X-%04X-%04X-%04X%08X", A, B >> 16, B & 0xFFFF, C >> 16, C & 0xFFFF, D);
	case EGuidFormats::DigitsWithHyphensLower: return FString::Printf ("%08x-%04x-%04x-%04x-%04x%08x", A, B >> 16, B & 0xFFFF, C >> 16, C & 0xFFFF, D);
	default: return FString::Printf ("%08X%08X%08X%08X", A, B, C, D);
	}
}

/*
==============================================================================

JSON

==============================================================================
*/

static const TArray<TSharedPtr<FJsonValue>> NoArray;
static const TSharedPtr<FJsonObject> NoObject;

const TArray<TSharedPtr<FJsonValue>>& FJsonValue::AsArray () const
{
	const TArray<TSharedPtr<FJsonValue>>* a = nullptr;
	return TryGetArray (a) ? *a : NoArray;
}

TSharedPtr<FJsonObject> FJsonValue::AsObject () const
{
	const TSharedPtr<FJsonObject>* o = nullptr;
	return TryGetObject (o) ? *o : TSharedPtr<FJsonObject> ();
}

const TArray<TSharedPtr<FJsonValue>>& FJsonObject::GetArrayField (const FString& f) const
{
	const TArray<TSharedPtr<FJsonValue>>* a = nullptr;
	return TryGetArrayField (f, a) ? *a : NoArray;
}

const TSharedPtr<FJsonObject>& FJsonObject::GetObjectField (const FString& f) const
{
	const TSharedPtr<FJsonObject>* o = nullptr;
	return TryGetObjectField (f, o) ? *o : NoObject;
}

static void JsonQuote (std::string& out, const std::string& s)
{
	out += '"';
	for (unsigned char c : s)
	{
		switch (c)
		{
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		case '\b': out += "\\b"; break;
		case '\f': out += "\\f"; break;
		default:
			if (c < 0x20) { char b[8]; std::snprintf (b, sizeof (b), "\\u%04x", c); out += b; }
			else out += (char)c;
		}
	}
	out += '"';
}

static void JsonWriteValue (std::string& out, const FJsonValue* v, bool pretty, int depth);

static void JsonIndent (std::string& out, bool pretty, int depth)
{
	if (!pretty) return;
	out += "\r\n";
	out.append ((size_t)depth, '\t');
}

static void JsonWriteObject (std::string& out, const FJsonObject& o, bool pretty, int depth)
{
	out += '{';
	bool first = true;
	for (const auto& kv : o.Values)
	{
		if (!first) out += ',';
		first = false;
		JsonIndent (out, pretty, depth + 1);
		JsonQuote (out, kv.Key.S);
		out += pretty ? ": " : ":";
		JsonWriteValue (out, kv.Value.Get (), pretty, depth + 1);
	}
	if (!first) JsonIndent (out, pretty, depth);
	out += '}';
}

static void JsonWriteValue (std::string& out, const FJsonValue* v, bool pretty, int depth)
{
	if (!v) { out += "null"; return; }
	switch (v->Type)
	{
	case EJson::Number:
	{
		char b[64];
		std::snprintf (b, sizeof (b), "%.17g", static_cast<const FJsonValueNumber*> (v)->Value);
		out += b;
		break;
	}
	case EJson::String: JsonQuote (out, static_cast<const FJsonValueString*> (v)->Value.S); break;
	case EJson::Boolean: out += static_cast<const FJsonValueBoolean*> (v)->Value ? "true" : "false"; break;
	case EJson::Array:
	{
		const auto& a = static_cast<const FJsonValueArray*> (v)->Value;
		out += '[';
		for (int32 i = 0; i < a.Num (); i++)
		{
			if (i) out += pretty ? ", " : ",";
			JsonWriteValue (out, a[i].Get (), pretty, depth);
		}
		out += ']';
		break;
	}
	case EJson::Object:
	{
		const auto& o = static_cast<const FJsonValueObject*> (v)->Value;
		if (o) JsonWriteObject (out, *o, pretty, depth);
		else out += "null";
		break;
	}
	default: out += "null";
	}
}

FString FJsonSerializer::Write (const FJsonObject& root, bool pretty)
{
	std::string out;
	JsonWriteObject (out, root, pretty, 0);
	return FString (std::move (out));
}

namespace
{
	struct FJsonParser
	{
		const char* P;
		const char* End;
		int Depth = 0;

		void Space () { while (P < End && (*P == ' ' || *P == '\t' || *P == '\n' || *P == '\r')) P++; }
		bool String (std::string& out)
		{
			if (P >= End || *P != '"') return false;
			P++;
			while (P < End && *P != '"')
			{
				char c = *P++;
				if (c != '\\') { out += c; continue; }
				if (P >= End) return false;
				c = *P++;
				switch (c)
				{
				case 'n': out += '\n'; break;
				case 'r': out += '\r'; break;
				case 't': out += '\t'; break;
				case 'b': out += '\b'; break;
				case 'f': out += '\f'; break;
				case 'u':
				{
					if (End - P < 4) return false;
					unsigned v = (unsigned)std::strtoul (std::string (P, 4).c_str (), nullptr, 16);
					P += 4;
					if (v < 0x80) out += (char)v;
					else if (v < 0x800) { out += (char)(0xC0 | (v >> 6)); out += (char)(0x80 | (v & 0x3F)); }
					else { out += (char)(0xE0 | (v >> 12)); out += (char)(0x80 | ((v >> 6) & 0x3F)); out += (char)(0x80 | (v & 0x3F)); }
					break;
				}
				default: out += c;
				}
			}
			if (P >= End) return false;
			P++;
			return true;
		}
		TSharedPtr<FJsonValue> Value ()
		{
			Space ();
			if (P >= End || ++Depth > 512) return nullptr;
			TSharedPtr<FJsonValue> r;
			if (*P == '{')
			{
				TSharedPtr<FJsonObject> o = Object ();
				if (o) r = TSharedPtr<FJsonValue> (MakeShared<FJsonValueObject> (o));
			}
			else if (*P == '[')
			{
				P++;
				TArray<TSharedPtr<FJsonValue>> a;
				Space ();
				if (P < End && *P == ']') P++;
				else for (;;)
				{
					TSharedPtr<FJsonValue> v = Value ();
					if (!v) { Depth--; return nullptr; }
					a.Add (v);
					Space ();
					if (P < End && *P == ',') { P++; continue; }
					if (P < End && *P == ']') { P++; break; }
					Depth--;
					return nullptr;
				}
				r = TSharedPtr<FJsonValue> (MakeShared<FJsonValueArray> (a));
			}
			else if (*P == '"')
			{
				std::string s;
				if (String (s)) r = TSharedPtr<FJsonValue> (MakeShared<FJsonValueString> (FString (s)));
			}
			else if (!std::strncmp (P, "true", 4)) { P += 4; r = TSharedPtr<FJsonValue> (MakeShared<FJsonValueBoolean> (true)); }
			else if (!std::strncmp (P, "false", 5)) { P += 5; r = TSharedPtr<FJsonValue> (MakeShared<FJsonValueBoolean> (false)); }
			else if (!std::strncmp (P, "null", 4)) { P += 4; r = TSharedPtr<FJsonValue> (MakeShared<FJsonValueNull> ()); }
			else
			{
				char* e = nullptr;
				double d = std::strtod (P, &e);
				if (e && e != P) { P = e; r = TSharedPtr<FJsonValue> (MakeShared<FJsonValueNumber> (d)); }
			}
			Depth--;
			return r;
		}
		TSharedPtr<FJsonObject> Object ()
		{
			Space ();
			if (P >= End || *P != '{') return nullptr;
			P++;
			TSharedPtr<FJsonObject> o (MakeShared<FJsonObject> ());
			Space ();
			if (P < End && *P == '}') { P++; return o; }
			for (;;)
			{
				Space ();
				std::string key;
				if (!String (key)) return nullptr;
				Space ();
				if (P >= End || *P != ':') return nullptr;
				P++;
				TSharedPtr<FJsonValue> v = Value ();
				if (!v) return nullptr;
				o->Values.Add (FString (key), v);
				Space ();
				if (P < End && *P == ',') { P++; continue; }
				if (P < End && *P == '}') { P++; return o; }
				return nullptr;
			}
		}
	};
}

bool FJsonSerializer::Read (const FString& text, TSharedPtr<FJsonObject>& out)
{
	FJsonParser p {text.S.data (), text.S.data () + text.S.size ()};
	out = p.Object ();
	return out.IsValid ();
}

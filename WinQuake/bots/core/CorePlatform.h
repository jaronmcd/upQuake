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
// The rest of the core library the bots use: the command line, paths and files,
// hashes, time, locks, background tasks, a byte archive and JSON.  Included
// at the end of CoreMinimal.h.  Nothing here includes windows.h, whose macros
// (DeleteFile, min, max) would rename the bots' own calls.

#pragma once

#define PLATFORM_WINDOWS	1

/*
==============================================================================

COMMAND LINE AND CONFIG

==============================================================================
*/

struct FCommandLine
{
	static const TCHAR* Get ();
};

struct FParse
{
	static bool Value (const TCHAR* stream, const TCHAR* match, FString& value, bool stoponseparator = true);
	static bool Value (const TCHAR* stream, const TCHAR* match, float& value);
	static bool Value (const TCHAR* stream, const TCHAR* match, double& value);
	static bool Value (const TCHAR* stream, const TCHAR* match, int32& value);
	static bool Value (const TCHAR* stream, const TCHAR* match, uint32& value);
	static bool Param (const TCHAR* stream, const TCHAR* param);
	static bool Token (const TCHAR*& stream, FString& arg, bool useescape);
};

struct FPlatformMisc
{
	static FString GetEnvironmentVariable (const TCHAR* name);
	static int32 NumberOfCores ();
};

struct FConfigCacheIni
{
	bool GetString (const TCHAR*, const TCHAR*, FString&, const FString&) { return false; }
	bool GetInt (const TCHAR*, const TCHAR*, int32&, const FString&) { return false; }
	bool GetFloat (const TCHAR*, const TCHAR*, float&, const FString&) { return false; }
	bool GetBool (const TCHAR*, const TCHAR*, bool&, const FString&) { return false; }
};
extern FConfigCacheIni* GConfig;
inline bool GIsAutomationTesting = false;	// no automation tests run here
extern FString GGameIni;
extern FString GEngineIni;

struct FDefaultValueHelper
{
	static bool ParseInt (const FString& text, int32& out);
	static bool ParseFloat (const FString& text, float& out);
	static bool ParseDouble (const FString& text, double& out);
};

/*
==============================================================================

TIME

==============================================================================
*/

struct FPlatformTime
{
	static double Seconds ();
	static uint32 Cycles () { return (uint32)(Seconds () * 1e6); }
	static uint64 Cycles64 () { return (uint64)(Seconds () * 1e7); }
	static double GetSecondsPerCycle () { return 1e-6; }
	static double GetSecondsPerCycle64 () { return 1e-7; }
};

// This process, and whether another still runs (CorePosix.cpp, CoreWindows.cpp)
struct FPlatformProcess
{
	static uint32 GetCurrentProcessId ();
	static bool IsApplicationRunning (uint32 pid);
};

struct FTimespan
{
	int64 Ticks;	// 100 ns
	FTimespan () : Ticks (0) {}
	explicit FTimespan (int64 t) : Ticks (t) {}
	static FTimespan FromMilliseconds (double ms) { return FTimespan ((int64)(ms * 10000.0)); }
	static FTimespan FromSeconds (double s) { return FTimespan ((int64)(s * 10000000.0)); }
	double GetTotalMilliseconds () const { return (double)Ticks / 10000.0; }
	double GetTotalSeconds () const { return (double)Ticks / 10000000.0; }
};

struct FDateTime
{
	int64 Seconds = 0;	// since the Unix epoch, local time
	static FDateTime Now ();
	static FDateTime UtcNow ();
	FString ToString () const { return ToString ("%Y.%m.%d-%H.%M.%S"); }
	FString ToString (const TCHAR* format) const;
	FString ToIso8601 () const { return ToString ("%Y-%m-%dT%H:%M:%S.000Z"); }
};

/*
==============================================================================

PATHS AND FILES

==============================================================================
*/

struct FPaths
{
	static FString ProjectSavedDir ();
	static FString ProjectDir ();
	static FString ConvertRelativePathToFull (const FString& path);
	static FString ConvertRelativePathToFull (const FString& base, const FString& path);
	static bool IsRelative (const FString& path);
	static FString GetPath (const FString& path);
	static FString GetCleanFilename (const FString& path);
	static FString GetBaseFilename (const FString& path, bool removepath = true);
	static FString GetExtension (const FString& path, bool includedot = false);
	static bool FileExists (const FString& path);
	static bool DirectoryExists (const FString& path);
	static void NormalizeDirectoryName (FString& path);
	static void NormalizeFilename (FString& path);
	static bool IsSamePath (const FString& a, const FString& b);
	static FString Combine (const FString& a) { return a; }
	template <typename... R> static FString Combine (const FString& a, const FString& b, const R&... rest) { return Combine (a / b, FString (rest)...); }
	static bool MakePathRelativeTo (FString&, const TCHAR*) { return false; }
};

class FArchive
{
public:
	virtual ~FArchive () {}
	virtual void Serialize (void* data, int64 count) = 0;
	virtual int64 TotalSize () { return -1; }
	virtual int64 Tell () { return 0; }
	virtual void Seek (int64) {}
	virtual bool Close () { return !Error; }
	virtual void Flush () {}
	bool IsError () const { return Error; }
	bool IsLoading () const { return Loading; }
	bool IsSaving () const { return !Loading; }
	void SetError () { Error = true; }

	// the encodings: a bool is four bytes; a string its length with
	// its terminator, then its characters and the terminator
	template <typename T, typename = std::enable_if_t<std::is_arithmetic_v<T> || std::is_enum_v<T>>>
	FArchive& operator<< (T& v)
	{
		if constexpr (std::is_same_v<T, bool>)
		{
			uint32 u = v ? 1 : 0;
			Serialize (&u, 4);
			v = u != 0;
		}
		else Serialize (&v, sizeof (T));
		return *this;
	}
	FArchive& operator<< (FString& s)
	{
		int32 n = s.IsEmpty () ? 0 : s.Len () + 1;
		Serialize (&n, 4);
		if (Loading)
		{
			if (n <= 0) { s.Empty (); return *this; }
			std::string b ((size_t)n, '\0');
			Serialize (&b[0], n);
			b.resize (std::strlen (b.c_str ()));
			s = FString (b);
		}
		else if (n) Serialize ((void*)*s, n);
		return *this;
	}
	FArchive& operator<< (FVector& v) { return *this << v.X << v.Y << v.Z; }
	FArchive& operator<< (FVector2D& v) { return *this << v.X << v.Y; }
	FArchive& operator<< (FIntVector& v) { return *this << v.X << v.Y << v.Z; }
	template <typename T> FArchive& operator<< (TArray<T>& a)
	{
		int32 n = a.Num ();
		*this << n;
		if (Loading) a.SetNum (n);
		for (T& t : a) *this << t;
		return *this;
	}
protected:
	bool Loading = false;
	bool Error = false;
};

class FMemoryWriter : public FArchive
{
	TArray<uint8>& Bytes;
	int64 Offset = 0;
public:
	explicit FMemoryWriter (TArray<uint8>& bytes, bool = false, bool append = false) : Bytes (bytes) { if (append) Offset = bytes.Num (); }
	void Serialize (void* data, int64 count) override
	{
		if (Offset + count > Bytes.Num ()) Bytes.SetNum ((int32)(Offset + count));
		std::memcpy (Bytes.GetData () + Offset, data, (size_t)count);
		Offset += count;
	}
	int64 TotalSize () override { return Bytes.Num (); }
	int64 Tell () override { return Offset; }
	void Seek (int64 o) override { Offset = o; }
};

class FMemoryReader : public FArchive
{
	const TArray<uint8>& Bytes;
	int64 Offset = 0;
public:
	explicit FMemoryReader (const TArray<uint8>& bytes, bool = false) : Bytes (bytes) { Loading = true; }
	void Serialize (void* data, int64 count) override
	{
		if (Offset + count > Bytes.Num ()) { Error = true; std::memset (data, 0, (size_t)count); return; }
		std::memcpy (data, Bytes.GetData () + Offset, (size_t)count);
		Offset += count;
	}
	int64 TotalSize () override { return Bytes.Num (); }
	int64 Tell () override { return Offset; }
	void Seek (int64 o) override { Offset = o; }
};

enum EFileRead { FILEREAD_None = 0, FILEREAD_NoFail = 1, FILEREAD_Silent = 2, FILEREAD_AllowWrite = 4 };
enum EFileWrite { FILEWRITE_None = 0, FILEWRITE_NoFail = 1, FILEWRITE_NoReplaceExisting = 2, FILEWRITE_EvenIfReadOnly = 4, FILEWRITE_Append = 8, FILEWRITE_AllowRead = 16, FILEWRITE_Silent = 32 };

class IFileManager
{
public:
	static IFileManager& Get ();
	FArchive* CreateFileReader (const TCHAR* path, uint32 flags = 0);
	FArchive* CreateFileWriter (const TCHAR* path, uint32 flags = 0);
	int64 FileSize (const TCHAR* path);
	bool FileExists (const TCHAR* path);
	bool DirectoryExists (const TCHAR* path);
	bool Delete (const TCHAR* path, bool requireexists = false, bool evenreadonly = false, bool quiet = false);
	bool Move (const TCHAR* dest, const TCHAR* src, bool replace = true, bool evenifreadonly = false, bool attributes = false, bool donotretry = false);
	bool MakeDirectory (const TCHAR* path, bool tree = false);
	bool DeleteDirectory (const TCHAR* path, bool requireexists = false, bool tree = false);
	void FindFiles (TArray<FString>& out, const TCHAR* wildcard, bool files, bool directories);
	FDateTime GetTimeStamp (const TCHAR* path);
};

class IFileHandle
{
public:
	virtual ~IFileHandle () {}
	virtual bool Write (const uint8* data, int64 count) = 0;
	virtual bool Read (uint8* data, int64 count) = 0;
	virtual bool Flush (bool fully = false) = 0;
	virtual int64 Size () = 0;
};

class IPlatformFile
{
public:
	bool CreateDirectoryTree (const TCHAR* path);
	bool CreateDirectory (const TCHAR* path);
	IFileHandle* OpenWrite (const TCHAR* path, bool append = false, bool allowread = false);
	IFileHandle* OpenRead (const TCHAR* path, bool allowwrite = false);
	bool DeleteFile (const TCHAR* path);
	bool FileExists (const TCHAR* path);
	bool DirectoryExists (const TCHAR* path);
	int64 FileSize (const TCHAR* path);
	bool MoveFile (const TCHAR* to, const TCHAR* from);
};

class FPlatformFileManager
{
public:
	static FPlatformFileManager& Get ();
	IPlatformFile& GetPlatformFile ();
};

struct FFileHelper
{
	enum class EHashOptions { None };
	enum class EEncodingOptions { AutoDetect, ForceAnsi, ForceUnicode, ForceUTF8, ForceUTF8WithoutBOM };
	static bool LoadFileToArray (TArray<uint8>& out, const TCHAR* path, uint32 flags = 0);
	static bool LoadFileToString (FString& out, const TCHAR* path, EHashOptions = EHashOptions::None, uint32 flags = 0);
	static bool SaveArrayToFile (TArrayView<const uint8> bytes, const TCHAR* path);
	static bool SaveStringToFile (const FString& text, const TCHAR* path, EEncodingOptions = EEncodingOptions::AutoDetect);
	static bool LoadFileToStringArray (TArray<FString>& out, const TCHAR* path);
};

// the one Windows call: replace a file by a move
bool CoreMoveFileReplace (const TCHAR* from, const TCHAR* to);

/*
==============================================================================

HASHES AND IDS

==============================================================================
*/

struct FSHAHash
{
	uint8 Hash[20];
	FSHAHash () { std::memset (Hash, 0, sizeof (Hash)); }
	FString ToString () const;
	void FromString (const FString& s);
	bool operator== (const FSHAHash& o) const { return !std::memcmp (Hash, o.Hash, 20); }
	bool operator!= (const FSHAHash& o) const { return !(*this == o); }
};
struct FSHA1
{
	static FSHAHash HashBuffer (const void* data, uint64 count);
	static void HashBuffer (const void* data, uint64 count, uint8* out);
};

struct FCrc
{
	static const uint32* GetTable ();
	// each character as four bytes, so narrow and wide strings agree
	template <typename C> static uint32 StrCrc32 (const C* data, uint32 crc = 0)
	{
		crc = ~crc;
		while (C c = *data++)
		{
			uint32 ch = (uint32)(std::make_unsigned_t<C>)c;
			for (int i = 0; i < 4; i++, ch >>= 8) crc = (crc >> 8) ^ GetTable ()[(crc ^ ch) & 0xff];
		}
		return ~crc;
	}
	static uint32 MemCrc32 (const void* data, int32 count, uint32 crc = 0)
	{
		crc = ~crc;
		const uint8* p = (const uint8*)data;
		for (int32 i = 0; i < count; i++) crc = (crc >> 8) ^ GetTable ()[(crc ^ p[i]) & 0xff];
		return ~crc;
	}
	template <typename C> static uint32 Strihash_DEPRECATED (const C* data) { return StrCrc32 (data); }
};

namespace EGuidFormats { enum Type { Digits, DigitsLower, DigitsWithHyphens, DigitsWithHyphensLower } ; }
struct FGuid
{
	uint32 A = 0, B = 0, C = 0, D = 0;
	static FGuid NewGuid ();
	bool IsValid () const { return (A | B | C | D) != 0; }
	FString ToString (EGuidFormats::Type format = EGuidFormats::Digits) const;
};

/*
==============================================================================

LOCKS AND TASKS

==============================================================================
*/

class FCriticalSection
{
	std::recursive_mutex M;
public:
	void Lock () { M.lock (); }
	void Unlock () { M.unlock (); }
	bool TryLock () { return M.try_lock (); }
};
class FScopeLock
{
	FCriticalSection* C;
public:
	explicit FScopeLock (FCriticalSection* c) : C (c) { C->Lock (); }
	~FScopeLock () { C->Unlock (); }
	FScopeLock (const FScopeLock&) = delete;
	FScopeLock& operator= (const FScopeLock&) = delete;
};

// a lock every process on the machine shares, by name
class FSystemWideCriticalSection
{
	void* Mutex = nullptr;
public:
	explicit FSystemWideCriticalSection (const FString& name, FTimespan timeout = FTimespan ());
	~FSystemWideCriticalSection ();
	bool IsValid () const { return Mutex != nullptr; }
	void Release ();
	FSystemWideCriticalSection (const FSystemWideCriticalSection&) = delete;
	FSystemWideCriticalSection& operator= (const FSystemWideCriticalSection&) = delete;
};

namespace UE::Tasks
{
	enum class ETaskPriority { High, Normal, BackgroundHigh, BackgroundNormal, BackgroundLow };

	class FCancellationToken
	{
		std::atomic<bool> Canceled {false};
	public:
		void Cancel () { Canceled = true; }
		bool IsCanceled () const { return Canceled; }
	};

	template <typename R> struct TTaskState
	{
		std::mutex M;
		std::condition_variable Done;
		std::atomic<bool> bCompleted {false};
		std::optional<R> Result;
	};

	// a handle to work on its own thread; letting go of the handle lets the
	// work finish unseen
	template <typename R>
	class TTask
	{
	public:
		std::shared_ptr<TTaskState<R>> State;
		TTask () {}
		bool IsValid () const { return State != nullptr; }
		bool IsCompleted () const { return State && State->bCompleted.load (); }
		bool Wait () const
		{
			if (!State) return false;
			std::unique_lock<std::mutex> l (State->M);
			State->Done.wait (l, [&] { return State->bCompleted.load (); });
			return true;
		}
		R& GetResult () { Wait (); return *State->Result; }
	};

	template <typename F>
	TTask<std::invoke_result_t<F>> Launch (const TCHAR*, F&& work, ETaskPriority = ETaskPriority::Normal)
	{
		using R = std::invoke_result_t<F>;
		TTask<R> task;
		task.State = std::make_shared<TTaskState<R>> ();
		std::thread ([state = task.State, w = std::forward<F> (work)] () mutable
		{
			R r = w ();
			{
				std::lock_guard<std::mutex> l (state->M);
				state->Result.emplace (std::move (r));
				state->bCompleted = true;
			}
			state->Done.notify_all ();
		}).detach ();
		return task;
	}
}

/*
==============================================================================

ALGORITHMS

==============================================================================
*/

namespace Algo
{
	template <typename C> void Reverse (C& c) { std::reverse (c.begin (), c.end ()); }
	template <typename C, typename P> void Sort (C& c, P p) { c.Sort (p); }
	template <typename C> void Sort (C& c) { c.Sort (); }
	template <typename C, typename P> void StableSort (C& c, P p) { c.StableSort (p); }
	template <typename C, typename V> auto Find (C& c, const V& v) { return c.FindByKey (v); }
	template <typename C, typename P> auto FindByPredicate (C& c, P p) { return c.FindByPredicate (p); }
	template <typename C, typename P> bool AnyOf (const C& c, P p) { for (const auto& e : c) if (p (e)) return true; return false; }
	template <typename C, typename P> bool AllOf (const C& c, P p) { for (const auto& e : c) if (!p (e)) return false; return true; }
	template <typename C, typename P> bool NoneOf (const C& c, P p) { return !AnyOf (c, p); }
	template <typename C, typename P> int32 CountIf (const C& c, P p) { int32 n = 0; for (const auto& e : c) n += p (e) ? 1 : 0; return n; }
	template <typename C, typename V> void Fill (C& c, const V& v) { for (auto& e : c) e = v; }
}

/*
==============================================================================

JSON

==============================================================================
*/

enum class EJson { None, Null, String, Number, Boolean, Array, Object };
class FJsonObject;

class FJsonValue
{
public:
	EJson Type = EJson::None;
	virtual ~FJsonValue () {}
	virtual bool TryGetNumber (double& out) const { return false; }
	virtual bool TryGetString (FString& out) const { return false; }
	virtual bool TryGetBool (bool& out) const { return false; }
	virtual bool TryGetArray (const TArray<TSharedPtr<FJsonValue>>*& out) const { return false; }
	virtual bool TryGetObject (const TSharedPtr<FJsonObject>*& out) const { return false; }
	bool TryGetNumber (float& out) const { double d; if (!TryGetNumber (d)) return false; out = (float)d; return true; }
	bool TryGetNumber (int32& out) const
	{
		double d;
		if (!TryGetNumber (d) || !(d >= (double)MIN_int32 && d <= (double)MAX_int32)) return false;
		out = (int32)(d >= 0 ? d + 0.5 : d - 0.5);
		return true;
	}
	bool TryGetNumber (uint32& out) const
	{
		double d;
		if (!TryGetNumber (d) || !(d >= 0 && d <= (double)MAX_uint32)) return false;
		out = (uint32)(d + 0.5);
		return true;
	}
	bool TryGetNumber (int64& out) const
	{
		double d;
		if (!TryGetNumber (d) || !(d >= -9.2e18 && d <= 9.2e18)) return false;
		out = (int64)(d >= 0 ? d + 0.5 : d - 0.5);
		return true;
	}
	double AsNumber () const { double d = 0; TryGetNumber (d); return d; }
	FString AsString () const { FString s; TryGetString (s); return s; }
	bool AsBool () const { bool b = false; TryGetBool (b); return b; }
	const TArray<TSharedPtr<FJsonValue>>& AsArray () const;
	TSharedPtr<FJsonObject> AsObject () const;
	bool IsNull () const { return Type == EJson::Null || Type == EJson::None; }
};

class FJsonValueNumber : public FJsonValue
{
public:
	double Value;
	explicit FJsonValueNumber (double v) : Value (v) { Type = EJson::Number; }
	bool TryGetNumber (double& out) const override { out = Value; return true; }
	bool TryGetString (FString& out) const override { out = FString::SanitizeFloat (Value, 0); return true; }
	bool TryGetBool (bool& out) const override { out = Value != 0; return true; }
};
class FJsonValueString : public FJsonValue
{
public:
	FString Value;
	explicit FJsonValueString (const FString& v) : Value (v) { Type = EJson::String; }
	bool TryGetString (FString& out) const override { out = Value; return true; }
	bool TryGetNumber (double& out) const override
	{
		if (!Value.IsNumeric ()) return false;
		out = FCString::Atod (*Value);
		return true;
	}
	bool TryGetBool (bool& out) const override
	{
		if (Value.Equals ("true", ESearchCase::IgnoreCase)) { out = true; return true; }
		if (Value.Equals ("false", ESearchCase::IgnoreCase)) { out = false; return true; }
		return false;
	}
};
class FJsonValueBoolean : public FJsonValue
{
public:
	bool Value;
	explicit FJsonValueBoolean (bool v) : Value (v) { Type = EJson::Boolean; }
	bool TryGetBool (bool& out) const override { out = Value; return true; }
	bool TryGetNumber (double& out) const override { out = Value ? 1 : 0; return true; }
	bool TryGetString (FString& out) const override { out = Value ? "true" : "false"; return true; }
};
class FJsonValueNull : public FJsonValue
{
public:
	FJsonValueNull () { Type = EJson::Null; }
};
class FJsonValueArray : public FJsonValue
{
public:
	TArray<TSharedPtr<FJsonValue>> Value;
	explicit FJsonValueArray (const TArray<TSharedPtr<FJsonValue>>& v) : Value (v) { Type = EJson::Array; }
	bool TryGetArray (const TArray<TSharedPtr<FJsonValue>>*& out) const override { out = &Value; return true; }
};
class FJsonValueObject : public FJsonValue
{
public:
	TSharedPtr<FJsonObject> Value;
	explicit FJsonValueObject (const TSharedPtr<FJsonObject>& v) : Value (v) { Type = EJson::Object; }
	bool TryGetObject (const TSharedPtr<FJsonObject>*& out) const override { out = &Value; return true; }
};

class FJsonObject
{
public:
	TMap<FString, TSharedPtr<FJsonValue>> Values;

	TSharedPtr<FJsonValue> TryGetField (const FString& f) const { const TSharedPtr<FJsonValue>* v = Values.Find (f); return v ? *v : TSharedPtr<FJsonValue> (); }
	bool HasField (const FString& f) const { return Values.Contains (f); }
	void RemoveField (const FString& f) { Values.Remove (f); }
	void SetField (const FString& f, const TSharedPtr<FJsonValue>& v) { Values.Add (f, v); }
	void SetNumberField (const FString& f, double v) { Values.Add (f, TSharedPtr<FJsonValue> (MakeShared<FJsonValueNumber> (v))); }
	void SetStringField (const FString& f, const FString& v) { Values.Add (f, TSharedPtr<FJsonValue> (MakeShared<FJsonValueString> (v))); }
	void SetBoolField (const FString& f, bool v) { Values.Add (f, TSharedPtr<FJsonValue> (MakeShared<FJsonValueBoolean> (v))); }
	void SetArrayField (const FString& f, const TArray<TSharedPtr<FJsonValue>>& v) { Values.Add (f, TSharedPtr<FJsonValue> (MakeShared<FJsonValueArray> (v))); }
	void SetObjectField (const FString& f, const TSharedPtr<FJsonObject>& v) { Values.Add (f, TSharedPtr<FJsonValue> (MakeShared<FJsonValueObject> (v))); }
	void SetObjectField (const FString& f, const TSharedRef<FJsonObject>& v) { SetObjectField (f, TSharedPtr<FJsonObject> (v)); }

	template <typename T> bool TryGetNumberField (const FString& f, T& out) const { auto v = TryGetField (f); return v && v->TryGetNumber (out); }
	bool TryGetStringField (const FString& f, FString& out) const { auto v = TryGetField (f); return v && v->TryGetString (out); }
	bool TryGetBoolField (const FString& f, bool& out) const { auto v = TryGetField (f); return v && v->TryGetBool (out); }
	bool TryGetArrayField (const FString& f, const TArray<TSharedPtr<FJsonValue>>*& out) const { auto v = TryGetField (f); return v && v->TryGetArray (out); }
	bool TryGetObjectField (const FString& f, const TSharedPtr<FJsonObject>*& out) const { auto v = TryGetField (f); return v && v->TryGetObject (out); }
	double GetNumberField (const FString& f) const { auto v = TryGetField (f); return v ? v->AsNumber () : 0; }
	int32 GetIntegerField (const FString& f) const { int32 n = 0; TryGetNumberField (f, n); return n; }
	FString GetStringField (const FString& f) const { auto v = TryGetField (f); return v ? v->AsString () : FString (); }
	bool GetBoolField (const FString& f) const { auto v = TryGetField (f); return v ? v->AsBool () : false; }
	const TArray<TSharedPtr<FJsonValue>>& GetArrayField (const FString& f) const;
	const TSharedPtr<FJsonObject>& GetObjectField (const FString& f) const;
};

template <typename C = TCHAR> struct TPrettyJsonPrintPolicy { static constexpr bool Pretty = true; };
template <typename C = TCHAR> struct TCondensedJsonPrintPolicy { static constexpr bool Pretty = false; };

template <typename C = TCHAR, typename P = TPrettyJsonPrintPolicy<C>>
class TJsonWriter
{
public:
	FString* Out;
	explicit TJsonWriter (FString* out) : Out (out) {}
	static constexpr bool Pretty = P::Pretty;
};
template <typename C = TCHAR, typename P = TPrettyJsonPrintPolicy<C>>
struct TJsonWriterFactory
{
	static TSharedRef<TJsonWriter<C, P>> Create (FString* out) { return MakeShared<TJsonWriter<C, P>> (out); }
};
template <typename C = TCHAR>
class TJsonReader
{
public:
	FString Text;
	explicit TJsonReader (const FString& t) : Text (t) {}
};
template <typename C = TCHAR>
struct TJsonReaderFactory
{
	static TSharedRef<TJsonReader<C>> Create (const FString& text) { return MakeShared<TJsonReader<C>> (text); }
};

struct FJsonSerializer
{
	static FString Write (const FJsonObject& root, bool pretty);
	static bool Read (const FString& text, TSharedPtr<FJsonObject>& out);
	template <typename C, typename P> static bool Serialize (const TSharedRef<FJsonObject>& root, const TSharedRef<TJsonWriter<C, P>>& writer)
	{
		*writer->Out += Write (*root, P::Pretty);
		return true;
	}
	template <typename C, typename P> static bool Serialize (const TSharedPtr<FJsonObject>& root, const TSharedRef<TJsonWriter<C, P>>& writer)
	{
		if (!root) return false;
		*writer->Out += Write (*root, P::Pretty);
		return true;
	}
	template <typename C> static bool Deserialize (const TSharedRef<TJsonReader<C>>& reader, TSharedPtr<FJsonObject>& out) { return Read (reader->Text, out); }
};

/*
==============================================================================

THE BRIDGE'S OWN HOOKS

==============================================================================
*/

// the console's printing, from any thread: other threads' lines wait for
// the main thread's next CoreLogFlush
void CoreLogFlush ();
// the game's directory, for Saved and the command line, set by the bridge
void CoreSetEngine (const char* gamedir, int argc, const char** argv);

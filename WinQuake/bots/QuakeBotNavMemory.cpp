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
#include "QuakeBotNavMemory.h"
#include "QuakeAtomicFile.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Misc/SecureHash.h"
#include "Serialization/Archive.h"

namespace
{
    constexpr uint32 Magic=0x4d4e4251,Version=2,LegacyVersion=1;
    constexpr int32 HashSize=20,MemoryHeaderSize=16,EntrySize=56,LegacyEntrySize=52,MaxMapName=64;
    constexpr int32 MaxFileSize=MemoryHeaderSize+MaxMapName+HashSize*4+FQuakeBotNavMemory::MaxEntries*EntrySize;
    using FIdentity=FQuakeBotNavMemory::FIdentity;
    using FEntry=FQuakeBotNavMemory::FEntry;
    FCriticalSection ClearMutex;
    TMap<FString,uint64> ClearEpochs;
    uint64 ClearSequence=0;

    bool ValidMap(const FString& Name)
    {
        if (Name.IsEmpty() || Name.Len()>MaxMapName) return false;
        for (TCHAR C : Name)
            if (!((C>='a' && C<='z') || (C>='A' && C<='Z') || (C>='0' && C<='9') || C=='_' || C=='-' || C==':')) return false;
        return true;
    }
    // Another game's map is q2:q2dm1, which Windows has no file for. No map of Quake's has an @.
    FString FileName(const FString& MapName)
    { return MapName.ToLower().Replace(TEXT(":"),TEXT("@")); }
    bool ValidHash(const FString& Hash)
    {
        if (Hash.Len()!=HashSize*2) return false;
        for (TCHAR C : Hash)
            if (!((C>='0' && C<='9') || (C>='a' && C<='f') || (C>='A' && C<='F'))) return false;
        return true;
    }
    bool ValidIdentity(const FIdentity& Identity)
    { return ValidMap(Identity.MapName) && ValidHash(Identity.BspHash) && ValidHash(Identity.GraphHash) && ValidHash(Identity.MovementHash); }
    FString PathFor(const FString& MapName,const FString& Directory,int32 Player=0)
    {
        // Prefix also keeps Windows device names such as CON from becoming a filename.
        return FPaths::ConvertRelativePathToFull(FPaths::Combine(Directory.IsEmpty() ? FQuakeBotNavMemory::GetDirectory() : Directory,
            TEXT("map-")+FileName(MapName)+(Player ? FString::Printf(TEXT("@player%d"),Player) : FString())+TEXT(".qbnm")));
    }
    bool ValidVector(const FVector& V)
    { return !V.ContainsNaN() && V.GetAbsMax()<=1048576.0; }
    bool ValidEntry(const FEntry& Entry)
    {
        return (Entry.Kind==EQuakeBotNavTraversal::Walk || Entry.Kind==EQuakeBotNavTraversal::Swim) &&
            Entry.Traversals>0 && ValidVector(Entry.From) && ValidVector(Entry.To) &&
            FVector::DistSquared(Entry.From,Entry.To)>=1.0 && FVector::DistSquared(Entry.From,Entry.To)<=8192.0*8192.0 &&
            Entry.Bounds.IsValid && ValidVector(Entry.Bounds.Min) && ValidVector(Entry.Bounds.Max) &&
            Entry.Bounds.Min.X<=Entry.Bounds.Max.X && Entry.Bounds.Min.Y<=Entry.Bounds.Max.Y && Entry.Bounds.Min.Z<=Entry.Bounds.Max.Z &&
            Entry.Bounds.GetSize().GetAbsMax()<=8192.0 && Entry.Bounds.IsInsideOrOn(Entry.From+FVector(0,0,24)) &&
            Entry.Bounds.ExpandBy(24).IsInsideOrOn(Entry.To+FVector(0,0,24));
    }
    bool UniqueEntry(TConstArrayView<FEntry> Prior,const FEntry& Entry)
    {
        for (const FEntry& Other : Prior)
            if (Other.From.Equals(Entry.From,.001) && Other.To.Equals(Entry.To,.001)) return false;
        return true;
    }
    void U32(TArray<uint8>& Out,uint32 Value)
    { for (int32 I=0; I<4; ++I) Out.Add(uint8(Value>>(I*8))); }
    void Vector(TArray<uint8>& Out,const FVector& Value)
    {
        for (int32 I=0; I<3; ++I)
        { const float Number=static_cast<float>(Value[I]); uint32 Word; FMemory::Memcpy(&Word,&Number,4); U32(Out,Word); }
    }
    void Hash(TArray<uint8>& Out,const FString& Value)
    { FSHAHash Digest; Digest.FromString(Value); Out.Append(Digest.Hash,HashSize); }
    struct FReader
    {
        TConstArrayView<uint8> Bytes; int32 Offset=0;
        bool U32(uint32& Out)
        {
            if (Offset+4>Bytes.Num()) return false;
            Out=uint32(Bytes[Offset])|(uint32(Bytes[Offset+1])<<8)|(uint32(Bytes[Offset+2])<<16)|(uint32(Bytes[Offset+3])<<24); Offset+=4; return true;
        }
        bool Vector(FVector& Out)
        {
            for (int32 I=0; I<3; ++I)
            { uint32 Word; float Number; if (!U32(Word)) return false; FMemory::Memcpy(&Number,&Word,4); Out[I]=Number; }
            return ValidVector(Out);
        }
        bool Hash(FString& Out)
        {
            if (Offset+HashSize>Bytes.Num()) return false;
            FSHAHash Digest; FMemory::Memcpy(Digest.Hash,Bytes.GetData()+Offset,HashSize); Offset+=HashSize; Out=Digest.ToString(); return true;
        }
    };
}

FString FQuakeBotNavMemory::GetDirectory()
{ return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()/TEXT("BotNavigationMemory")); }

FString FQuakeBotNavMemory::HashBytes(TConstArrayView<uint8> Bytes)
{ return FSHA1::HashBuffer(Bytes.GetData(),Bytes.Num()).ToString(); }

FQuakeBotNavMemory::ELoadResult FQuakeBotNavMemory::Load(const FIdentity& Expected,TArray<FEntry>& Out,FString& Error,const FString& Directory)
{
    Out.Reset(); Error.Reset();
    if (!ValidIdentity(Expected)) { Error=TEXT("Invalid navigation memory identity"); return ELoadResult::Error; }
    auto& Files=IFileManager::Get();
    FString Path=PathFor(Expected.MapName,Directory,Expected.Player);
    if (Expected.Player && !Files.FileExists(*Path)) Path=PathFor(Expected.MapName,Directory); // where every game's once were
    TUniquePtr<FArchive> File(Files.CreateFileReader(*Path,FILEREAD_Silent));
    if (!File)
    {
        if (!Files.FileExists(*Path)) return ELoadResult::Missing;
        Error=TEXT("Cannot read navigation memory"); return ELoadResult::Error;
    }
    const int64 Size=File->TotalSize();
    auto Reject=[&](const TCHAR* Why) { Error=Why; return ELoadResult::Rejected; };
    if (Size<MemoryHeaderSize+HashSize*4+1 || Size>MaxFileSize) return Reject(TEXT("Navigation memory size is invalid"));
    TArray<uint8> Bytes; Bytes.SetNumUninitialized(static_cast<int32>(Size));
    File->Serialize(Bytes.GetData(),Bytes.Num());
    if (File->IsError() || !File->Close()) { Error=TEXT("Cannot read complete navigation memory"); return ELoadResult::Error; }
    FSHAHash Checksum=FSHA1::HashBuffer(Bytes.GetData(),Bytes.Num()-HashSize);
    if (FMemory::Memcmp(Checksum.Hash,Bytes.GetData()+Bytes.Num()-HashSize,HashSize)!=0) return Reject(TEXT("Navigation memory checksum mismatch"));
    FReader Reader{MakeArrayView(Bytes).Left(Bytes.Num()-HashSize)};
    uint32 FileMagic,FileVersion,MapLength,Count;
    if (!Reader.U32(FileMagic) || !Reader.U32(FileVersion) || !Reader.U32(MapLength) || !Reader.U32(Count) ||
        FileMagic!=Magic || (FileVersion!=Version && FileVersion!=LegacyVersion) || MapLength==0 || MapLength>MaxMapName || Count>MaxEntries ||
        Size!=MemoryHeaderSize+int64(MapLength)+HashSize*4+int64(Count)*(FileVersion==LegacyVersion ? LegacyEntrySize : EntrySize))
        return Reject(TEXT("Navigation memory header is unsupported or malformed"));
    FIdentity Actual;
    for (uint32 I=0; I<MapLength; ++I) Actual.MapName.AppendChar(TCHAR(Bytes[Reader.Offset++]));
    if (!Reader.Hash(Actual.BspHash) || !Reader.Hash(Actual.GraphHash) || !Reader.Hash(Actual.MovementHash) || !ValidIdentity(Actual))
        return Reject(TEXT("Navigation memory identity is malformed"));
    // The navigation the routes were learned over may since have changed (its
    // generator improved, or a map's .nav file added or taken away). Routes
    // are kept as floor positions, never node numbers, and each is walked
    // again in the world before it's taken back, so a new graph is no reason
    // to forget them; a different map or different movement is.
    if (!Actual.MapName.Equals(Expected.MapName,ESearchCase::IgnoreCase) || !Actual.BspHash.Equals(Expected.BspHash,ESearchCase::IgnoreCase) ||
        !Actual.MovementHash.Equals(Expected.MovementHash,ESearchCase::IgnoreCase))
        return ELoadResult::Stale;
    TArray<FEntry> Loaded; Loaded.Reserve(static_cast<int32>(Count));
    for (uint32 I=0; I<Count; ++I)
    {
        FEntry Entry; FVector Min,Max;
        if (!Reader.Vector(Entry.From) || !Reader.Vector(Entry.To) || !Reader.Vector(Min) || !Reader.Vector(Max) || !Reader.U32(Entry.Traversals))
            return Reject(TEXT("Navigation memory walk is malformed"));
        uint32 Kind=0;
        if (FileVersion==Version && (!Reader.U32(Kind) || Kind>static_cast<uint32>(EQuakeBotNavTraversal::Swim)))
            return Reject(TEXT("Navigation memory traversal kind is unsupported"));
        Entry.Kind=static_cast<EQuakeBotNavTraversal>(Kind);
        Entry.Bounds=FBox(Min,Max);
        if (!ValidEntry(Entry) || !UniqueEntry(Loaded,Entry)) return Reject(TEXT("Navigation memory walk is invalid or duplicated"));
        Loaded.Add(Entry);
    }
    Out=MoveTemp(Loaded); return ELoadResult::Loaded;
}

int32 FQuakeBotNavMemory::AddBrain(const FIdentity& Identity,TArray<FEntry>& Entries,const FString& Brain)
{
    TArray<FEntry> Known; FString Error;
    if (Brain.IsEmpty() || Load(Identity,Known,Error,Brain)!=ELoadResult::Loaded) return 0;
    const int32 Own=Entries.Num();
    for (const FEntry& Entry : Known)
    {
        if (Entries.Num()>=MaxEntries) break;
        if (UniqueEntry(Entries,Entry)) Entries.Add(Entry);
    }
    return Entries.Num()-Own;
}

bool FQuakeBotNavMemory::Save(const FIdentity& Identity,TConstArrayView<FEntry> Entries,FString& Error,const FString& Directory)
{
    Error.Reset();
    if (!ValidIdentity(Identity) || Entries.Num()>MaxEntries) { Error=TEXT("Invalid navigation memory identity or count"); return false; }
    TArray<FEntry> Stored; Stored.Reserve(Entries.Num());
    for (int32 I=0; I<Entries.Num(); ++I)
    {
        FEntry Entry=Entries[I];
        if (!ValidEntry(Entry)) { Error=TEXT("Only valid successful navigation walks can be saved"); return false; }
        // Quake coordinates are floats; validate their disk representation as
        // well, so narrowing cannot create a duplicate or invalid snapshot.
        for (FVector* V : {&Entry.From,&Entry.To,&Entry.Bounds.Min,&Entry.Bounds.Max})
            for (int32 Axis=0; Axis<3; ++Axis) (*V)[Axis]=static_cast<float>((*V)[Axis]);
        if (!ValidEntry(Entry) || !UniqueEntry(Stored,Entry)) { Error=TEXT("Only unique successful navigation walks can be saved"); return false; }
        Stored.Add(Entry);
    }
    TArray<uint8> Bytes; Bytes.Reserve(MemoryHeaderSize+Identity.MapName.Len()+HashSize*4+Entries.Num()*EntrySize);
    U32(Bytes,Magic); U32(Bytes,Version); U32(Bytes,Identity.MapName.Len()); U32(Bytes,Entries.Num());
    for (TCHAR C : Identity.MapName.ToLower()) Bytes.Add(static_cast<uint8>(C));
    Hash(Bytes,Identity.BspHash); Hash(Bytes,Identity.GraphHash); Hash(Bytes,Identity.MovementHash);
    for (const FEntry& Entry : Stored)
    {
        Vector(Bytes,Entry.From); Vector(Bytes,Entry.To); Vector(Bytes,Entry.Bounds.Min); Vector(Bytes,Entry.Bounds.Max);
        U32(Bytes,Entry.Traversals); U32(Bytes,static_cast<uint32>(Entry.Kind));
    }
    FSHAHash Checksum=FSHA1::HashBuffer(Bytes.GetData(),Bytes.Num()); Bytes.Append(Checksum.Hash,HashSize);
    if (QuakeAtomicFile::Write(PathFor(Identity.MapName,Directory,Identity.Player),Bytes,Error)) return true;
    Error=TEXT("Navigation memory: ")+Error; return false;
}

bool FQuakeBotNavMemory::Clear(const FString& MapName,FString& Error,const FString& Directory)
{
    Error.Reset();
    if (!ValidMap(MapName)) { Error=TEXT("Invalid navigation memory map name"); return false; }
    for (const int32 Player : {0,2,3})
        if (!IFileManager::Get().Delete(*PathFor(MapName,Directory,Player),false,false,true)) { Error=TEXT("Cannot clear navigation memory for this map"); return false; }
    FScopeLock Lock(&ClearMutex);
    ClearEpochs.Add(MapName.ToLower(),++ClearSequence);
    return true;
}

uint64 FQuakeBotNavMemory::GetClearEpoch(const FString& MapName)
{
    FScopeLock Lock(&ClearMutex);
    return ClearEpochs.FindRef(MapName.ToLower());
}

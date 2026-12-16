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
#pragma once

#include "QuakeCServer.h"

namespace QuakeCMotion
{
    inline constexpr int32 OnGround = 512;

    inline int32 TraceMode(float MoveType, float Solidity)
    {
        if (MoveType == 9.f) return 2;
        return Solidity == 0.f || Solidity == 1.f ? 1 : 0;
    }

    struct FEdict
    {
        int32 Entity;
        uint64 Generation;

        bool IsCurrent(const FQuakeCEntityHost& Host) const
        {
            return Host.IsAlive(Entity) && Host.GetEntityGeneration(Entity) == Generation;
        }
    };

    // Resolve offsets on first use for this operation's program. A world
    // callback may mutate the host, so every read obtains the current view.
    class FFieldAccess
    {
    public:
        explicit FFieldAccess(FQuakeCServer& InServer) : Server(InServer) {}

        struct FField { const TCHAR* Name; int32 Offset = INDEX_NONE; };
        FField Origin{TEXT("origin")}, Velocity{TEXT("velocity")};
        FField MoveType{TEXT("movetype")}, Flags{TEXT("flags")}, Ground{TEXT("groundentity")}, Solid{TEXT("solid")};
        FField Mins{TEXT("mins")}, Maxs{TEXT("maxs")};

        bool ReadWord(int32 Entity, FField& Field, uint32& Value, FString& Error)
        {
            if (!Resolve(Field, Error)) return false;
            const auto Words = Server.GetHost().ViewLiveEntityFields(Entity);
            if (!Words.IsValidIndex(Field.Offset)) return InvalidField(Field, Error);
            Value = Words[Field.Offset];
            return true;
        }

        bool ReadRawNumber(int32 Entity, FField& Field, float& Value, FString& Error)
        {
            uint32 Word;
            if (!ReadWord(Entity, Field, Word, Error)) return false;
            FMemory::Memcpy(&Value, &Word, sizeof(Value));
            return true;
        }

        bool ReadNumber(int32 Entity, FField& Field, float& Value, FString& Error)
        {
            if (!ReadRawNumber(Entity, Field, Value, Error)) return false;
            if (FMath::IsFinite(Value)) return true;
            return InvalidField(Field, Error);
        }

        bool ReadVectorComponents(int32 Entity, FField& Field, float (&Parts)[3], FString& Error)
        {
            if (!Resolve(Field, Error)) return false;
            const auto Words = Server.GetHost().ViewLiveEntityFields(Entity);
            if (!Words.IsValidIndex(Field.Offset + 2)) return InvalidField(Field, Error);
            FMemory::Memcpy(Parts, Words.GetData() + Field.Offset, sizeof(Parts));
            return true;
        }

        bool ReadVector(int32 Entity, FField& Field, FVector& Value, FString& Error)
        {
            float Parts[3];
            if (!ReadVectorComponents(Entity, Field, Parts, Error)) return false;
            if (!FMath::IsFinite(Parts[0]) || !FMath::IsFinite(Parts[1]) || !FMath::IsFinite(Parts[2]))
                return InvalidField(Field, Error);
            Value = FVector(Parts[0], Parts[1], Parts[2]);
            return true;
        }

        bool ReadBounds(int32 Entity, FField& Minimum, FField& Maximum, FBox& Out, FString& Error)
        {
            FVector Min, Max;
            if (!ReadVector(Entity, Minimum, Min, Error) || !ReadVector(Entity, Maximum, Max, Error)) return false;
            Out = FBox(Min, Max);
            return true;
        }

        bool WriteNumber(int32 Entity, FField& Field, float Value, FString& Error)
        {
            if (!FMath::IsFinite(Value)) return InvalidField(Field, Error);
            uint32 Word;
            FMemory::Memcpy(&Word, &Value, sizeof(Word));
            return WriteWord(Entity, Field, Word, Error);
        }

        bool WriteWord(int32 Entity, FField& Field, uint32 Word, FString& Error)
        {
            return Resolve(Field, Error) && Server.GetHost().WriteEntityField(Entity, Field.Offset, 1, &Word, Error);
        }

        bool WriteVector(int32 Entity, FField& Field, const FVector& Value, FString& Error)
        {
            if (Value.ContainsNaN() || Value.GetAbsMax() > MAX_flt) return InvalidField(Field, Error);
            const float Parts[3] = {static_cast<float>(Value.X), static_cast<float>(Value.Y), static_cast<float>(Value.Z)};
            uint32 Words[3];
            FMemory::Memcpy(Words, Parts, sizeof(Words));
            return Resolve(Field, Error) && Server.GetHost().WriteEntityField(Entity, Field.Offset, 3, Words, Error);
        }

    private:
        static bool InvalidField(const FField& Field, FString& Error)
        {
            Error = FString::Printf(TEXT("Invalid QuakeC motion field %s"), Field.Name);
            return false;
        }

        bool Resolve(FField& Field, FString& Error)
        {
            if (Field.Offset != INDEX_NONE) return true;
            FQuakeCDefinition Definition;
            if (Server.GetProgram().FindField(Field.Name, Definition))
            {
                Field.Offset = Definition.Offset;
                return true;
            }
            Error = FString::Printf(TEXT("Missing QuakeC motion field %s"), Field.Name);
            return false;
        }

        FQuakeCServer& Server;
    };
}

namespace QuakeCPusher
{
    using QuakeCMotion::FEdict;
    using QuakeCMotion::OnGround;

    class FFields : public QuakeCMotion::FFieldAccess
    {
    public:
        using FFieldAccess::FFieldAccess;
        FField LocalTime{TEXT("ltime")}, NextThink{TEXT("nextthink")}, Think{TEXT("think")}, Blocked{TEXT("blocked")};
        FField AbsMin{TEXT("absmin")}, AbsMax{TEXT("absmax")};
    };
}

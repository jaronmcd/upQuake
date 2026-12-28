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

#include "CoreMinimal.h"
#include <atomic>

namespace QuakeCContactMotion
{
    inline constexpr int32 MaxSlideSweeps = 4;
    inline constexpr double FloorNormalZ = .7;
    inline constexpr double StepHeight = 18.0;
    // Whether the map is Quake III's, where meeting one plane twice in a frame
    // pushes off it, as SV_FlyMove has it. Set as a map loads, read by workers.
    inline std::atomic<bool> bNudgesOffPlanes{false};

    inline FVector ClipVelocity(const FVector& Velocity, const FVector& PlaneNormal, double Restitution = 0.0)
    {
        FVector Result = Restitution == 0.0
            ? FVector::VectorPlaneProject(Velocity, PlaneNormal)
            : Velocity - (1.0 + Restitution) * Velocity.ProjectOnToNormal(PlaneNormal);
        for (int32 Axis = 0; Axis < 3; ++Axis)
        {
            if (FMath::Abs(Result[Axis]) < .1)
            {
                Result[Axis] = 0.0;
            }
        }
        return Result;
    }

    /** Advances the collision constraints for one frame. The caller owns hull sweeps,
     * impact callbacks, and writing the accepted motion back to the entity. */
    class FSlide
    {
    public:
        FSlide(const FVector& Velocity, double Seconds)
            : FrameVelocity(Velocity), SegmentVelocity(Velocity), RemainingSeconds(Seconds) {}

        FVector Destination(const FVector& Origin, const FVector& Velocity) const
        {
            return Origin + Velocity * RemainingSeconds;
        }

        void BeginSegment(const FVector& Velocity)
        {
            SegmentVelocity = Velocity;
            Planes.Reset();
        }

        bool ResolveImpact(float Fraction, const FVector& Normal, FVector& Velocity)
        {
            RemainingSeconds -= RemainingSeconds * Fraction;
            if (bNudgesOffPlanes && Planes.ContainsByPredicate([&](const FVector& Plane) { return FVector::DotProduct(Plane, Normal) > .99; }))
            {
                Velocity += Normal;
                return true;
            }
            Planes.Add(Normal);

            FVector Candidate;
            if (!FindTangent(Candidate))
            {
                if (Planes.Num() != 2)
                {
                    Velocity = FVector::ZeroVector;
                    return false;
                }
                // Keep the crease length in the projection. Shallow intersections
                // damp the motion, and use the live velocity after the impact.
                const FVector Crease = FVector::CrossProduct(Planes[0], Planes[1]);
                Candidate = Crease * FVector::DotProduct(Velocity, Crease);
            }
            // Avoid reversing the original motion in a corner.
            Velocity = FVector::DotProduct(Candidate, FrameVelocity) > 0.0 ? Candidate : FVector::ZeroVector;
            return true;
        }

    private:
        bool FindTangent(FVector& Out) const
        {
            for (int32 PlaneIndex = 0; PlaneIndex < Planes.Num(); ++PlaneIndex)
            {
                const FVector Candidate = ClipVelocity(SegmentVelocity, Planes[PlaneIndex]);
                bool bEntersAnotherPlane = false;
                for (int32 Other = 0; Other < Planes.Num(); ++Other)
                {
                    if (Other != PlaneIndex && FVector::DotProduct(Candidate, Planes[Other]) < 0.0)
                    {
                        bEntersAnotherPlane = true;
                        break;
                    }
                }
                if (!bEntersAnotherPlane)
                {
                    Out = Candidate;
                    return true;
                }
            }
            return false;
        }

        const FVector FrameVelocity;
        FVector SegmentVelocity;
        double RemainingSeconds;
        TArray<FVector, TInlineAllocator<MaxSlideSweeps>> Planes;
    };
}

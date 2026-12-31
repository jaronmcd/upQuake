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
#include "QuakeBotGeneratedNav.h"

class FQuakeCHullTrace;
class FQuakeCServer;
class FQuakeBotTeleports;
class FQuakeBotPlatforms;
/** Data-only navigation graph. Coordinates are in Quake map space. Nothing in
 * this graph establishes that it matches a BSP; callers must validate that
 * separately before using it for movement. */
class FQuakeBotNavigation
{
public:
    struct FNode { FVector Origin=FVector::ZeroVector; uint16 Flags=0, Radius=0; int32 FirstLink=0, LinkCount=0; bool bLearned=false; };
    struct FLink { int32 Target=INDEX_NONE, Type=0, Traversal=INDEX_NONE; };
    struct FTraversal { FVector Points[3]; };
    struct FEntityLink
    {
        int32 Link=INDEX_NONE, Entity=0; FVector Mins=FVector::ZeroVector, Maxs=FVector::ZeroVector;
        uint64 EntityGeneration=0,TriggerGeneration=0;
        int32 Trigger=INDEX_NONE,ModelIndex=INDEX_NONE;
        FBox TriggerBounds=FBox(ForceInit);
    };
    using FJumpPad=FQuakeBotGeneratedNav::FPad;
    // A type-2 link by way of a jump pad instead of a teleporter.
    struct FPadLink { int32 Link=INDEX_NONE,Pad=INDEX_NONE; FVector Landing=FVector::ZeroVector; };
    struct FPath { TArray<int32> Nodes, Links; double Cost=0; };
    struct FSecretDoorLink
    {
        int32 Entity=0;
        uint64 Generation=0;
        FVector ClosedOrigin=FVector::ZeroVector;
        FBox ClosedBounds=FBox(ForceInit),WalkBounds=FBox(ForceInit);
    };
    // A jump measured by the movement predictor: start at rest at Runup and
    // jump on crossing Takeoff on the line toward the target node.
    struct FSimulatedJump
    {
        FVector Runup=FVector::ZeroVector, Takeoff=FVector::ZeroVector;
        bool bDouble=false; FVector Step=FVector::ZeroVector;	// jumped again off Step, as Quake II's players can
    };
    // A stationary solid brush with no touch effect, which an entity-aware
    // simulation already moved against. Only that same, unmoved brush may be
    // disregarded when the link's path box is checked for new obstructions.
    struct FKnownBrush
    {
        int32 Entity=0;
        uint64 Generation=0;
        FBox Bounds=FBox(ForceInit);
    };
    // A stock door that opens because a player walks at it: no name, key or
    // health, so LinkDoors gives its group a touch field reaching sixty
    // units out, which a walker crosses before its hull meets the door.
    struct FAutomaticDoor
    {
        int32 Entity=0;
        uint64 Generation=0;
        FBox Bounds=FBox(ForceInit),OpenBounds=FBox(ForceInit),Field=FBox(ForceInit);
    };
    struct FOpeningDoor { int32 Entity=0; uint64 Generation=0; };
    // A train link bound to the live func_train whose track passes both
    // ends: the deck's bounds where it stops beside the boarding node and
    // beside the node the link reaches.
    struct FTrainLink
    {
        int32 Entity=0;
        uint64 Generation=0;
        FBox From=FBox(ForceInit),To=FBox(ForceInit);
    };
    struct FGeneratedPlatformSafety
    {
        FBox Approach=FBox(ForceInit),Exit=FBox(ForceInit),Ride=FBox(ForceInit),Trigger=FBox(ForceInit);
    };
    struct FWorldFit
    {
        int32 Nodes=0, ClearNodes=0, WalkLinks=0, ClearWalkLinks=0;
        int32 RaisedNodes=0;
        // Nodes moved after the raw fit: raised onto a floor or eased off a
        // wall, with their positions in the file.
        TArray<int32> RepairedNodes;
        TArray<FVector> RepairedFrom;
        bool bCompatible=false;
        bool bGenerated=false;
        // Indexed by this graph's current nodes/links; discard on graph reload.
        // Only type-zero walk links are checked here; all others stay zero.
        TArray<uint8> NodeClear, WalkLinkClear;
        // A small raised-hull tolerance, requiring current entity checks and
        // movement validation; it does not contribute to BSP compatibility.
        TArray<uint8> TolerantWalkCandidate; // 1: raised diagonal, 2: descent, 4: simulated walk, 5: swim, 6: long walk, 7: through doors that open on the way
        // For kind 7: the doors the walk opens by walking at them, which its
        // path box may hold while they are closed.
        TArray<TArray<FOpeningDoor>> OpeningDoors;
        // Type-7 links with a live train that serves both ends.
        TArray<FTrainLink> TrainLinks;
        TArray<uint8> GeneratedWalk;
        // A modeled brush is a required floor, not merely an obstruction to
        // ignore. Losing it invalidates the walk even if the corridor clears.
        TArray<FQuakeCHullTrace::FCapturedMapBrush> WalkSupports;
        TArray<int32> RequiredWalkSupport;
        TArray<FBox> SimulatedWalkBounds;
        TArray<FBox> GeneratedTeleportTriggers;
        TArray<FVector> GeneratedTeleportDestinations;
        TArray<FGeneratedPlatformSafety> GeneratedPlatforms;
        // 1: coarse hull screen, 2: simulated direct drop; neither is a physics proof.
        TArray<uint8> DropLinkCandidate;
        // Type-one jumps. 1: the file's own arc passes static hull screens;
        // 2: the file's arc is obstructed but a predicted run-up and jump land.
        TArray<uint8> JumpLinkCandidate;
        TArray<FSimulatedJump> SimulatedJumps;
        // For links with SimulatedWalkBounds from an entity-aware simulation.
        TArray<TArray<FKnownBrush>> SimulatedBrushes;
        TArray<FSecretDoorLink> SecretDoors;
        // Lift links whose rider column passes slime, lava or sky.
        TArray<uint8> HarmfulLiquid;
        // Walks that meet a closed door they do not open themselves: one fired
        // only by a button, a counter, a shot, a key, or a trigger the walk
        // reaches beyond the door. Filled only with a live server.
        TArray<uint8> ClosedDoorWalks;
        // Links from where a bot can still return to the map's main area to
        // where, by any admitted link, it no longer can: never take them.
        TArray<uint8> TrapLinks;
        // Live topology is separate from the expensive movement fit. The
        // roster refreshes it before decisions; unchanged device/door state
        // reuses the previous masks, including at unchanged server time.
        uint64 ReachabilityRevision=0;
        const FQuakeCServer* ReachabilityServer=nullptr;
        const FQuakeBotTeleports* ReachabilityTeleports=nullptr;
        const FQuakeBotPlatforms* ReachabilityPlatforms=nullptr;
        TArray<uint32> ReachabilitySnapshot;
        TArray<uint8> ReachabilityDevices;
        int32 ReachabilityNodes=0;
    };
    // A trigger that fires a door when a player touches it, facing along
    // MoveDir when that is set.
    struct FDoorOpener { FBox Bounds=FBox(ForceInit); FVector MoveDir=FVector::ZeroVector; };

    // Transactional: malformed or unsupported data leaves the existing graph intact.
    bool LoadNav(TConstArrayView<uint8> Bytes, FString& Error);
    // Convert worker-generated player-center coordinates to the graph's
    // floor-origin convention. This validates data, not its current world fit.
    bool LoadGenerated(const FQuakeBotGeneratedNav::FResult& Generated,FString& Error,FWorldFit* OutFit=nullptr);
    // Reads the file FindNavigationData finds. Rejects a poor static BSP fit
    // without replacing this graph.
    bool LoadForMap(const FString& MapName, const FQuakeCHullTrace& Trace, FWorldFit& Fit, FString& Error,FQuakeCServer* Server=nullptr);
    // The explicit navigation directory: -QuakeNavDirectory, else
    // QUAKE_NAV_DIR, else the configured NavigationDirectory.
    static FString GetNavigationDirectory();
    // A map's file from the explicit directory, else the game's layers, else
    // the project's bundled data, else beside a configured MusicDirectory.
    // OutSource names where it was found.
    static bool FindNavigationData(const FString& MapName,TArray<uint8>& Bytes,FString* OutSource=nullptr);
    // Link types that are jumps: long (1), barrier (5) and manual (8). Only
    // long jumps have a static arc screen; all three may be predicted.
    static bool IsJumpLink(int32 Type) { return Type==1 || Type==5 || Type==8; }
    // Records the stationary SOLID_BSP brushes whose touch has no effect in
    // stock QuakeC: none, a door without a key, or a secret door.
    static bool CaptureKnownBrushes(FQuakeCServer& Server,TArray<FKnownBrush>& Out,FString& Error);
    // The same live, stationary brush with the recorded bounds and inert touch.
    static bool IsKnownBrushUnchanged(FQuakeCServer& Server,const FKnownBrush& Brush);
    // A door that opens because a player walks at it, as it stands now. A
    // door still waiting for LinkDoors is judged by the same stock contract
    // that will give it a field.
    static bool InspectAutomaticDoor(FQuakeCServer& Server,int32 Entity,FAutomaticDoor& Out,bool& bAutomatic,FString& Error);
    static bool CaptureAutomaticDoors(FQuakeCServer& Server,TArray<FAutomaticDoor>& Out,FString& Error);
    static bool IsOpeningDoorCurrent(FQuakeCServer& Server,const FOpeningDoor& Door);
    // Whether a player walking straight from floor origin From to To gets
    // past a closed Door: its hull passes beside the door, or touches one of
    // Openers, facing the way it walks, before it reaches the door.
    static bool IsDoorOpenedOnTheWay(const FVector& From,const FVector& To,const FBox& Door,TConstArrayView<FDoorOpener> Openers);
    // Nonnegative finite costs only. Returning false disables an edge. A zero
    // heuristic keeps routes optimal even when teleport links are inexpensive.
    using FLinkCost = TFunctionRef<bool(int32, int32, const FLink&, double&)>;
    bool FindPath(int32 Start, int32 Goal, FLinkCost Cost, FPath& Out, FString& Error) const;
    // Screens static hulls; with a live server it also considers selected
    // simulated steps and trigger bounds. This is not proof of mover routes.
    bool CheckWorldFit(const FQuakeCHullTrace& Trace, FWorldFit& Out, FString& Error,FQuakeCServer* Server=nullptr) const;
    // Refresh door/device return connectivity without repeating movement
    // predictions or changing graph IDs. Current collision checks still own
    // whether an individual route can actually be traversed.
    // Pass the actual navigator bindings during play; a fresh rematch must
    // not count an exit that the active follower can no longer use.
    bool RefreshReachability(FQuakeCServer& Server,FWorldFit& Fit,FString& Error,
        const FQuakeBotTeleports* Teleports=nullptr,const FQuakeBotPlatforms* Platforms=nullptr) const;
    const TArray<FNode>& GetNodes() const { return Nodes; }
    const TArray<FLink>& GetLinks() const { return Links; }
    const TArray<FTraversal>& GetTraversals() const { return Traversals; }
    const TArray<FEntityLink>& GetEntityLinks() const { return EntityLinks; }
    const TArray<FJumpPad>& GetPads() const { return Pads; }
    const TArray<FPadLink>& GetPadLinks() const { return PadLinks; }
    const FPadLink* FindPadLink(int32 Link) const { return PadLinks.FindByPredicate([Link](const FPadLink& Pad) { return Pad.Link==Link; }); }
    // What a link counts for in a route: a teleporter next to nothing, all
    // others the way they go, a pad's flight too.
    double GetLinkCost(int32 From,int32 Link) const
    { return Links[Link].Type==2 && !FindPadLink(Link) ? 32.0 : FVector::Distance(Nodes[From].Origin,Nodes[Links[Link].Target].Origin); }
    // A drop's traversal is optional in the rerelease's files: an unset one
    // means "step off this node and land on the target", with no intermediate
    // path to follow. Screening and following must fall back to the nodes
    // instead of discarding the link, which silently lost 16 of E1M1's 61
    // drops, one of them the only way to 23 of its 36 items. Both points use
    // the traversal convention, a player centre less 24 units.
    bool HasTraversal(const FLink& Link) const { return Traversals.IsValidIndex(Link.Traversal); }
    FVector GetDropLaunch(const FLink& Link,const FVector& Standing) const
    { return HasTraversal(Link) ? Traversals[Link.Traversal].Points[1] : Standing; }
    FVector GetDropLanding(const FLink& Link) const
    {
        if (HasTraversal(Link)) return Traversals[Link.Traversal].Points[2];
        return Nodes.IsValidIndex(Link.Target) ? Nodes[Link.Target].Origin : FVector::ZeroVector;
    }
    int32 GetVersion() const { return Version; }
    // Append-only overlay endpoints: existing node/link IDs and active paths stay valid.
    // Callers must have validated the player hull and incident walk/swim paths.
    int32 AddLearnedNode(const FVector& Floor,FWorldFit& Fit);
private:
    bool RepairEmbeddedNodes(const FQuakeCHullTrace& Trace,FQuakeCServer& Server,TArray<int32>& OutRepaired,int32& OutRaised,FString& Error);
    int32 Version=0;
    TArray<FNode> Nodes;
    TArray<FLink> Links;
    TArray<FTraversal> Traversals;
    TArray<FEntityLink> EntityLinks;
    TArray<FJumpPad> Pads;
    TArray<FPadLink> PadLinks;
};

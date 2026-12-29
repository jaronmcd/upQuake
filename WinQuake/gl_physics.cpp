/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-20 for submerged contact friction.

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
// gl_physics.cpp -- rigid body world on Jolt Physics, behind gl_physics.h
//
// Jolt's tolerances are tuned for metres, so the world runs at 32 Quake
// units to the metre (a player is 56 units, 1.75 m) and everything is
// converted at this boundary.  Quake's 800 units/s^2 gravity is 25 m/s^2.

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Skeleton/Skeleton.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>

#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <thread>
#include <vector>

#include "gl_physics.h"

using namespace JPH;

static const float	UNITS = 32.0f;			// Quake units per metre
static const float	STEP = 1.0f / 90.0f;	// longest single physics step

namespace Layers
{
	static constexpr ObjectLayer	WORLD = 0;		// the map
	static constexpr ObjectLayer	BODY = 1;		// a body's parts
	static constexpr ObjectLayer	PUSHER = 2;		// doors, lifts: moved by the game
	static constexpr ObjectLayer	LOOSE = 3;		// boxes on their own: dropped weapons
	static constexpr ObjectLayer	LIVE = 4;		// the living's parts
	static constexpr ObjectLayer	NUM = 5;
}

namespace BroadPhaseLayers
{
	static constexpr BroadPhaseLayer	STATIC (0);
	static constexpr BroadPhaseLayer	MOVING (1);
	static constexpr uint				NUM (2);
}

// bodies hit the map, pushers, each other and the living, a body's own
// parts only where its group filter lets them (not a part and the one it
// hangs from, nor two that overlap as it's made); the living hit the map,
// pushers and bodies, not each other; loose boxes the map and pushers
class ObjectLayerPairs final : public ObjectLayerPairFilter
{
public:
	bool ShouldCollide (ObjectLayer a, ObjectLayer b) const override
	{
		bool	fixed = a == Layers::WORLD || b == Layers::WORLD || a == Layers::PUSHER || b == Layers::PUSHER;

		if (a == Layers::LOOSE || b == Layers::LOOSE)
			return fixed;
		if (a == Layers::LIVE && b == Layers::LIVE)
			return false;
		return a == Layers::BODY || b == Layers::BODY || a == Layers::LIVE || b == Layers::LIVE;
	}
};

class BroadPhaseLayers_ final : public BroadPhaseLayerInterface
{
public:
	uint GetNumBroadPhaseLayers () const override { return BroadPhaseLayers::NUM; }
	BroadPhaseLayer GetBroadPhaseLayer (ObjectLayer layer) const override
	{
		return layer == Layers::WORLD ? BroadPhaseLayers::STATIC : BroadPhaseLayers::MOVING;
	}
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
	const char *GetBroadPhaseLayerName (BroadPhaseLayer layer) const override
	{
		return layer == BroadPhaseLayers::STATIC ? "static" : "moving";
	}
#endif
};

class ObjectVsBroadPhase final : public ObjectVsBroadPhaseLayerFilter
{
public:
	bool ShouldCollide (ObjectLayer layer, BroadPhaseLayer bp) const override
	{
		// pushers share the moving layer with bodies; the pair filter says
		// which of those meet
		return layer == Layers::BODY || layer == Layers::LOOSE || layer == Layers::LIVE ? true : bp == BroadPhaseLayers::MOVING;
	}
};

static ObjectLayerPairs			layer_pairs;
static BroadPhaseLayers_		broadphase_layers;
static ObjectVsBroadPhase		object_vs_broadphase;

static TempAllocatorImpl		*temp_allocator;
static JobSystemThreadPool		*job_system;
static PhysicsSystem			*physics;
static BodyID					world_body;
static std::vector<Ref<Constraint>>	constraints;	// handle = index; freed slots are null

// a ball joint's limits as it was made, before any target widened them
struct BuiltLimits
{
	float	normal, plane, twistmin, twistmax;
};
static std::vector<BuiltLimits>		builtlimits;	// by handle

// rigs made as Jolt's ragdolls: their bodies carry the rig's number + 1 as
// user data, and the ragdoll goes when the last of them does
struct Rig
{
	Ref<Ragdoll>	ragdoll;
	int				alive;		// its bodies still in the world
};
static std::vector<Rig>				rigs;
static CollisionGroup::GroupID		lastgroup;

static void TraceImpl (const char *fmt, ...)
{
	va_list	args;
	char	text[1024];

	va_start (args, fmt);
	vsnprintf (text, sizeof(text), fmt, args);
	va_end (args);
	fprintf (stderr, "jolt: %s\n", text);
}

static inline Vec3 ToVec (const float v[3])
{
	return Vec3 (v[0] / UNITS, v[1] / UNITS, v[2] / UNITS);
}

static inline Vec3 ToAxis (const float v[3])
{
	return Vec3 (v[0], v[1], v[2]).Normalized ();
}

static inline void FromVec (Vec3Arg v, float out[3])
{
	out[0] = v.GetX () * UNITS;
	out[1] = v.GetY () * UNITS;
	out[2] = v.GetZ () * UNITS;
}

static inline BodyID ToBody (int handle)
{
	return BodyID ((uint32)handle);
}

static int	workers;		// Jolt's pool now

// One fewer than the CPUs, 8 at most: the ragdolls' 28 bodies at most don't
// keep more busy, and past that (19 on a 20-thread laptop, some of them on
// its slower cores) each step took a fifth longer, waiting on the last
static unsigned AutoWorkers (void)
{
	unsigned	cpus = std::thread::hardware_concurrency ();

	return cpus > 9 ? 8 : cpus > 1 ? cpus - 1 : 1;
}

extern "C" void PHYS_SetWorkers (int want)
{
	if (!job_system)
		return;
	if (want < 0)
		want = (int)AutoWorkers ();
	if (want > 64)
		want = 64;
	if (want == workers)
		return;
	job_system->SetNumThreads (want);	// between steps: none of its jobs are running
	workers = want;
}

extern "C" void PHYS_Init (void)
{
	unsigned	threads;

	if (physics)
		return;

	RegisterDefaultAllocator ();
	Trace = TraceImpl;
	Factory::sInstance = new Factory ();
	RegisterTypes ();

	temp_allocator = new TempAllocatorImpl (16 * 1024 * 1024);
	threads = AutoWorkers ();
	job_system = new JobSystemThreadPool (cMaxPhysicsJobs, cMaxPhysicsBarriers, (int)threads);
	workers = (int)threads;

	physics = new PhysicsSystem ();
	physics->Init (8192, 0, 16384, 16384, broadphase_layers, object_vs_broadphase, layer_pairs);
	physics->SetGravity (Vec3 (0, 0, -800.0f / UNITS));
}

extern "C" void PHYS_Clear (void)
{
	BodyIDVector	bodies;

	if (!physics)
		return;
	BodyInterface	&bi = physics->GetBodyInterface ();

	for (Ref<Constraint> &c : constraints)
		if (c)
			physics->RemoveConstraint (c);
	constraints.clear ();
	builtlimits.clear ();

	for (Rig &r : rigs)
		if (r.ragdoll)
		{
			for (size_t i=0 ; i<r.ragdoll->GetBodyCount () ; i++)
				if (bi.IsAdded (r.ragdoll->GetBodyID ((int)i)))
					bi.RemoveBody (r.ragdoll->GetBodyID ((int)i));
			r.ragdoll = nullptr;		// destroys its bodies
		}
	rigs.clear ();

	physics->GetBodies (bodies);
	for (BodyID id : bodies)
	{
		bi.RemoveBody (id);
		bi.DestroyBody (id);
	}
	world_body = BodyID ();
}

extern "C" void PHYS_Shutdown (void)
{
	if (!physics)
		return;
	PHYS_Clear ();
	delete physics;
	physics = nullptr;
	delete job_system;
	job_system = nullptr;
	delete temp_allocator;
	temp_allocator = nullptr;
	UnregisterTypes ();
	delete Factory::sInstance;
	Factory::sInstance = nullptr;
}

static ShapeRefC MakeMesh (const float *verts, int numverts, const int *tris, int numtris)
{
	VertexList		vertices;
	IndexedTriangleList	triangles;
	int				i;

	vertices.reserve (numverts);
	for (i=0 ; i<numverts ; i++)
		vertices.push_back (Float3 (verts[i*3] / UNITS, verts[i*3+1] / UNITS, verts[i*3+2] / UNITS));
	triangles.reserve (numtris);
	for (i=0 ; i<numtris ; i++)
		triangles.push_back (IndexedTriangle (tris[i*3], tris[i*3+1], tris[i*3+2]));

	MeshShapeSettings	mesh (std::move (vertices), std::move (triangles));
	mesh.SetEmbedded ();
	ShapeSettings::ShapeResult	result = mesh.Create ();
	if (result.HasError ())
	{
		TraceImpl ("mesh: %s", result.GetError ().c_str ());
		return nullptr;
	}
	return result.Get ();
}

extern "C" void PHYS_SetWorldMesh (const float *verts, int numverts, const int *tris, int numtris)
{
	BodyInterface	&bi = physics->GetBodyInterface ();
	ShapeRefC		shape;

	if (!world_body.IsInvalid ())
	{
		bi.RemoveBody (world_body);
		bi.DestroyBody (world_body);
		world_body = BodyID ();
	}
	if (!numtris || !(shape = MakeMesh (verts, numverts, tris, numtris)))
		return;

	BodyCreationSettings	settings (shape, RVec3::sZero (), Quat::sIdentity (), EMotionType::Static, Layers::WORLD);
	settings.mFriction = 0.6f;
	world_body = bi.CreateAndAddBody (settings, EActivation::DontActivate);
	physics->OptimizeBroadPhase ();
}

extern "C" int PHYS_CreatePusher (const float *verts, int numverts, const int *tris, int numtris, const float origin[3], const float quat[4])
{
	BodyInterface	&bi = physics->GetBodyInterface ();
	ShapeRefC		shape;

	if (!numtris || !(shape = MakeMesh (verts, numverts, tris, numtris)))
		return -1;

	BodyCreationSettings	settings (shape, ToVec (origin), Quat (quat[0], quat[1], quat[2], quat[3]).Normalized (),
		EMotionType::Kinematic, Layers::PUSHER);
	settings.mFriction = 0.6f;
	BodyID	id = bi.CreateAndAddBody (settings, EActivation::DontActivate);
	return id.IsInvalid () ? -1 : (int)id.GetIndexAndSequenceNumber ();
}

extern "C" void PHYS_MovePusher (int handle, const float origin[3], const float quat[4], float dt, int *still)
{
	BodyInterface	&bi = physics->GetBodyInterface ();
	RVec3			now = bi.GetPosition (ToBody (handle)), target = ToVec (origin);
	Quat			turned = Quat (quat[0], quat[1], quat[2], quat[3]).Normalized ();
	Quat			turn = turned * bi.GetRotation (ToBody (handle)).Conjugated ();

	if (dt <= 0 || ((now - target).LengthSq () < 1e-10f && turn.GetXYZ ().LengthSq () < 1e-10f))
	{
		// at rest: no velocity left to push with.  Only a move gives a
		// kinematic body velocity, so once cleared it stays cleared
		if (!*still)
			bi.SetLinearAndAngularVelocity (ToBody (handle), Vec3::sZero (), Vec3::sZero ());
		*still = 1;
		return;
	}
	*still = 0;
	if ((now - target).LengthSq () > (256.0f / UNITS) * (256.0f / UNITS))
		bi.SetPositionAndRotation (ToBody (handle), target, turned, EActivation::DontActivate);	// teleported
	else
		bi.MoveKinematic (ToBody (handle), target, turned, dt);
}

extern "C" void PHYS_Step (float dt, float gravity)
{
	int		steps;

	if (!physics || dt <= 0)
		return;
	if (dt > 0.1f)
		dt = 0.1f;		// a hitch shouldn't fling bodies through walls
	steps = (int)ceilf (dt / STEP);
	physics->SetGravity (Vec3 (0, 0, -gravity / UNITS));
	physics->Update (dt, steps, temp_allocator, job_system);
}

extern "C" int PHYS_CreateBox (const float center[3], const float quat[4], const float halfextents[3], float mass,
	float lineardamping, float angulardamping)
{
	BodyInterface	&bi = physics->GetBodyInterface ();
	Vec3			half = ToVec (halfextents);
	float			radius;

	// Jolt rounds box corners by a convex radius that must fit inside
	radius = std::min (cDefaultConvexRadius, 0.5f * std::min (half.GetX (), std::min (half.GetY (), half.GetZ ())));
	BoxShapeSettings	box (half, radius);
	box.SetEmbedded ();		// on the stack: references mustn't free it

	BodyCreationSettings	settings (&box, ToVec (center), Quat (quat[0], quat[1], quat[2], quat[3]).Normalized (),
		EMotionType::Dynamic, Layers::LOOSE);
	settings.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
	settings.mMassPropertiesOverride.mMass = mass;
	settings.mLinearDamping = lineardamping;
	settings.mAngularDamping = angulardamping;
	settings.mMotionQuality = EMotionQuality::LinearCast;
	settings.mFriction = 0.6f;
	settings.mRestitution = 0.1f;
	settings.mMaxLinearVelocity = 3000.0f / UNITS;

	Body *body = bi.CreateBody (settings);
	if (!body)
		return -1;
	bi.AddBody (body->GetID (), EActivation::Activate);
	return (int)body->GetID ().GetIndexAndSequenceNumber ();
}

extern "C" void PHYS_DestroyBody (int handle)
{
	BodyInterface	&bi = physics->GetBodyInterface ();
	uint64			rig;

	if (handle < 0)
		return;
	rig = bi.GetUserData (ToBody (handle));
	if (rig > 0 && rig <= rigs.size () && rigs[rig - 1].ragdoll)
	{
		// a rig's: out of the world now, destroyed with the rest of it
		Rig	&r = rigs[rig - 1];

		if (bi.IsAdded (ToBody (handle)))
		{
			bi.RemoveBody (ToBody (handle));
			r.alive--;
		}
		if (r.alive <= 0)
			r.ragdoll = nullptr;
		return;
	}
	bi.RemoveBody (ToBody (handle));
	bi.DestroyBody (ToBody (handle));
}

extern "C" void PHYS_GetTransform (int handle, float pos[3], float quat[4])
{
	BodyInterface	&bi = physics->GetBodyInterface ();
	RVec3			p;
	Quat			q;

	bi.GetPositionAndRotation (ToBody (handle), p, q);
	FromVec (Vec3 (p), pos);
	quat[0] = q.GetX ();
	quat[1] = q.GetY ();
	quat[2] = q.GetZ ();
	quat[3] = q.GetW ();
}

extern "C" void PHYS_SetTransform (int handle, const float pos[3], const float quat[4])
{
	physics->GetBodyInterface ().SetPositionAndRotation (ToBody (handle), ToVec (pos),
		Quat (quat[0], quat[1], quat[2], quat[3]).Normalized (), EActivation::Activate);
}

extern "C" void PHYS_SetVelocity (int handle, const float linear[3], const float angular[3])
{
	physics->GetBodyInterface ().SetLinearAndAngularVelocity (ToBody (handle), ToVec (linear),
		Vec3 (angular[0], angular[1], angular[2]));
}

// Stabilizing a rig can redistribute the requested masses.
extern "C" float PHYS_GetMass (int handle)
{
	BodyLockRead lock (physics->GetBodyLockInterface (), ToBody (handle));
	if (!lock.Succeeded () || !lock.GetBody ().IsDynamic ())
		return 0;
	float inv = lock.GetBody ().GetMotionProperties ()->GetInverseMass ();
	return inv > 0 ? 1 / inv : 0;
}

extern "C" void PHYS_GetVelocity (int handle, float linear[3], float angular[3])
{
	BodyInterface	&bi = physics->GetBodyInterface ();
	Vec3			l, a;

	bi.GetLinearAndAngularVelocity (ToBody (handle), l, a);
	FromVec (l, linear);
	angular[0] = a.GetX ();
	angular[1] = a.GetY ();
	angular[2] = a.GetZ ();
}

extern "C" void PHYS_AddImpulse (int handle, const float impulse[3], const float point[3])
{
	physics->GetBodyInterface ().AddImpulse (ToBody (handle), ToVec (impulse), ToVec (point));
}

extern "C" void PHYS_AddForce (int handle, const float force[3])
{
	physics->GetBodyInterface ().AddForce (ToBody (handle), ToVec (force));
}

extern "C" void PHYS_SetGravityFactor (int handle, float factor)
{
	physics->GetBodyInterface ().SetGravityFactor (ToBody (handle), factor);
}

extern "C" void PHYS_SetWetSliding (int handle, int sliding)
{
	physics->GetBodyInterface ().SetFriction (ToBody (handle), sliding ? 0.32f : 0.6f);
}

extern "C" void PHYS_SetRestitution (int handle, float restitution)
{
	physics->GetBodyInterface ().SetRestitution (ToBody (handle), restitution);
}

extern "C" int PHYS_IsActive (int handle)
{
	return physics->GetBodyInterface ().IsActive (ToBody (handle));
}

extern "C" void PHYS_Wake (int handle)
{
	physics->GetBodyInterface ().ActivateBody (ToBody (handle));
}

// a constraint in the world, as a handle
static int KeepConstraint (Constraint *c)
{
	BuiltLimits		built = { 0, 0, 0, 0 };
	size_t			i;

	if (c->GetSubType () == EConstraintSubType::SwingTwist)
	{
		SwingTwistConstraint	*s = static_cast<SwingTwistConstraint *> (c);

		built.normal = s->GetNormalHalfConeAngle ();
		built.plane = s->GetPlaneHalfConeAngle ();
		built.twistmin = s->GetTwistMinAngle ();
		built.twistmax = s->GetTwistMaxAngle ();
	}

	for (i=0 ; i<constraints.size () ; i++)
		if (!constraints[i])
			break;
	if (i == constraints.size ())
		constraints.push_back (c);
	else
		constraints[i] = c;
	if (builtlimits.size () < constraints.size ())
		builtlimits.resize (constraints.size ());
	builtlimits[i] = built;
	return (int)i;
}

static Ref<TwoBodyConstraintSettings> JointSettings (const physpart_t *p)
{
	if (p->hinge)
	{
		Ref<HingeConstraintSettings>	s = new HingeConstraintSettings;

		s->mSpace = EConstraintSpace::WorldSpace;
		s->mPoint1 = s->mPoint2 = ToVec (p->anchor);
		s->mHingeAxis1 = ToAxis (p->axis1);
		s->mNormalAxis1 = ToAxis (p->normal1);
		s->mHingeAxis2 = ToAxis (p->axis2);
		s->mNormalAxis2 = ToAxis (p->normal2);
		s->mLimitsMin = p->lo;
		s->mLimitsMax = p->hi;
		return s.GetPtr ();
	}
	Ref<SwingTwistConstraintSettings>	s = new SwingTwistConstraintSettings;

	s->mSpace = EConstraintSpace::WorldSpace;
	s->mPosition1 = s->mPosition2 = ToVec (p->anchor);
	s->mTwistAxis1 = ToAxis (p->axis1);
	s->mPlaneAxis1 = ToAxis (p->normal1);
	s->mTwistAxis2 = ToAxis (p->axis2);
	s->mPlaneAxis2 = ToAxis (p->normal2);
	s->mNormalHalfConeAngle = p->normalcone;
	s->mPlaneHalfConeAngle = p->planecone;
	s->mTwistMinAngle = p->twistlo;
	s->mTwistMaxAngle = p->twisthi;
	return s.GetPtr ();
}

/*
A rig made as Jolt's ragdoll: a skeleton of its parts, parents first; masses
and inertia evened out along its chains so the joints hold (Stabilize);
a part never colliding with the one it hangs from, nor with any it overlaps
as it's made; the joints nearer the root solved first.
*/
extern "C" int PHYS_CreateRig (int numparts, const physpart_t *parts, float lineardamping, float angulardamping,
	int living, int *bodies, int *joints)
{
	int				order[64], index[64], n, k, i, p;
	size_t			slot;

	if (numparts < 1 || numparts > 64)
		return 0;

	// parents first
	n = 0;
	for (i=0 ; i<numparts ; i++)
		index[i] = -1;
	for (i=0 ; i<numparts ; i++)
		if (parts[i].parent < 0)
		{
			index[i] = n;
			order[n++] = i;
		}
	for (k=0 ; k<n ; k++)
		for (i=0 ; i<numparts ; i++)
			if (index[i] < 0 && parts[i].parent == order[k])
			{
				index[i] = n;
				order[n++] = i;
			}
	if (n != numparts)
		return 0;		// not a tree

	Ref<Skeleton>			skeleton = new Skeleton;
	Ref<RagdollSettings>	settings = new RagdollSettings;
	Array<Mat44>			pose (numparts);

	settings->mSkeleton = skeleton;
	settings->mParts.resize (numparts);
	for (k=0 ; k<numparts ; k++)
	{
		const physpart_t		*src = &parts[order[k]];
		RagdollSettings::Part	&part = settings->mParts[k];
		Vec3					half = ToVec (src->half);
		float					radius;
		char					name[16];

		snprintf (name, sizeof(name), "%d", order[k]);
		skeleton->AddJoint (name, src->parent >= 0 ? index[src->parent] : -1);

		radius = std::min (cDefaultConvexRadius, 0.5f * std::min (half.GetX (), std::min (half.GetY (), half.GetZ ())));
		part.SetShape (new BoxShape (half, radius));
		part.mPosition = ToVec (src->center);
		part.mRotation = Quat (src->quat[0], src->quat[1], src->quat[2], src->quat[3]).Normalized ();
		part.mMotionType = EMotionType::Dynamic;
		part.mObjectLayer = living ? Layers::LIVE : Layers::BODY;
		part.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
		part.mMassPropertiesOverride.mMass = src->mass;
		part.mLinearDamping = lineardamping;
		part.mAngularDamping = angulardamping;
		part.mMotionQuality = EMotionQuality::LinearCast;
		part.mFriction = 0.6f;
		part.mRestitution = 0.1f;
		part.mMaxLinearVelocity = 3000.0f / UNITS;
		if (src->parent >= 0)
			part.mToParent = JointSettings (src);
		pose[k] = Mat44::sRotationTranslation (part.mRotation, Vec3 (part.mPosition));
	}
	if (!skeleton->AreJointsCorrectlyOrdered () || !settings->Stabilize ())
		return 0;
	settings->DisableParentChildCollisions (pose.data (), 0.5f / UNITS);
	settings->CalculateConstraintPriorities ();
	settings->CalculateBodyIndexToConstraintIndex ();

	for (slot=0 ; slot<rigs.size () ; slot++)
		if (!rigs[slot].ragdoll)
			break;
	if (slot == rigs.size ())
		rigs.push_back (Rig ());
	Ragdoll	*ragdoll = settings->CreateRagdoll (++lastgroup, slot + 1, physics);
	if (!ragdoll)
		return 0;
	rigs[slot].ragdoll = ragdoll;
	rigs[slot].alive = numparts;
	ragdoll->AddToPhysicsSystem (EActivation::Activate);

	for (k=0 ; k<numparts ; k++)
	{
		bodies[order[k]] = (int)ragdoll->GetBodyID (k).GetIndexAndSequenceNumber ();
		p = settings->GetConstraintIndexForBodyIndex (k);
		joints[order[k]] = p >= 0 ? KeepConstraint (ragdoll->GetConstraint (p)) : -1;
	}
	return 1;
}

extern "C" float PHYS_RayTest (const float start[3], const float end[3])
{
	RRayCast	ray (ToVec (start), ToVec (end) - ToVec (start));
	RayCastResult	hit;

	if (physics->GetNarrowPhaseQuery ().CastRay (ray, hit))
		return hit.mFraction;
	return 1;
}

extern "C" int PHYS_NumBodies (void)
{
	return (int)physics->GetNumBodies ();
}

extern "C" void PHYS_DestroyConstraint (int handle)
{
	if (handle < 0 || handle >= (int)constraints.size () || !constraints[handle])
		return;
	physics->RemoveConstraint (constraints[handle]);
	constraints[handle] = nullptr;
}

static Constraint *GetConstraint (int handle)
{
	if (handle < 0 || handle >= (int)constraints.size ())
		return nullptr;
	return constraints[handle].GetPtr ();
}

static void WakeConstraint (Constraint *c)
{
	TwoBodyConstraint	*t = static_cast<TwoBodyConstraint *> (c);
	BodyInterface		&bi = physics->GetBodyInterface ();

	bi.ActivateBody (t->GetBody1 ()->GetID ());
	bi.ActivateBody (t->GetBody2 ()->GetID ());
}

extern "C" void PHYS_SetMotor (int handle, float frequency, float damping)
{
	Constraint		*c = GetConstraint (handle);
	EMotorState		state = frequency > 0 ? EMotorState::Position : EMotorState::Off;
	SpringSettings	spring (ESpringMode::FrequencyAndDamping, frequency > 0 ? frequency : 0, damping);

	if (!c)
		return;
	switch (c->GetSubType ())
	{
	case EConstraintSubType::SwingTwist:
	{
		SwingTwistConstraint	*s = static_cast<SwingTwistConstraint *> (c);

		s->GetSwingMotorSettings ().mSpringSettings = spring;
		s->GetTwistMotorSettings ().mSpringSettings = spring;
		s->SetSwingMotorState (state);
		s->SetTwistMotorState (state);
		break;
	}
	case EConstraintSubType::Hinge:
	{
		HingeConstraint	*h = static_cast<HingeConstraint *> (c);

		h->GetMotorSettings ().mSpringSettings = spring;
		h->SetMotorState (state);
		break;
	}
	default:
		return;
	}
	WakeConstraint (c);
}

static const float	WIDEN_MARGIN = 0.26f;		// radians past the target, about 15 degrees
static const float	WIDEST = 0.95f * JPH_PI;
static const float	DRAWN_MARGIN = 0.05f;		// radians past a drawn rotation a clamp allows

extern "C" void PHYS_SetMotorTarget (int handle, const float quat[4], const float last[4], float dt, int widen)
{
	Constraint	*c = GetConstraint (handle);
	Quat		q = Quat (quat[0], quat[1], quat[2], quat[3]).Normalized ();
	Vec3		spin = Vec3::sZero ();
	bool		moving = last && dt > 0;

	if (!c)
		return;
	if (moving)		// how fast the target turns, in body 1's frame
		spin = (q * Quat (last[0], last[1], last[2], last[3]).Normalized ().Conjugated ()).GetAngularVelocity (dt);
	switch (c->GetSubType ())
	{
	case EConstraintSubType::SwingTwist:
	{
		SwingTwistConstraint	*s = static_cast<SwingTwistConstraint *> (c);
		TwoBodyConstraint		*t = static_cast<TwoBodyConstraint *> (c);

		if (s->GetSwingMotorState () != EMotorState::Off)
		{
			EMotorState	state = moving ? EMotorState::PositionAndVelocity : EMotorState::Position;

			s->SetSwingMotorState (state);
			s->SetTwistMotorState (state);
			s->SetTargetAngularVelocityBS (t->GetBody2 ()->GetRotation ().Conjugated ()
				* t->GetBody1 ()->GetRotation () * spin);
		}

		if (widen)
		{
			// the target in the constraint's frame, as swing and twist
			Quat	c1 = s->GetConstraintToBody1Matrix ().GetQuaternion ();
			Quat	c2 = s->GetConstraintToBody2Matrix ().GetQuaternion ();
			Quat	cs = (c1.Conjugated () * q * c2).Normalized ();
			Quat	swing, twist;
			float	a, t;

			cs.GetSwingTwist (swing, twist);
			a = 2.0f * ACos (min (1.0f, std::fabs (swing.GetW ())));
			t = 2.0f * ATan2 (twist.GetX (), twist.GetW ());
			if (t > JPH_PI)
				t -= 2.0f * JPH_PI;
			else if (t < -JPH_PI)
				t += 2.0f * JPH_PI;
			a = min (a + WIDEN_MARGIN, WIDEST);
			if (s->GetNormalHalfConeAngle () < a)
				s->SetNormalHalfConeAngle (a);
			if (s->GetPlaneHalfConeAngle () < a)
				s->SetPlaneHalfConeAngle (a);
			if (s->GetTwistMinAngle () > t - WIDEN_MARGIN)
				s->SetTwistMinAngle (max (t - WIDEN_MARGIN, -WIDEST));
			if (s->GetTwistMaxAngle () < t + WIDEN_MARGIN)
				s->SetTwistMaxAngle (min (t + WIDEN_MARGIN, WIDEST));
		}
		s->SetTargetOrientationBS (q);
		break;
	}
	case EConstraintSubType::Hinge:
	{
		HingeConstraint	*h = static_cast<HingeConstraint *> (c);
		float			lo, hi, t;

		if (h->GetMotorState () != EMotorState::Off)
		{
			h->SetMotorState (moving ? EMotorState::PositionAndVelocity : EMotorState::Position);
			h->SetTargetAngularVelocity (h->GetLocalSpaceHingeAxis1 ().Dot (spin));
		}
		if (widen)
		{
			// the angle it wants, unclamped, then room for it
			lo = h->GetLimitsMin ();
			hi = h->GetLimitsMax ();
			h->SetLimits (-JPH_PI, JPH_PI);
			h->SetTargetOrientationBS (q);
			t = h->GetTargetAngle ();
			lo = min (lo, max (t - WIDEN_MARGIN, -WIDEST));
			hi = max (hi, min (t + WIDEN_MARGIN, WIDEST));
			h->SetLimits (min (lo, 0.0f), max (hi, 0.0f));
		}
		h->SetTargetOrientationBS (q);
		break;
	}
	default:
		break;
	}
}

// a swing's angle about the constraint's y and z, and a twist's about x
static float SwingAngle (float component)
{
	return 2.0f * ASin (min (1.0f, std::fabs (component)));
}

static float TwistAngle (Quat twist)
{
	float	t = 2.0f * ATan2 (twist.GetX (), twist.GetW ());

	if (t > JPH_PI)
		t -= 2.0f * JPH_PI;
	else if (t < -JPH_PI)
		t += 2.0f * JPH_PI;
	return t;
}

extern "C" int PHYS_ClampToLimits (int handle, float quat[4], const float drawn[4])
{
	Constraint	*c = GetConstraint (handle);

	if (!c || c->GetSubType () != EConstraintSubType::SwingTwist || handle >= (int)builtlimits.size ())
		return 0;

	// in the constraint's frame: the joint's own limits, or as far on
	// each axis as the drawn rotation goes
	SwingTwistConstraint		*s = static_cast<SwingTwistConstraint *> (c);
	SwingTwistConstraintPart	part;
	BuiltLimits	*b = &builtlimits[handle];
	Quat	c1 = s->GetConstraintToBody1Matrix ().GetQuaternion ();
	Quat	c2 = s->GetConstraintToBody2Matrix ().GetQuaternion ();
	Quat	q = Quat (quat[0], quat[1], quat[2], quat[3]).Normalized ();
	Quat	d = Quat (drawn[0], drawn[1], drawn[2], drawn[3]).Normalized ();
	Quat	cs = (c1.Conjugated () * q * c2).Normalized ();
	Quat	cd = (c1.Conjugated () * d * c2).Normalized ();
	Quat	swing, twist;
	float	plane, normal, t, tmin, tmax;
	uint	clamped;

	cd.GetSwingTwist (swing, twist);
	plane = max (b->plane, SwingAngle (swing.GetY ()) + DRAWN_MARGIN);
	normal = max (b->normal, SwingAngle (swing.GetZ ()) + DRAWN_MARGIN);
	t = TwistAngle (twist);
	tmin = min (b->twistmin, t - DRAWN_MARGIN);
	tmax = max (b->twistmax, t + DRAWN_MARGIN);
	part.SetLimits (tmin, tmax, -plane, plane, -normal, normal);
	cs.GetSwingTwist (swing, twist);
	part.ClampSwingTwist (swing, twist, clamped);
	if (!clamped)
		return 0;
	q = (c1 * swing * twist * c2.Conjugated ()).Normalized ();
	quat[0] = q.GetX ();
	quat[1] = q.GetY ();
	quat[2] = q.GetZ ();
	quat[3] = q.GetW ();
	return 1;
}

extern "C" void PHYS_SetAllowSleeping (int handle, int allow)
{
	BodyLockWrite	lock (physics->GetBodyLockInterface (), ToBody (handle));

	if (lock.Succeeded ())
		lock.GetBody ().SetAllowSleeping (allow != 0);
}

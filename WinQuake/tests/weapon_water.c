// Linux test, build as for swimming.c with -DGLQUAKE and liquid.c.
#include "gl_ragdoll.c"
#include <assert.h>

client_state_t cl;
static float z, gravity, speed;
static int awake, struck;

void PHYS_GetTransform (int id, float *p, float *q)
{
	p[0] = p[1] = 0;
	p[2] = z;
	q[0] = q[1] = q[2] = 0;
	q[3] = 1;
}
void PHYS_GetVelocity (int id, float *lin, float *ang)
{
	VectorClear (lin);
	VectorClear (ang);
	lin[0] = speed;
}
void PHYS_SetVelocity (int id, const float *lin, const float *ang) { speed = lin[0]; }
void PHYS_SetGravityFactor (int id, float g) { gravity = g; }
void PHYS_Wake (int id) { awake = 1; }
int PHYS_IsActive (int id) { return awake; }
mleaf_t *Mod_PointInLeaf (float *p, model_t *m)
{
	static mleaf_t leaf;
	leaf.contents = p[2] < 0 ? CONTENTS_WATER : CONTENTS_EMPTY;
	return &leaf;
}
float R_LiquidTop (vec3_t p) { return 0; }
void R_LocalCurrent (vec3_t p, int contents, qboolean ambient, vec3_t flow) { VectorClear (flow); }
qboolean R_WaterPressure (vec3_t p, vec3_t lin, float dt, float response)
{
	if (struck)
		lin[0] += 100 * response;
	return struck;
}

int main (void)
{
	ragweapon_t w = {0};
	float partial;
	VectorSet (w.half, 8, 2, 2);
	cl_corpsedamage.value = 1;
	awake = 1;
	speed = 100;
	WeaponWater (&w, 0.02f);
	assert (w.wet && speed < 100 && speed > 0);
	partial = gravity;
	z = -10;
	WeaponWater (&w, 0.02f);
	assert (gravity > 0 && gravity < partial && partial < 1);
	awake = 0;
	speed = 0;
	struck = 1;
	WeaponWater (&w, 0.02f);
	assert (awake && speed > 0);
	z = 10;
	WeaponWater (&w, 0.02f);
	assert (!w.wet && gravity == 1);
	return 0;
}

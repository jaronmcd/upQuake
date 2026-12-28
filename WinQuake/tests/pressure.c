// Linux test, build as for swimming.c with -DGLQUAKE.
#include "gl_liquidfx.c"
#include <assert.h>

client_state_t cl;
cvar_t r_liquids, r_enhanced;
static qboolean blocked;

qboolean SV_RecursiveHullCheck (const hull_t *hull, int num, float lo, float hi,
	vec3_t from, vec3_t to, trace_t *trace)
{
	trace->fraction = blocked ? 0.5f : 1;
	return !blocked;
}

int main (void)
{
	static model_t world;
	vec3_t pos = {60, 0, 0}, velocity = {0, 0, 0};
	cl.worldmodel = &world;
	r_enhanced.value = r_liquids.value = r_splashes.value = 1;
	nextshock = 1;
	shocks[0].reach = 160;
	shocks[0].strength = 200;
	cl.time = 0.09;
	assert (!R_WaterPressure (pos, velocity, 0.01f, 1));
	cl.oldtime = cl.time;
	cl.time = 0.11;
	blocked = true;
	assert (!R_WaterPressure (pos, velocity, 0.02f, 1));
	blocked = false;
	assert (R_WaterPressure (pos, velocity, 0.02f, 0.5f));
	assert (fabs (velocity[0] - 39.0625f) < 0.001f);
	assert (!velocity[1] && !velocity[2]);
	cl.oldtime = cl.time;
	cl.time = 0.13;
	assert (!R_WaterPressure (pos, velocity, 0.02f, 1));
	return 0;
}

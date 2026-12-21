// Linux test, build as for swimming.c with -DGLQUAKE and no mathlib.c.
#include "gl_liquidsim.c"
#include <assert.h>

client_state_t cl;
cvar_t r_liquids, r_enhanced;

int main (void)
{
	byte cells[32*32];
	float hang[32*32];
	vec3_t source = {0, 0, 0}, sample = {40, 0, 0};
	int i;

	r_enhanced.value = r_liquids.value = 1;
	numsimbodies = 1;
	simbodies[0].top = true;
	simbodies[0].size[0] = 32;
	simbodies[0].size[1] = 32;
	simbodies[0].open = cells;
	simbodies[0].hang = hang;
	for (i = 0; i < 32*32; i++)
	{
		cells[i] = 1;
		hang[i] = NO_HANG;
	}
	R_LiquidDisturb (source, -12, 16, 0.06f);
	assert (R_LiquidWaveOffset (source) == -4);
	assert (R_LiquidWaveOffset (sample) == 0);
	cl.time = 40 / impacts[0].speed;
	assert (R_LiquidWaveOffset (sample) < 0);
	r_liquids.value = 0;
	assert (R_LiquidWaveOffset (sample) == 0);
	r_liquids.value = 1;
	cl.time = 2;
	assert (R_LiquidWaveOffset (sample) == 0);
	// At the source the initial pulse is gone before the echo arrives.
	source[0] = 22;
	source[1] = 66;
	R_LiquidDisturb (source, 4, 16, 0.06f);
	cl.time = 2 + 44 / impacts[1].speed;
	assert (R_LiquidWaveOffset (source) > 0.1f);
	// Dry columns block the return, but covered water does not.
	cells[16*32 + 3] = 0;
	assert (R_LiquidWaveOffset (source) == 0);
	cells[16*32 + 3] = 2;
	assert (R_LiquidWaveOffset (source) > 0.1f);
	// All four banks should reflect a normal incidence wave.
	for (i = 0; i < 4; i++)
	{
		impact_t w = {0};
		w.x = w.y = 65;
		w.speed = 100;
		w.width = 8;
		ImpactBanks (&w);
		assert (ImpactPulse (&w, w.x, w.y, 2*w.wall[i], i) > 0);
	}
	return 0;
}

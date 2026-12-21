// Linux test, build as for swimming.c with -DGLQUAKE and no mathlib.c.
#include "gl_liquidsim.c"
#include <assert.h>

client_state_t cl;
cvar_t r_liquids, r_enhanced;

int main (void)
{
	byte cells[32];
	float hang[32];
	vec3_t source = {0, 0, 0}, sample = {40, 0, 0};
	int i;

	r_enhanced.value = r_liquids.value = 1;
	numsimbodies = 1;
	simbodies[0].top = true;
	simbodies[0].size[0] = 32;
	simbodies[0].size[1] = 1;
	simbodies[0].open = cells;
	simbodies[0].hang = hang;
	for (i = 0; i < 32; i++)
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
	return 0;
}

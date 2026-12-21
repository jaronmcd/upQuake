// Linux test, build as for swimming.c with -DGLQUAKE.
#include "gl_liquidfx.c"
#include <assert.h>

int r_framecount;
client_state_t cl;

int main (void)
{
	static const vec3_t expected[] = {
		{24, 0, 0}, {0, 24, 0}, {-24, 0, 0}, {0, -24, 0}, {0, 0, 24}, {0, 0, -24}
	};
	vec3_t flow, particles;
	int c, i;

	for (c = CONTENTS_CURRENT_0; c >= CONTENTS_CURRENT_DOWN; c--)
	{
		assert (R_MapCurrent (c, flow));
		R_WaterCurrent (c, particles);
		for (i = 0; i < 3; i++)
		{
			assert (flow[i] == expected[CONTENTS_CURRENT_0 - c][i]);
			assert (particles[i] == flow[i]);
		}
	}
	assert (!R_MapCurrent (CONTENTS_WATER, flow));
	assert (DotProduct (flow, flow) == 0);
	R_WaterCurrent (CONTENTS_WATER, particles);
	assert (DotProduct (particles, particles) > 0);
	assert (!R_MapCurrent (CONTENTS_SLIME, flow));
	assert (!R_MapCurrent (CONTENTS_LAVA, flow));
	return 0;
}

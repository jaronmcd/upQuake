// Linux test, build as for swimming.c with -DGLQUAKE and liquid.c.
#include "gl_ragdoll.c"
#include <assert.h>

int main (void)
{
	float flat[3][3] = {{1,0,0}, {0,1,0}, {0,0,1}};
	float upright[3][3] = {{0,0,1}, {0,1,0}, {-1,0,0}};
	vec3_t half = {12, 6, 2}, velocity = {0, 0, -240};
	liquidhold_t broad, narrow;
	float across = WaterDragSpeed (velocity, half, flat);
	float end = WaterDragSpeed (velocity, half, upright);

	assert (across > 240 && end < 240 && end > 0);
	assert (LiquidHold (CONTENTS_WATER, 12, 1060, across, 0, &broad));
	assert (LiquidHold (CONTENTS_WATER, 12, 1060, end, 0, &narrow));
	assert (broad.drag > narrow.drag && broad.gravity == narrow.gravity);
	VectorSet (velocity, 240, 0, 0);
	assert (WaterDragSpeed (velocity, half, flat) == end);
	assert (WaterDragSpeed (velocity, half, upright) == across);
	VectorClear (velocity);
	assert (WaterDragSpeed (velocity, half, flat) == 0);
	return 0;
}

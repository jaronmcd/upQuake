// From WinQuake after building glquake, link with build/gl/gl_physics.o
// and the objects under build/jolt, using C++17 and -pthread.
#include "gl_physics.h"
#include <cassert>
#include <cmath>

static float Slide (int wet, bool restore)
{
	float pos[] = {0, 0, 2}, q[] = {0, 0, 0, 1}, half[] = {8, 6, 2};
	float v[] = {40, 0, 0}, spin[] = {0, 0, 0};
	int id = PHYS_CreateBox (pos, q, half, 2, 0, 0);
	assert (id >= 0);
	if (wet)
		PHYS_SetWetSliding (id, 1);
	if (restore)
		PHYS_SetWetSliding (id, 0);
	PHYS_SetVelocity (id, v, spin);
	for (int i = 0; i < 180; i++)
		PHYS_Step (1.0f / 120, 160);
	PHYS_GetTransform (id, pos, q);
	PHYS_GetVelocity (id, v, spin);
	assert (std::fabs (v[0]) < 1 && pos[2] > 1 && pos[2] < 3);
	PHYS_DestroyBody (id);
	return pos[0];
}

int main ()
{
	float floor[] = {-128,-128,0, 128,-128,0, 128,128,0, -128,128,0};
	int tris[] = {0,1,2, 0,2,3};
	PHYS_Init ();
	PHYS_SetWorldMesh (floor, 4, tris, 2);
	float normal = Slide (0, false);
	assert (Slide (1, false) > normal * 1.1f);
	assert (std::fabs (Slide (1, true) - normal) < 0.1f);
	PHYS_Shutdown ();
}

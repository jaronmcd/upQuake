// Linux test, build as for swimming.c.
#include "snd_world.c"
#include <assert.h>

// A pool against the wall x = 0, with a current below z = 0.
mleaf_t *Mod_PointInLeaf (float *point, model_t *model)
{
	static mleaf_t leaf;
	leaf.contents = point[0] < 0 ? CONTENTS_SOLID :
		(point[2] < 0 ? CONTENTS_CURRENT_90 : CONTENTS_EMPTY);
	return &leaf;
}

int main (void)
{
	static model_t world;
	vec3_t listener = {20, 0, -16}, hit = {-0.125f, 0, -16};
	assert (SourceContents (&world, listener, hit) == CONTENTS_WATER);
	assert (LiquidCutoff (SourceContents (&world, listener, hit)) == 1000);
	assert (hit[0] == -0.125f);
	hit[0] = -5;
	assert (SourceContents (&world, listener, hit) == CONTENTS_SOLID);
	hit[0] = -0.125f;
	hit[2] = 8;
	assert (SourceContents (&world, listener, hit) == CONTENTS_EMPTY);
	hit[0] = 2;
	hit[2] = 0.1f;
	assert (SourceContents (&world, listener, hit) == CONTENTS_EMPTY);
	return 0;
}

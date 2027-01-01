// quake3_tone.c -- a place's light, brought to what the map's own has (gl_quake3bake.c), always comes to something that can be shown (make check-light)
#include "../gl_quake3bake.c"
#include <assert.h>

int main (void)
{
	static double	ours[TONE_STEPS], own[TONE_STEPS];
	static float	tone[TONE_STEPS];
	vec3_t	light;
	float	by, more, full, least = 0;
	int		i, k;

	srand (1);
	for (i=0 ; i<TONE_STEPS ; i++)
	{
		ours[i] = rand () % 100;
		own[i] = i < TONE_STEPS * 2 / 3 ? rand () % 100 : 0;		// darker than ours, so most are taken down
	}
	MakeTone (ours, own, tone);
	for (i=0 ; i<1000000 ; i++)
	{
		full = i & 1 ? LIGHT_MOST : 1;
		for (k=0 ; k<3 ; k++)
			light[k] = rand () % 4 ? full * rand () / RAND_MAX : 0;		// one color often has none
		by = Tone (tone, light, full, &more);
		least = min (least, more);
		assert (by >= 0 && by <= TONE_MOST && Most (light) * by + more <= full * 1.0001f);
		for (k=0 ; k<3 ; k++)
			assert (powf (light[k] * by + more, 1 / 2.2f) >= 0);		// below none it has no root, and would be shown as all there is
	}
	assert (least == 0);
	printf ("quake3_tone: passed\n");
	return 0;
}

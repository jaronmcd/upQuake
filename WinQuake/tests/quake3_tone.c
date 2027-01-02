// quake3_tone.c -- a place's light, brought to what the map's own has (gl_quake3bake.c), always comes to something that can be shown (make check-light)
#include "../gl_quake3bake.c"
#include <assert.h>

client_state_t cl;
int r_framecount, d_lightstylevalue[256];
static int sent;

int R_Quake3Pulses (void) { return 1; }
float R_Quake3Pulse (int index) { return 0.5f; }
void R_Quake3PatchLight (int surface, int s, int t, int width, int height, const byte *light) { assert (0); }

static void PatchGrid (int place, const byte *light)
{
	assert (place == 0 && light == bake.relit.grid);
	sent++;
}

// Water samples a pulsing cell before a model arrives there.
static void ArenaWater (void)
{
	static model_t world;
	static q3scene_t scene;
	static byte own[8] = {64, 64, 64}, lit = 1, grid[8];
	static vec3_t zero;
	vec3_t ambient, directed, dir;
	float full;
	int i;

	cl.worldmodel = bake.map = &world;
	world.quake3 = &scene;
	bake.scene = &scene;
	for (i=0 ; i<3 ; i++)
		scene.gridsize[i] = scene.gridstep[i] = 1;
	scene.grid = own;
	bake.relit = scene;
	bake.relit.grid = grid;
	bake.numgrid = bake.numpulses = 1;
	bake.gridlit = bake.gridkinds = &lit;
	bake.gridall = bake.gridone = bake.gridway = &zero;
	bake.pulseall[0] = bake.pulseone[0] = &zero;
	bake.gridshown = calloc (1, sizeof(*bake.gridshown));
	bake.levels[0] = 1;
	bake.mix = 0.25f;
	bake.ready = true;

	r_framecount = 1;
	R_Quake3BakeFollow (0, NULL, 0);
	assert (d_lightstylevalue[STYLE_PULSE] == 256);
	r_framecount++;
	R_Quake3BakeFollow (1, NULL, 0);
	assert (d_lightstylevalue[STYLE_PULSE] == 160);
	R_Quake3BakeWater (1);
	R_Quake3BakeLight (zero, 0, ambient, directed, dir);
	full = ambient[0];
	assert (full != own[0] && bake.gridshown[0].mixed == bake.pulseframe && !sent);
	r_framecount++;
	R_Quake3BakeFollow (1, NULL, 0);
	R_Quake3BakeGridAt (zero, PatchGrid);
	R_Quake3BakeGridAt (zero, PatchGrid);
	assert (sent == 1);

	R_Quake3BakeWater (0.5f);
	assert (d_lightstylevalue[STYLE_PULSE] == 256);
	R_Quake3BakeLight (zero, 0, ambient, directed, dir);
	assert (ambient[0] == (full + own[0]) * 0.5f);
	R_Quake3BakeWater (0);
	R_Quake3BakeLight (zero, 0, ambient, directed, dir);
	assert (ambient[0] == own[0]);
	free (bake.gridshown);
}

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
	ArenaWater ();
	printf ("quake3_tone: passed\n");
	return 0;
}

// Run from WinQuake with
// cc -I. $(sdl2-config --cflags) -DGLQUAKE -ffunction-sections -fdata-sections tests/lighting.c mathlib.c -Wl,--gc-sections -lm -o /tmp/lighting && /tmp/lighting
#include "gl_enhance.c"
#include <assert.h>

client_state_t cl;
texture_t *r_notexture_mip;
cvar_t r_enhanced = {"r_enhanced", "1"};

static void TestPanels (void)
{
	texture_t frames[3] = {0}, *list[] = {frames, frames+1, frames+2};
	etexture_t data[3] = {0};
	model_t world = {0};
	texture_t *base = frames;
	int style;

	cl.worldmodel = &world;
	world.textures = list;
	world.numtextures = 3;
	etextures = data;
	for (int i=0 ; i<3 ; i++)
	{
		frames[i].anim_total = 3 * TEXTURE_ANIM_CYCLE;
		frames[i].anim_min = i * TEXTURE_ANIM_CYCLE;
		frames[i].anim_next = list[(i+1)%3];
	}
	assert (PanelStyle (&base) == STYLE_GLOW && !numpanels);
	data[1].emission = 0.5f;
	data[2].emission = 0.25f;
	style = PanelStyle (&base);
	assert (style == STYLE_PANEL && base == frames+1);
	base = frames+2;
	assert (PanelStyle (&base) == style && numpanels == 1 && base == frames+1);
	r_glowlights.value = 1;
	assert (BakeTimeScale (style) == 0.5f);
	float expected[] = {0, 1, 0.5f, 0};
	for (int i=0 ; i<4 ; i++)
	{
		cl.time = 0.01 + i * TEXTURE_ANIM_CYCLE / 10.0;
		AnimatePanels ();
		assert (enh_stylescale[style] == expected[i]);
	}
	r_glowlights.value = 0;
	cl.time = 0.21;
	AnimatePanels ();
	assert (!enh_stylescale[style]);
}

static void TestBounce (void)
{
	model_t world = {0};
	msurface_t face = {0};
	mtexinfo_t info = {0};
	texture_t tx = {0};
	etexture_t data = {0};
	int index = 0;
	vec3_t patch = {0.65f, 0.35f, 0.2f}, result;

	cl.worldmodel = &world;
	world.surfaces = &face;
	face.texinfo = &info;
	info.texture = &tx;
	tx.width = tx.height = 16;
	surf_etex = &index;
	etextures = &data;
	data.patches = &patch;
	VectorCopy (patch, data.diffuse);
	baked_lamphue = 1;
	ReflectedColour (&face, 0, 0, result);
	assert (result[0] > patch[0] && result[2] < patch[2]);
	assert (fabsf (0.30f*(result[0]-patch[0]) + 0.59f*(result[1]-patch[1]) + 0.11f*(result[2]-patch[2])) < 1e-6f);
	VectorSet (patch, 1, 0, 0);
	VectorCopy (patch, data.diffuse);
	ReflectedColour (&face, 0, 0, result);
	assert (result[0] <= 1 && result[1] >= 0 && result[2] >= 0);
}

// A model going past the edge of a lamp's reach: its light changes a little
// each frame rather than all at once, and comes to the same in the end
static float Passing (float blend, float *last)
{
	static mleaf_t	leaf;
	static model_t	world;
	static float	pool[3];
	float	cube[18], before = 0, most = 0;
	vec3_t	p = {0, 0, 0};

	leaf.contents = CONTENTS_EMPTY;
	world.nodes = (mnode_t *)&leaf;
	cl.worldmodel = &world;
	sample_pool = pool;
	r_enhanced.value = r_enhancedlighting.value = r_modellight.value = 1;
	r_modelblend.value = blend;
	for (int i=0 ; i<256 ; i++)
		enh_stylescale[i] = 1;
	num_elights = 1;
	memset (elights, 0, sizeof(elights[0]));
	VectorSet (elights[0].origin, 100, 0, 0);
	VectorSet (elights[0].color, 1, 1, 1);
	elights[0].intensity = 1;
	elights[0].exponent = 1;
	elights[0].radius = 100;
	bakecount++;		// lit afresh
	cl.time = 1;
	for (int i=0 ; i<200 ; i++)
	{
		cl.time += 0.01;
		if (i < 30)
			p[0] += 3;
		assert (E_ModelLight (16, p, cube));
		if (i)
			most = fmaxf (most, fabsf (cube[0] - before));
		before = cube[0];
	}
	*last = before;
	return most;
}

static void TestModelBlend (void)
{
	float	smooth, step, a, b, sum = 0;

	step = Passing (0, &a);
	smooth = Passing (1, &b);
	assert (a > 0.5f && fabsf (a - b) < 0.001f);
	assert (smooth < step * 0.6f);
	for (int i=0 ; i<PROBE_SLOTS ; i++)
		if (probes[i].key == 16)
			for (int k=0 ; k<probes[i].count ; k++)
				sum += probes[i].kept[k].weight;
	assert (fabsf (sum - 1) < 0.001f);
	// carried somewhere else at once, it's lit as it is there
	vec3_t	far = {-500, 0, 0};
	float	cube[18];
	cl.time += 0.01;
	assert (E_ModelLight (16, far, cube) && cube[0] == 0);
}

int main (void)
{
	TestPanels ();
	TestBounce ();
	TestModelBlend ();
	return 0;
}

// Run from WinQuake with
// cc -I. $(sdl2-config --cflags) -DGLQUAKE -ffunction-sections -fdata-sections tests/lighting.c -Wl,--gc-sections -lm -o /tmp/lighting && /tmp/lighting
#include "gl_enhance.c"
#include <assert.h>

client_state_t cl;
texture_t *r_notexture_mip;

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

int main (void)
{
	TestPanels ();
	TestBounce ();
	return 0;
}

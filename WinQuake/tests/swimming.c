// Standalone Linux movement test. Run from WinQuake with
// cc -I. $(sdl2-config --cflags) -ffunction-sections -fdata-sections tests/swimming.c mathlib.c -Wl,--gc-sections -lm -o /tmp/swimming && /tmp/swimming
#include "sv_user.c"
#include <assert.h>

cvar_t sv_friction;
double host_frametime;
static edict_t player;
static vec3_t motion;

// Flat pool with the waterline at z = 0.
int SV_PointContents (vec3_t point)
{
	return point[2] < 0 ? CONTENTS_WATER : CONTENTS_EMPTY;
}

static void CheckSwimming (int hz)
{
	int i;
	host_frametime = 1.0 / hz;
	player.v.waterlevel = 3;
	player.v.watertype = CONTENTS_WATER;
	memset (motion, 0, sizeof (motion));
	cmd.forwardmove = 400;
	for (i = 0; i < hz; i++)
		SV_WaterMove ();
	assert (fabs (motion[0] - 224) < 0.01);

	// A lighter sideways stroke should steer immediately.
	cmd.forwardmove = 0;
	cmd.sidemove = 100;
	sv_swimsteer.value = 0;
	SV_WaterMove ();
	assert (motion[1] == 0);
	motion[0] = 224;
	sv_swimsteer.value = 1;
	SV_WaterMove ();
	assert (motion[1] < 0 && Length (motion) <= 224);
	cmd.sidemove = 0;

	// Horizontal glide loses the same fraction over a second at every rate.
	motion[0] = 224;
	motion[1] = 0;
	for (i = 0; i < hz; i++)
		SV_WaterMove ();
	assert (fabs (motion[0] - 224 * exp (-3)) < 0.01);

	// Idle at the surface with six units of water above the chin.
	player.v.waterlevel = 2;
	player.v.origin[2] = -20;
	memset (motion, 0, sizeof (motion));
	for (i = 0; i < hz * 2; i++)
	{
		SV_WaterMove ();
		player.v.origin[2] += motion[2] * host_frametime;
	}
	assert (player.v.origin[2] >= -14 && player.v.origin[2] < -11);
	assert (fabs (motion[2]) < 0.01);

	motion[2] = -300;
	SV_WaterMove ();
	assert (motion[2] < -250);

	// Fully submerged players still sink.
	player.v.waterlevel = 3;
	for (i = 0; i < hz * 4; i++)
		SV_WaterMove ();
	assert (fabs (motion[2] + 42) < 0.01);
}

int main (void)
{
	int hz;
	sv_player = &player;
	velocity = motion;
	player.v.view_ofs[2] = 22;
	sv_maxspeed.value = 320;
	sv_accelerate.value = 10;
	sv_friction.value = 4;
	sv_swimfloat.value = sv_swimsteer.value = 1;
	for (hz = 30; hz <= 144; hz++)
		CheckSwimming (hz);
	return 0;
}

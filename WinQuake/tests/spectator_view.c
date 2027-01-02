// Free flight can receive a dead player's last health and damage kick.
#include "../quakedef.h"
#include <assert.h>

client_static_t cls;
client_state_t cl;
entity_t cl_entities[MAX_EDICTS];
refdef_t r_refdef;
double host_frametime;

extern float v_dmg_time, v_dmg_pitch, v_dmg_roll;
void V_CalcViewRoll (void);

int main (void)
{
	cls.signon = SIGNONS;
	cl.stats[STAT_HEALTH] = -99;
	V_CalcViewRoll ();
	assert (r_refdef.viewangles[ROLL] == 80);

	cl.stats[STAT_SPECTATE] = -1;
	r_refdef.viewangles[PITCH] = 15;
	r_refdef.viewangles[YAW] = 45;
	v_dmg_time = 0.25f;
	v_dmg_pitch = v_dmg_roll = 10;
	V_CalcViewRoll ();
	assert (r_refdef.viewangles[ROLL] == 0);
	assert (r_refdef.viewangles[PITCH] == 15 && r_refdef.viewangles[YAW] == 45);
	assert (v_dmg_time == 0);

	// The death view still belongs to a player watched through their eyes.
	cl.stats[STAT_SPECTATE] = 2;
	cl.stats[STAT_SPECTATEEYES] = 1;
	V_CalcViewRoll ();
	assert (r_refdef.viewangles[ROLL] == 80);
	return 0;
}

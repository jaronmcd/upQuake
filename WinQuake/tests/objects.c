// Linux test, build as for swimming.c with liquid.c added.
#include "sv_phys.c"
#include <assert.h>

server_t sv;
server_static_t svs;
cvar_t r_enhanced;
double host_frametime;
static edict_t objects[4];
static qboolean blocked;

edict_t *EDICT_NUM (int n) { return &objects[n]; }
int SV_PointContents (vec3_t pos) { return pos[2] < 0 ? CONTENTS_WATER : CONTENTS_EMPTY; }
char *PR_GetString (int n) { return n == 1 ? "progs/backpack.mdl" : "progs/g_shot.mdl"; }
eval_t *GetEdictFieldValue (edict_t *e, char *field) { return NULL; }
trace_t SV_Move (vec3_t a, vec3_t mins, vec3_t maxs, vec3_t b, int type, edict_t *ignore)
{
	trace_t tr = {0};
	tr.fraction = blocked ? 0.5f : 1;
	return tr;
}

int main (void)
{
	edict_t *source = &objects[1], *pack = &objects[2], *pickup = &objects[3];
	float kick;
	int i;

	sv.num_edicts = 4;
	r_enhanced.value = sv_liquiddrag.value = 1;
	sv_gravity.value = 800;
	host_frametime = 0.02;
	source->v.origin[2] = pack->v.origin[2] = -48;
	pack->v.origin[0] = 50;
	pack->v.model = 1;
	pack->v.movetype = MOVETYPE_TOSS;
	pack->v.flags = FL_ONGROUND;
	pickup->v = pack->v;
	pickup->v.model = 2;
	SV_WaterBlast (source, 120);
	for (i = 0; i < 4; i++)
		AdvanceWaterBlasts ();
	assert (!pack->v.velocity[0]);
	AdvanceWaterBlasts ();
	kick = pack->v.velocity[0];
	assert (kick > 0 && pack->v.velocity[2] > 0 && !((int)pack->v.flags & FL_ONGROUND));
	assert (!pickup->v.velocity[0]);
	blocked = true;
	SV_WaterBlast (source, 120);
	for (i = 0; i < 20; i++)
		AdvanceWaterBlasts ();
	assert (pack->v.velocity[0] == kick);
	VectorCopy (vec3_origin, pack->v.velocity);
	pack->v.origin[2] = -7;
	for (i = 0; i < 50; i++)
	{
		assert (SV_LiquidHold (pack));
		pack->v.origin[2] += host_frametime * pack->v.velocity[2];
	}
	assert (pack->v.origin[2] < -16 && pack->v.velocity[2] < 0);
	return 0;
}

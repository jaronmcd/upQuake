// Quake II's movement (q2_pmove.c) against where id's own qcommon/pmove.c
// takes the same player through the same generated room: no game data.
#define	LADDER_BRUSH	(SOLID|LADDER|DETAIL)		// as a ladder with a wall's texture has it
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "collide_room.h"
#pragma GCC diagnostic pop
#include "../q2_pmove.h"

#define	MSEC	16			// what both count alike: id's code counts whole eighths of it

typedef struct
{
	const char	*what;
	float	origin[3];
	float	pitch, yaw;
	int		steps[4][4];	// frames, forward, side, up: until 0 frames
	int		end[3], velocity[3], flags;		// in eighths, as id's leaves them
} walk_t;

static const walk_t walks[] = {
#include "q2_pmove_walks.h"
};

static cworld_t	*world;

static void Trace (void *context, const float start[3], const float mins[3], const float maxs[3], const float end[3], pmtrace_t *out)
{
	cquery_t	query;
	ctrace_t	trace;

	(void)context;
	memcpy (query.start, start, sizeof(query.start));
	memcpy (query.end, end, sizeof(query.end));
	memcpy (query.mins, mins, sizeof(query.mins));
	memcpy (query.maxs, maxs, sizeof(query.maxs));
	query.mask = Collide_Mask (COLLIDE_QUAKE2, CLIP_PLAYER);
	assert (Collide_TraceWorld (world, &query, &trace));
	out->allsolid = trace.allsolid;
	out->startsolid = trace.startsolid;
	out->fraction = trace.fraction;
	memcpy (out->endpos, trace.endpos, sizeof(out->endpos));
	memcpy (out->normal, trace.normal, sizeof(out->normal));
	out->contents = trace.contents;
	out->surfaceflags = trace.surfaceflags;
	out->ent = trace.fraction < 1 || trace.startsolid ? 0 : -1;
}

static int Contents (void *context, const float point[3])
{
	int		contents = 0;

	(void)context;
	assert (Collide_WorldContents (world, point, &contents));
	return contents;
}

static void Start (const walk_t *w, pmove_t *pm)
{
	int		i;

	memset (pm, 0, sizeof(*pm));
	for (i=0 ; i<3 ; i++)
		pm->origin[i] = (int)(w->origin[i] * 8);
	pm->viewangles[0] = w->pitch;
	pm->viewangles[1] = w->yaw;
	pm->frametime = MSEC * 0.001;
	pm->gravity = 800;
	pm->trace = Trace;
	pm->pointcontents = Contents;
}

static void Step (const int step[4], pmove_t *pm)
{
	pm->forwardmove = step[1];
	pm->sidemove = step[2];
	pm->upmove = step[3];
	Quake2_Pmove (pm);
}

static void MakeRoom (void)
{
	file_t	map = Quake2Room ();
	char	error[128];

	world = Collide_FromMap (map.data, map.size, error, sizeof(error));
	free (map.data);
	if (!world)
	{
		fprintf (stderr, "%s\n", error);
		exit (1);
	}
}

int main (void)
{
	int		i, j, n, bad = 0;

	MakeRoom ();
	for (i=0 ; i<(int)(sizeof(walks)/sizeof(walks[0])) ; i++)
	{
		const walk_t	*w = &walks[i];
		pmove_t			pm;

		Start (w, &pm);
		for (j=0 ; j<4 && w->steps[j][0] ; j++)
			for (n=0 ; n<w->steps[j][0] ; n++)
				Step (w->steps[j], &pm);
		for (j=0 ; j<3 ; j++)		// an eighth off is another processor's rounding
			if (abs (pm.origin[j] - w->end[j]) > 1 || abs (pm.velocity[j] - w->velocity[j]) > 1)
				break;
		if (j < 3 || pm.pm_flags != w->flags)
		{
			fprintf (stderr, "%s: ended at %d %d %d going %d %d %d, flags %d: id's at %d %d %d going %d %d %d, flags %d\n", w->what,
				pm.origin[0], pm.origin[1], pm.origin[2], pm.velocity[0], pm.velocity[1], pm.velocity[2], pm.pm_flags,
				w->end[0], w->end[1], w->end[2], w->velocity[0], w->velocity[1], w->velocity[2], w->flags);
			bad++;
		}
	}
	Collide_Release (world);
	if (!bad)
		printf ("Quake II movement: %d walks end where id's do\n", i);
	return bad != 0;
}

/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified 2026-12-18 for enhanced lighting.
Modified 2026-12-29 for Quake III surfaces lit only by the map.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// gl_bounce.c -- light bouncing from what moves
//
// Quake's dynamic lights (muzzle flashes, rockets, explosions, the glow of
// a power-up) light what they reach directly: the world shader draws the
// nearest few with shadows (gl_shadow.c), the lightmaps the rest.  Here
// their light bounces once off the walls as well, as the bake's own bounce
// does for the map's lights (gl_enhance.c), and so gets where they don't:
// round the corner from a blast, onto the floor through a doorway.
//
// Each frame, rays go out every way from each of the few lights that
// matter most to the view, and stop where they strike the world or a
// brush entity, where it is now.  Each place struck gives back the light
// that fell on it, in its texture's colour, as a light of its own facing
// out of the face, spread over the patch of face its ray stands for.  The
// lightmap samples in reach take the light of each place in front of them
// that they can see.  What a sample sees is what the bake's bounce rays
// from it found, how far each went before it struck something (enh_seen):
// a place is seen where the rays nearest its way got as far as its face,
// so a wall between keeps the light out.  Those rays saw the world alone,
// so a brush entity where it is now (a door, a lift) is traced against as
// well.  The light goes into the enhanced lightmaps with the rest
// (E_BuildLightMap), and models take it from under them as they take the
// bake's.
//
// Quake II's and III's maps aren't baked: gl_bouncemap.c works out what their
// samples see.  Quake II's faces take the light in their lightmaps too, and
// Quake III's are drawn again with it (gl_quake3.c).

#include "quakedef.h"

#undef	min
#undef	max
#define	min(a,b)	((a) < (b) ? (a) : (b))
#define	max(a,b)	((a) > (b) ? (a) : (b))
#define	VectorClear(v)	((v)[0]=(v)[1]=(v)[2]=0)

cvar_t	r_flashbounce = {"r_flashbounce", "1", true};	// how much of Quake's dynamic lights bounces (1: as much as their walls give back)

#define	BOUNCE_LIGHTS	4			// dynamic lights bounced at once
#define	BOUNCE_RAYS		64			// from each, every way
#define	BOUNCE_REACH	512.0f		// as far as a place lit gives its light, at most
#define	BOUNCE_LEAST	0.004f		// light too faint to show, which sets how far a place reaches
#define	BOUNCE_SHOWN	0.004f		// a surface with no more than this anywhere on it keeps its lightmap as it was
#define	BOUNCE_SLACK	2.0f		// how far short of a place a ray from a sample may stop and still see it
#define	BOUNCE_SLACKPER	0.02f		// ...and more for each unit of the way
#define	MODEL_PLACES	48			// the most places that light a model, the brightest there
#define	MODELS_KEPT		256
#define	SEEN_GRID		32			// the ways from a face, across it, to the bake's rays nearest each

// a place a light's ray struck
typedef struct
{
	vec3_t	point;		// on the face
	vec3_t	from;		// a unit out from it: where its light leaves
	vec3_t	normal;		// the face's, toward the light
	vec3_t	power;		// what it gives back, all told: the light on it, times its patch, times its colour
	float	brightest;	// of power's three
	float	area;		// its patch, which its light is spread over near it
	float	reach;
} patch_t;

static patch_t	patches[BOUNCE_LIGHTS * BOUNCE_RAYS];
static int		numpatches;

static vec3_t	raydirs[BOUNCE_RAYS];

// the bake's rays nearest each way from a face, and how much each counts
typedef struct
{
	byte	ray[3];
	float	w[3];
} seencell_t;

static seencell_t	seencells[SEEN_GRID][SEEN_GRID];
static qboolean		seenmade;

// what can be lit, and what its samples see: the bake's (gl_enhance.c), or on
// a map of Quake II's or III's its own (gl_bouncemap.c).  By surface
static bounceface_t	*faces, *bakedfaces;
static int		numfaces;
static qboolean	foreign;		// not the bake's
static int		surfbake = -1;
static model_t	*surfmodel;

// the surfaces lit this frame, and the patches each may see
typedef struct
{
	bounceface_t	*face;
	brushpose_t	*pose;		// NULL for world surfaces
	int			first, count;	// in candidates
	qboolean	movers;		// a brush entity may stand between: those in this box
	vec3_t		mins, maxs;
} receiver_t;

static receiver_t	*receivers;
static int			numreceivers, maxreceivers;
static int			*candidates;
static int			numcandidates, maxcandidates;
static float		*light;			// their samples' light, each's [size*3]
static int			lightsize;
static model_t		*litmodel;		// the world receivers' surfaces are of
static int			numlights;		// bounced this frame
static int			numways, numseen, numhidden;	// ways from a sample to a place weighed, seen wholly, not at all
static double		frametime[4];	// how long it took (ms), for r_bounceinfo: in all, the rays, finding the surfaces, lighting them

/*
===============
MakeSeenCells

For each way from a face (across it, as the bake's rays are laid out:
cosine-weighted, so evenly over the disc under the hemisphere), the three
of its rays nearest, each counting by how near
===============
*/
static void MakeSeenCells (void)
{
	float	(*dirs)[3], x, y, z, r, d, best[3], w;
	int		gx, gy, i, k, j, ray[3];

	E_BounceRays (&dirs);
	for (gy=0 ; gy<SEEN_GRID ; gy++)
		for (gx=0 ; gx<SEEN_GRID ; gx++)
		{
			x = (gx + 0.5f) / SEEN_GRID * 2 - 1;
			y = (gy + 0.5f) / SEEN_GRID * 2 - 1;
			r = x*x + y*y;
			if (r > 0.999f)
			{
				r = sqrtf (0.999f / r);
				x *= r;
				y *= r;
			}
			z = sqrtf (max (0, 1 - x*x - y*y));
			best[0] = best[1] = best[2] = -2;
			ray[0] = ray[1] = ray[2] = 0;
			for (i=0 ; i<ENH_RAYS ; i++)
			{
				d = x * dirs[i][0] + y * dirs[i][1] + z * dirs[i][2];
				for (k=0 ; k<3 && d <= best[k] ; k++)
					;
				if (k == 3)
					continue;
				for (j=2 ; j>k ; j--)
				{
					best[j] = best[j-1];
					ray[j] = ray[j-1];
				}
				best[k] = d;
				ray[k] = i;
			}
			for (k=0, w=0 ; k<3 ; k++)
			{
				seencells[gy][gx].ray[k] = ray[k];
				seencells[gy][gx].w[k] = 1 / (acosf (min (best[k], 1)) + 0.05f);
				w += seencells[gy][gx].w[k];
			}
			for (k=0 ; k<3 ; k++)
				seencells[gy][gx].w[k] /= w;
		}
	seenmade = true;
}

/*
===============
PrepareSurfaces

The faces the bake saw from, each one's samples' middle and reach found
once a bake; false when there's nothing to light
===============
*/
static qboolean PrepareSurfaces (void)
{
	model_t		*m = cl.worldmodel;
	msurface_t	*surf;
	bounceface_t	*f;
	vec3_t		mins, maxs, d;
	float		*p, r;
	int			i, j, k, size;

	foreign = !E_Active ();
	if (!seenmade)
		MakeSeenCells ();
	if (foreign)
	{
		faces = R_BounceMap (&numfaces, false);
		return faces != NULL;
	}
	faces = bakedfaces;
	numfaces = m->numsurfaces;
	if (surfmodel == m && surfbake == E_BakeCount ())
		return faces != NULL;
	surfmodel = m;
	surfbake = E_BakeCount ();
	free (bakedfaces);
	faces = bakedfaces = calloc (m->numsurfaces + 1, sizeof(*faces));
	if (!faces)
		return false;
	for (i=0, surf=m->surfaces, f=faces ; i<m->numsurfaces ; i++, surf++, f++)
	{
		if (!surf->enh_points || !surf->enh_seen)
			continue;
		f->points = surf->enh_points;
		f->seen = surf->enh_seen;
		f->width = (surf->extents[0] >> 4) + 1;
		f->height = (surf->extents[1] >> 4) + 1;
		f->owner = E_SurfaceOwner (surf);
		VectorCopy (surf->plane->normal, f->normal);
		if (surf->flags & SURF_PLANEBACK)
			VectorScale (f->normal, -1, f->normal);
		size = f->width * f->height;
		for (k=0 ; k<3 ; k++)
		{
			mins[k] = 1e30f;
			maxs[k] = -1e30f;
		}
		for (j=0, p=f->points ; j<size ; j++, p+=3)
			for (k=0 ; k<3 ; k++)
			{
				mins[k] = min (mins[k], p[k]);
				maxs[k] = max (maxs[k], p[k]);
			}
		for (k=0 ; k<3 ; k++)
			f->mid[k] = (mins[k] + maxs[k]) * 0.5f;
		r = 0;
		for (j=0, p=f->points ; j<size ; j++, p+=3)
		{
			VectorSubtract (p, f->mid, d);
			r = max (r, DotProduct (d, d));
		}
		f->rad = sqrtf (r);
	}
	return true;
}

/*
===============
ChooseLights

The dynamic lights that matter most to the view, by how far they reach
toward it (as the shadows of flashes choose theirs)
===============
*/
static int ChooseLights (int *chosen)
{
	dlight_t	*dl;
	vec3_t		d;
	float		score[BOUNCE_LIGHTS], s;
	int			i, k, n = 0;

	for (i=0, dl=cl_dlights ; i<MAX_DLIGHTS ; i++, dl++)
	{
		if (dl->die < cl.time || dl->radius <= dl->minlight)
			continue;
		VectorSubtract (dl->origin, r_refdef.vieworg, d);
		s = dl->radius / (1 + max (0, Length (d) - dl->radius) / 256);
		if (n < BOUNCE_LIGHTS || s > score[n-1])
		{
			k = n < BOUNCE_LIGHTS ? n++ : n - 1;
			while (k > 0 && score[k-1] < s)
			{
				score[k] = score[k-1];
				chosen[k] = chosen[k-1];
				k--;
			}
			score[k] = s;
			chosen[k] = i;
		}
	}
	return n;
}

/*
===============
CastRays

Where a light's rays strike, out to its reach, each a place lit.  The
light on it is what the world shader gives a flash's (Quake's, eased,
the same whichever way it comes onto the face), and its patch the face
its ray stands for: the ray's share of the sphere at that distance,
spread along the face as it slants
===============
*/
static void CastRays (dlight_t *dl, float scale)
{
	patch_t	*pa;
	ehit_t	hit;
	vec3_t	end, d;
	float	dist, lit, cosi, area, el;
	int		i;

	for (i=0 ; i<BOUNCE_RAYS && numpatches<BOUNCE_LIGHTS*BOUNCE_RAYS ; i++)
	{
		VectorMA (dl->origin, dl->radius, raydirs[i], end);
		if (!(foreign ? R_BounceTrace (dl->origin, end, &hit) : E_TraceNow (dl->origin, end, &hit)))
			continue;
		VectorSubtract (hit.point, dl->origin, d);
		dist = Length (d);
		lit = dl->radius - dist;
		cosi = -DotProduct (hit.normal, raydirs[i]);
		if (lit <= dl->minlight || cosi <= 0)
			continue;
		el = (foreign ? r_maplights.value * 2 : r_maplights.value) * powf (lit / 128.0f, 2.2f);	// there 1's all of a face's own color
		area = 4 * M_PI / BOUNCE_RAYS * dist * dist / max (cosi, 0.25f);

		pa = &patches[numpatches];
		VectorCopy (hit.point, pa->point);
		VectorMA (hit.point, 1, hit.normal, pa->from);
		VectorCopy (hit.normal, pa->normal);
		pa->power[0] = hit.color[0] * dl->color[0] * el * area * scale;
		pa->power[1] = hit.color[1] * dl->color[1] * el * area * scale;
		pa->power[2] = hit.color[2] * dl->color[2] * el * area * scale;
		pa->brightest = max (pa->power[0], max (pa->power[1], pa->power[2]));
		pa->area = area;
		pa->reach = min (BOUNCE_REACH, sqrtf (pa->brightest / (M_PI * BOUNCE_LEAST)));
		if (pa->reach > 8)
			numpatches++;
	}
}

/*
===============
FindReceivers

The surfaces each place lit may reach, of the world and of the brush
entities where they are now, and which places each may see; room for
their light
===============
*/
static qboolean FindReceivers (void)
{
	bounceface_t	*f;
	receiver_t	*rc;
	patch_t		*pa;
	brushpose_t	*pose;
	vec3_t		mid, normal, d, mins, maxs;
	float		rad, dist;
	int			i, j, k, c, size, total = 0, *grown;
	void		*grownr;

	// as far as any place reaches
	for (c=0 ; c<3 ; c++)
	{
		mins[c] = 1e30f;
		maxs[c] = -1e30f;
	}
	for (j=0, pa=patches ; j<numpatches ; j++, pa++)
		for (c=0 ; c<3 ; c++)
		{
			mins[c] = min (mins[c], pa->from[c] - pa->reach);
			maxs[c] = max (maxs[c], pa->from[c] + pa->reach);
		}

	numreceivers = numcandidates = 0;
	for (i=0, f=faces ; i<numfaces ; i++, f++)
	{
		if (!f->width || f->aside)
			continue;
		rad = f->rad;
		pose = !f->owner ? NULL : foreign ? R_BounceMoverAt (f->owner) : E_MoverAt (f->owner);
		if (f->owner && !pose)
			continue;
		if (pose)
			E_BrushPoint (pose, f->mid, mid);
		else
			VectorCopy (f->mid, mid);
		if (mid[0] + rad < mins[0] || mid[0] - rad > maxs[0] || mid[1] + rad < mins[1] || mid[1] - rad > maxs[1]
			|| mid[2] + rad < mins[2] || mid[2] - rad > maxs[2])
			continue;
		VectorCopy (f->normal, normal);
		if (pose)
			E_BrushRotate (pose, normal);
		k = numcandidates;
		for (j=0, pa=patches ; j<numpatches ; j++, pa++)
		{
			VectorSubtract (mid, pa->from, d);
			dist = DotProduct (d, d);
			if (dist >= (pa->reach + rad) * (pa->reach + rad))
				continue;
			if (DotProduct (d, pa->normal) <= -rad || (!f->normals && -DotProduct (d, normal) <= -rad))
				continue;		// each behind the other
			if (numcandidates == maxcandidates)
			{
				grown = realloc (candidates, (maxcandidates ? maxcandidates * 2 : 4096) * sizeof(int));
				if (!grown)
					break;
				candidates = grown;
				maxcandidates = maxcandidates ? maxcandidates * 2 : 4096;
			}
			candidates[numcandidates++] = j;
		}
		if (numcandidates == k)
			continue;

		if (numreceivers == maxreceivers)
		{
			grownr = realloc (receivers, (maxreceivers ? maxreceivers * 2 : 256) * sizeof(receiver_t));
			if (!grownr)
			{
				numcandidates = k;
				break;
			}
			receivers = grownr;
			maxreceivers = maxreceivers ? maxreceivers * 2 : 256;
		}
		rc = &receivers[numreceivers++];
		rc->face = f;
		rc->pose = pose;
		rc->first = k;
		rc->count = numcandidates - k;

		// a brush entity near enough to stand between it and a place
		for (c=0 ; c<3 ; c++)
		{
			rc->mins[c] = mid[c] - rad;
			rc->maxs[c] = mid[c] + rad;
		}
		for (j=k ; j<numcandidates ; j++)
		{
			pa = &patches[candidates[j]];
			for (c=0 ; c<3 ; c++)
			{
				rc->mins[c] = min (rc->mins[c], pa->from[c]);
				rc->maxs[c] = max (rc->maxs[c], pa->from[c]);
			}
		}
		rc->movers = (foreign ? R_BounceMoversNear (rc->mins, rc->maxs) : E_MoversNear (rc->mins, rc->maxs)) > 0;

		size = f->width * f->height;
		total += size * 3;
	}
	if (!numreceivers)
		return false;

	if (total > lightsize)
	{
		free (light);
		light = malloc (total * 2 * sizeof(float));
		lightsize = light ? total * 2 : 0;
		if (!light)
		{
			numreceivers = 0;
			return false;
		}
	}
	return true;
}

/*
===============
SeenFrom

How much of a place a sample sees: of the bake's three rays from it
nearest the way to it, those that got as far as the place's face (or,
going along it, as far as the place)
===============
*/
static float SeenFrom (unsigned short *seen, vec3_t *wd, vec3_t d, float dist, float height,
	vec3_t tangent, vec3_t bitangent, patch_t *pa)
{
	seencell_t	*cell;
	float		x, y, along, toward, vis = 0;
	int			gx, gy, k, ray;

	x = DotProduct (d, tangent) / dist;
	y = DotProduct (d, bitangent) / dist;
	gx = (int)((x + 1) * 0.5f * SEEN_GRID);
	gy = (int)((y + 1) * 0.5f * SEEN_GRID);
	gx = gx < 0 ? 0 : gx >= SEEN_GRID ? SEEN_GRID - 1 : gx;
	gy = gy < 0 ? 0 : gy >= SEEN_GRID ? SEEN_GRID - 1 : gy;
	cell = &seencells[gy][gx];
	for (k=0 ; k<3 ; k++)
	{
		ray = cell->ray[k];
		along = dist;
		toward = -DotProduct (wd[ray], pa->normal);
		if (toward > 0.05f && height / toward < along)
			along = height / toward;		// it meets the place's face sooner
		if (seen[ray] + BOUNCE_SLACK + BOUNCE_SLACKPER * along >= along)
			vis += cell->w[k];
	}
	return vis;
}

/*
===============
LightSample

A sample's light from the places its surface may see: each place's light
falls off as from a patch of its size, by the cosines at both ends,
easing to nothing at its reach
===============
*/
typedef struct
{
	receiver_t	*rc;
	vec3_t		normal, tangent, bitangent;
	vec3_t		wd[ENH_RAYS];	// the bake's rays from its samples, in the world
	qboolean	useseen;
} surfwork_t;

// the way a sample's rays went, as its face stands now
static void Facing (surfwork_t *sw, const float *normal)
{
	brushpose_t	*pose = sw->rc->pose;
	float		(*dirs)[3];
	int			j, k;

	VectorCopy (normal, sw->normal);
	E_NormalFrame (sw->normal, sw->tangent, sw->bitangent);
	if (pose)
	{
		E_BrushRotate (pose, sw->normal);
		E_BrushRotate (pose, sw->tangent);
		E_BrushRotate (pose, sw->bitangent);
	}
	E_BounceRays (&dirs);
	for (k=0 ; k<ENH_RAYS ; k++)
		for (j=0 ; j<3 ; j++)
			sw->wd[k][j] = sw->tangent[j] * dirs[k][0] + sw->bitangent[j] * dirs[k][1] + sw->normal[j] * dirs[k][2];
}

static void LightSample (surfwork_t *sw, int i, float *out)
{
	receiver_t	*rc = sw->rc;
	patch_t		*pa;
	vec3_t		p, d;
	float		*pt = rc->face->points + i * 3, dist2, dist, cin, height, x, f;
	unsigned short	*seen = rc->face->seen + i * ENH_RAYS;
	float		*n;
	int			j;
	qboolean	faced = true;

	if (rc->face->normals)
	{	// the rest of the way it faces once something's worth it
		n = rc->face->normals + i * 3;
		VectorCopy (n, sw->normal);
		if (rc->pose)
			E_BrushRotate (rc->pose, sw->normal);
		faced = false;
	}
	if (rc->pose)
		E_BrushPoint (rc->pose, pt, p);
	else
		VectorCopy (pt, p);
	VectorClear (out);
	for (j=0 ; j<rc->count ; j++)
	{
		pa = &patches[candidates[rc->first + j]];
		VectorSubtract (pa->from, p, d);
		dist2 = DotProduct (d, d);
		if (dist2 >= pa->reach * pa->reach)
			continue;
		dist2 = max (dist2, 1);
		dist = sqrtf (dist2);
		cin = DotProduct (d, sw->normal) / dist;
		height = (p[0] - pa->point[0]) * pa->normal[0] + (p[1] - pa->point[1]) * pa->normal[1]
			+ (p[2] - pa->point[2]) * pa->normal[2];
		if (cin <= 0 || height <= 0)
			continue;
		x = 1 - dist2 / (pa->reach * pa->reach);
		f = cin * (height / dist) * x * x / (M_PI * dist2 + pa->area);
		if (f * pa->brightest < BOUNCE_LEAST * 0.25f)
			continue;
		numways++;
		if (sw->useseen)
		{
			if (!faced)
				Facing (sw, rc->face->normals + i * 3);
			faced = true;
			x = SeenFrom (seen, sw->wd, d, dist, height, sw->tangent, sw->bitangent, pa);
			numseen += x >= 0.999f;
			numhidden += x <= 0;
			f *= x;
			if (f <= 0)
				continue;
		}
		if (rc->movers && (foreign ? R_BounceBlockedNow (p, pa->from) : E_BlockedNow (p, pa->from)))
			continue;
		VectorMA (out, f, pa->power, out);
	}
}

/*
===============
LightReceiver

A surface's samples' light: worked out at every other sample each way,
and the last, and filled between, as it changes slowly over a face
===============
*/
static void LightReceiver (receiver_t *rc, float *out)
{
	surfwork_t	sw;
	float		*a, *b, *o;
	int			smax, tmax, si, ti, k;

	sw.rc = rc;
	if (!rc->face->normals)
		Facing (&sw, rc->face->normal);
	// a brush entity's samples saw from where it started, not from where it's gone
	sw.useseen = !rc->pose || (!rc->pose->rotated && VectorCompare (rc->pose->origin, vec3_origin));

	smax = rc->face->width;
	tmax = rc->face->height;
	if (rc->face->list)
	{
		for (si=0 ; si<smax ; si++)
			LightSample (&sw, si, out + si * 3);
		return;
	}
	for (ti=0 ; ti<tmax ; ti++)
	{
		if ((ti & 1) && ti != tmax - 1)
			continue;
		for (si=0 ; si<smax ; si++)
			if (!(si & 1) || si == smax - 1)
				LightSample (&sw, ti * smax + si, out + (ti * smax + si) * 3);
		for (si=1 ; si<smax-1 ; si+=2)
		{
			o = out + (ti * smax + si) * 3;
			for (k=0 ; k<3 ; k++)
				o[k] = 0.5f * (o[k-3] + o[k+3]);
		}
	}
	for (ti=1 ; ti<tmax-1 ; ti+=2)
		for (si=0 ; si<smax ; si++)
		{
			o = out + (ti * smax + si) * 3;
			a = o - smax * 3;
			b = o + smax * 3;
			for (k=0 ; k<3 ; k++)
				o[k] = 0.5f * (a[k] + b[k]);
		}
}

// a surface's lightmap takes it from there; Quake III's are drawn with it (gl_quake3.c)
static void SetBounce (bounceface_t *f, float *out)
{
	f->bounce = out;
	if (!foreign || !cl.worldmodel->quake3)
		cl.worldmodel->surfaces[f - faces].bounce = out;
}

bounceface_t *R_BounceQuake3 (int surface)
{
	return numreceivers && foreign && litmodel == cl.worldmodel && surface < numfaces && faces[surface].bounce ? &faces[surface] : NULL;
}

/*
===============
R_BounceAt

What a model gets from the places lit, whichever way it faces: on Quake's
maps it has it from the floor's samples, but these don't light models by
that.  Worked out once a frame for each, by its key
===============
*/
qboolean R_BounceAt (uintptr_t key, vec3_t p, vec3_t out)
{
	static struct {uintptr_t key; int frame; vec3_t at, light;} had[MODELS_KEPT];
	patch_t	*pa, *best[MODEL_PLACES];
	float	much[MODEL_PLACES], dist2, height, x, f;
	vec3_t	d;
	int		i, k, n = 0, slot = (unsigned)((key >> 4) * 2654435761u) % MODELS_KEPT;

	VectorClear (out);
	if (!numpatches || !foreign || litmodel != cl.worldmodel)
		return false;
	if (had[slot].key == key && had[slot].frame == r_framecount && VectorCompare (had[slot].at, p))
	{
		VectorCopy (had[slot].light, out);
		return true;
	}
	for (i=0, pa=patches ; i<numpatches ; i++, pa++)
	{
		VectorSubtract (p, pa->from, d);
		dist2 = max (DotProduct (d, d), 1);
		height = DotProduct (d, pa->normal);
		if (dist2 >= pa->reach * pa->reach || height <= 0)
			continue;
		x = 1 - dist2 / (pa->reach * pa->reach);
		f = 0.5f * height / sqrtf (dist2) * x * x / (M_PI * dist2 + pa->area);
		if (f * pa->brightest < BOUNCE_LEAST * 0.25f || (n == MODEL_PLACES && f * pa->brightest <= much[n-1] * best[n-1]->brightest))
			continue;
		for (k = n < MODEL_PLACES ? n++ : n - 1 ; k && much[k-1] * best[k-1]->brightest < f * pa->brightest ; k--)
		{
			much[k] = much[k-1];
			best[k] = best[k-1];
		}
		much[k] = f;
		best[k] = pa;
	}
	for (i=0 ; i<n ; i++)
		if (!R_BounceBlocked (p, best[i]->from))
			VectorMA (out, much[i], best[i]->power, out);
	had[slot].key = key;
	had[slot].frame = r_framecount;
	VectorCopy (p, had[slot].at);
	VectorCopy (out, had[slot].light);
	return true;
}

/*
===============
R_BounceFrame

Each frame, before the view: last frame's light taken off, this frame's
found and handed to the surfaces it falls on, for their lightmaps
===============
*/
void R_BounceFrame (void)
{
	model_t		*m = cl.worldmodel;
	receiver_t	*rc;
	float		scale, shown, *out;
	int			chosen[BOUNCE_LIGHTS], n, i, j, size, numlit = 0;
	double		start;

	numlights = numpatches = 0;
	numways = numseen = numhidden = 0;
	frametime[0] = frametime[1] = frametime[2] = frametime[3] = 0;
	if (litmodel == m)
		for (i=0 ; i<numreceivers ; i++)
			SetBounce (receivers[i].face, NULL);
	numreceivers = 0;
	litmodel = m;

	scale = ENHANCED (r_flashbounce);
	if (!m || scale <= 0 || r_fullbright.value || (!E_Active () && !R_ForeignLit ()) || !PrepareSurfaces ())
		return;
	shown = foreign ? BOUNCE_SHOWN * 0.4f : BOUNCE_SHOWN;	// there it's added to light as it's shown, and less can be seen
	start = CPU_Now ();
	n = numlights = ChooseLights (chosen);
	if (!n)
		return;

	if (foreign)
		R_BounceMoversNow ();
	numpatches = 0;
	for (i=0 ; i<n ; i++)
		CastRays (&cl_dlights[chosen[i]], scale);
	frametime[1] = (CPU_Now () - start) * 1000;
	if (!numpatches || !FindReceivers ())
		return;
	frametime[2] = (CPU_Now () - start) * 1000 - frametime[1];

	for (i=0, rc=receivers, out=light ; i<numreceivers ; i++, rc++)
	{
		if (rc->movers)
		{
			if (foreign)
				R_BounceMoversNear (rc->mins, rc->maxs);
			else
				E_MoversNear (rc->mins, rc->maxs);
		}
		size = rc->face->width * rc->face->height * 3;
		LightReceiver (rc, out);
		for (j=0 ; j<size && out[j] <= shown ; j++)
			;
		if (j == size)
			continue;		// too faint to be worth building its lightmap again
		SetBounce (rc->face, out);
		out += size;
		receivers[numlit++] = *rc;
	}
	numreceivers = numlit;
	frametime[0] = (CPU_Now () - start) * 1000;
	frametime[3] = frametime[0] - frametime[1] - frametime[2];
}

/*
===============
R_BounceInfo_f

What bounced this frame: the lights, the places their rays lit, and the
surfaces and samples those light.  On a map still being worked out, waits for
that first
===============
*/
static void R_BounceInfo_f (void)
{
	receiver_t	*rc;
	float		*l, best = 0, sum = 0;
	int			i, j, size, samples = 0, pairs = 0;

	if (R_ForeignLit () && ENHANCED (r_flashbounce) > 0)
		R_BounceMap (&i, true);

	for (i=0, rc=receivers, l=light ; i<numreceivers ; i++, rc++)
	{
		size = rc->face->width * rc->face->height;
		samples += size;
		pairs += size * rc->count;
		for (j=0 ; j<size*3 ; j++, l++)
		{
			best = max (best, *l);
			sum += *l;
		}
	}
	Con_Printf ("bounce: %i lights, %i places lit, %i surfaces with %i samples (%i ways looked at, "
		"%i bright enough to weigh, %i of those seen wholly and %i not at all), "
		"light %.3f at most, %.4f on average, %.2f ms (rays %.2f, surfaces found %.2f, lit %.2f)\n",
		numlights, numpatches, numreceivers, samples, pairs, numways, numseen, numhidden,
		best, samples ? sum / (samples * 3) : 0, frametime[0], frametime[1], frametime[2], frametime[3]);
}

// a new map: last map's surfaces are gone, not to be touched
void R_BounceNewMap (void)
{
	numreceivers = numpatches = 0;
	litmodel = NULL;
	surfmodel = NULL;
}

void R_BounceInit (void)
{
	float	z, r, phi;
	int		i;

	Cvar_RegisterVariable (&r_flashbounce);
	Cmd_AddCommand ("r_bounceinfo", R_BounceInfo_f);

	// evenly every way: a spiral down the sphere
	for (i=0 ; i<BOUNCE_RAYS ; i++)
	{
		z = 1 - (2 * i + 1) / (float)BOUNCE_RAYS;
		r = sqrtf (max (0, 1 - z*z));
		phi = i * 2.39996323f;
		raydirs[i][0] = r * cosf (phi);
		raydirs[i][1] = r * sinf (phi);
		raydirs[i][2] = z;
	}
}

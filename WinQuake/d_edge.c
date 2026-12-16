/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-01, 2026-12-09, 2026-12-13.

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
// d_edge.c

#include "quakedef.h"
#include "r_local.h"
#include "d_local.h"

static int	miplevel;

float		scale_for_mip;
int			ubasestep, errorterm, erroradjustup, erroradjustdown;
int			vstartscan;

// FIXME: should go away
extern void			R_RotateBmodel (void);
extern void			R_TransformFrustum (void);

vec3_t		transformed_modelorg;

void D_CalcGradients (msurface_t *pface);

static int D_WrapTexel (int value, int size)
{
	value %= size;
	return value < 0 ? value + size : value;
}

/*
==============
D_DrawPoly

Convex masked or translucent faces drawn against the solid scene.
==============
*/
void D_DrawPoly (void)
{
	msurface_t *face = r_polydesc.pcurrentface;
	const polyvert_t *verts = r_polydesc.pverts;
	texture_t *texture = R_TextureAnimation (face->texinfo->texture);
	qboolean fence = texture->name[0] == '{';
	qboolean liquid = (face->flags & SURF_DRAWTURB) != 0;
	int alpha = (int)(255 * ENTALPHA_DECODE (currententity->alpha));
	float bottom = verts[0].v, top = bottom, dist, du, dv, zi;
	float left, right, u, s, t, sdivz, tdivz;
	int x, y, i, j, z, si, ti, sx, tx, w, h, ey, ex;
	vec3_t normal;
	const byte *raw;
	surfcache_t *cache = NULL;
	byte *dest, pixel;
	short *depth;

	if (!alpha || (face->flags & SURF_DRAWSKY))
		return;
	dist = face->plane->dist - DotProduct (modelorg, face->plane->normal);
	if (fabsf (dist) < 0.00001f)
		return;
	TransformVector (face->plane->normal, normal);
	d_zistepu = normal[0] * xscaleinv / dist;
	d_zistepv = -normal[1] * yscaleinv / dist;
	d_ziorigin = normal[2] / dist - xcenter*d_zistepu - ycenter*d_zistepv;

	miplevel = fence || liquid ? 0 : D_MipLevelForScale (r_polydesc.nearzi
		* scale_for_mip * face->texinfo->mipadjust);
	if (!liquid)
		cache = D_CacheSurface (face, miplevel);
	w = texture->width >> miplevel;
	h = texture->height >> miplevel;
	raw = (byte *)texture + texture->offsets[miplevel];
	TransformVector (modelorg, transformed_modelorg);
	D_CalcGradients (face);

	for (i=1 ; i<r_polydesc.numverts ; i++)
	{
		if (verts[i].v < top)
			top = verts[i].v;
		if (verts[i].v > bottom)
			bottom = verts[i].v;
	}
	y = (int)ceilf (top);
	if (y < r_refdef.vrect.y)
		y = r_refdef.vrect.y;
	ey = (int)ceilf (bottom);
	if (ey > r_refdef.vrectbottom)
		ey = r_refdef.vrectbottom;
	for ( ; y<ey ; y++)
	{
		left = r_refdef.vrectright;
		right = r_refdef.vrect.x;
		for (i=0, j=r_polydesc.numverts-1 ; i<r_polydesc.numverts ; j=i++)
		{
			if ((verts[i].v > y) == (verts[j].v > y))
				continue;
			u = verts[i].u + (y - verts[i].v) * (verts[j].u - verts[i].u) / (verts[j].v - verts[i].v);
			if (u < left)
				left = u;
			if (u > right)
				right = u;
		}
		x = (int)ceilf (left);
		if (x < r_refdef.vrect.x)
			x = r_refdef.vrect.x;
		ex = (int)ceilf (right);
		if (ex > r_refdef.vrectright)
			ex = r_refdef.vrectright;
		if (x >= ex)
			continue;
		dest = d_viewbuffer + y*screenwidth + x;
		depth = d_pzbuffer + y*d_zwidth + x;
		du = x;
		dv = y;
		zi = d_ziorigin + dv*d_zistepv + du*d_zistepu;
		sdivz = d_sdivzorigin + dv*d_sdivzstepv + du*d_sdivzstepu;
		tdivz = d_tdivzorigin + dv*d_tdivzstepv + du*d_tdivzstepu;
		for ( ; x<ex ; x++, dest++, depth++, zi+=d_zistepu, sdivz+=d_sdivzstepu, tdivz+=d_tdivzstepu)
		{
			if (zi <= 0)
				continue;
			z = (int)(zi * 32768);
			if (z > 32767)
				z = 32767;
			if (z < *depth)
				continue;
			s = sdivz / zi + sadjust / 65536.0f;
			t = tdivz / zi + tadjust / 65536.0f;
			si = (int)s;
			ti = (int)t;
			if (liquid)
			{
				sx = si + face->texturemins[0] + (int)(8*sinf (t*0.0982f + cl.time*2));
				tx = ti + face->texturemins[1] + (int)(8*sinf (s*0.0982f + cl.time*2));
				pixel = raw[D_WrapTexel (tx, h)*w + D_WrapTexel (sx, w)];
			}
			else
			{
				si = si < 0 ? 0 : si >= cache->width ? cache->width - 1 : si;
				ti = ti < 0 ? 0 : ti >= cache->height ? cache->height - 1 : ti;
				if (fence)
				{
					sx = D_WrapTexel (si + face->texturemins[0], w);
					tx = D_WrapTexel (ti + face->texturemins[1], h);
					if (raw[tx*w + sx] == 255)
						continue;
				}
				pixel = cache->data[ti*cache->width + si];
			}
			if (alpha == 255)
			{
				*dest = pixel;
				*depth = z;
			}
			else
				*dest = D_BlendPixel (pixel, *dest, alpha);
		}
	}
}


/*
=============
D_MipLevelForScale
=============
*/
int D_MipLevelForScale (float scale)
{
	int		lmiplevel;

	if (scale >= d_scalemip[0] )
		lmiplevel = 0;
	else if (scale >= d_scalemip[1] )
		lmiplevel = 1;
	else if (scale >= d_scalemip[2] )
		lmiplevel = 2;
	else
		lmiplevel = 3;

	if (lmiplevel < d_minmip)
		lmiplevel = d_minmip;

	return lmiplevel;
}


/*
==============
D_DrawSolidSurface
==============
*/

// FIXME: clean this up

void D_DrawSolidSurface (surf_t *surf, int color)
{
	espan_t	*span;
	byte	*pdest;
	int		u, u2, pix;
	
	pix = (color<<24) | (color<<16) | (color<<8) | color;
	for (span=surf->spans ; span ; span=span->pnext)
	{
		pdest = (byte *)d_viewbuffer + screenwidth*span->v;
		u = span->u;
		u2 = span->u + span->count - 1;
		((byte *)pdest)[u] = pix;

		if (u2 - u < 8)
		{
			for (u++ ; u <= u2 ; u++)
				((byte *)pdest)[u] = pix;
		}
		else
		{
			for (u++ ; u & 3 ; u++)
				((byte *)pdest)[u] = pix;

			u2 -= 4;
			for ( ; u <= u2 ; u+=4)
				*(int *)((byte *)pdest + u) = pix;
			u2 += 4;
			for ( ; u <= u2 ; u++)
				((byte *)pdest)[u] = pix;
		}
	}
}


/*
==============
D_CalcGradients
==============
*/
void D_CalcGradients (msurface_t *pface)
{
	mplane_t	*pplane;
	float		mipscale;
	vec3_t		p_temp1;
	vec3_t		p_saxis, p_taxis;
	float		t;

	pplane = pface->plane;

	mipscale = 1.0 / (float)(1 << miplevel);

	TransformVector (pface->texinfo->vecs[0], p_saxis);
	TransformVector (pface->texinfo->vecs[1], p_taxis);

	t = xscaleinv * mipscale;
	d_sdivzstepu = p_saxis[0] * t;
	d_tdivzstepu = p_taxis[0] * t;

	t = yscaleinv * mipscale;
	d_sdivzstepv = -p_saxis[1] * t;
	d_tdivzstepv = -p_taxis[1] * t;

	d_sdivzorigin = p_saxis[2] * mipscale - xcenter * d_sdivzstepu -
			ycenter * d_sdivzstepv;
	d_tdivzorigin = p_taxis[2] * mipscale - xcenter * d_tdivzstepu -
			ycenter * d_tdivzstepv;

	VectorScale (transformed_modelorg, mipscale, p_temp1);

	t = 0x10000*mipscale;
	sadjust = ((fixed16_t)(DotProduct (p_temp1, p_saxis) * 0x10000 + 0.5)) -
			((pface->texturemins[0] << 16) >> miplevel)
			+ pface->texinfo->vecs[0][3]*t;
	tadjust = ((fixed16_t)(DotProduct (p_temp1, p_taxis) * 0x10000 + 0.5)) -
			((pface->texturemins[1] << 16) >> miplevel)
			+ pface->texinfo->vecs[1][3]*t;

//
// -1 (-epsilon) so we never wander off the edge of the texture
//
	bbextents = ((pface->extents[0] << 16) >> miplevel) - 1;
	bbextentt = ((pface->extents[1] << 16) >> miplevel) - 1;
}


/*
==============
D_DrawSurfaces
==============
*/
void D_DrawSurfaces (void)
{
	surf_t			*s;
	msurface_t		*pface;
	surfcache_t		*pcurrentcache;
	vec3_t			world_transformed_modelorg;
	vec3_t			local_modelorg;

	currententity = &cl_entities[0];
	TransformVector (modelorg, transformed_modelorg);
	VectorCopy (transformed_modelorg, world_transformed_modelorg);

// TODO: could preset a lot of this at mode set time
	if (r_drawflat.value)
	{
		for (s = &surfaces[1] ; s<surface_p ; s++)
		{
			if (!s->spans)
				continue;

			d_zistepu = s->d_zistepu;
			d_zistepv = s->d_zistepv;
			d_ziorigin = s->d_ziorigin;

			D_DrawSolidSurface (s, (int)(intptr_t)s->data & 0xFF);
			D_DrawZSpans (s->spans);
		}
	}
	else
	{
		for (s = &surfaces[1] ; s<surface_p ; s++)
		{
			if (!s->spans)
				continue;

			r_drawnpolycount++;

			d_zistepu = s->d_zistepu;
			d_zistepv = s->d_zistepv;
			d_ziorigin = s->d_ziorigin;

			if (s->flags & SURF_DRAWSKY)
			{
				if (!D_DrawSkyBoxSpans (s->spans))
				{
					if (!r_skymade)
						R_MakeSky ();
					D_DrawSkyScans8 (s->spans);
				}
				D_DrawZSpans (s->spans);
			}
			else if (s->flags & SURF_DRAWBACKGROUND)
			{
			// set up a gradient for the background surface that places it
			// effectively at infinity distance from the viewpoint
				d_zistepu = 0;
				d_zistepv = 0;
				d_ziorigin = -0.9;

				D_DrawSolidSurface (s, CL_FreeSpectating () ? 0 : (int)r_clearcolor.value & 0xFF);
				D_DrawZSpans (s->spans);
			}
			else if (s->flags & SURF_DRAWTURB)
			{
				pface = s->data;
				miplevel = 0;
				cacheblock = (pixel_t *)
						((byte *)pface->texinfo->texture +
						pface->texinfo->texture->offsets[0]);
				cachewidth = 64;

				if (s->insubmodel)
				{
				// FIXME: we don't want to do all this for every polygon!
				// TODO: store once at start of frame
					currententity = s->entity;	//FIXME: make this passed in to
												// R_RotateBmodel ()
					VectorSubtract (r_origin, currententity->origin,
							local_modelorg);
					TransformVector (local_modelorg, transformed_modelorg);

					R_RotateBmodel ();	// FIXME: don't mess with the frustum,
										// make entity passed in
				}

				D_CalcGradients (pface);
				Turbulent8 (s->spans);
				D_DrawZSpans (s->spans);

				if (s->insubmodel)
				{
				//
				// restore the old drawing state
				// FIXME: we don't want to do this every time!
				// TODO: speed up
				//
					currententity = &cl_entities[0];
					VectorCopy (world_transformed_modelorg,
								transformed_modelorg);
					VectorCopy (base_vpn, vpn);
					VectorCopy (base_vup, vup);
					VectorCopy (base_vright, vright);
					VectorCopy (base_modelorg, modelorg);
					R_TransformFrustum ();
				}
			}
			else
			{
				if (s->insubmodel)
				{
				// FIXME: we don't want to do all this for every polygon!
				// TODO: store once at start of frame
					currententity = s->entity;	//FIXME: make this passed in to
												// R_RotateBmodel ()
					VectorSubtract (r_origin, currententity->origin, local_modelorg);
					TransformVector (local_modelorg, transformed_modelorg);

					R_RotateBmodel ();	// FIXME: don't mess with the frustum,
										// make entity passed in
				}

				pface = s->data;
				miplevel = D_MipLevelForScale (s->nearzi * scale_for_mip
				* pface->texinfo->mipadjust);

			// FIXME: make this passed in to D_CacheSurface
				pcurrentcache = D_CacheSurface (pface, miplevel);

				cacheblock = (pixel_t *)pcurrentcache->data;
				cachewidth = pcurrentcache->width;

				D_CalcGradients (pface);

				(*d_drawspans) (s->spans);

				D_DrawZSpans (s->spans);

				if (s->insubmodel)
				{
				//
				// restore the old drawing state
				// FIXME: we don't want to do this every time!
				// TODO: speed up
				//
					currententity = &cl_entities[0];
					VectorCopy (world_transformed_modelorg,
								transformed_modelorg);
					VectorCopy (base_vpn, vpn);
					VectorCopy (base_vup, vup);
					VectorCopy (base_vright, vright);
					VectorCopy (base_modelorg, modelorg);
					R_TransformFrustum ();
				}
			}
		}
	}
}


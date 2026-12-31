/*
===========================================================================
Copyright (C) 2026 the upQuake developers

This file is part of upQuake's Quake III Arena, and is free software; you can
redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version.

It is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR
A PARTICULAR PURPOSE.  See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
===========================================================================
*/
//
// tr_body.c -- players' bodies as the program has them bent or blown apart
// (q3bodies.h).  Each of a body's three models is an entity whose surfaces are
// its .md3's, with their own shaders, but whose corners are where the program
// says, in the map: its place only says where they're measured from
#include "tr_local.h"
#include "../../../q3bodies.h"

static surfaceType_t	caps = SF_BODYCAPS;
static shader_t			*capShader;

int RE_BodyShape( const qhandle_t models[3], const int *first, const int *num, int count ) {
	const char	*names[3];
	const void	*files[3];
	int			lengths[3];
	model_t		*model;
	int			i;

	for ( i = 0 ; i < 3 ; i++ ) {
		model = R_GetModelByHandle( models[i] );
		if ( model->type != MOD_MESH ) {
			return 0;
		}
		names[i] = model->name;
		files[i] = model->md3[0];
		lengths[i] = model->md3[0]->ofsEnd;
	}
	return R_BodyShape( names, files, lengths, first, num, count );
}

// what's seen where one's cut, in Quake's reds
void R_InitBodies( void ) {
	byte	data[8 * 8 * 4];
	int		i;

	for ( i = 0 ; i < 8 * 8 ; i++ ) {
		data[i * 4] = 55 + 8 * ( ( i * 7 + i / 8 * 5 ) % 9 );
		data[i * 4 + 1] = data[i * 4 + 2] = 0;
		data[i * 4 + 3] = 255;
	}
	capShader = R_GetShaderByHandle( RE_RegisterShaderFromImage( "*bodycaps", LIGHTMAP_NONE,
		R_CreateImage( "*bodycaps", data, 8, 8, qtrue, qfalse, GL_REPEAT ), qtrue ) );
}

static int BodyFog( const q3bodymesh_t *mesh ) {
	int		i, j;

	if ( tr.refdef.rdflags & RDF_NOWORLDMODEL ) {
		return 0;
	}
	for ( i = 1 ; i < tr.world->numfogs ; i++ ) {
		const fog_t	*fog = &tr.world->fogs[i];

		for ( j = 0 ; j < 3 && mesh->mins[j] < fog->bounds[1][j] && mesh->maxs[j] > fog->bounds[0][j] ; j++ ) {
		}
		if ( j == 3 ) {
			return i;
		}
	}
	return 0;
}

static shader_t *BodyShader( const trRefEntity_t *ent, const md3Surface_t *surface ) {
	const md3Shader_t	*own;
	const skin_t		*skin;
	int					i;

	if ( ent->e.customShader ) {
		return R_GetShaderByHandle( ent->e.customShader );
	}
	if ( ent->e.customSkin > 0 && ent->e.customSkin < tr.numSkins ) {
		skin = R_GetSkinByHandle( ent->e.customSkin );
		for ( i = 0 ; i < skin->numSurfaces ; i++ ) {
			if ( !strcmp( skin->surfaces[i]->name, surface->name ) ) {
				return skin->surfaces[i]->shader;
			}
		}
		return tr.defaultShader;
	}
	if ( surface->numShaders <= 0 ) {
		return tr.defaultShader;
	}
	own = (const md3Shader_t *)( (const byte *)surface + surface->ofsShaders );
	return tr.shaders[own->shaderIndex];
}

/*
=================
R_AddBodySurfaces

R_AddMD3Surfaces, but always at its finest
=================
*/
void R_AddBodySurfaces( trRefEntity_t *ent ) {
	const q3bodymesh_t	*mesh = R_BodyMesh( ent->e.body - 1 );
	md3Header_t		*header;
	md3Surface_t	*surface;
	shader_t		*shader;
	vec3_t			bounds[2];
	qboolean		personal = ( ent->e.renderfx & RF_THIRD_PERSON ) && !tr.viewParms.isPortal;
	int				i, fog;

	if ( !mesh || ent->e.bodyPart < 0 || ent->e.bodyPart > 2 ) {
		return;
	}
	VectorSubtract( mesh->mins, ent->e.origin, bounds[0] );
	VectorSubtract( mesh->maxs, ent->e.origin, bounds[1] );
	if ( R_CullLocalBox( bounds ) == CULL_OUT ) {
		return;
	}
	if ( !personal || r_shadows->integer > 1 ) {
		R_SetupEntityLighting( &tr.refdef, ent );
	}
	fog = BodyFog( mesh );
	header = tr.currentModel->md3[0];
	surface = (md3Surface_t *)( (byte *)header + header->ofsSurfaces );
	for ( i = 0 ; i < header->numSurfaces ; i++, surface = (md3Surface_t *)( (byte *)surface + surface->ofsEnd ) ) {
		shader = BodyShader( ent, surface );
		if ( !personal && r_shadows->integer == 2 && !fog && !mesh->apart
			&& !( ent->e.renderfx & ( RF_NOSHADOW | RF_DEPTHHACK ) ) && shader->sort == SS_OPAQUE ) {
			R_AddDrawSurf( (void *)surface, tr.shadowShader, 0, qfalse );
		}
		if ( r_shadows->integer == 3 && !fog && ( ent->e.renderfx & RF_SHADOW_PLANE ) && shader->sort == SS_OPAQUE ) {
			R_AddDrawSurf( (void *)surface, tr.projectionShadowShader, 0, qfalse );
		}
		if ( !personal ) {
			R_AddDrawSurf( (void *)surface, shader, fog, qfalse );
		}
	}
	if ( mesh->numcaps && ent->e.bodyPart == 1 && !personal && !ent->e.customShader ) {
		R_AddDrawSurf( &caps, capShader, fog, qfalse );
	}
}

static void Corner( const q3bodymesh_t *mesh, const float *at, const float *normal, float s, float t ) {
	const float	*from = backEnd.currentEntity->e.origin;
	int			n = tess.numVertexes++;

	VectorSubtract( at, from, tess.xyz[n] );
	tess.xyz[n][2] -= mesh->sunk;
	VectorCopy( normal, tess.normal[n] );
	tess.texCoords[n][0][0] = s;
	tess.texCoords[n][0][1] = t;
}

void RB_SurfaceBody( md3Surface_t *surface ) {
	const refEntity_t	*ent = &backEnd.currentEntity->e;
	const q3bodymesh_t	*mesh = R_BodyMesh( ent->body - 1 );
	const md3Header_t	*header = R_GetModelByHandle( ent->hModel )->md3[0];
	const md3Surface_t	*s;
	const int	*tris = (const int *)( (const byte *)surface + surface->ofsTriangles );
	const float	*st = (const float *)( (const byte *)surface + surface->ofsSt );
	int			vert, tri, i, j, base;

	if ( !mesh || !header ) {
		return;
	}
	vert = mesh->firstvert[ent->bodyPart];
	tri = mesh->firsttri[ent->bodyPart];
	s = (const md3Surface_t *)( (const byte *)header + header->ofsSurfaces );
	for ( i = 0 ; i < header->numSurfaces && s != surface ; i++ ) {
		vert += s->numVerts;
		tri += s->numTriangles;
		s = (const md3Surface_t *)( (const byte *)s + s->ofsEnd );
	}
	if ( s != surface || vert + s->numVerts > mesh->numverts || tri + s->numTriangles > mesh->numtris ) {
		return;
	}
	if ( !mesh->apart ) {
		RB_CHECKOVERFLOW( s->numVerts, s->numTriangles * 3 );
		base = tess.numVertexes;
		for ( i = 0 ; i < s->numVerts ; i++ ) {
			Corner( mesh, mesh->verts + ( vert + i ) * 3, mesh->normals + ( vert + i ) * 3, st[i * 2], st[i * 2 + 1] );
		}
		for ( i = 0 ; i < s->numTriangles * 3 ; i++ ) {
			tess.indexes[tess.numIndexes++] = base + tris[i];
		}
		return;
	}
	for ( i = 0 ; i < s->numTriangles ; i++ ) {
		if ( mesh->pieces[tri + i] == 255 || ( ent->bodyPiece >= 0 && mesh->pieces[tri + i] != ent->bodyPiece ) ) {
			continue;
		}
		RB_CHECKOVERFLOW( 3, 3 );
		for ( j = 0 ; j < 3 ; j++ ) {
			tess.indexes[tess.numIndexes++] = tess.numVertexes;
			Corner( mesh, mesh->corners + ( ( tri + i ) * 3 + j ) * 3, mesh->cornernormals + ( ( tri + i ) * 3 + j ) * 3,
				st[tris[i * 3 + j] * 2], st[tris[i * 3 + j] * 2 + 1] );
		}
	}
}

// seen from either side
void RB_SurfaceBodyCaps( void *surface ) {
	const refEntity_t	*ent = &backEnd.currentEntity->e;
	const q3bodymesh_t	*mesh = R_BodyMesh( ent->body - 1 );
	int			i, j, base;

	if ( !mesh ) {
		return;
	}
	for ( i = 0 ; i < mesh->numcaps ; i++ ) {
		if ( ent->bodyPiece >= 0 && mesh->cappieces[i] != ent->bodyPiece ) {
			continue;
		}
		RB_CHECKOVERFLOW( 3, 6 );
		base = tess.numVertexes;
		for ( j = 0 ; j < 3 ; j++ ) {
			Corner( mesh, mesh->caps + ( i * 3 + j ) * 3, mesh->capnormals + ( i * 3 + j ) * 3,
				mesh->capst[( i * 3 + j ) * 2], mesh->capst[( i * 3 + j ) * 2 + 1] );
		}
		for ( j = 0 ; j < 6 ; j++ ) {
			tess.indexes[tess.numIndexes++] = base + ( j < 3 ? j : 5 - j );
		}
	}
}

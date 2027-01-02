/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-01, 2026-12-03,
2026-12-09, 2026-12-13, 2026-12-27, 2026-12-28, 2026-12-30 and 2027-01-01.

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
// models.c -- model loading and caching

// models are the only shared resource between a client and server running
// on the same machine.

#include "quakedef.h"
#include "gameplay.h"
#include "gl_q3model.h"
#include "q3_image.h"

model_t	*loadmodel;
char	loadname[32];	// for hunk tags

void Mod_LoadSpriteModel (model_t *mod, void *buffer);
void Mod_LoadBrushModel (model_t *mod, void *buffer);
void Mod_LoadAliasModel (model_t *mod, void *buffer);
model_t *Mod_LoadModel (model_t *mod, qboolean crash);

byte	mod_novis[MAX_MAP_LEAFS/8];

#define	MAX_MOD_KNOWN	4096		// every brush entity's model is one
model_t	mod_known[MAX_MOD_KNOWN];
int		mod_numknown;

cvar_t gl_subdivide_size = {"gl_subdivide_size", "128", true};

/*
===============
Mod_Init
===============
*/
void Mod_Init (void)
{
	Cvar_RegisterVariable (&gl_subdivide_size);
	memset (mod_novis, 0xff, sizeof(mod_novis));
}

/*
===============
Mod_Init

Caches the data if needed
===============
*/
void *Mod_Extradata (model_t *mod)
{
	void	*r;
	
	r = Cache_Check (&mod->cache);
	if (r)
		return r;

	Mod_LoadModel (mod, true);
	
	if (!mod->cache.data)
		Sys_Error ("Mod_Extradata: caching failed");
	return mod->cache.data;
}

/*
===============
Mod_PointInLeaf
===============
*/
mleaf_t *Mod_PointInLeaf (vec3_t p, model_t *model)
{
	mnode_t		*node;
	float		d;
	mplane_t	*plane;
	
	if (!model || !model->nodes)
		Sys_Error ("Mod_PointInLeaf: bad model");

	node = model->nodes;
	while (1)
	{
		if (node->contents < 0)
			return (mleaf_t *)node;
		plane = node->plane;
		d = DotProduct (p,plane->normal) - plane->dist;
		if (d > 0)
			node = node->children[0];
		else
			node = node->children[1];
	}
	
	return NULL;	// never reached
}


/*
===================
Mod_DecompressVis
===================
*/
byte *Mod_DecompressVis (byte *in, model_t *model)
{
	static byte	decompressed[MAX_MAP_LEAFS/8];
	int		c;
	byte	*out;
	int		row;

	row = (model->numleafs+7)>>3;	
	out = decompressed;

#if 0
	memcpy (out, in, row);
#else
	if (!in)
	{	// no vis info, so make all visible
		while (row)
		{
			*out++ = 0xff;
			row--;
		}
		return decompressed;		
	}

	do
	{
		if (*in)
		{
			*out++ = *in++;
			continue;
		}
	
		c = in[1];
		in += 2;
		while (c)
		{
			*out++ = 0;
			c--;
		}
	} while (out - decompressed < row);
#endif
	
	return decompressed;
}

byte *Mod_LeafPVS (mleaf_t *leaf, model_t *model)
{
	if (leaf == model->leafs)
		return mod_novis;
	return Mod_DecompressVis (leaf->compressed_vis, model);
}

/*
===============
Mod_AddLiquidPVS

A map's visibility was worked out with its liquids opaque, as Quake drew
them: from above the water nothing under it is visible, nor from under it
anything above.  To be seen through, a liquid surface has to show its
other side, so to the leafs in vis this adds the leafs visible from across
each liquid surface they hold (Mod_LoadLiquidLinks pairs those).  It goes
one surface deep: what's seen through two is left out.
===============
*/
void Mod_AddLiquidPVS (model_t *model, byte *vis)
{
	static byte	seen[MAX_MAP_LEAFS/8], added[MAX_MAP_LEAFS/8];
	byte		*pvs;
	int			i, k, from, to, bytes;

	if (!model->numliquidlinks)
		return;

	bytes = (model->numleafs+7)>>3;
	memcpy (seen, vis, bytes);
	memset (added, 0, bytes);
	for (i=0 ; i<model->numliquidlinks*2 ; i++)
	{
		from = model->liquidlinks[i];
		to = model->liquidlinks[i^1];
		if (!(seen[from>>3] & (1<<(from&7))) || (added[to>>3] & (1<<(to&7))))
			continue;
		added[to>>3] |= 1<<(to&7);
		pvs = Mod_LeafPVS (model->leafs + to + 1, model);
		for (k=0 ; k<bytes ; k++)
			vis[k] |= pvs[k];
		vis[to>>3] |= 1<<(to&7);
	}
}

/*
===============
Mod_AddPortalPVS

And what the portals and mirrors of a Quake III map show, of those whose
surface is in vis: the leafs visible from where each looks from
===============
*/
void Mod_AddPortalPVS (model_t *model, byte *vis)
{
	static byte	seen[MAX_MAP_LEAFS/8];
	const q3scene_t		*scene = model->quake3;
	q3portal_t	*p;
	vec3_t	at;
	byte	*pvs;
	int		i, j, k, bytes = (model->numleafs+7)>>3;

	if (!scene || !scene->numportals)
		return;
	memcpy (seen, vis, bytes);
	for (i=0, p=scene->portals ; i<scene->numportals ; i++, p++)
	{
		for (j=1 ; j<=model->numleafs && j<=scene->numleafs ; j++)
			if (seen[(j-1)>>3] & (1<<((j-1)&7)))
			{
				for (k=0 ; k<scene->leafs[j][1] && scene->leafsurfaces[scene->leafs[j][0] + k] != p->surface ; k++)
					;
				if (k < scene->leafs[j][1])
					break;
			}
		if (j > model->numleafs || j > scene->numleafs)
			continue;
		VectorMA (p->camera, 8, p->mirror ? p->normal : p->dir, at);
		pvs = Mod_LeafPVS (Mod_PointInLeaf (at, model), model);
		for (k=0 ; k<bytes ; k++)
			vis[k] |= pvs[k];
	}
}

/*
===================
Mod_ClearAll
===================
*/
void Mod_ClearAll (void)
{
	int		i;
	model_t	*mod;
	
	GL_BeginMapTextures ();
	R_Quake3Forget ();
	for (i=0 , mod=mod_known ; i<mod_numknown ; i++, mod++)
		if (mod->type != mod_alias)
		{
			mod->needload = true;
			if (mod->name[0] != '*')
			{	// its own models only share them
				Collide_Release (mod->brushes);
				Quake3_FreeScene (mod->quake3);
			}
			mod->brushes = NULL;
			mod->quake3 = NULL;
		}
}

/*
==================
Mod_FindName

==================
*/
model_t *Mod_FindName (char *name)
{
	int		i;
	model_t	*mod;
	
	if (!name[0])
		Sys_Error ("Mod_ForName: NULL name");
		
//
// search the currently loaded models
//
	for (i=0 , mod=mod_known ; i<mod_numknown ; i++, mod++)
		if (!strcmp (mod->name, name) )
			break;
			
	if (i == mod_numknown)
	{
		if (mod_numknown == MAX_MOD_KNOWN)
			Sys_Error ("mod_numknown == MAX_MOD_KNOWN");
		strcpy (mod->name, name);
		mod->needload = true;
		mod_numknown++;
	}

	return mod;
}

/*
==================
Mod_TouchModel

==================
*/
void Mod_TouchModel (char *name)
{
	model_t	*mod;
	
	mod = Mod_FindName (name);
	
	if (!mod->needload)
	{
		if (mod->type == mod_alias)
			Cache_Check (&mod->cache);
	}
}

static q2map_t	*mod_quake2;	// the map being loaded, when it's Quake II's made into a BSP2

static void *Mod_LoadSource (void *context, const char *name, int *length)
{
	(void)context;
	return MapSource_Load (name, length);
}

/*
==================
Mod_LoadQuake2

maps/q2:<map>.bsp, from Quake II's own files.  A demo played, or a server
elsewhere, asks for one with nothing mounted yet.
==================
*/
static model_t *Mod_LoadQuake2 (model_t *mod, qboolean crash)
{
	char	name[MAX_QPATH], why[160];
	q2map_t	map;
	void	*data;
	int		length;

	COM_StripExtension (mod->name + strlen ("maps/"), name);
	if (!MapSource_Palette ())
	{
		Host_FindGames ();
		if (!MapSource_Begin (name))
		{
			Con_Printf ("%s needs Quake II's files: name their folder with -quake2dir\n", mod->name);
			return NULL;
		}
	}
	data = MapSource_LoadMap (name, &length);
	if (!data)
	{
		if (crash)
			Sys_Error ("Mod_LoadQuake2: %s not found", mod->name);
		return NULL;
	}
	if (!Quake2_Convert (data, length, Mod_LoadSource, NULL, &map, why, sizeof(why)))
	{
		Quake2_Free (&map);
		free (data);
		if (crash)
			Host_Error ("%s can't be played: %s", mod->name, why);
		Con_Printf ("%s can't be played: %s\n", mod->name, why);
		return NULL;
	}
	free (data);

	COM_FileBase (mod->name, loadname);
	loadmodel = mod;
	mod->needload = false;
	mod->brushes = Collide_Retain (map.world);
	mod_quake2 = &map;
	Mod_LoadBrushModel (mod, map.bsp);
	mod_quake2 = NULL;
	Quake2_Free (&map);
	return mod;
}

/*
==================
Mod_LoadQuake3

maps/q3:<map>.bsp, the same way from Quake III's
==================
*/
static void Mod_ListSource (void *context, const char *prefix, const char *suffix, void (*found) (const char *name, void *to), void *to)
{
	(void)context;
	MapSource_List (prefix, suffix, found, to);
}

/*
=================
Mod_LoadQuake3Lamps

What lit a Quake III map (maplight.h), its glowing surfaces in the colors of
their pictures: the mean, as strong as its strongest
=================
*/
void Mod_LoadQuake3Lamps (model_t *mod, const q3files_t *files)
{
	q3scene_t	*scene = mod->quake3;
	q3shader_t	*s;
	maplamp_t	*lamp;
	vec3_t		*colors = calloc (scene->numshaders + 1, sizeof(*colors));
	byte		*file, *rgba;
	double		sum[3], most;
	int			i, j, k, length, width, height;

	if (!colors)
		return;
	for (i=0, lamp=scene->lamps ; i<scene->numlamps ; i++, lamp++)
	{
		if (lamp->texture < 0)
			continue;
		if (!colors[lamp->texture][0] && !colors[lamp->texture][1] && !colors[lamp->texture][2])
		{
			s = &scene->shaders[lamp->texture];
			for (k=0 ; k<3 ; k++)
				colors[lamp->texture][k] = 1;
			file = Quake3_LoadImage (files, s->lightimage[0] ? s->lightimage : s->name, &length);
			for (j=0 ; j<s->numstages && !file ; j++)
				if (s->stages[j].numframes)
					file = Quake3_LoadImage (files, s->stages[j].frames[0], &length);
			rgba = file ? Q3Image_Decode (file, length, &width, &height) : NULL;
			if (rgba)
			{
				sum[0] = sum[1] = sum[2] = 0;
				for (j=0 ; j<width*height ; j++)
					for (k=0 ; k<3 ; k++)
						sum[k] += rgba[j*4 + k];
				most = max (sum[0], max (sum[1], sum[2]));
				for (k=0 ; k<3 && most > 0 ; k++)
					colors[lamp->texture][k] = sum[k] / most;
			}
			free (rgba);
			free (file);
		}
		for (k=0 ; k<3 ; k++)
			lamp->color[k] *= colors[lamp->texture][k];
	}
	free (colors);
	mod->light.lamps = scene->lamps;
	mod->light.numlamps = scene->numlamps;
	VectorCopy (scene->sun, mod->light.sun);
	VectorCopy (scene->sundir, mod->light.sundir);
}

static model_t *Mod_LoadQuake3 (model_t *mod, qboolean crash)
{
	char		name[MAX_QPATH], why[160];
	q3files_t	files = {Mod_LoadSource, Mod_ListSource, NULL};
	q3map_t		map;
	void		*data;
	int			length;

	COM_StripExtension (mod->name + strlen ("maps/"), name);
	if (!MapSource_Holds (GAME_QUAKE3))
	{
		Host_FindGames ();
		if (!MapSource_Begin (name))
		{
			Con_Printf ("%s needs Quake III's files: name their folder with -quake3dir\n", mod->name);
			return NULL;
		}
	}
	data = MapSource_LoadMap (name, &length);
	if (!data)
	{
		if (crash)
			Sys_Error ("Mod_LoadQuake3: %s not found", mod->name);
		return NULL;
	}
	if (!Quake3_Convert (data, length, &files, &map, why, sizeof(why)))
	{
		Quake3_Free (&map);
		free (data);
		if (crash)
			Host_Error ("%s can't be played: %s", mod->name, why);
		Con_Printf ("%s can't be played: %s\n", mod->name, why);
		return NULL;
	}
	free (data);

	COM_FileBase (mod->name, loadname);
	loadmodel = mod;
	mod->needload = false;
	mod->brushes = Collide_Retain (map.world);
	mod->quake3 = map.scene;
	map.scene = NULL;
	Mod_LoadBrushModel (mod, map.bsp);
	Quake3_Free (&map);
	Mod_LoadQuake3Lamps (mod, &files);
	return mod;
}

/*
==================
Mod_LoadModel

Loads a model into the cache
==================
*/
model_t *Mod_LoadModel (model_t *mod, qboolean crash)
{
	void	*d;
	unsigned *buf;
	byte	stackbuf[1024];		// avoid dirtying the cache heap
	game_t	game;
	void	*own;

	if (!mod->needload)
	{
		if (mod->type == mod_alias)
		{
			d = Cache_Check (&mod->cache);
			if (d)
				return mod;
		}
		else
			return mod;		// not cached at all
	}

//
// because the world is so huge, load it one piece at a time
//
	if (!crash)
	{
	
	}
	
//
// load the file
//
	own = NULL;
	if (!strcmp (mod->name, Q3_RAGDOLL))
		own = R_Q3RagMdl ();
	else if (IS_QUAKE3 (mod->name))
	{
		return R_Q3LoadModel (mod) ? mod : NULL;
	}
	if (!strncmp (mod->name, "maps/", 5))
	{
		MapSource_Split (mod->name + 5, &game);
		if (game == GAME_QUAKE2)
			return Mod_LoadQuake2 (mod, crash);
		if (game == GAME_QUAKE3)
			return Mod_LoadQuake3 (mod, crash);
	}
	if (Q2_NAME (mod->name))
		own = Quake2_LoadModel (mod->name);
	buf = own ? own : (unsigned *)COM_LoadStackFile (mod->name, stackbuf, sizeof(stackbuf));
	if (!buf)
	{
		if (crash)
			Sys_Error ("Mod_NumForName: %s not found", mod->name);
		return NULL;
	}
	
//
// allocate a new model
//
	COM_FileBase (mod->name, loadname);
	
	loadmodel = mod;

//
// fill it in
//

// call the apropriate loader
	mod->needload = false;
	
	switch (LittleLong(*(unsigned *)buf))
	{
	case IDPOLYHEADER:
		Mod_LoadAliasModel (mod, buf);
		break;
		
	case IDSPRITEHEADER:
		Mod_LoadSpriteModel (mod, buf);
		break;
	
	default:
		{
			mapinfo_t	info;

			if (Map_InspectMemory (buf, com_filesize, &info) != MAP_PLAYABLE)
			{
				mod->needload = true;		// not loaded, so ask again next time
				if (crash)
					Host_Error ("%s is no map or model upQuake can load", mod->name);
				Con_Printf ("%s is no map or model upQuake can load\n", mod->name);
				return NULL;
			}
		}
		Mod_LoadBrushModel (mod, buf);
		break;
	}
	free (own);

	return mod;
}

/*
==================
Mod_ForName

Loads in a model for the given name
==================
*/
model_t *Mod_ForName (char *name, qboolean crash)
{
	model_t	*mod;
	
	mod = Mod_FindName (name);
	
	return Mod_LoadModel (mod, crash);
}


/*
===============================================================================

					BRUSHMODEL LOADING

===============================================================================
*/

byte	*mod_base;
static int	mod_vislen;	// what the map being loaded has of each
static int	mod_bspversion;		// BSPVERSION, BSP2VERSION or BSP2VERSION_2PSB, as it's loaded


/*
=================
Mod_TileTexture

A texture 8 texels but not 16 across or down (a few of the later maps'
have them: mg1's horde2 a trim 256 by 8), which the software renderer's
16-texel blocks would read past, is made twice that size by repeating
it, every mip alike.  As texels wrap that looks the same.
=================
*/
static void Mod_TileTexture (texture_t *tx, miptex_t *mt)
{
	byte	*in, *out;
	int		j, x, y, w, h, tw, th, ofs;

	ofs = sizeof(texture_t);
	for (j=0 ; j<MIPLEVELS ; j++)
	{
		w = mt->width >> j;
		h = mt->height >> j;
		tw = tx->width >> j;
		th = tx->height >> j;
		in = (byte *)mt + mt->offsets[j];
		out = (byte *)tx + ofs;
		tx->offsets[j] = ofs;
		for (y=0 ; y<th ; y++)
			for (x=0 ; x<tw ; x++)
				out[y*tw + x] = in[(y % h)*w + x % w];
		ofs += tw*th;
	}
}

/*
=================
Mod_AnimateTextures

Quake II's animations, linked frame to frame by its map rather than named
=================
*/
static void Mod_AnimateTextures (void)
{
	texture_t	*tx, **list = loadmodel->textures;
	int			i, j, count, *next = mod_quake2->next;

	for (i=0 ; i<loadmodel->numtextures ; i++)
	{
		if (!list[i] || list[i]->anim_total)
			continue;
		for (j=next[i], count=1 ; j>=0 && list[j] && j != i && count<64 ; j=next[j])
			count++;
		if (j != i || count < 2)
			continue;			// it doesn't come round
		for (j=0, tx=list[i] ; j<count ; j++, i=next[i], tx=list[i])
		{
			tx->anim_total = count * Q2_ANIM_TENTHS;
			tx->anim_min = j * Q2_ANIM_TENTHS;
			tx->anim_max = (j + 1) * Q2_ANIM_TENTHS;
			tx->anim_next = list[next[i]];
		}
	}
}

// The colors a texture's pixels stand for
const byte *Mod_TexturePalette (texture_t *tx)
{
	return tx->foreign && MapSource_Palette () ? MapSource_Palette () : host_basepal;
}

/*
=================
Mod_LoadTextures
=================
*/
static void Mod_LoadTextures (lump_t *l, qboolean upload)
{
	int		i, j, pixels, num, max, altmax, tw, th;
	miptex_t	*mt;
	texture_t	*tx, *tx2;
	texture_t	*anims[10];
	texture_t	*altanims[10];
	dmiptexlump_t *m;
	char		name[sizeof(tx->name) + 1];

	if (!l->filelen)
	{
		loadmodel->textures = NULL;
		return;
	}
	m = (dmiptexlump_t *)(mod_base + l->fileofs);
	
	m->nummiptex = LittleLong (m->nummiptex);
	
	loadmodel->numtextures = m->nummiptex;
	loadmodel->textures = Hunk_AllocName (m->nummiptex * sizeof(*loadmodel->textures) , loadname);

	for (i=0 ; i<m->nummiptex ; i++)
	{
		m->dataofs[i] = LittleLong(m->dataofs[i]);
		if (m->dataofs[i] == -1)
			continue;
		mt = (miptex_t *)((byte *)m + m->dataofs[i]);
		mt->width = LittleLong (mt->width);
		mt->height = LittleLong (mt->height);
		for (j=0 ; j<MIPLEVELS ; j++)
			mt->offsets[j] = LittleLong (mt->offsets[j]);
		
		if ( (mt->width & 7) || (mt->height & 7) )
			Sys_Error ("Texture %s is not 8 aligned", mt->name);
		tw = mt->width & 15 ? mt->width*2 : mt->width;
		th = mt->height & 15 ? mt->height*2 : mt->height;
		pixels = tw*th/64*85;
		tx = Hunk_AllocName (sizeof(texture_t) +pixels, loadname );
		loadmodel->textures[i] = tx;

		memcpy (tx->name, mt->name, sizeof(tx->name));
		tx->width = tw;
		tx->height = th;
		tx->fence = mt->name[0] == '{' || (mt->name[0] == '+' && mt->name[2] == '{');
		tx->foreign = mod_quake2 != NULL;
		if (tw != mt->width || th != mt->height)
			Mod_TileTexture (tx, mt);
		else
		{
			for (j=0 ; j<MIPLEVELS ; j++)
				tx->offsets[j] = mt->offsets[j] + sizeof(texture_t) - sizeof(miptex_t);
			// the pixels immediately follow the structures
			memcpy ( tx+1, mt+1, pixels);
		}
		

		if (!upload)
			continue;
		if (!Q_strncmp(mt->name,"sky",3))	
			R_InitSky (tx);
		else
		{
			memcpy (name, tx->name, sizeof(tx->name));
			name[sizeof(tx->name)] = 0;
			texture_mode = GL_LINEAR_MIPMAP_NEAREST; //_LINEAR;
			// lightmapped surfaces get a fullbright mask; liquids ('*')
			// are drawn unlit and alpha tested, so they mustn't
			gl_fullbright_mask = (mt->name[0] != '*') && !tx->foreign;	// Quake II's palette has no such colors
			GL_SetTexturePalette (tx->foreign ? Mod_TexturePalette (tx) : NULL);
			if (tx->fence)
				tx->gl_texturenum = GL_LoadFenceTexture (name, tx->width, tx->height, (byte *)(tx+1));
			else
				tx->gl_texturenum = GL_LoadMapTexture (name, tx->width, tx->height, (byte *)(tx+1), false);
			GL_SetTexturePalette (NULL);
			gl_fullbright_mask = false;
			texture_mode = GL_LINEAR;
		}
	}
	if (mod_quake2)
	{
		Mod_AnimateTextures ();
		return;
	}

//
// sequence the animations
//
	for (i=0 ; i<m->nummiptex ; i++)
	{
		tx = loadmodel->textures[i];
		if (!tx || tx->name[0] != '+')
			continue;
		if (tx->anim_next)
			continue;	// allready sequenced

	// find the number of frames in the animation
		memset (anims, 0, sizeof(anims));
		memset (altanims, 0, sizeof(altanims));

		max = tx->name[1];
		altmax = 0;
		if (max >= 'a' && max <= 'z')
			max -= 'a' - 'A';
		if (max >= '0' && max <= '9')
		{
			max -= '0';
			altmax = 0;
			anims[max] = tx;
			max++;
		}
		else if (max >= 'A' && max <= 'J')
		{
			altmax = max - 'A';
			max = 0;
			altanims[altmax] = tx;
			altmax++;
		}
		else
			Sys_Error ("Bad animating texture %s", tx->name);

		for (j=i+1 ; j<m->nummiptex ; j++)
		{
			tx2 = loadmodel->textures[j];
			if (!tx2 || tx2->name[0] != '+')
				continue;
			if (strcmp (tx2->name+2, tx->name+2))
				continue;

			num = tx2->name[1];
			if (num >= 'a' && num <= 'z')
				num -= 'a' - 'A';
			if (num >= '0' && num <= '9')
			{
				num -= '0';
				anims[num] = tx2;
				if (num+1 > max)
					max = num + 1;
			}
			else if (num >= 'A' && num <= 'J')
			{
				num = num - 'A';
				altanims[num] = tx2;
				if (num+1 > altmax)
					altmax = num+1;
			}
			else
				Sys_Error ("Bad animating texture %s", tx->name);
		}
		
	// link them all together
		for (j=0 ; j<max ; j++)
		{
			tx2 = anims[j];
			if (!tx2)
				Sys_Error ("Missing frame %i of %s",j, tx->name);
			tx2->anim_total = max * TEXTURE_ANIM_CYCLE;
			tx2->anim_min = j * TEXTURE_ANIM_CYCLE;
			tx2->anim_max = (j+1) * TEXTURE_ANIM_CYCLE;
			tx2->anim_next = anims[ (j+1)%max ];
			if (altmax)
				tx2->alternate_anims = altanims[0];
		}
		for (j=0 ; j<altmax ; j++)
		{
			tx2 = altanims[j];
			if (!tx2)
				Sys_Error ("Missing frame %i of %s",j, tx->name);
			tx2->anim_total = altmax * TEXTURE_ANIM_CYCLE;
			tx2->anim_min = j * TEXTURE_ANIM_CYCLE;
			tx2->anim_max = (j+1) * TEXTURE_ANIM_CYCLE;
			tx2->anim_next = altanims[ (j+1)%altmax ];
			if (max)
				tx2->alternate_anims = anims[0];
		}
	}
}

/*
=================
Mod_LoadLamps

What lit a Quake II map (maplight.h), its glowing faces in the colors of
their pictures: the mean, twice as bright, up to full, and as strong in hue
as the light id's maps have from them (2.2 comes nearest, over ten maps)
=================
*/
static void Mod_LoadLamps (void)
{
	const byte	*palette = MapSource_Palette ();
	maplamp_t	*lamp;
	vec3_t		*colors;
	char		path[48];
	byte		*wal;
	double		sum[3];
	float		most;
	int			i, j, k, length, size, offset;

	if (!mod_quake2->numlamps)
		return;
	colors = calloc (mod_quake2->numlamptextures + 1, sizeof(*colors));
	if (!colors)
		return;
	for (i=0 ; i<mod_quake2->numlamptextures ; i++)
	{
		snprintf (path, sizeof(path), "textures/%s.wal", mod_quake2->lamptextures[i]);
		wal = palette ? MapSource_Load (path, &length) : NULL;
		colors[i][0] = colors[i][1] = colors[i][2] = 1;
		if (wal && length >= 100)
		{
			offset = LittleLong (((int *)wal)[10]);
			size = LittleLong (((int *)wal)[8]) * LittleLong (((int *)wal)[9]);
			if (offset >= 100 && size > 0 && size <= length - offset)
			{
				sum[0] = sum[1] = sum[2] = 0;
				for (j=0 ; j<size ; j++)
					for (k=0 ; k<3 ; k++)
						sum[k] += palette[wal[offset + j]*3 + k];
				for (k=0, most=0 ; k<3 ; k++)
				{
					colors[i][k] = sum[k] / size / 255;
					most = max (most, colors[i][k]);
				}
				for (k=0 ; k<3 && most > 0 ; k++)
					colors[i][k] = pow (colors[i][k] / most, 2.2) * min (1, most * 2);
			}
		}
		free (wal);
	}
	loadmodel->light.numlamps = mod_quake2->numlamps;
	loadmodel->light.lamps = Hunk_AllocName (mod_quake2->numlamps * sizeof(maplamp_t), loadname);
	memcpy (loadmodel->light.lamps, mod_quake2->lamps, mod_quake2->numlamps * sizeof(maplamp_t));
	for (i=0, lamp=loadmodel->light.lamps ; i<mod_quake2->numlamps ; i++, lamp++)
		for (k=0 ; k<3 && lamp->texture >= 0 ; k++)
			lamp->color[k] *= colors[lamp->texture][k];
	free (colors);
}

/*
=================
Mod_LoadLighting
=================
*/
void Mod_LoadLighting (lump_t *l)
{
	char	litname[MAX_QPATH];
	byte	*lit;

	memset (&loadmodel->light, 0, sizeof(loadmodel->light));
	if (!l->filelen)
		return;
	loadmodel->light.count = l->filelen;
	loadmodel->light.grey = Hunk_AllocName ( l->filelen, loadname);
	memcpy (loadmodel->light.grey, mod_base + l->fileofs, l->filelen);
	if (mod_quake2)
	{	// its light has color of its own
		loadmodel->light.color = Hunk_AllocName (mod_quake2->rgblen, loadname);
		memcpy (loadmodel->light.color, mod_quake2->rgb, mod_quake2->rgblen);
		Mod_LoadLamps ();
		return;
	}

	// the map's .lit, if it has one that fits: the light compiler's colour
	// of the same light, three bytes for each of the lump's, after "QLIT"
	// and its version, 1.  One made for another version of the map (the
	// rerelease's, beside the original's) is another size, and left out.
	COM_StripExtension (loadmodel->name, litname);
	strcat (litname, ".lit");
	lit = COM_LoadHunkFile (litname);
	if (!lit)
		return;
	if (com_filesize == 8 + 3 * l->filelen && !memcmp (lit, "QLIT", 4) && LittleLong (((int *)lit)[1]) == 1)
		loadmodel->light.color = lit + 8;
	else
		Con_Printf ("%s doesn't fit %s: left out\n", litname, loadmodel->name);
}


/*
=================
Mod_LoadVisibility
=================
*/
void Mod_LoadVisibility (lump_t *l)
{
	mod_vislen = l->filelen;
	if (!l->filelen)
	{
		loadmodel->visdata = NULL;
		return;
	}
	loadmodel->visdata = Hunk_AllocName ( l->filelen, loadname);	
	memcpy (loadmodel->visdata, mod_base + l->fileofs, l->filelen);
}


/*
=================
Mod_LoadEntities
=================
*/
void Mod_LoadEntities (lump_t *l)
{
	if (!l->filelen)
	{
		loadmodel->entities = NULL;
		return;
	}
	loadmodel->entities = Hunk_AllocName ( l->filelen, loadname);	
	memcpy (loadmodel->entities, mod_base + l->fileofs, l->filelen);
}


/*
=================
Mod_LoadVertexes
=================
*/
void Mod_LoadVertexes (lump_t *l)
{
	dvertex_t	*in;
	mvertex_t	*out;
	int			i, count;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	loadmodel->vertexes = out;
	loadmodel->numvertexes = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		out->position[0] = LittleFloat (in->point[0]);
		out->position[1] = LittleFloat (in->point[1]);
		out->position[2] = LittleFloat (in->point[2]);
	}
}

/*
=================
Mod_LoadSubmodels
=================
*/
void Mod_LoadSubmodels (lump_t *l)
{
	dmodel_t	*in;
	dmodel_t	*out;
	int			i, j, count;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	loadmodel->submodels = out;
	loadmodel->numsubmodels = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		for (j=0 ; j<3 ; j++)
		{	// spread the mins / maxs by a pixel
			out->mins[j] = LittleFloat (in->mins[j]) - 1;
			out->maxs[j] = LittleFloat (in->maxs[j]) + 1;
			out->origin[j] = LittleFloat (in->origin[j]);
		}
		for (j=0 ; j<MAX_MAP_HULLS ; j++)
		{
			int head = LittleLong (in->headnode[j]);
			int limit = j ? loadmodel->numclipnodes : loadmodel->numnodes;

			// Only collision hulls can start directly in solid or empty space.
			if (head >= limit || (!j && head < 0))
				Sys_Error ("Mod_LoadSubmodels: bad head node for model %i hull %i in %s", i, j, loadmodel->name);
			out->headnode[j] = head;
		}
		out->visleafs = LittleLong (in->visleafs);
		out->firstface = LittleLong (in->firstface);
		out->numfaces = LittleLong (in->numfaces);
		if (out->firstface < 0 || out->firstface > loadmodel->numsurfaces
			|| out->numfaces < 0 || out->numfaces > loadmodel->numsurfaces - out->firstface)
			Sys_Error ("Mod_LoadSubmodels: bad face range for model %i in %s", i, loadmodel->name);
	}
}

/*
=================
Mod_LoadEdges
=================
*/
void Mod_LoadEdges (lump_t *l)
{
	dedge_t *in;
	dedge_bsp2_t	*in2;
	medge_t *out;
	int 	i, count, size;

	in = (void *)(mod_base + l->fileofs);
	in2 = (void *)in;
	size = mod_bspversion == BSPVERSION ? sizeof(*in) : sizeof(*in2);
	if (l->filelen % size)
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / size;
	out = Hunk_AllocName ( (count + 1) * sizeof(*out), loadname);	

	loadmodel->edges = out;
	loadmodel->numedges = count;

	for ( i=0 ; i<count ; i++, out++)
	{
		if (mod_bspversion == BSPVERSION)
		{
			out->v[0] = (unsigned short)LittleShort(in[i].v[0]);
			out->v[1] = (unsigned short)LittleShort(in[i].v[1]);
		}
		else
		{
			out->v[0] = LittleLong(in2[i].v[0]);
			out->v[1] = LittleLong(in2[i].v[1]);
		}
		if (out->v[0] >= loadmodel->numvertexes || out->v[1] >= loadmodel->numvertexes)
			Sys_Error ("Mod_LoadEdges: bad vertex number in %s", loadmodel->name);
	}
}

/*
=================
Mod_LoadTexinfo
=================
*/
void Mod_LoadTexinfo (lump_t *l)
{
	texinfo_t *in;
	mtexinfo_t *out;
	int 	i, j, count;
	int		miptex;
	float	len1, len2;

	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	loadmodel->texinfo = out;
	loadmodel->numtexinfo = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		for (j=0 ; j<4 ; j++)
		{
			out->vecs[0][j] = LittleFloat (in->vecs[0][j]);
			out->vecs[1][j] = LittleFloat (in->vecs[1][j]);
		}
		len1 = Length (out->vecs[0]);
		len2 = Length (out->vecs[1]);
		len1 = (len1 + len2)/2;
		if (len1 < 0.32)
			out->mipadjust = 4;
		else if (len1 < 0.49)
			out->mipadjust = 3;
		else if (len1 < 0.99)
			out->mipadjust = 2;
		else
			out->mipadjust = 1;
#if 0
		if (len1 + len2 < 0.001)
			out->mipadjust = 1;		// don't crash
		else
			out->mipadjust = 1 / floor( (len1+len2)/2 + 0.1 );
#endif

		miptex = LittleLong (in->miptex);
		out->flags = LittleLong (in->flags);
	
		if (!loadmodel->textures)
		{
			out->texture = r_notexture_mip;	// checkerboard texture
			out->flags = 0;
		}
		else
		{
			if (miptex >= loadmodel->numtextures)
				Sys_Error ("miptex >= loadmodel->numtextures");
			out->texture = loadmodel->textures[miptex];
			if (!out->texture)
			{
				out->texture = r_notexture_mip; // texture not found
				out->flags = 0;
			}
		}
	}
}

/*
================
CalcSurfaceExtents

Fills in s->texturemins[] and s->extents[]
================
*/
void CalcSurfaceExtents (msurface_t *s)
{
	float	mins[2], maxs[2], val;
	int		i,j, e, extents[2];
	mvertex_t	*v;
	mtexinfo_t	*tex;
	int		bmins[2], bmaxs[2];

	mins[0] = mins[1] = 999999;
	maxs[0] = maxs[1] = -99999;

	tex = s->texinfo;
	
	for (i=0 ; i<s->numedges ; i++)
	{
		e = loadmodel->surfedges[s->firstedge+i];
		if (e >= 0)
			v = &loadmodel->vertexes[loadmodel->edges[e].v[0]];
		else
			v = &loadmodel->vertexes[loadmodel->edges[-e].v[1]];
		
		for (j=0 ; j<2 ; j++)
		{
			val = v->position[0] * tex->vecs[j][0] + 
				v->position[1] * tex->vecs[j][1] +
				v->position[2] * tex->vecs[j][2] +
				tex->vecs[j][3];
			if (val < mins[j])
				mins[j] = val;
			if (val > maxs[j])
				maxs[j] = val;
		}
	}

	for (i=0 ; i<2 ; i++)
	{	
		bmins[i] = floor(mins[i]/16);
		bmaxs[i] = ceil(maxs[i]/16);

		s->texturemins[i] = bmins[i] * 16;
		extents[i] = (bmaxs[i] - bmins[i]) * 16;
		if (!(tex->flags & TEX_SPECIAL) && (extents[i] < 0 || extents[i] > MAX_LIGHTMAP_EXTENT))
			Sys_Error ("Bad surface extents");
	}

	// A special texture can exceed the usual extents, but only sky and
	// turbulent faces bypass lightmap allocation.
	if (Q_strncmp (tex->texture->name, "sky", 3) && tex->texture->name[0] != '*'
		&& (extents[0] < 0 || extents[0] / 16 + 1 >= LIGHTMAP_SIZE
			|| extents[1] < 0 || extents[1] / 16 + 1 > LIGHTMAP_SIZE
			|| (extents[0] / 16 + 1) * (extents[1] / 16 + 1) > MAX_LIGHTMAP_SAMPLES))
		Sys_Error ("Bad lightmap extents");
	s->extents[0] = extents[0];
	s->extents[1] = extents[1];
}


/*
=================
Mod_LoadFaces
=================
*/
void Mod_LoadFaces (lump_t *l)
{
	dface_t		*in;
	dface_bsp2_t	*in2;
	msurface_t 	*out;
	int			i, count, surfnum, size;
	int			planenum, side, texinfo;
	byte		*styles;

	in = (void *)(mod_base + l->fileofs);
	in2 = (void *)in;
	size = mod_bspversion == BSPVERSION ? sizeof(*in) : sizeof(*in2);
	if (l->filelen % size)
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / size;
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	loadmodel->surfaces = out;
	loadmodel->numsurfaces = count;

	for ( surfnum=0 ; surfnum<count ; surfnum++, out++)
	{
		if (mod_bspversion == BSPVERSION)
		{
			out->firstedge = LittleLong(in[surfnum].firstedge);
			out->numedges = (unsigned short)LittleShort(in[surfnum].numedges);
			planenum = (unsigned short)LittleShort(in[surfnum].planenum);
			side = LittleShort(in[surfnum].side);
			texinfo = (unsigned short)LittleShort (in[surfnum].texinfo);
			styles = in[surfnum].styles;
			i = LittleLong(in[surfnum].lightofs);
		}
		else
		{
			out->firstedge = LittleLong(in2[surfnum].firstedge);
			out->numedges = LittleLong(in2[surfnum].numedges);
			planenum = LittleLong(in2[surfnum].planenum);
			side = LittleLong(in2[surfnum].side);
			texinfo = LittleLong (in2[surfnum].texinfo);
			styles = in2[surfnum].styles;
			i = LittleLong(in2[surfnum].lightofs);
		}
		out->flags = 0;
		if (planenum < 0 || planenum >= loadmodel->numplanes || texinfo < 0 || texinfo >= loadmodel->numtexinfo
			|| out->numedges < 0 || out->firstedge < 0 || out->firstedge > loadmodel->numsurfedges
			|| out->numedges > loadmodel->numsurfedges - out->firstedge)
			Sys_Error ("Mod_LoadFaces: bad face %i in %s", surfnum, loadmodel->name);

		if (side)
			out->flags |= SURF_PLANEBACK;			

		out->plane = loadmodel->planes + planenum;

		out->texinfo = loadmodel->texinfo + texinfo;

		CalcSurfaceExtents (out);
				
	// lighting info

		MapLight_SetFace (&loadmodel->light, i, styles, out->extents, &out->light);
		
	// set the drawing flags flag
		
		if (!Q_strncmp(out->texinfo->texture->name,"sky",3))	// sky
		{
			out->flags |= (SURF_DRAWSKY | SURF_DRAWTILED);
#ifndef QUAKE2
			GL_SubdivideSurface (out);	// cut up polygon for warps
#endif
			continue;
		}
		
		if (!Q_strncmp(out->texinfo->texture->name,"*",1))		// turbulent
		{
			out->flags |= (SURF_DRAWTURB | SURF_DRAWTILED);
			for (i=0 ; i<2 ; i++)
			{
				out->extents[i] = 16384;
				out->texturemins[i] = -8192;
			}
			GL_SubdivideSurface (out);	// cut up polygon for warps
			continue;
		}

		if (loadmodel->brushes && (out->texinfo->flags & (TEX_THIRD | TEX_TWOTHIRDS)))
			out->flags |= SURF_DRAWGLASS;
	}
}


/*
=================
Mod_SetParent
=================
*/
void Mod_SetParent (mnode_t *node, mnode_t *parent)
{
	node->parent = parent;
	if (node->contents < 0)
		return;
	Mod_SetParent (node->children[0], node);
	Mod_SetParent (node->children[1], node);
}

/*
=================
Mod_LoadNodes
=================
*/
void Mod_LoadNodes (lump_t *l)
{
	int			i, j, count, p, size, children[2];
	dnode_t		*in;
	dnode_bsp2_t	*in2;
	dnode_2psb_t	*inp;
	mnode_t 	*out;

	in = (void *)(mod_base + l->fileofs);
	in2 = (void *)in;
	inp = (void *)in;
	size = mod_bspversion == BSPVERSION ? sizeof(*in) : mod_bspversion == BSP2VERSION ? sizeof(*in2) : sizeof(*inp);
	if (l->filelen % size)
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / size;
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	loadmodel->nodes = out;
	loadmodel->numnodes = count;

	for ( i=0 ; i<count ; i++, out++)
	{
		if (mod_bspversion == BSPVERSION)
		{
			for (j=0 ; j<3 ; j++)
			{
				out->minmaxs[j] = LittleShort (in[i].mins[j]);
				out->minmaxs[3+j] = LittleShort (in[i].maxs[j]);
			}
			p = LittleLong(in[i].planenum);
			out->firstsurface = (unsigned short)LittleShort (in[i].firstface);
			out->numsurfaces = (unsigned short)LittleShort (in[i].numfaces);
			// unsigned, so past 32767 nodes: from the top down, leafs
			for (j=0 ; j<2 ; j++)
			{
				children[j] = (unsigned short)LittleShort (in[i].children[j]);
				if (children[j] >= count)
					children[j] -= 65536;
			}
		}
		else if (mod_bspversion == BSP2VERSION)
		{
			for (j=0 ; j<3 ; j++)
			{
				out->minmaxs[j] = LittleFloat (in2[i].mins[j]);
				out->minmaxs[3+j] = LittleFloat (in2[i].maxs[j]);
			}
			p = LittleLong(in2[i].planenum);
			out->firstsurface = LittleLong (in2[i].firstface);
			out->numsurfaces = LittleLong (in2[i].numfaces);
			for (j=0 ; j<2 ; j++)
				children[j] = LittleLong (in2[i].children[j]);
		}
		else
		{
			for (j=0 ; j<3 ; j++)
			{
				out->minmaxs[j] = LittleShort (inp[i].mins[j]);
				out->minmaxs[3+j] = LittleShort (inp[i].maxs[j]);
			}
			p = LittleLong(inp[i].planenum);
			out->firstsurface = LittleLong (inp[i].firstface);
			out->numsurfaces = LittleLong (inp[i].numfaces);
			for (j=0 ; j<2 ; j++)
				children[j] = LittleLong (inp[i].children[j]);
		}
		if (p < 0 || p >= loadmodel->numplanes || out->firstsurface > (unsigned)loadmodel->numsurfaces
			|| out->numsurfaces > (unsigned)loadmodel->numsurfaces - out->firstsurface)
			Sys_Error ("Mod_LoadNodes: bad node %i in %s", i, loadmodel->name);
		out->plane = loadmodel->planes + p;

		for (j=0 ; j<2 ; j++)
		{
			p = children[j];
			if (p >= 0 && p < count)
				out->children[j] = loadmodel->nodes + p;
			else if (p < 0 && -1 - p < loadmodel->numleafs)
				out->children[j] = (mnode_t *)(loadmodel->leafs + (-1 - p));
			else
				Sys_Error ("Mod_LoadNodes: bad child of node %i in %s", i, loadmodel->name);
		}
	}
	
	Mod_SetParent (loadmodel->nodes, NULL);	// sets nodes and leafs
}

/*
=================
Mod_LoadLeafs
=================
*/
void Mod_LoadLeafs (lump_t *l)
{
	dleaf_t 	*in;
	dleaf_bsp2_t	*in2;
	dleaf_2psb_t	*inp;
	mleaf_t 	*out;
	int			i, j, count, p, size;
	unsigned int	first, num;
	byte		*ambient;

	in = (void *)(mod_base + l->fileofs);
	in2 = (void *)in;
	inp = (void *)in;
	size = mod_bspversion == BSPVERSION ? sizeof(*in) : mod_bspversion == BSP2VERSION ? sizeof(*in2) : sizeof(*inp);
	if (l->filelen % size)
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / size;
	if (count > MAX_MAP_LEAFS)
		Sys_Error ("Mod_LoadLeafs: %s has %i leafs, past the %i this engine takes", loadmodel->name, count, MAX_MAP_LEAFS);
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	loadmodel->leafs = out;
	loadmodel->numleafs = count;

	for ( i=0 ; i<count ; i++, out++)
	{
		if (mod_bspversion == BSPVERSION)
		{
			for (j=0 ; j<3 ; j++)
			{
				out->minmaxs[j] = LittleShort (in[i].mins[j]);
				out->minmaxs[3+j] = LittleShort (in[i].maxs[j]);
			}
			out->contents = LittleLong(in[i].contents);
			first = (unsigned short)LittleShort(in[i].firstmarksurface);
			num = (unsigned short)LittleShort(in[i].nummarksurfaces);
			p = LittleLong(in[i].visofs);
			ambient = in[i].ambient_level;
		}
		else if (mod_bspversion == BSP2VERSION)
		{
			for (j=0 ; j<3 ; j++)
			{
				out->minmaxs[j] = LittleFloat (in2[i].mins[j]);
				out->minmaxs[3+j] = LittleFloat (in2[i].maxs[j]);
			}
			out->contents = LittleLong(in2[i].contents);
			first = LittleLong(in2[i].firstmarksurface);
			num = LittleLong(in2[i].nummarksurfaces);
			p = LittleLong(in2[i].visofs);
			ambient = in2[i].ambient_level;
		}
		else
		{
			for (j=0 ; j<3 ; j++)
			{
				out->minmaxs[j] = LittleShort (inp[i].mins[j]);
				out->minmaxs[3+j] = LittleShort (inp[i].maxs[j]);
			}
			out->contents = LittleLong(inp[i].contents);
			first = LittleLong(inp[i].firstmarksurface);
			num = LittleLong(inp[i].nummarksurfaces);
			p = LittleLong(inp[i].visofs);
			ambient = inp[i].ambient_level;
		}
		if (first > (unsigned)loadmodel->nummarksurfaces || num > (unsigned)loadmodel->nummarksurfaces - first)
			Sys_Error ("Mod_LoadLeafs: bad leaf %i in %s", i, loadmodel->name);

		out->firstmarksurface = loadmodel->marksurfaces + first;
		out->nummarksurfaces = num;
		
		if (p < 0 || p >= mod_vislen)
			out->compressed_vis = NULL;	// sees everything
		else
			out->compressed_vis = loadmodel->visdata + p;
		out->efrags = NULL;
		
		for (j=0 ; j<4 ; j++)
			out->ambient_sound_level[j] = ambient[j];

		// gl underwater warp
		if (out->contents != CONTENTS_EMPTY)
		{
			for (j=0 ; j<out->nummarksurfaces ; j++)
				out->firstmarksurface[j]->flags |= SURF_UNDERWATER;
		}
	}	
}

/*
=================
Mod_LoadClipnodes
=================
*/
void Mod_LoadClipnodes (lump_t *l)
{
	dclipnode_t *in;
	dclipnode_bsp2_t	*in2;
	mclipnode_t	*out;
	int			i, j, count, size;
	hull_t		*hull;

	in = (void *)(mod_base + l->fileofs);
	in2 = (void *)in;
	size = mod_bspversion == BSPVERSION ? sizeof(*in) : sizeof(*in2);
	if (l->filelen % size)
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / size;
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	loadmodel->clipnodes = out;
	loadmodel->numclipnodes = count;

	hull = &loadmodel->hulls[1];
	hull->clipnodes = out;
	hull->firstclipnode = 0;
	hull->lastclipnode = count-1;
	hull->planes = loadmodel->planes;
	hull->clip_mins[0] = -16;
	hull->clip_mins[1] = -16;
	hull->clip_mins[2] = -24;
	hull->clip_maxs[0] = 16;
	hull->clip_maxs[1] = 16;
	hull->clip_maxs[2] = 32;

	hull = &loadmodel->hulls[2];
	hull->clipnodes = out;
	hull->firstclipnode = 0;
	hull->lastclipnode = count-1;
	hull->planes = loadmodel->planes;
	hull->clip_mins[0] = -32;
	hull->clip_mins[1] = -32;
	hull->clip_mins[2] = -24;
	hull->clip_maxs[0] = 32;
	hull->clip_maxs[1] = 32;
	hull->clip_maxs[2] = 64;

	for (i=0 ; i<count ; i++, out++)
	{
		if (mod_bspversion == BSPVERSION)
		{
			out->planenum = LittleLong(in[i].planenum);
			// unsigned, so past 32767 clipnodes: from the top down, contents
			for (j=0 ; j<2 ; j++)
			{
				out->children[j] = (unsigned short)LittleShort(in[i].children[j]);
				if (out->children[j] >= count)
					out->children[j] -= 65536;
			}
		}
		else
		{
			out->planenum = LittleLong(in2[i].planenum);
			out->children[0] = LittleLong(in2[i].children[0]);
			out->children[1] = LittleLong(in2[i].children[1]);
			if (out->children[0] >= count || out->children[1] >= count)
				Sys_Error ("Mod_LoadClipnodes: bad child of clipnode %i in %s", i, loadmodel->name);
		}
		if (out->planenum < 0 || out->planenum >= loadmodel->numplanes)
			Sys_Error ("Mod_LoadClipnodes: bad plane in %s", loadmodel->name);
	}
}

/*
=================
Mod_MakeHull0

Deplicate the drawing hull structure as a clipping hull
=================
*/
void Mod_MakeHull0 (void)
{
	mnode_t		*in, *child;
	mclipnode_t *out;
	int			i, j, count;
	hull_t		*hull;
	
	hull = &loadmodel->hulls[0];	
	
	in = loadmodel->nodes;
	count = loadmodel->numnodes;
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	hull->clipnodes = out;
	hull->firstclipnode = 0;
	hull->lastclipnode = count-1;
	hull->planes = loadmodel->planes;

	for (i=0 ; i<count ; i++, out++, in++)
	{
		out->planenum = in->plane - loadmodel->planes;
		for (j=0 ; j<2 ; j++)
		{
			child = in->children[j];
			if (child->contents < 0)
				out->children[j] = child->contents;
			else
				out->children[j] = child - loadmodel->nodes;
		}
	}
}

/*
=================
Mod_LoadMarksurfaces
=================
*/
void Mod_LoadMarksurfaces (lump_t *l)
{	
	int		i, count, size;
	unsigned int	j;
	unsigned short	*in;
	unsigned int	*in2;
	msurface_t **out;
	
	in = (void *)(mod_base + l->fileofs);
	in2 = (void *)in;
	size = mod_bspversion == BSPVERSION ? sizeof(*in) : sizeof(*in2);
	if (l->filelen % size)
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / size;
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	loadmodel->marksurfaces = out;
	loadmodel->nummarksurfaces = count;

	for ( i=0 ; i<count ; i++)
	{
		j = mod_bspversion == BSPVERSION ? (unsigned short)LittleShort(in[i]) : (unsigned int)LittleLong(in2[i]);
		if (j >= loadmodel->numsurfaces)
			Sys_Error ("Mod_ParseMarksurfaces: bad surface number");
		out[i] = loadmodel->surfaces + j;
	}
}

/*
=================
Mod_LoadSurfedges
=================
*/
void Mod_LoadSurfedges (lump_t *l)
{	
	int		i, count;
	int		*in, *out;
	
	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_AllocName ( count*sizeof(*out), loadname);	

	loadmodel->surfedges = out;
	loadmodel->numsurfedges = count;

	for ( i=0 ; i<count ; i++)
	{
		int edge = LittleLong (in[i]);

		if (edge <= -loadmodel->numedges || edge >= loadmodel->numedges)
			Sys_Error ("Mod_LoadSurfedges: bad edge at surfedge %i in %s", i, loadmodel->name);
		out[i] = edge;
	}
}


/*
=================
Mod_LoadPlanes
=================
*/
void Mod_LoadPlanes (lump_t *l)
{
	int			i, j;
	mplane_t	*out;
	dplane_t 	*in;
	int			count;
	int			bits;
	
	in = (void *)(mod_base + l->fileofs);
	if (l->filelen % sizeof(*in))
		Sys_Error ("MOD_LoadBmodel: funny lump size in %s",loadmodel->name);
	count = l->filelen / sizeof(*in);
	out = Hunk_AllocName ( count*2*sizeof(*out), loadname);	
	
	loadmodel->planes = out;
	loadmodel->numplanes = count;

	for ( i=0 ; i<count ; i++, in++, out++)
	{
		bits = 0;
		for (j=0 ; j<3 ; j++)
		{
			out->normal[j] = LittleFloat (in->normal[j]);
			if (out->normal[j] < 0)
				bits |= 1<<j;
		}

		out->dist = LittleFloat (in->dist);
		out->type = LittleLong (in->type);
		out->signbits = bits;
	}
}

/*
=================
RadiusFromBounds
=================
*/
float RadiusFromBounds (vec3_t mins, vec3_t maxs)
{
	int		i;
	vec3_t	corner;

	for (i=0 ; i<3 ; i++)
	{
		corner[i] = fabs(mins[i]) > fabs(maxs[i]) ? fabs(mins[i]) : fabs(maxs[i]);
	}

	return Length (corner);
}

/*
=================
Mod_LoadBrushModel
=================
*/
/*
=================
Mod_LoadLiquidLinks

Pairs the leafs either side of each liquid surface, for Mod_AddLiquidPVS.
A surface can border more than one leaf a side, so it's sampled at its
middle and part way out to each corner.
=================
*/
static void Mod_LoadLiquidLinks (void)
{
	msurface_t	*surf;
	mleaf_t		*a, *b;
	vec3_t		center, corner, p, q;
	float		*v;
	int			i, j, k, e, la, lb, count, max, *links;

	max = 1024;
	links = malloc (max * 2 * sizeof(int));
	count = 0;
	for (i=0, surf=loadmodel->surfaces ; i<loadmodel->numsurfaces ; i++, surf++)
	{
		if (!(surf->flags & SURF_DRAWTURB) || surf->numedges < 3)
			continue;

		VectorCopy (vec3_origin, center);
		for (j=0 ; j<surf->numedges ; j++)
		{
			e = loadmodel->surfedges[surf->firstedge + j];
			v = loadmodel->vertexes[e >= 0 ? loadmodel->edges[e].v[0] : loadmodel->edges[-e].v[1]].position;
			VectorAdd (center, v, center);
		}
		VectorScale (center, 1.0 / surf->numedges, center);

		for (j=-1 ; j<surf->numedges ; j++)
		{
			if (j < 0)
			{
				VectorCopy (center, corner);
			}
			else
			{
				e = loadmodel->surfedges[surf->firstedge + j];
				v = loadmodel->vertexes[e >= 0 ? loadmodel->edges[e].v[0] : loadmodel->edges[-e].v[1]].position;
				for (k=0 ; k<3 ; k++)
					corner[k] = center[k] + (v[k] - center[k]) * 0.75;
			}
			VectorMA (corner, 2, surf->plane->normal, p);
			VectorMA (corner, -2, surf->plane->normal, q);
			a = Mod_PointInLeaf (p, loadmodel);
			b = Mod_PointInLeaf (q, loadmodel);
			if (a->contents == b->contents || a->contents == CONTENTS_SOLID || b->contents == CONTENTS_SOLID)
				continue;	// not between a liquid and the open, at this point
			la = a - loadmodel->leafs - 1;
			lb = b - loadmodel->leafs - 1;
			if (la < 0 || lb < 0)
				continue;

			for (k=0 ; k<count ; k++)
				if ((links[k*2] == la && links[k*2+1] == lb) || (links[k*2] == lb && links[k*2+1] == la))
					break;
			if (k < count)
				continue;
			if (count == max)
			{
				max *= 2;
				links = realloc (links, max * 2 * sizeof(int));
				if (!links)
					Sys_Error ("Mod_LoadLiquidLinks: out of memory");
			}
			links[count*2] = la;
			links[count*2+1] = lb;
			count++;
		}
	}

	loadmodel->numliquidlinks = count;
	loadmodel->liquidlinks = Hunk_AllocName (count * 2 * sizeof(int) + 1, loadname);
	memcpy (loadmodel->liquidlinks, links, count * 2 * sizeof(int));
	free (links);
}

static void Mod_LoadBrushGeometry (model_t *mod, dheader_t *header, qboolean upload)
{
	int i;

	loadmodel = mod;
	loadmodel->type = mod_brush;

	i = LittleLong (header->version);	// one of Quake's: Mod_LoadModel has checked
	mod_bspversion = i;
	mod->bspversion = i;

// swap all the lumps
	mod_base = (byte *)header;

	for (i=0 ; i<sizeof(dheader_t)/4 ; i++)
		((int *)header)[i] = LittleLong ( ((int *)header)[i]);

// load into heap
	
	Mod_LoadVertexes (&header->lumps[LUMP_VERTEXES]);
	Mod_LoadEdges (&header->lumps[LUMP_EDGES]);
	Mod_LoadSurfedges (&header->lumps[LUMP_SURFEDGES]);
	Mod_LoadTextures (&header->lumps[LUMP_TEXTURES], upload);
	if (upload)
		Mod_LoadLighting (&header->lumps[LUMP_LIGHTING]);
	Mod_LoadPlanes (&header->lumps[LUMP_PLANES]);
	Mod_LoadTexinfo (&header->lumps[LUMP_TEXINFO]);
	Mod_LoadFaces (&header->lumps[LUMP_FACES]);
	Mod_LoadMarksurfaces (&header->lumps[LUMP_MARKSURFACES]);
	Mod_LoadVisibility (&header->lumps[LUMP_VISIBILITY]);
	Mod_LoadLeafs (&header->lumps[LUMP_LEAFS]);
	Mod_LoadNodes (&header->lumps[LUMP_NODES]);
}

// The Q3 converter writes only the liquid faces into its BSP2. Arena has
// its own model registry and the host already has the map's lamps.
void Mod_LoadQ3Water (model_t *mod, void *buffer)
{
	gl_subdivide_size.value = Q_atof (gl_subdivide_size.string);
	Mod_LoadBrushGeometry (mod, buffer, false);
	mod->nummodelsurfaces = mod->numsurfaces;
	mod->numleafs = mod->quake3->numleafs - 1;	// skip the solid leaf
}

void Mod_LoadBrushModel (model_t *mod, void *buffer)
{
	int			i, j;
	dheader_t	*header = buffer;
	dmodel_t	*bm;

	Mod_LoadBrushGeometry (mod, header, true);
	Mod_LoadClipnodes (&header->lumps[LUMP_CLIPNODES]);
	Mod_LoadEntities (&header->lumps[LUMP_ENTITIES]);
	Mod_LoadSubmodels (&header->lumps[LUMP_MODELS]);

	Mod_MakeHull0 ();
	Mod_LoadLiquidLinks ();

	if (mod->brushes)
		mod->bspversion = BSPVERSION;	// it's within what Quake's protocol holds, which this chooses
	mod->numframes = 2;		// regular and alternate animation
	
//
// set up the submodels (FIXME: this is confusing)
//
	for (i=0 ; i<mod->numsubmodels ; i++)
	{
		bm = &mod->submodels[i];

		mod->hulls[0].firstclipnode = bm->headnode[0];
		for (j=1 ; j<MAX_MAP_HULLS ; j++)
		{
			mod->hulls[j].firstclipnode = bm->headnode[j];
			mod->hulls[j].lastclipnode = mod->numclipnodes-1;
		}
		
		mod->firstmodelsurface = bm->firstface;
		mod->nummodelsurfaces = bm->numfaces;
		
		VectorCopy (bm->maxs, mod->maxs);
		VectorCopy (bm->mins, mod->mins);

		mod->radius = RadiusFromBounds (mod->mins, mod->maxs);

		mod->numleafs = bm->visleafs;

		if (i < mod->numsubmodels-1)
		{	// duplicate the basic information
			char	name[10];

			sprintf (name, "*%i", i+1);
			loadmodel = Mod_FindName (name);
			*loadmodel = *mod;
			strcpy (loadmodel->name, name);
			mod = loadmodel;
		}
	}
}

/*
==============================================================================

ALIAS MODELS

==============================================================================
*/

aliashdr_t	*pheader;

stvert_t	stverts[MAXALIASVERTS];
mtriangle_t	triangles[MAXALIASTRIS];

// a pose is a single set of vertexes.  a frame may be
// an animating sequence of poses
trivertx_t	*poseverts[MAXALIASFRAMES];
int			posenum;

byte		**player_8bit_texels_tbl;
byte		*player_8bit_texels;

/*
=================
Mod_LoadAliasFrame
=================
*/
void * Mod_LoadAliasFrame (void * pin, maliasframedesc_t *frame)
{
	trivertx_t		*pframe, *pinframe;
	int				i, j;
	daliasframe_t	*pdaliasframe;
	
	pdaliasframe = (daliasframe_t *)pin;

	strcpy (frame->name, pdaliasframe->name);
	frame->firstpose = posenum;
	frame->numposes = 1;

	for (i=0 ; i<3 ; i++)
	{
	// these are byte values, so we don't have to worry about
	// endianness
		frame->bboxmin.v[i] = pdaliasframe->bboxmin.v[i];
		frame->bboxmax.v[i] = pdaliasframe->bboxmax.v[i];
	}

	pinframe = (trivertx_t *)(pdaliasframe + 1);

	poseverts[posenum] = pinframe;
	posenum++;

	pinframe += pheader->numverts;

	return (void *)pinframe;
}


/*
=================
Mod_LoadAliasGroup
=================
*/
void *Mod_LoadAliasGroup (void * pin,  maliasframedesc_t *frame)
{
	daliasgroup_t		*pingroup;
	int					i, numframes;
	daliasinterval_t	*pin_intervals;
	void				*ptemp;
	
	pingroup = (daliasgroup_t *)pin;

	numframes = LittleLong (pingroup->numframes);

	frame->firstpose = posenum;
	frame->numposes = numframes;

	for (i=0 ; i<3 ; i++)
	{
	// these are byte values, so we don't have to worry about endianness
		frame->bboxmin.v[i] = pingroup->bboxmin.v[i];
		frame->bboxmax.v[i] = pingroup->bboxmax.v[i];
	}

	pin_intervals = (daliasinterval_t *)(pingroup + 1);

	frame->interval = LittleFloat (pin_intervals->interval);

	pin_intervals += numframes;

	ptemp = (void *)pin_intervals;

	for (i=0 ; i<numframes ; i++)
	{
		poseverts[posenum] = (trivertx_t *)((daliasframe_t *)ptemp + 1);
		posenum++;

		ptemp = (trivertx_t *)((daliasframe_t *)ptemp + 1) + pheader->numverts;
	}

	return ptemp;
}

//=========================================================

/*
=================
Mod_FloodFillSkin

Fill background pixels so mipmapping doesn't have haloes - Ed
=================
*/

typedef struct
{
	short		x, y;
} floodfill_t;

extern unsigned d_8to24table[];

// must be a power of 2
#define FLOODFILL_FIFO_SIZE 0x1000
#define FLOODFILL_FIFO_MASK (FLOODFILL_FIFO_SIZE - 1)

#define FLOODFILL_STEP( off, dx, dy ) \
{ \
	if (pos[off] == fillcolor) \
	{ \
		pos[off] = 255; \
		fifo[inpt].x = x + (dx), fifo[inpt].y = y + (dy); \
		inpt = (inpt + 1) & FLOODFILL_FIFO_MASK; \
	} \
	else if (pos[off] != 255) fdc = pos[off]; \
}

void Mod_FloodFillSkin( byte *skin, int skinwidth, int skinheight )
{
	byte				fillcolor = *skin; // assume this is the pixel to fill
	floodfill_t			fifo[FLOODFILL_FIFO_SIZE];
	int					inpt = 0, outpt = 0;
	int					filledcolor = -1;
	int					i;

	if (Q2_NAME (loadmodel->name))
		return;			// id's drew them as they are

	if (filledcolor == -1)
	{
		filledcolor = 0;
		// attempt to find opaque black
		for (i = 0; i < 256; ++i)
			if (d_8to24table[i] == (255 << 0)) // alpha 1.0
			{
				filledcolor = i;
				break;
			}
	}

	// can't fill to filled color or to transparent color (used as visited marker)
	if ((fillcolor == filledcolor) || (fillcolor == 255))
	{
		//printf( "not filling skin from %d to %d\n", fillcolor, filledcolor );
		return;
	}

	fifo[inpt].x = 0, fifo[inpt].y = 0;
	inpt = (inpt + 1) & FLOODFILL_FIFO_MASK;

	while (outpt != inpt)
	{
		int			x = fifo[outpt].x, y = fifo[outpt].y;
		int			fdc = filledcolor;
		byte		*pos = &skin[x + skinwidth * y];

		outpt = (outpt + 1) & FLOODFILL_FIFO_MASK;

		if (x > 0)				FLOODFILL_STEP( -1, -1, 0 );
		if (x < skinwidth - 1)	FLOODFILL_STEP( 1, 1, 0 );
		if (y > 0)				FLOODFILL_STEP( -skinwidth, 0, -1 );
		if (y < skinheight - 1)	FLOODFILL_STEP( skinwidth, 0, 1 );
		skin[x + skinwidth * y] = fdc;
	}
}

/*
===============
Mod_LoadSkinTexture

Skins carry a fullbright mask, like world textures
===============
*/
static int Mod_LoadSkinTexture (char *name, int width, int height, byte *data)
{
	int		texnum;

	if (Q2_NAME (name))
	{	// no color of its glows by itself
		GL_SetTexturePalette (Quake2_Colors ());
		texnum = GL_LoadTexture (name, width, height, data, true, false);
		GL_SetTexturePalette (NULL);
		return texnum;
	}
	gl_fullbright_mask = true;
	texnum = GL_LoadTexture (name, width, height, data, true, false);
	gl_fullbright_mask = false;
	return texnum;
}

/*
===============
Mod_LoadAllSkins
===============
*/
void *Mod_LoadAllSkins (int numskins, daliasskintype_t *pskintype)
{
	int		i, j, k;
	char	name[MAX_QPATH + 24];
	int		s;
	byte	*copy;
	byte	*skin;
	byte	*texels;
	daliasskingroup_t		*pinskingroup;
	int		groupskins;
	daliasskininterval_t	*pinskinintervals;
	
	if (numskins < 1 || numskins > MAX_SKINS)
		Sys_Error ("Mod_LoadAliasModel: Invalid # of skins: %d\n", numskins);

	s = pheader->skinwidth * pheader->skinheight;

	for (i=0 ; i<numskins ; i++)
	{
		if (pskintype->type == ALIAS_SKIN_SINGLE) {
			skin = (byte *)(pskintype + 1);		// each skin's own background filled
			Mod_FloodFillSkin( skin, pheader->skinwidth, pheader->skinheight );

			// save 8 bit texels for the player model to remap
	//		if (!strcmp(loadmodel->name,"progs/player.mdl")) {
				texels = Hunk_AllocName(s, loadname);
				pheader->texels[i] = texels - (byte *)pheader;
				memcpy (texels, (byte *)(pskintype + 1), s);
	//		}
			snprintf (name, sizeof(name), "%s_%i", loadmodel->name, i);
			pheader->gl_texturenum[i][0] =
			pheader->gl_texturenum[i][1] =
			pheader->gl_texturenum[i][2] =
			pheader->gl_texturenum[i][3] =
				Mod_LoadSkinTexture (name, pheader->skinwidth, 
				pheader->skinheight, (byte *)(pskintype + 1));
			pskintype = (daliasskintype_t *)((byte *)(pskintype+1) + s);
		} else {
			// animating skin group.  yuck.
			pskintype++;
			pinskingroup = (daliasskingroup_t *)pskintype;
			groupskins = LittleLong (pinskingroup->numskins);
			pinskinintervals = (daliasskininterval_t *)(pinskingroup + 1);

			pskintype = (void *)(pinskinintervals + groupskins);

			for (j=0 ; j<groupskins ; j++)
			{
					skin = (byte *)pskintype;
					Mod_FloodFillSkin( skin, pheader->skinwidth, pheader->skinheight );
					if (j == 0) {
						texels = Hunk_AllocName(s, loadname);
						pheader->texels[i] = texels - (byte *)pheader;
						memcpy (texels, (byte *)(pskintype), s);
					}
					snprintf (name, sizeof(name), "%s_%i_%i", loadmodel->name, i, j);
					pheader->gl_texturenum[i][j&3] = 
						Mod_LoadSkinTexture (name, pheader->skinwidth, 
						pheader->skinheight, (byte *)(pskintype));
					pskintype = (daliasskintype_t *)((byte *)(pskintype) + s);
			}
			k = j;
			for (/* */; j < 4; j++)
				pheader->gl_texturenum[i][j&3] = 
				pheader->gl_texturenum[i][j - k]; 
		}
	}

	return (void *)pskintype;
}

//=========================================================================

/*
=================
Mod_LoadAliasModel
=================
*/
void Mod_LoadAliasModel (model_t *mod, void *buffer)
{
	int					i, j;
	mdl_t				*pinmodel;
	stvert_t			*pinstverts;
	dtriangle_t			*pintriangles;
	int					version, numframes, numskins;
	int					size;
	daliasframetype_t	*pframetype;
	daliasskintype_t	*pskintype;
	int					start, end, total;
	
	start = Hunk_LowMark ();

	pinmodel = (mdl_t *)buffer;

	version = LittleLong (pinmodel->version);
	if (version != ALIAS_VERSION)
		Sys_Error ("%s has wrong version number (%i should be %i)",
				 mod->name, version, ALIAS_VERSION);

//
// allocate space for a working header, plus all the data except the frames,
// skin and group info
//
	size = 	sizeof (aliashdr_t) 
			+ (LittleLong (pinmodel->numframes) - 1) *
			sizeof (pheader->frames[0]);
	pheader = Hunk_AllocName (size, loadname);
	
	mod->flags = LittleLong (pinmodel->flags);

//
// endian-adjust and copy the data, starting with the alias model header
//
	pheader->boundingradius = LittleFloat (pinmodel->boundingradius);
	pheader->numskins = LittleLong (pinmodel->numskins);
	pheader->skinwidth = LittleLong (pinmodel->skinwidth);
	pheader->skinheight = LittleLong (pinmodel->skinheight);

	if (pheader->skinheight > MAX_LBM_HEIGHT)
		Sys_Error ("model %s has a skin taller than %d", mod->name,
				   MAX_LBM_HEIGHT);

	pheader->numverts = LittleLong (pinmodel->numverts);

	if (pheader->numverts <= 0)
		Sys_Error ("model %s has no vertices", mod->name);

	if (pheader->numverts > MAXALIASVERTS)
		Sys_Error ("model %s has too many vertices", mod->name);

	pheader->numtris = LittleLong (pinmodel->numtris);

	if (pheader->numtris <= 0)
		Sys_Error ("model %s has no triangles", mod->name);

	pheader->numframes = LittleLong (pinmodel->numframes);
	numframes = pheader->numframes;
	if (numframes < 1)
		Sys_Error ("Mod_LoadAliasModel: Invalid # of frames: %d\n", numframes);

	pheader->size = LittleFloat (pinmodel->size) * ALIAS_BASE_SIZE_RATIO;
	mod->synctype = LittleLong (pinmodel->synctype);
	mod->numframes = pheader->numframes;

	for (i=0 ; i<3 ; i++)
	{
		pheader->scale[i] = LittleFloat (pinmodel->scale[i]);
		pheader->scale_origin[i] = LittleFloat (pinmodel->scale_origin[i]);
		pheader->eyeposition[i] = LittleFloat (pinmodel->eyeposition[i]);
	}


//
// load the skins
//
	pskintype = (daliasskintype_t *)&pinmodel[1];
	pskintype = Mod_LoadAllSkins (pheader->numskins, pskintype);

//
// load base s and t vertices
//
	pinstverts = (stvert_t *)pskintype;

	for (i=0 ; i<pheader->numverts ; i++)
	{
		stverts[i].onseam = LittleLong (pinstverts[i].onseam);
		stverts[i].s = LittleLong (pinstverts[i].s);
		stverts[i].t = LittleLong (pinstverts[i].t);
	}

//
// load triangle lists
//
	pintriangles = (dtriangle_t *)&pinstverts[pheader->numverts];

	for (i=0 ; i<pheader->numtris ; i++)
	{
		triangles[i].facesfront = LittleLong (pintriangles[i].facesfront);

		for (j=0 ; j<3 ; j++)
		{
			triangles[i].vertindex[j] =
					LittleLong (pintriangles[i].vertindex[j]);
		}
	}

//
// load the frames
//
	posenum = 0;
	pframetype = (daliasframetype_t *)&pintriangles[pheader->numtris];

	for (i=0 ; i<numframes ; i++)
	{
		aliasframetype_t	frametype;

		frametype = LittleLong (pframetype->type);

		if (frametype == ALIAS_SINGLE)
		{
			pframetype = (daliasframetype_t *)
					Mod_LoadAliasFrame (pframetype + 1, &pheader->frames[i]);
		}
		else
		{
			pframetype = (daliasframetype_t *)
					Mod_LoadAliasGroup (pframetype + 1, &pheader->frames[i]);
		}
	}

	pheader->numposes = posenum;

	mod->type = mod_alias;

// FIXME: do this right
	mod->mins[0] = mod->mins[1] = mod->mins[2] = -16;
	mod->maxs[0] = mod->maxs[1] = mod->maxs[2] = 16;

	// how far its frames reach from its origin: a body's past 20, a
	// nail's or a gib's within it (gl_liquidfx.c)
	mod->radius = 0;
	for (i=0 ; i<pheader->numframes ; i++)
	{
		vec3_t	fmins, fmaxs;
		float	r;

		for (j=0 ; j<3 ; j++)
		{
			fmins[j] = pheader->scale_origin[j] + pheader->scale[j] * pheader->frames[i].bboxmin.v[j];
			fmaxs[j] = pheader->scale_origin[j] + pheader->scale[j] * pheader->frames[i].bboxmax.v[j];
		}
		r = RadiusFromBounds (fmins, fmaxs);
		if (r > mod->radius)
			mod->radius = r;
	}

	if (!strncmp (mod->name, Q2_PLAIN, sizeof(Q2_PLAIN)-1))
		for (j=0 ; j<3 ; j++)
		{	// whole, whichever way it's turned: id's are larger than Quake's
			mod->mins[j] = -mod->radius;
			mod->maxs[j] = mod->radius;
		}

	//
	// build the draw lists
	//
	GL_MakeAliasModelDisplayLists (mod, pheader);

	//
	// keep the source mesh for ragdolls
	//
	{
		mtriangle_t	*tris;
		stvert_t	*st;
		trivertx_t	*verts;

		tris = Hunk_Alloc (pheader->numtris * sizeof(*tris));
		memcpy (tris, triangles, pheader->numtris * sizeof(*tris));
		pheader->srctris = (byte *)tris - (byte *)pheader;

		st = Hunk_Alloc (pheader->numverts * sizeof(*st));
		memcpy (st, stverts, pheader->numverts * sizeof(*st));
		pheader->srcstverts = (byte *)st - (byte *)pheader;

		verts = Hunk_Alloc (pheader->numposes * pheader->numverts * sizeof(*verts));
		for (i=0 ; i<pheader->numposes ; i++)
			memcpy (verts + i * pheader->numverts, poseverts[i], pheader->numverts * sizeof(*verts));
		pheader->srcverts = (byte *)verts - (byte *)pheader;
	}

//
// move the complete, relocatable alias model to the cache
//	
	end = Hunk_LowMark ();
	total = end - start;
	
	Cache_Alloc (&mod->cache, total, loadname);
	if (!mod->cache.data)
		return;
	memcpy (mod->cache.data, pheader, total);

	Hunk_FreeToLowMark (start);
}

//=============================================================================

/*
=================
Mod_LoadSpriteFrame
=================
*/
void * Mod_LoadSpriteFrame (void * pin, mspriteframe_t **ppframe, int framenum)
{
	dspriteframe_t		*pinframe;
	mspriteframe_t		*pspriteframe;
	int					i, width, height, size, origin[2];
	unsigned short		*ppixout;
	byte				*ppixin;
	char				name[MAX_QPATH + 12];

	pinframe = (dspriteframe_t *)pin;

	width = LittleLong (pinframe->width);
	height = LittleLong (pinframe->height);
	size = width * height;

	pspriteframe = Hunk_AllocName (sizeof (mspriteframe_t),loadname);

	Q_memset (pspriteframe, 0, sizeof (mspriteframe_t));

	*ppframe = pspriteframe;

	pspriteframe->width = width;
	pspriteframe->height = height;
	origin[0] = LittleLong (pinframe->origin[0]);
	origin[1] = LittleLong (pinframe->origin[1]);

	pspriteframe->up = origin[1];
	pspriteframe->down = origin[1] - height;
	pspriteframe->left = origin[0];
	pspriteframe->right = width + origin[0];

	snprintf (name, sizeof(name), "%s_%i", loadmodel->name, framenum);
	if (Q2_NAME (loadmodel->name))
		GL_SetTexturePalette (Quake2_Colors ());
	pspriteframe->gl_texturenum = GL_LoadMapTexture (name, width, height, (byte *)(pinframe + 1), true);
	if (Q2_NAME (loadmodel->name))
		GL_SetTexturePalette (NULL);

	return (void *)((byte *)pinframe + sizeof (dspriteframe_t) + size);
}


/*
=================
Mod_LoadSpriteGroup
=================
*/
void * Mod_LoadSpriteGroup (void * pin, mspriteframe_t **ppframe, int framenum)
{
	dspritegroup_t		*pingroup;
	mspritegroup_t		*pspritegroup;
	int					i, numframes;
	dspriteinterval_t	*pin_intervals;
	float				*poutintervals;
	void				*ptemp;

	pingroup = (dspritegroup_t *)pin;

	numframes = LittleLong (pingroup->numframes);

	pspritegroup = Hunk_AllocName (sizeof (mspritegroup_t) +
				(numframes - 1) * sizeof (pspritegroup->frames[0]), loadname);

	pspritegroup->numframes = numframes;

	*ppframe = (mspriteframe_t *)pspritegroup;

	pin_intervals = (dspriteinterval_t *)(pingroup + 1);

	poutintervals = Hunk_AllocName (numframes * sizeof (float), loadname);

	pspritegroup->intervals = poutintervals;

	for (i=0 ; i<numframes ; i++)
	{
		*poutintervals = LittleFloat (pin_intervals->interval);
		if (*poutintervals <= 0.0)
			Sys_Error ("Mod_LoadSpriteGroup: interval<=0");

		poutintervals++;
		pin_intervals++;
	}

	ptemp = (void *)pin_intervals;

	for (i=0 ; i<numframes ; i++)
	{
		ptemp = Mod_LoadSpriteFrame (ptemp, &pspritegroup->frames[i], framenum * 100 + i);
	}

	return ptemp;
}


/*
=================
Mod_LoadSpriteModel
=================
*/
void Mod_LoadSpriteModel (model_t *mod, void *buffer)
{
	int					i;
	int					version;
	dsprite_t			*pin;
	msprite_t			*psprite;
	int					numframes;
	int					size;
	dspriteframetype_t	*pframetype;
	
	pin = (dsprite_t *)buffer;

	version = LittleLong (pin->version);
	if (version != SPRITE_VERSION)
		Sys_Error ("%s has wrong version number "
				 "(%i should be %i)", mod->name, version, SPRITE_VERSION);

	numframes = LittleLong (pin->numframes);

	size = sizeof (msprite_t) +	(numframes - 1) * sizeof (psprite->frames);

	psprite = Hunk_AllocName (size, loadname);

	mod->cache.data = psprite;

	psprite->type = LittleLong (pin->type);
	psprite->maxwidth = LittleLong (pin->width);
	psprite->maxheight = LittleLong (pin->height);
	psprite->beamlength = LittleFloat (pin->beamlength);
	mod->synctype = LittleLong (pin->synctype);
	psprite->numframes = numframes;

	mod->mins[0] = mod->mins[1] = -psprite->maxwidth/2;
	mod->maxs[0] = mod->maxs[1] = psprite->maxwidth/2;
	mod->mins[2] = -psprite->maxheight/2;
	mod->maxs[2] = psprite->maxheight/2;
	
//
// load the frames
//
	if (numframes < 1)
		Sys_Error ("Mod_LoadSpriteModel: Invalid # of frames: %d\n", numframes);

	mod->numframes = numframes;

	pframetype = (dspriteframetype_t *)(pin + 1);

	for (i=0 ; i<numframes ; i++)
	{
		spriteframetype_t	frametype;

		frametype = LittleLong (pframetype->type);
		psprite->frames[i].type = frametype;

		if (frametype == SPR_SINGLE)
		{
			pframetype = (dspriteframetype_t *)
					Mod_LoadSpriteFrame (pframetype + 1,
										 &psprite->frames[i].frameptr, i);
		}
		else
		{
			pframetype = (dspriteframetype_t *)
					Mod_LoadSpriteGroup (pframetype + 1,
										 &psprite->frames[i].frameptr, i);
		}
	}

	mod->type = mod_sprite;
}

//=============================================================================

/*
================
Mod_Print
================
*/
void Mod_Print (void)
{
	int		i;
	model_t	*mod;

	Con_Printf ("Cached models:\n");
	for (i=0, mod=mod_known ; i < mod_numknown ; i++, mod++)
	{
		Con_Printf ("%8p : %s\n",mod->cache.data, mod->name);
	}
}



/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-01, 2026-12-03,
2026-12-09, 2026-12-13, 2026-12-15, 2026-12-16, 2026-12-17, 2026-12-18, 2026-12-20, 2026-12-27, 2026-12-28, 2026-12-29, 2026-12-30, 2027-01-01.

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
// disable data conversion warnings

#pragma warning(disable : 4244)     // MIPS
#pragma warning(disable : 4136)     // X86
#pragma warning(disable : 4051)     // ALPHA
  
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#ifdef __APPLE__
#include <SDL_opengl.h>
#include <OpenGL/glu.h>
#else
#include <GL/gl.h>
#include <GL/glu.h>
#include <GL/glext.h>	// Linux's gl.h brings this in itself; Windows' doesn't
#endif

#ifdef _WIN32
// windows.h makes these empty, a leftover from 16-bit pointers; Quake's
// code uses them as names
#undef near
#undef far
#endif

void GL_BeginRendering (int *x, int *y, int *width, int *height);
void GL_EndRendering (void);


#ifdef _WIN32
// Function prototypes for the Texture Object Extension routines
typedef GLboolean (APIENTRY *ARETEXRESFUNCPTR)(GLsizei, const GLuint *,
                    const GLboolean *);
typedef void (APIENTRY *BINDTEXFUNCPTR)(GLenum, GLuint);
typedef void (APIENTRY *DELTEXFUNCPTR)(GLsizei, const GLuint *);
typedef void (APIENTRY *GENTEXFUNCPTR)(GLsizei, GLuint *);
typedef GLboolean (APIENTRY *ISTEXFUNCPTR)(GLuint);
typedef void (APIENTRY *PRIORTEXFUNCPTR)(GLsizei, const GLuint *,
                    const GLclampf *);
typedef void (APIENTRY *TEXSUBIMAGEPTR)(int, int, int, int, int, int, int, int, void *);

extern	BINDTEXFUNCPTR bindTexFunc;
extern	DELTEXFUNCPTR delTexFunc;
extern	TEXSUBIMAGEPTR TexSubImage2DFunc;
#endif

extern	int texture_extension_number;
extern	int		texture_mode;

void R_SetFrustum (void);
extern	float	gldepthmin, gldepthmax;
#define R_NEAR_CLIP 4.0f
extern float r_farclip;

void GL_Upload32 (unsigned *data, int width, int height,  qboolean mipmap, qboolean alpha);
void GL_Upload8 (byte *data, int width, int height,  qboolean mipmap, qboolean alpha);
int GL_LoadTexture (const char *identifier, int width, int height, byte *data, qboolean mipmap, qboolean alpha);
int GL_LoadMapTexture (const char *identifier, int width, int height, byte *data, qboolean alpha);
int GL_LoadFenceTexture (const char *identifier, int width, int height, byte *data);	// a '{' texture: palette 255 a hole
void GL_BeginMapTextures (void);
void GL_SetTexturePalette (const byte *palette);	// for the textures loaded next; NULL for Quake's own
void GL_EndMapTextures (void);
void GL_FreeTextureCache (void);
int GL_LoadPicTexture (qpic_t *pic);
void GL_SubdivideSurface (msurface_t *fa);
void GL_MakeAliasModelDisplayLists (model_t *m, aliashdr_t *hdr);
qboolean VID_Is8bit (void);

// gl_enhance.c
extern cvar_t	r_enhanced, r_baked, r_contrast, r_maplights, r_glowlights, r_pixellight;
void E_Init (void);
void E_NewMap (void);
void E_Rebake (void);
void E_AnimateLight (void);
qboolean E_Active (void);
qboolean E_Bakes (void);	// it is, or will be with enhanced lighting on
float E_Contrast (void);	// how far the darks are deepened (r_contrast)
float E_Baked (void);		// how much of the map's own light stays (r_baked)
qboolean E_StylesChanged (msurface_t *surf);
void E_InvalidateLightmaps (void);
void E_BuildLightMap (msurface_t *surf, float *dest, int stride);
void E_AddDirect (msurface_t *surf, int k, float *dest, int stride);	// a live light's share of it (gl_shadow.c)
void E_LightPoint (msurface_t *surf, int ds, int dt, vec3_t out);
qboolean E_ModelLight (uintptr_t key, vec3_t p, float *cube);	// the light on each side of a cube there
void E_CubeAdd (float *cube, vec3_t d, float dist, vec3_t color);
qboolean R_ModelCube (uintptr_t key, vec3_t p, float *cube);	// ...with the dynamic lights (gl_rmain.c)
extern float	r_modelcube[18];	// R_AliasLighting's
extern qboolean	r_modelcubed;

// gl_lightgrid.c: models lit by a Quake III map's own grid
typedef struct
{
	vec3_t	ambient, directed;	// 1 is all of the model's own color
	vec3_t	towards;			// the way the directed comes from
	float	lamp;				// what 1 of the light of one of the map's lamps, of 255, is in these: 0 where their shadows don't fall
} gridlight_t;
qboolean R_GridLight (uintptr_t key, vec3_t p, gridlight_t *out);	// false for any other map
qboolean R_GridEnhanced (void);			// other games' models are lit by it too
void R_GridShade (const gridlight_t *light, const vec3_t n, vec3_t out, qboolean most);	// on a face turned n; most: 1 at most, as Quake III has it
extern gridlight_t	r_modelgrid;		// R_AliasLighting's
extern qboolean	r_modelgridded;

// gl_ragdoll.c
void Rag_Init (void);
void Rag_NewMap (void);
void Rag_PlayerAim (int entnum, const vec3_t dir);
qboolean Rag_LightningMuzzle (entity_t *ent, vec3_t point, vec3_t out);
void Rag_ProcessEvents (void);
struct q2gdeath_s;
struct q2ghit_s;
void Rag_Q2Death (const struct q2gdeath_s *d);	// from Quake II's own game (q2game.h)
void Rag_Q2Hit (const struct q2ghit_s *hit);
void Rag_Update (float dt);
int Rag_NumberOf (const entity_t *e);		// of one to be drawn, for these; 0 if it's none of the game's own
qboolean Rag_HidesEntity (int entnum);		// a ragdoll stands in for it, or it's eaten (R_PieceGone)
qboolean Rag_DeadStandsIn (int entnum);		// the same, but not a living rig
qboolean Rag_DrawnVerts (int entnum, model_t *model, vec3_t *out);
void R_DrawRagdolls (void);
void Rag_DrawEntity (int entnum);
void Rag_DrawQ3Later (int entnum);		// what's seen through of Quake III's living, on a rig (R_Q3DrawLater)
qboolean Rag_DrawShell (int entnum, float out);	// the outside of a living rig, that far out; false if it isn't on one
float R_EntityAlpha (entity_t *e);
void R_AliasLerp (entity_t *e, aliashdr_t *hdr, int *pose0, int *pose1, float *blend);
float R_AliasBlend (entity_t *e);
void R_DrawAliasCaster (entity_t *e);
void R_DrawBrushCaster (entity_t *e);
qboolean R_DrawWorldCaster (vec3_t origin, float radius, qboolean nosky);
qboolean R_DrawWorldRegion (vec3_t u, vec3_t v, float cu, float cv, float half);
void Rag_DrawCaster (int i);
qboolean Rag_CasterBounds (int i, vec3_t mins, vec3_t maxs, int *entnum);

// gl_enhance.c: the baked lights, for shadows
typedef struct
{
	vec3_t		origin, color;		// colour: linear, times intensity
	float		radius, exponent;	// falloff (1 - (d/r)^2)^exponent
	int			style;
	qboolean	spot;
	vec3_t		spotdir;
	float		cosouter, cosinner;
	qboolean	liquid;				// lava's or slime's glow, from just above it
} elightinfo_t;
float E_DiffuseDistance (float distance, float radius);
int E_NumLights (void);
qboolean E_SunInfo (vec3_t dir, vec3_t color);
void E_LightInfo (int i, elightinfo_t *out);
void E_CurrentLightColor (int i, vec3_t out);
typedef struct
{
	msurface_t	*surf;
	float		*share;		// per lightmap sample: the light's falloff where the bake saw it
} ereach_t;
int E_LightReach (int i, ereach_t **reach);
int E_SurfaceReach (msurface_t *surf, int **lights, int **styles);	// a world surface's lights, by the bake
qboolean E_SunShare (msurface_t *surf, float *out);
int E_BakeCount (void);
qboolean E_Visible (vec3_t start, vec3_t end);
void E_Signon (void);
void E_PendingBake (void);
void E_StopWork (void);
extern float	enh_stylescale[256];

// gl_enhance.c: for light bouncing from what moves (gl_bounce.c)
typedef struct
{
	vec3_t		point;		// where it struck
	vec3_t		normal;		// the face's, toward where the ray came from
	vec3_t		color;		// local material colour, linear
} ehit_t;
void E_BounceRays (float (**dirs)[3]);	// the bounce rays' ways (ENH_RAYS), in a face's frame: along its tangent, bitangent and normal
void E_SurfaceFrame (msurface_t *surf, vec3_t normal, vec3_t tangent, vec3_t bitangent);
void E_NormalFrame (vec3_t normal, vec3_t tangent, vec3_t bitangent);
int E_FacePolygon (msurface_t *surf, vec3_t *verts);	// up to 64
void E_FacePoints (msurface_t *surf, float *out);		// where each of its samples looks out from
int E_SurfaceOwner (msurface_t *surf);	// its submodel, 0 the world's
typedef struct
{
	vec3_t origin, angles, axis[3];
	qboolean rotated;
} brushpose_t;
brushpose_t *E_MoverAt (int submodel);	// valid until the next frame
void E_BrushPose (brushpose_t *pose, vec3_t origin, vec3_t angles);
void E_BrushLocal (brushpose_t *pose, vec3_t world, vec3_t local);
void E_BrushRotate (brushpose_t *pose, vec3_t v);
void E_BrushPoint (brushpose_t *pose, vec3_t local, vec3_t world);
qboolean E_TraceNow (vec3_t start, vec3_t end, ehit_t *hit);	// the face struck first, of the world or of them
int E_AirRay (vec3_t start, vec3_t end, vec3_t point, vec3_t color, float *light, qboolean *liquid);	// for the air (gl_atmosphere.c)
qboolean E_SkyAndSun (vec3_t sundir, vec3_t skycolor);
int E_MoversNear (vec3_t mins, vec3_t maxs);	// those in a box, for E_BlockedNow; how many
qboolean E_BlockedNow (vec3_t start, vec3_t end);	// by one of those

// gl_bounce.c
extern cvar_t	r_flashbounce;
void R_BounceInit (void);
void R_BounceNewMap (void);
void R_BounceFrame (void);
qboolean R_BounceAt (uintptr_t key, vec3_t p, vec3_t out);	// what a model there gets, on a map of Quake II's or III's
typedef struct
{
	float		*points;		// [width*height*3]: where each sample's rays left from, in its model
	float		*normals;		// [width*height*3], NULL where it's flat
	unsigned short	*seen;		// [width*height*ENH_RAYS]: how far each went before it struck something
	vec3_t		normal;
	int			width, height;	// 0 for one that isn't lit
	qboolean	aside;			// Quake III's that no passing light shows on: nothing bounces to it, but the map's own light can be worked out
	qboolean	list;			// a sample for each corner: all are worked out, none filled between others
	int			s, t;			// in its page of a Quake III map's light
	int			owner;			// its submodel, 0 the world's
	vec3_t		mid;			// its samples' middle, and how far the farthest is from it
	float		rad;
	float		*bounce;		// [width*height*3]: this frame's, NULL for none
} bounceface_t;
bounceface_t *R_BounceQuake3 (int surface);		// one with some this frame, or NULL

// gl_bouncemap.c: the same questions as E_'s, of a map that isn't baked
bounceface_t *R_BounceMap (int *num, qboolean finish);	// NULL till they're ready, unless it's to wait for them
void R_BounceStop (void);
typedef struct
{
	int			surface, corner;	// a Quake III map's, and where in its indexes the triangle starts
	float		part[3];		// how much of each of its corners
	vec3_t		color;			// what it gives back
	qboolean	sky, behind;
} mapstrike_t;
qboolean R_BounceMapStrikes (vec3_t start, vec3_t end, int owner, mapstrike_t *hit);
qboolean R_BounceMapStopped (vec3_t start, vec3_t end, int owner, const void **by);
qboolean R_BounceMapPlace (int index, float s, float t, vec3_t point, vec3_t normal);

// gl_quake3bake.c: enhanced lighting for Quake III's maps
extern cvar_t	r_bakedquake3, r_lamppulse;
void R_Quake3BakeFrame (void);
void R_Quake3BakeShow (const int *surfaces, int num);		// those about to be drawn, in the light they have now
void R_Quake3BakeStop (void);
qboolean R_Quake3BakeNow (const byte **light, const byte **covered, const byte **grid);
qboolean R_RelightStopping (void);		// native Quake III is leaving this map
void Mod_LoadQ3Water (model_t *mod, void *buffer);
void R_Quake3ShowLiquids (unsigned (*lightmap) (int page, float *scale));
void R_Quake3FreeWater (void);
void R_Quake3Undrawn (model_t *m);				// its surfaces as light has them, for a program that doesn't draw it
void R_Quake3BakeInfo (void);
void R_Quake3BakeLight (vec3_t p, int hidden, vec3_t ambient, vec3_t directed, vec3_t dir);	// 0 to 255 each
unsigned R_Quake3BakeChanges (void);
unsigned R_Quake3BakePulse (void);
qboolean R_Quake3BakePulsesAt (vec3_t p);
// gl_quake3.c: light to draw the map with, three bytes for each texel of its
// pages and then each corner, where covered isn't 0: how much of it, 0 for the map's own
// grid's what its models are lit by, in the same way
void R_Quake3SetLight (const byte *light, const byte *covered, const byte *grid, float much);
void R_Quake3PatchTo (void (*patch) (int surface, int page, int s, int t, int width, int height, const byte *light));
void R_Quake3BakeFollow (float swing, const int *surfaces, int num);
void R_Quake3BakeWater (float fade);
void R_Quake3BakeGridAt (vec3_t p, void (*patch) (int place, const byte *light));
void R_Quake3PatchLight (int surface, int s, int t, int width, int height, const byte *light);
// its lamps that blink or flicker: the light style of the first kind, past all of Quake's
#define	STYLE_PULSE		MAPLIGHT_PLAYED		// no light of a map's own has it (PutLamp)
#define	MAX_PULSES		8
int R_Quake3Pulses (void);
float R_Quake3Pulse (int index);
void R_BounceMoversNow (void);
brushpose_t *R_BounceMoverAt (int model);
int R_BounceMoversNear (vec3_t mins, vec3_t maxs);
qboolean R_BounceBlockedNow (vec3_t start, vec3_t end);
qboolean R_BounceBlocked (vec3_t start, vec3_t end);	// by anything
qboolean R_BounceTrace (vec3_t start, vec3_t end, ehit_t *hit);

// gl_shadow.c
void R_ShadowInit (void);
void R_ShadowNewMap (void);
void R_ShadowFrame (void);
void R_ShadowView (void);
void R_ShadowShares (vec3_t point, vec3_t light, float *share);
extern cvar_t	r_livelights, r_shadowsourceradius;
extern qboolean	r_livedirect;		// every map light drawn live this frame
qboolean R_ShadowLive (int light);	// one of them: one the bake keeps isn't
int R_ShadowLiveList (msurface_t *surf, int **list, byte **styles);	// a world surface's, as rows of their table: how many
int R_ShadowBrushLights (msurface_t *surf, vec3_t center, vec3_t normal, int *list, byte **styles);
int R_ShadowLiveDirect (msurface_t *surf, int **reach, byte **layer);	// the same, for their light in its bake
#define	LIVE_PER_SURFACE	32	// of them on a world surface, at most: the rest stay in its bake
#define	LIVE_STYLES			4	// the styles they're in on a world surface, likewise (the world shader's livescale holds four)
void R_BuildDirectMaps (void);		// their light in the bake, beside the lightmaps (gl_rsurf.c)
GLuint R_DirectTexture (int block);
qboolean GLSL_LiveReady (void);		// the world shaders that draw them were made (gl_shader.c)
void GLSL_SetLive (qboolean on, GLuint atlas, float *table, int rows, int size, int across);
int GLSL_LiveRows (void);			// rows the world shader's table of them holds
#define	LIVE_UNIT	(SHADOW_UNIT + SHADOW_SLOTS + 1)	// and the next: free with cube-map arrays, the moving things' array before
qboolean GLSL_LiveOn (void);		// drawn this frame

// the world's light worked out once a texel each frame (gl_texel.c)
extern cvar_t	r_texellight;
void R_TexelInit (void);
void R_TexelNewMap (void);
qboolean R_TexelFrame (msurface_t **surfs, int count, qboolean polys);	// the world surfaces about to be drawn, polys their buffer bound: true if any are lit so
qboolean R_TexelPlaced (msurface_t *s);	// this frame
qboolean R_TexelPlace (msurface_t *s, float *at);	// its place in the atlas, for the world shader: false for none
#define	TEXEL_UNIT	(LIVE_UNIT + 2)	// the atlas, free with cube-map arrays
qboolean GLSL_TexelReady (void);	// its shaders were made (gl_shader.c)
void GLSL_TexelMark (int stamp, int cap);
void GLSL_TexelSlot (int slot);
qboolean GLSL_TexelLight (int cap);
qboolean GLSL_TexelWorld (qboolean on, GLuint atlas);
int GLSL_SurfaceSlots (msurface_t *s);
qboolean GLSL_WorldLit (void);
qboolean GLSL_SameWorldLighting (msurface_t *a, msurface_t *b);
void R_GpuStampTexels (void);		// between the texels' passes and the world's (gl_rmain.c)
void GLSL_SetModelShadow (float *share);
typedef struct
{
	float	pos[4];			// where the sun's view looks from; w 1 when there's sun
	float	dir[3];			// toward the sun
	float	u[4], v[4];		// the map's axes; u.w 1/width, v.w its texels
	float	color[3];		// the sun's light, scaled and faded
	GLuint	statictex, dynamictex;
} glsunshadow_t;
#define	SUN_UNIT	(SHADOW_UNIT + 2 * SHADOW_SLOTS)
#ifdef __APPLE__
#define	FLASH_SLOTS	1		// fit the macOS legacy context's 16 samplers
#else
#define	FLASH_SLOTS	4		// dynamic lights drawn with shadows at once, at most
#endif
#define	FLASH_UNIT	(SUN_UNIT + 2)
typedef struct
{
	float	pos[4];			// origin, radius (0: none)
	float	minlight, strength;
	float	color[3];
	GLuint	tex;
} glflash_t;
extern float	*lightmaps;		// every block's (gl_rsurf.c), and the map's own light in color beside it
extern byte		*litmaps;
extern int	r_flashshadowmask;	// dynamic lights the world shader draws, not the lightmaps
void R_ShadowChooseFlashes (void);
// each shadow light's share of the bake, laid out as the lightmaps are
#define	LIGHTMAP_BLOCKS	1024	// lightmap textures, each LIGHTMAP_SIZE square; storage grows as a map takes them
#define	LIGHTMAP_SIZE	128
#define	LAYER_UNIT		(FLASH_UNIT + FLASH_SLOTS)	// and the next: four channels each
#define	SUNLAYER_UNIT	(LAYER_UNIT + (SHADOW_SLOTS + 3) / 4)	// the sun's share, likewise
#define	RELIEF_UNIT		(SUNLAYER_UNIT + 1)	// the relief beside the texture drawn (gl_relief.c)
#define	LIT_UNIT		(RELIEF_UNIT + 1)	// Quake's light in colour beside the lightmap, from a .lit (gl_rsurf.c)
#define	DIR_UNIT		(LIT_UNIT + 1)		// which way the bake's light comes from, beside the lightmap (gl_enhance.c)
GLuint E_BakeDirTexture (int block);
extern qboolean	lit_on;			// the map has a .lit, and its colour is built
extern cvar_t	r_lit;			// Quake's light drawn in the colour of the map's .lit
GLuint R_LitTexture (int block);
void R_LightPointTint (vec3_t tint);	// the colour R_LightPoint read, for models
extern vec3_t	shadetint;			// ...the alias model drawn's (gl_rmain.c)
void R_UploadLightmap (int block);
qboolean GLSL_LitUnit (void);	// enough texture units for it
GLuint R_ShadowLayer (int which, int block);
GLuint R_ShadowSunLayer (int block);
void R_DrawWorldSphere (vec3_t origin, float radius);

// gl_shadow.c: the dynamic lights with shadows, on any game's map
qboolean R_ForeignLit (void);			// enhanced lighting on a map of Quake II's or III's, which isn't baked
float R_ForeignScale (void);			// how bright those lights are on its surfaces, 1 as they came
GLuint R_FlashCube (int i, float *strength, float *size);	// cl_dlights[i]'s this frame, 0 for none
float R_ModelFlash (uintptr_t key, const dlight_t *dl, const vec3_t p);
float R_FlashSeen (const dlight_t *dl, const vec3_t p);		// 0 to 1: how much of it gets to a model at p
// how much of a light is seen from dir (dist long) off it, its cube's faces flsize across
#define	FLASH_SEEN \
	"float Seen (samplerCube c, vec3 dir, float dist)\n" \
	"{\n" \
	"	vec3 a = normalize (cross (dir, abs (dir.z) < 0.9 * dist ? vec3 (0.0, 0.0, 1.0) : vec3 (1.0, 0.0, 0.0)));\n" \
	"	vec3 b = normalize (cross (dir, a));\n" \
	"	float k = 1.2 * dist / flsize;\n" \
	"	vec4 d = vec4 (textureCube (c, dir + a * k).r, textureCube (c, dir - a * k).r,\n" \
	"		textureCube (c, dir + b * k).r, textureCube (c, dir - b * k).r);\n" \
	"	return dot (smoothstep (vec4 (-1.0), vec4 (1.0), d - (dist - 3.0 - 0.03 * dist)), vec4 (0.25));\n" \
	"}\n"
// ...and what it gives a face of a map that isn't baked, facing it by slope, far from it: 1 is all the face's own color
#define	FLASH_GIVES \
	"float Gives (float reach, float far, float slope)\n" \
	"{\n" \
	"	return min (max (reach - far, 0.0) / 128.0 * (0.4 + 0.6 * slope), 1.5);\n" \
	"}\n"
void R_AliasLighting (entity_t *e, vec3_t enhlight);
extern float	shadelight, *shadedots;
void Rag_KillCam (void);
qboolean Rag_KillCamOn (void);		// showing the body this frame

// gl_ragreview.c
void RagRev_Init (void);
void RagRev_MapLoading (void);
void RagRev_BeforePhysics (void);
void RagRev_ServerFrame (void);
void RagRev_View (void);
void RagRev_Move (usercmd_t *cmd);
qboolean RagRev_Key (int key, qboolean down);
qboolean RagRev_HidesHud (void);		// its camera has the whole screen
qboolean RagRev_Running (void);
void RagRev_Draw (void);

// gl_shader.c
void GLSL_Init (void);
qboolean GLSL_InitWater (void);
void GLSL_UseWorld (void);
qboolean GLSL_BrushFog (vec3_t mins, vec3_t maxs);
void GLSL_EndBrushFog (void);
void GLSL_UseAlias (vec3_t mins, vec3_t maxs);
void GLSL_SetModelWet (float amount, float line);
void GLSL_SetModelBurn (float amount, float line, int contents);
void GLSL_SetModelWounds (GLuint tex);
void GLSL_UseLitter (void);
void GLSL_SetModelLight (vec3_t light, float *cube, const gridlight_t *grid);
void GLSL_SetWorldTexture (const texture_t *texture);
void GLSL_SetFence (qboolean fence);
void GLSL_Disable (void);
// liquids: the scene behind on this unit (2D) and its depth on the next,
// beside the shadow cubes that are bound there as cube maps
#define	LIQUID_SCENE_UNIT	3		// past the static cubes' unit, which the liquid shader reads for glints
#define	LIQUID_LIGHT_UNIT	(LIQUID_SCENE_UNIT + 2)	// the light in the water (gl_waterlight.c)
#define	LIQUID_BLOOD_UNIT	(LIQUID_SCENE_UNIT + 3)	// the blood in it (gl_waterblood.c), and its grain on the next
#define	CAUSTIC_OPEN_UNIT	(LIQUID_BLOOD_UNIT + 2)	// where the water's open to the air, for the caustics (gl_liquid.c)
#define	AIR_UNIT			(CAUSTIC_OPEN_UNIT + 1)	// the walls' colour and the sky in the air, for the sun's shafts (gl_atmosphere.c), and how thick it is on the next
void GLSL_UseLiquid (float *viewport, float *depthrange, float time, vec3_t eye, qboolean under, vec3_t fog, float glints, float identityLight);
void GLSL_SetLiquid (float *murk, float *look, float *motion, float *body, float texvecs[2][4], float *box, float *paint, float *film, int contents);
void GLSL_SetWaterPixels (const float texel[2]);
typedef struct
{
	vec3_t	mean, detail;	// gain with the moving texture averaged or sampled
	float	pageScale;
	GLuint	page;
	float	axes[2][4];
} watermaterial_t;
const watermaterial_t *R_Quake3WaterMaterial (int face);
void GLSL_SetWaterMaterial (const watermaterial_t *m);
void GLSL_UseUnderwater (float *viewport, float *depthrange, float time, float *murk, float *tanhalf, float warp, float emerging,
	vec3_t eye, vec3_t forward, vec3_t right, vec3_t up, float identityLight);
void GLSL_SetWaterLight (float *from, float *per, int steps, float scatter);
void GLSL_BindWaterLight (GLuint tex);
void GLSL_SetWaterBlood (float *from, float *per, int steps, float *color, float thick);
void GLSL_BindWaterBlood (GLuint tex, GLuint grain);
void GLSL_BindLiquidScene (GLuint color, GLuint depth);
// teleporters showing where they lead (gl_teleport.c), drawn with the
// liquids; the place pictured as a cube map, beside the lightmaps' unit
#define	TELEPORT_UNIT	1
typedef struct
{
	GLuint	cube;			// the place pictured
	float	turn[9];		// from the way into the face to the way out of the place (by columns)
	float	middle[3];		// the face's middle, which the eye pictured stands for
	float	portal[4];		// how much shows, how much it's brightened, how far the ball around the eye reaches
} glteleview_t;
void GLSL_UseTeleporter (float time, vec3_t eye, qboolean under, vec3_t fog);
void GLSL_SetTeleporter (const glteleview_t *view, float density);
void GLSL_UsePicture (void);
qboolean GLSL_UseParticles (void);	// enhanced particles (gl_part.c)
void GLSL_SetPictureSurface (int width, int height, GLuint lit, qboolean fence);
void R_TeleportInit (void);
void R_TeleportNewMap (void);
extern cvar_t	r_teleportlayers;
void R_TeleportFrame (void);
const glteleview_t *R_TeleportView (msurface_t *s);
void R_DrawPicture (vec3_t eye);		// gl_rsurf.c: the world as its own light shows it
void R_CubeFace (int face, vec3_t origin);	// gl_shadow.c: the view down a cube map's face
// bodies of liquid moving (gl_liquidsim.c): what's drawn from one, for the
// liquid, caustics and world shaders, on this unit; its own passes read
// from these four, where only cube maps are bound otherwise
#define	SIM_UNIT				(DIR_UNIT + 1)
#define	SIM_PASS_UNIT			(SHADOW_UNIT + 4)
#define	SIM_SOURCES				16		// things disturbing a body in a step, at most
#define	SIM_SOURCES_STRING		"16"
#define	SIM_PRESSES				32		// things lying on a body, at most
#define	SIM_PRESSES_STRING		"32"
void GLSL_SetSim (const float *place, GLuint tex);
qboolean GLSL_SimReady (void);
void GLSL_UseSimStep (float texelx, float texely, float *rates, float wavek, int count, float *source, float *way);
void GLSL_UseSimShow (float texelx, float texely, float cell, float fall);
void GLSL_UseSimPress (int count, float *press);
void GLSL_UseCaustics (float time, float strength, qboolean cutaway, const float *openplace, GLuint opentex);
void GLSL_SetRim (float rim, const float *stain, qboolean water);
void GLSL_SetCaustics (float top, const float *body, const float *murk, const float *box);
#define	NO_WATERLINE	-100000.0f
void GLSL_SetWaterline (float z, const float *shore, const float *sim, GLuint simtex, const float *line);
void GLSL_SetSurface (msurface_t *s);
void GLSL_SetRelief (int texnum);

// relief from each world texture's own texels (gl_relief.c)
extern cvar_t	r_relief, r_reliefjoints, r_reliefround, r_wornedges;

// a world surface whose corners are worn round draws this in place of its
// polygon: triangles of points with their texture and lightmap places,
// normal and wear
#define	WORN_VERTEX	11		// xyz, texture st, lightmap st and wear, normal
typedef struct wornmesh_s
{
	int				numverts, numtris;
	float			*verts;		// WORN_VERTEX each
	unsigned short	*tris;		// three each
	int				firstrounding;	// from here on, its halves of its roundings and its shares of caps
	qboolean		recessed;	// the wall's mortar or seams are in the mesh
	int				firstindex;		// its triangles' place in the buffer they're all drawn from
	int				numpartners;
	msurface_t		**partners;		// the faces across its worn corners
	int				drawnframe;		// r_framecount it was last drawn whole
} wornmesh_t;
qboolean R_WornBegin (qboolean shaded);	// around drawing meshes: shaded for the world shader, else casters; true where the world's polygons are in the buffer bound too
int R_WorldPoints (float **verts, int *numverts, GLuint **tris, int *numindices);	// the world buffer's, which the worn corners' begins with; its generation, 0 for none
int R_BindWorldBuffer (void);			// for the world shader where there are no worn corners; its generation, 0 for none
int R_WorldBufferGen (void);
void R_DrawWornMesh (msurface_t *s, qboolean roundings);	// roundings: only its roundings
extern int	r_worngen;			// counts the meshes made or let go
qboolean R_WornRange (msurface_t *s, qboolean roundings, int *first, int *count);	// its place in the buffer, for drawing many at once
void R_WornEnd (void);
void R_ReliefInit (void);
void R_ReliefNewMap (void);
void R_ReliefFrame (void);
float R_SurfaceWaterline (msurface_t *s);
const float *R_SurfaceShore (msurface_t *s);
const float *R_SurfaceLine (msurface_t *s);
const float *R_SurfaceSim (msurface_t *s, GLuint *tex);
void R_AddLiquidEntitySurface (msurface_t *s);

// splashes and bubbles (gl_liquidfx.c)
void R_LiquidFxInit (void);
void R_LiquidFxNewMap (void);
void R_WaterLedge (vec3_t p);
void R_LiquidFxFrame (void);
void R_ModelWet (int entnum, qboolean gun);
// Keep the original leaf tag for transport, but treat a current as
// water for surface crossings, lighting, simulation and the view.
static inline int R_LiquidMedium (int c)
{
	return c <= CONTENTS_CURRENT_0 && c >= CONTENTS_CURRENT_DOWN ? CONTENTS_WATER : c;
}
qboolean R_MapCurrent (int contents, vec3_t flow);
void R_WaterCurrent (int contents, vec3_t flow);
void R_LocalCurrent (vec3_t pos, int contents, qboolean ambient, vec3_t flow);
#define WATER_BOUNCE_HEIGHT 224
#define WATER_CASTERS 4
int R_WaterCasters (float spheres[WATER_CASTERS][4]);
void R_LiquidFxDraw (qboolean inliquid, float *fog);
#define LIQUID_DRAW_RINGS 8
int R_LiquidFoamRings (vec3_t eye, float pos[LIQUID_DRAW_RINGS][4], float shape[LIQUID_DRAW_RINGS][4]);
// What Quake's own weapons do, which how they splash and what they leave on
// walls was made for: another game's are larger or smaller by what theirs do
#define	DAMAGE_PELLET	4.0f
#define	DAMAGE_BOLT		30.0f	// the lightning gun's, each time it strikes
#define	DAMAGE_SPIKE	9.0f	// a death knight's
#define	DAMAGE_BLAST	120.0f	// a rocket's and a grenade's
void R_LiquidShot (vec3_t start, vec3_t end, float damage, float times);	// times: by which a powerup has made it more
void R_LiquidShotHit (vec3_t hit, float damage);
float R_MissileDamage (model_t *m);		// another game's missile's; 0 for Quake's and what isn't one
entity_t *R_ShotFrom (vec3_t hit, vec3_t start);
qboolean R_LiquidQuakeBubble (int entnum, entity_t *ent);	// QuakeC's bubble: shown as the liquids' own, its sprite left out
qboolean R_WaterRocketTrail (vec3_t start, vec3_t end);
void R_LiquidBeam (int ent, vec3_t start, vec3_t end, qboolean lightning, float damage, float times);
void R_WaterBolt (vec3_t p);
void R_LiquidExplosion (vec3_t org, float energy, qboolean shock);	// energy: against a rocket's of Quake's
qboolean R_WaterBlastAt (vec3_t at, vec3_t origin);
qboolean R_WaterPressure (vec3_t pos, vec3_t velocity, float dt, float response);
void R_WaterGibBubbles (vec3_t pos);
void R_SubmergedWake (vec3_t pos, vec3_t velocity, float top, float size, float dt);
void R_WaterBlastParticles (vec3_t org, float energy);
qboolean R_LiquidSound (int entnum, int channel, sfx_t *sfx);	// the server's splash, made here instead
qboolean R_LiquidBlood (vec3_t org, vec3_t dir, int color, int count);
enum {ENTER_QUIET, ENTER_BODY, ENTER_PIECE};		// how a part going into a liquid sounds
void R_LiquidEnter (vec3_t org, int contents, float speed, float size, int heard);
void R_LiquidRipple (vec3_t a, vec3_t b, float speed, float size);	// a nail or shell going in
void R_LiquidEating (vec3_t org, int contents, float amount, float size, float frametime);
float R_PieceEaten (int entnum, float *line, int *contents);	// a gib or head lava or slime is eating
qboolean R_PieceGone (int entnum);		// ...all of it
void R_LiquidFxSurface (msurface_t *s, qboolean lava);
float R_LiquidTop (vec3_t p);

// what a fight leaves on the world: weapons' marks and blood (gl_marks.c),
// a layer the world shader reads on this unit
#define	MARK_UNIT	(SIM_UNIT + 1)
enum {MARK_HOLE, MARK_PIT, MARK_BIGPIT, MARK_ACID, MARK_BURN, MARK_SCORCH, MARK_TAR, MARK_PUBLIC};
extern cvar_t	r_marks, r_blood;

// the Quad's and the Pentagram's colours (gl_rlight.c)
extern cvar_t	r_poweruphue;
void R_ClearPowerups (void);
void R_PowerupSound (int ent, sfx_t *sfx);
void R_PowerupLights (int num, entity_t *ent);
qboolean R_HasQuad (int num);
qboolean R_QuadShot (int num, entity_t *ent);
void R_NoteBlast (vec3_t org, float damage);		// a server run here says what a blast does
float R_BlastEnergy (vec3_t org);				// against a rocket's of Quake's

// lightning lighting the room, your own beam on your aim, and others'
// from their guns (gl_rlight.c)
extern cvar_t	r_weaponfx;
qboolean R_UpWeapons (void);
// gl_upfx.c: upQuake's, by uplook_t (upfx.h)
void R_UpBlast (int look, vec3_t at, float size);
void R_UpImpact (int look, vec3_t at, float *away, float size);	// away NULL: whatever wall's near
void R_UpTrail (int look, vec3_t from, vec3_t to, float size);
void R_UpBeam (int look, int key, vec3_t from, vec3_t to);
void R_UpRail (int look, vec3_t from, vec3_t to);
void R_UpFlash (int look, int ent, const float *at, const float *way, float size);
void R_UpGun (int num, entity_t *ent);		// one of the players has fired: Quake's, and Quake II's by its rules
void R_UpAway (vec3_t at, vec3_t out);		// which way is off what's about it
void R_UpNewMap (void);
void R_UpFrame (void);
void R_DrawUpEffects (int side);				// an upside_t (upfx.h)
qboolean R_UpSide (int side, vec3_t at);		// whether what's there is for that pass
extern cvar_t	r_beamlight, r_beamreach, r_beampulse, cl_beamfollow;
void R_BeamFollow (beam_t *b);
void R_BeamFrom (beam_t *b);
void R_BeamLights (beam_t *b, int n);

// gl_held.c
extern cvar_t r_heldweapons, r_heldweaponlift;
extern byte *gl_aliasskip;
void GL_DrawAliasFrame (aliashdr_t *paliashdr, int pose0, int pose1, float blend);	// gl_rmain.c
void R_HeldInit (void);
void R_ClearHeld (void);
void R_HeldSound (int ent, sfx_t *sfx);
void R_HeldTrack (int num, entity_t *e);
int R_HeldWeapon (entity_t *e);
qboolean R_HeldBegin (entity_t *e, aliashdr_t *hdr, int pose0, int pose1, float blend);
void R_HeldDraw (aliashdr_t *hdr, qboolean caster);
qboolean R_ViewFlashAt (vec3_t out);
qboolean R_HeldMuzzle (entity_t *e, vec3_t out);
#define	HP_BODY		0		// what each vertex of a model holding weapons is
#define	HP_GUN		1
#define	HP_AXE		2
#define	HP_FLASH	3
const byte *R_HeldParts (model_t *m);
byte *R_HeldFlashOff (model_t *m, int pose0, int pose1);
qboolean R_HeldPlace (model_t *model, int weapon, vec3_t *verts, float out[3][4]);
qboolean R_HeldLiving (model_t *model, int weapon, int pose, vec3_t *verts, float place[3][4],
	vec3_t flashmove, qboolean *flash);
void R_HeldBox (int weapon, float place[3][4], vec3_t center, float rot[3][3], vec3_t half);
void R_HeldDrawPlaced (int weapon, float place[3][4], float light, vec3_t tint, qboolean caster);
qboolean R_TraceSolid (vec3_t a, vec3_t b, trace_t *out);	// gl_litter.c
msurface_t *R_FaceOnLine (vec3_t start, vec3_t end);	// gl_litter.c
void R_MarksInit (void);
void R_MarksNewMap (void);
void R_MarksFrame (void);
// wounds on bodies' skins (gl_wounds.c), on unit 1 for the model shader
extern cvar_t	r_wounds, r_bloodshade;
typedef enum {WOUND_PELLET, WOUND_NAIL, WOUND_CUT, WOUND_BURN, WOUND_SCORCH, WOUND_BRUISE, WOUND_BLOOD} woundkind_t;
int R_WoundsBody (int handle, model_t *model, int owner, vec3_t (*corners)[3], byte *shown,
	vec3_t start, vec3_t end, vec3_t hint, woundkind_t kind, float damage);
void R_WoundsInit (void);
void R_WoundsNewMap (void);
void R_WoundsFrame (void);
void R_WoundsHook (prhook_t hook);
void R_PowerupHook (prhook_t hook);
void R_WoundsTrace (float *start, float *end, edict_t *hit);
int R_WoundsTake (int entnum, model_t *model);
void R_WoundsDrop (int handle);
int R_WoundsOf (int entnum, model_t *model);
void R_WoundsBind (int handle);
qboolean R_WoundsBlood (vec3_t org, vec3_t dir, int count);
void Rag_Carried (model_t *model, byte *out);	// gl_ragdoll.c
qboolean R_SurfaceMarks (msurface_t *s, float *at);
void R_MarkShot (vec3_t sent, int kind, float power);	// power: its damage against that of Quake's own that leaves one
void R_MarkTrace (vec3_t start, vec3_t end, float times);	// a pellet's or the axe's trace that struck a wall
void R_MarkBlast (vec3_t org, int kind, float power);
void R_DrawSheets (int model);		// what's marked of a Quake III map, or of one of its movers
void R_MarkBeam (int ent, vec3_t start, vec3_t end, model_t *model);
void R_MarkBlood (vec3_t org, vec3_t dir, int count);
void R_MarkBloodTrail (vec3_t start, vec3_t end, qboolean slight);
void R_MarkGib (int entnum, entity_t *ent);
void R_MarkKnock (vec3_t org, vec3_t vel, float reach);
void R_WashBlood (vec3_t from, vec3_t to);
void R_MarkPool (vec3_t org, float size, float depth);
void R_MarkSpatter (vec3_t surface, int contents, float size, float *color);

// gl_litter.c
void R_LitterInit (void);
void R_LitterNewMap (void);
void R_LitterFrame (void);
void R_DrawLitter (void);
void R_LitterRocket (vec3_t from, vec3_t to);
void R_LitterStep (vec3_t foot, float base, qboolean heavy);
void R_LitterLanding (vec3_t pos, float bottom);
void R_LitterBlast (vec3_t pos, qboolean quad);
void R_LitterNail (vec3_t pos, qboolean super);
void R_LitterShells (int ent, const float *origin, const float *angles, qboolean casing, int shells);	// of Quake II's and III's guns

// each body of liquid moving as a whole (gl_liquidsim.c)
void R_LiquidSimInit (void);
void R_LiquidSimNewMap (int numbodies, const int *surfbody, int numsurf, const int *bodykinds, const byte *surfhang);
void R_LiquidSimFrame (void);
const float *R_LiquidSimPlace (int body, GLuint *tex);
int R_LiquidSimMesh (int surf, float **verts);
void R_LiquidDisturb (vec3_t org, float height, float size, float time);
void R_LiquidPush (vec3_t org, vec3_t vel, float size, float depth, float frametime);
float R_LiquidWaveOffset (vec3_t surface);
void R_LiquidPlayerHull (const float *feet, float head, float width, float vz, int index);
void R_LiquidPress (vec3_t org, float volume, float size, int key);

// liquids seen through, with waves, and the view from inside them (gl_liquid.c)
float R_CausticStrength (void);
extern cvar_t *const r_liquidsettings[];
extern cvar_t	r_liquids, r_caustics, r_waterpixels, r_waterwaves, r_wetrim, r_shorefoam;
extern msurface_t	*waterchain;	// the world's liquid surfaces in view (gl_rsurf.c)
void R_LiquidsInit (void);
void R_LiquidsNewMap (qboolean wateronly);
GLuint R_LavaCover (vec3_t from, vec3_t per);
void R_DrawLiquids (float identityLight);
void R_DrawWaterExit (int frame);
void R_DrawTranslucentBrushLiquids (void);
void R_DrawCaustics (void);
qboolean R_CutawayModel (vec3_t mins, vec3_t maxs, float *murk, const float **box, float *top);
int R_LiquidEye (float *murk, float *surface);	// 0 in the air, 1 in water, 2 in slime or lava

// gl_waterlight.c
void R_WaterLightInit (void);
void R_WaterLightGL (void);
void R_WaterLightNewMap (void);
void R_WaterLightStop (void);
qboolean R_WaterLightBake (void);
qboolean R_WaterLightFrame (void);
const float *R_WaterLightAt (const vec3_t p);
GLuint R_WaterLightField (float *from, float *per, float *scatter);
// Rendering budgets only. Gameplay and CPU wave queries use the same
// inputs at every quality level.
enum {WATER_LOW, WATER_MEDIUM, WATER_HIGH, WATER_ULTRA};
extern cvar_t r_waterquality;
static inline int R_WaterQuality (void)
{
	float v = r_waterquality.value;
	return v <= 0.5f ? WATER_LOW : v <= 1.5f ? WATER_MEDIUM : v <= 2.5f ? WATER_HIGH : WATER_ULTRA;
}

static inline int R_WaterLightSteps (void)
{
	static const int samples[] = {0, 6, 12, 20};
	return samples[R_WaterQuality ()];
}

// Maximum sunlight samples above and below the surface respectively.
static inline int R_WaterShaftSteps (qboolean submerged)
{
	static const int samples[][2] = {{4, 6}, {8, 10}, {12, 16}, {16, 20}};
	return samples[R_WaterQuality ()][submerged != 0];
}

// gl_waterblood.c
extern cvar_t	r_waterblood;
void R_WaterBloodInit (void);
void R_WaterBloodNewMap (void);
void R_WaterBloodBlast (vec3_t org, float energy);
void R_WaterBloodFrame (void);
GLuint R_WaterBloodField (float *from, float *per, float *thick);
void R_WaterBloodColor (float light, float *color);
float R_WaterBloodDensity (vec3_t p);
GLuint R_WaterBloodGrain (void);
qboolean R_WaterBloodShed (vec3_t p, float amount);
qboolean R_WaterBloodBurst (vec3_t org, float amount);
void R_WaterBloodWound (vec3_t org, int count);
void R_WaterBloodInjury (vec3_t org, float damage);
void R_WaterBloodSlime (vec3_t feet, vec3_t center, float damage);
void R_WaterBloodSound (sfx_t *sfx, vec3_t org);
qboolean R_WaterBloodTakesTrail (vec3_t end);
void R_WaterBloodBody (vec3_t pos, float top, int contents, float share, float dt, float age, int piece, float *wettime);
void R_WaterBloodGone (vec3_t *pos, int numpos, int first, int count);
void R_WaterBloodParting (vec3_t pos);
qboolean R_LiquidBloodWisp (vec3_t org, float size);	// gl_liquidfx.c
#define	WATERBLOOD_STEPS	40		// along each view ray through the water, at most

// the map's lights drawn with shadows, and the moving things' (gl_shadow.c)
#ifdef __APPLE__
#define	SHADOW_SLOTS	2		// map lights with shadows in the legacy context
#else
#define	SHADOW_SLOTS	8		// map lights drawn with shadows at once
#endif
#define	SHADOW_UNIT		2		// first texture unit of their cubes
typedef struct
{
	float	pos[4];			// origin, radius (0: none)
	float	color[4];		// linear colour, times intensity, style and fade; falloff exponent
	float	spot[4];		// direction, cos outer (-2: not a spot)
	float	inner;			// cos inner
	float	moving;			// 1: something's in its cube of moving things
	float	cover;			// shadow as an opaque brush reaches the source
	GLuint	statictex, dynamictex;	// in cube-map arrays, the arrays, the same for every slot
	float	layer;			// ...and where in the static one its cube is (the moving things' is the slot's)
} glshadowslot_t;
extern qboolean	gl_cubearrays;		// the lights' cubes are in cube-map arrays (gl_shader.c)
void GLSL_UseShadowDistance (qboolean along);
void GLSL_SetShadowCutout (qboolean fence, float alpha);
void GLSL_BindShadowMask (int texnum);
qboolean R_ShadowSunNow (glsunshadow_t *sun, float *viewinverse, qboolean warmup);
void GLSL_UseShafts (float *viewport, float *depthrange, float *tanhalf, float *viewinverse, float *lastview, glsunshadow_t *sun,
	float density, float frame, float waterabove, float waterunder, float *water, float *watermurk);

// fog, when a map asks for it (gl_fog.c)
extern cvar_t	r_fog, r_skyfog;
void Fog_Init (void);
void Fog_NewMap (void);
void Fog_Message (float density, float red, float green, float blue, float time);
void Fog_Frame (void);
void Fog_EndFrame (void);
void Fog_SkyBegin (void);
void Fog_SkyEnd (void);
void Fog_Sky (msurface_t *fa);

// gl_rmain.c: see-through entities
extern float r_entalpha;
void R_EntityAlphaBlend (void);
void R_DrawTranslucentEntities (void);

// gl_warp.c: skyboxes
qboolean Sky_BoxLight (vec3_t color);
void R_ShutdownLightmapWorkers (void);
qboolean Sky_DrawBox (msurface_t *fa);

// sunlight in the air (gl_atmosphere.c)
extern cvar_t	r_sunshafts, r_shaftcolor, r_shaftsky;
void R_AtmosphereInit (void);
void R_AtmosphereNewMap (void);
void GLSL_UseSpread (float *viewport, float *depthrange);
void GLSL_SetAir (GLuint tex, GLuint thick, const float *from, const float *per, float color, const float *skyglow);
void R_DrawAtmosphere (void);
qboolean R_AtmosphereBeforeWater (void);

// mist over pools (gl_mist.c)
extern cvar_t	r_poolmist;
void R_MistInit (void);
void R_MistNewMap (void);
void R_DrawMist (void);

// gl_portal.c: Quake III's mirrors and portals
extern cvar_t	r_reflections;
extern qboolean	r_portalview;
void R_PortalInit (void);
void R_PortalNewMap (void);
void R_PortalFrame (void);
GLuint R_PortalPicture (int surface, float *matrix);

// gl_flare.c: the glow round lamps
void R_FlaresInit (void);
void R_FlaresClear (void);
void R_FlaresNewMap (void);
void R_AddFlare (vec3_t origin, vec3_t dir, vec3_t color, float area, int style);
void R_DrawFlares (void);
void R_DrawExhaust (const vec3_t at);
void GLSL_UseMist (float *viewport, float *depthrange, float time, vec3_t eye, vec3_t forward, float amount);
void GLSL_SetMist (vec3_t mins, vec3_t maxs, vec3_t color);
void R_DrawBoxInside (vec3_t mins, vec3_t maxs);	// its sides that face away from the eye

// the fog of Quake III's maps (gl_fogvol.c)
extern cvar_t	r_fogvolumes;
void R_FogVolumesInit (void);
void R_FogVolumesNewMap (void);
void R_DrawFogVolumes (void);
const q3fog_t *R_FogVolumeAt (const vec3_t p);
qboolean R_FogVolumeRound (const vec3_t p);
const q3fog_t *R_FogVolume (int i);
float R_FogVolumeLeft (const q3fog_t *fog, const vec3_t p);
qboolean R_FogVolumeTint (const vec3_t p, const byte *in, byte out[3]);
void GLSL_UseFogVolumes (float *viewport, float *depthrange, const vec3_t eye, const vec3_t forward);
void GLSL_SetFogVolume (const q3fog_t *fog);
int R_LiquidPool (msurface_t *s, int *contents);	// gl_liquid.c: the body of water or slime this is the top of, or -1
// Quake II's and III's maps: what moves takes the light of the map's lamps and
// sun off the surfaces behind it, over what's been drawn of them
int R_ShadowLampMask (const vec3_t mid, float reach);	// a bit for each slot whose shadows can fall there, and the sun's: 1<<SHADOW_SLOTS
void R_ShadeQuake2 (msurface_t **surfs, int num, entity_t *e);
void GLSL_SetLamps (float *viewinverse, float facesize, glshadowslot_t *slots, glsunshadow_t *sun);	// after GLSL_SetShadows, whose units they're on
qboolean GLSL_BeginLamps (float shown);		// false when there's nothing to take off; shown: of the light drawn, what 255 is
void GLSL_LampShown (float shown);
void GLSL_LampSurface (int mask, qboolean grey);	// the light it's drawn with is on unit 0 and in its color; grey: in the first's alpha
void GLSL_LampGrid (GLuint tex, const float *from, const float *step, const int *size);	// likewise: Quake III's surfaces', the light from all round by place, its alpha 0 in walls
void GLSL_LampModel (const float *ambient);	// before the first: they're a model's, and in its light this is from all round
void GLSL_EndLamps (void);
qboolean GLSL_BeginSheets (GLuint marks);		// marks over a Quake III map
void GLSL_SheetPass (int glowing);
void GLSL_Sheet (const float *at);
void GLSL_EndSheets (void);
int GLSL_LampSurfaceMask (msurface_t *s, entity_t *e);
void GLSL_SetShadows (float *viewinverse, vec3_t campos, float facesize, glshadowslot_t *slots, glsunshadow_t *sun,
	glflash_t *flashes, float flashsize, float flashscale);

// the view's brightness, the classic look's and the enhanced one's apart (gl_shader.c)
extern cvar_t	r_classicgamma;
float GL_Gamma (void);
void GLSL_DrawContacts (void);
void GLSL_DrawGamma (void);

// set while uploading world textures and model skins: alpha becomes a
// fullbright mask (0 for palette 224-255) that the shaders read
extern qboolean gl_fullbright_mask;
void GL_Upload8_EXT (byte *data, int width, int height,  qboolean mipmap, qboolean alpha);
void GL_Set2D (void);
void GL_BuildLightmaps (void);

// gl_warp.c
void EmitWaterPolys (msurface_t *fa);
void EmitSkyPolys (msurface_t *fa);
void EmitBothSkyLayers (msurface_t *fa);
void R_DrawSkyChain (msurface_t *s);

// gl_rmain.c / gl_rsurf.c / gl_rlight.c / gl_refrag.c
qboolean R_CullBox (vec3_t mins, vec3_t maxs);
void R_RotateForEntity (entity_t *e);
void R_DrawWorld (void);
void R_DrawWaterSurfaces (void);
void R_DrawGlass (void);
void R_DrawBrushModel (entity_t *e);
void R_RenderBrushPoly (msurface_t *fa);
void R_AnimateLight (void);
void R_DlightOrigin (int index, vec3_t origin);
void R_MarkLights (dlight_t *light, int bit, mnode_t *node);
void R_RenderDlights (void);
int R_LightPoint (vec3_t p);

// gl_quake3.c
void R_Quake3NewMap (void);
void R_Quake3Forget (void);
qboolean R_Quake3World (void);		// whether the map's one of Quake III's
void R_Quake3DrawWorld (void);
void R_Quake3DrawMover (entity_t *e);
void R_Quake3CastWorld (vec3_t origin, float radius);	// what's solid of it near there, for a light's shadows
void R_Quake3CastMover (entity_t *e);
void R_Quake3SkyLeafs (byte *leafs);		// marks those with sky, by their number
void R_Quake3DrawLater (void);
qboolean R_Quake3SkyAndSun (vec3_t sundir, vec3_t skycolor);	// as E_SkyAndSun
qboolean R_Quake3LiquidColor (const vec3_t p, vec3_t color);	// what the liquid there is painted, on average, 0 to 1
// how gl_liquid.c draws water or slime of one of its shaders
typedef struct
{
	vec3_t		murk;			// its color where nothing's seen through it, 0 to 1
	vec3_t		through, detail;	// multiplier from all layers, and from all but the moving one
	vec3_t		film;			// scales the source image to the material's colour
	qboolean	thick;			// not seen through, however shallow
} q3liquidlook_t;
qboolean R_Quake3LiquidLook (const texture_t *t, q3liquidlook_t *look);
qboolean R_Quake3Solid (int surface);		// one of the world's that's drawn over whatever's behind it
int R_Quake3Stops (int shader, vec3_t color);	// light: 1, and the color it gives back; -1 for sky; 0 lets it through
qboolean R_Quake3Painted (int shader);			// whether a passing light shows on it
int R_Quake3Light (vec3_t p, vec3_t tint);
int R_LightPointBox (vec3_t mins, vec3_t maxs);	// for what lies on something: the floor nearest its underside
void R_StoreEfrags (efrag_t **ppefrag);

// r_part.c
void R_InitParticles (void);
void R_ClearParticles (void);
void R_DrawParticles (void);
int GL_FindTexture (char *identifier);

typedef struct
{
	float	x, y, z;
	float	s, t;
	float	r, g, b;
} glvert_t;

extern glvert_t glv;

extern	int glx, gly, glwidth, glheight;

#ifdef _WIN32
extern	PROC glArrayElementEXT;
extern	PROC glColorPointerEXT;
extern	PROC glTexturePointerEXT;
extern	PROC glVertexPointerEXT;
#endif

// r_local.h -- private refresh defs

#define ALIAS_BASE_SIZE_RATIO		(1.0 / 11.0)
					// normalizing factor so player model works out to about
					//  1 pixel per triangle
#define	MAX_LBM_HEIGHT		480

#define TILE_SIZE		128		// size of textures generated by R_GenTiledSurf

#define SKYSHIFT		7
#define	SKYSIZE			(1 << SKYSHIFT)
#define SKYMASK			(SKYSIZE - 1)

#define BACKFACE_EPSILON	0.01


void R_TimeRefresh_f (void);
void R_ReadPointFile_f (void);
texture_t *R_TextureAnimation (texture_t *base);

typedef struct surfcache_s
{
	struct surfcache_s	*next;
	struct surfcache_s 	**owner;		// NULL is an empty chunk of memory
	int					lightadj[MAXLIGHTMAPS]; // checked for strobe flush
	int					dlight;
	int					size;		// including header
	unsigned			width;
	unsigned			height;		// DEBUG only needed for debug
	float				mipscale;
	struct texture_s	*texture;	// checked for animating textures
	byte				data[4];	// width*height elements
} surfcache_t;


typedef struct
{
	pixel_t		*surfdat;	// destination for generated surface
	int			rowbytes;	// destination logical width in bytes
	msurface_t	*surf;		// description for surface to generate
	fixed8_t	lightadj[MAXLIGHTMAPS];
							// adjust for lightmap levels for dynamic lighting
	texture_t	*texture;	// corrected for animating textures
	int			surfmip;	// mipmapped ratio of surface texels / world pixels
	int			surfwidth;	// in mipmapped texels
	int			surfheight;	// in mipmapped texels
} drawsurf_t;


typedef enum {
	pt_static, pt_grav, pt_slowgrav, pt_fire, pt_explode, pt_explode2, pt_blob, pt_blob2,
	pt_blooddrop,		// blood falling to the floor, which marks where it lands (gl_marks.c)
	pt_bloodtrace,		// the same, a shot's, thrown on the way it went: unseen but with r_particles
	pt_waterbubble, pt_watergrit, pt_waterspray
} ptype_t;

// how an enhanced particle moves and shows (gl_part.c); ps_quake is
// Quake's own way, as every particle is with r_particles 0
typedef enum {
	ps_quake,
	ps_mist,		// a hit's puff of blood: hangs a moment and thins out
	ps_drop,		// a drop of blood: falls, darkening, and marks where it lands
	ps_trail,		// blood left behind a gib: sinks and thins out
	ps_dust,		// a shot's puff off a wall: blown out of it, hangs and thins out
	ps_chip,		// a chip off a wall: thrown out, falls and bounces
	ps_spark,		// a spark: thrown, falls and bounces, glowing
	ps_ember,		// a spark off a weld: as one, cooling from white-hot as it flies
	ps_count
} pstyle_t;

// !!! if this is changed, it must be changed in d_ifacea.h too !!!
typedef struct particle_s
{
// driver-usable fields
	vec3_t		org;
	float		color;
// drivers never touch the following fields
	struct particle_s	*next;
	vec3_t		vel;
	float		ramp;
	float		die;
	ptype_t		type;
// enhanced particles (gl_part.c), all 0 when it's made
	float		life;		// how long it had to last when first drawn
	byte		style;		// pstyle_t
	byte		shade;		// the colormap row it's lit by, plus one; 0: its own colour
	short		waterline;	// bubble or spray lighting reference, in world units
} particle_t;

// enhanced particles (gl_part.c)
extern cvar_t	r_particles;
void R_PartInit (void);
qboolean R_PartEnhanced (void);			// r_particles is on
void R_MoveWaterParticle (particle_t *p, float dt);
void R_WaterParticleColor (particle_t *p, byte *rgb);
particle_t *R_PartNew (void);			// one taken from the free ones, its fields 0; NULL if none
void R_PartFreed (particle_t *p);		// one given back: its enhanced fields 0 again
void R_PartLight (particle_t *p, int light);	// lit by the colormap row light (R_PartRow)
int R_PartRow (vec3_t org);				// the colormap row what's at org is lit by there
qboolean R_PartBegin (void);			// before drawing them: false to draw them as GLQuake did
void R_PartDraw (particle_t *p);
void R_PartEnd (void);
void R_PartMove (particle_t *p, vec3_t from, float frametime);	// an enhanced one moved from from
qboolean R_PartPuff (vec3_t org, int color, int count);	// a shot's puff off a wall, made the enhanced way
float R_AirLight (vec3_t p);			// gl_liquidfx.c

// blood that falls and marks where it lands (gl_marks.c)
int R_BloodFalling (void);
void R_BloodFall (particle_t *p, int *falling);
qboolean R_BloodLands (vec3_t from, vec3_t to);
qboolean R_BloodShot (vec3_t org, int count, vec3_t drift, qboolean *quad);
void R_BloodLoose (vec3_t org, vec3_t dir, int count);		// blood whose way isn't told: along QuakeC's dir
void R_BloodBlastAt (vec3_t org, qboolean quad);			// TE_EXPLOSION in a game only watched
void R_BloodBeam (vec3_t org, int count);				// the lightning's hit on a body (colour 225)
void R_BloodHook (prhook_t hook);
void R_SkinBlood (vec3_t org, vec3_t facing, vec3_t dir, int count);	// r_part.c


//====================================================


extern	entity_t	r_worldentity;
extern	qboolean	r_cache_thrash;		// compatability
extern	vec3_t		modelorg, r_entorigin;
extern	entity_t	*currententity;
extern	int			r_visframecount;	// ??? what difs?
extern	int			r_framecount;
extern	mplane_t	frustum[4];
extern	int		c_brush_polys, c_alias_polys;


//
// view origin
//
extern	vec3_t	vup;
extern	vec3_t	vpn;
extern	vec3_t	vright;
extern	vec3_t	r_origin;

//
// screen size info
//
extern	refdef_t	r_refdef;
extern	mleaf_t		*r_viewleaf, *r_oldviewleaf;
extern	int			r_viewcontents;	// the eye's medium can differ from the visibility leaf
extern	texture_t	*r_notexture_mip;
extern	int		d_lightstylevalue[256];	// 8.8 fraction of base light value

extern	qboolean	envmap;
extern	int	currenttexture;
extern	int	cnttextures[2];
extern	int	particletexture;
extern	int	playertextures;

extern	int	skytexturenum;		// index in cl.loadmodel, not gl texture object

extern	cvar_t	r_norefresh;
extern	cvar_t	r_gputime;
extern	cvar_t	r_drawentities;
extern	cvar_t	r_drawworld;
extern	cvar_t	r_drawviewmodel;
extern	cvar_t	r_speeds;
extern	cvar_t	r_waterwarp;
extern	cvar_t	r_fullbright;
extern	cvar_t	r_lightmap;
extern	cvar_t	r_shadows;
extern	cvar_t	r_lerpmodels;
extern	cvar_t	r_mirroralpha;
extern	cvar_t	r_wateralpha;
extern	cvar_t	r_dynamic;
extern	cvar_t	r_novis;

extern	cvar_t	gl_clear;
extern	cvar_t	gl_cull;
extern	cvar_t	gl_poly;
extern	cvar_t	gl_texsort;
extern	cvar_t	gl_smoothmodels;
extern	cvar_t	gl_affinemodels;
extern	cvar_t	gl_polyblend;
extern	cvar_t	gl_keeptjunctions;
extern	cvar_t	gl_reporttjunctions;
extern	cvar_t	gl_flashblend;
extern	cvar_t	gl_nocolors;
extern	cvar_t	gl_doubleeyes;

extern	int		gl_lightmap_format;
extern	int		gl_solid_format;
extern	int		gl_alpha_format;

extern	cvar_t	gl_max_size;
extern	cvar_t	gl_playermip;

extern	int			mirrortexturenum;	// quake texturenum, not gltexturenum
extern	qboolean	mirror;
extern	mplane_t	*mirror_plane;

extern	float	r_world_matrix[16];

extern	const char *gl_vendor;
extern	const char *gl_renderer;
extern	const char *gl_version;
extern	const char *gl_extensions;

void R_TranslatePlayerSkin (int playernum);
void GL_Bind (int texnum);
void GL_SelectTexture (GLenum target);

// Multitexture
// The code was written for GL_SGIS_multitexture.  The hooks are filled from
// GL_ARB_multitexture, which works the same way with different texture unit
// names.
#define    TEXTURE0_SGIS				0x84C0	// GL_TEXTURE0_ARB
#define    TEXTURE1_SGIS				0x84C1	// GL_TEXTURE1_ARB

#ifndef APIENTRY
#define APIENTRY
#endif

typedef void (APIENTRY *lpMTexFUNC) (GLenum, GLfloat, GLfloat);
typedef void (APIENTRY *lpSelTexFUNC) (GLenum);
extern lpMTexFUNC qglMTexCoord2fSGIS;
typedef void (APIENTRY *lpMTex3FUNC) (GLenum, GLfloat, GLfloat, GLfloat);
extern lpMTex3FUNC qglMTexCoord3f;
extern lpSelTexFUNC qglSelectTextureSGIS;

extern qboolean gl_mtexable;

void GL_DisableMultitexture(void);
void GL_EnableMultitexture(void);

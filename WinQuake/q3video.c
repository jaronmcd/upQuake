/*
Copyright (C) 2026 the upQuake developers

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
/*
q3video.c -- the window id's renderer draws in, for the library

The renderer counts on the display's gamma ramp for two things: the player's
brightness, and "overbright" light, twice as bright as the picture can hold.
A ramp changed today is the whole desktop's, where one can be changed at all,
so here the finished picture is drawn through the ramp instead.
*/

#include "thirdparty/quake3/renderer/tr_local.h"
#include "q3library.h"


#ifndef GL_CLAMP_TO_EDGE
#define	GL_CLAMP_TO_EDGE	0x812F
#endif
#define	FRAGMENT_SHADER		0x8B30
#define	LINK_STATUS			0x8B82

static GLuint	( APIENTRY *pCreateShader )( GLenum );
static void		( APIENTRY *pShaderSource )( GLuint, GLsizei, const char *const *, const GLint * );
static void		( APIENTRY *pCompileShader )( GLuint );
static GLuint	( APIENTRY *pCreateProgram )( void );
static void		( APIENTRY *pAttachShader )( GLuint, GLuint );
static void		( APIENTRY *pLinkProgram )( GLuint );
static void		( APIENTRY *pGetProgramiv )( GLuint, GLenum, GLint * );
static void		( APIENTRY *pUseProgram )( GLuint );
static GLint	( APIENTRY *pGetUniformLocation )( GLuint, const char * );
static void		( APIENTRY *pUniform1i )( GLint, GLint );

static struct {
	GLuint		program;
	GLuint		screen, ramp;
	int			width, height;		// the screen texture's
	qboolean	identity;			// nothing to change
} gammapass;

static const char gammashader[] =
	"uniform sampler2D screen, ramp;\n"
	"void main ()\n"
	"{\n"
	"	vec3 at = texture2D(screen, gl_TexCoord[0].st).rgb * (255.0 / 256.0) + 0.5 / 256.0;\n"
	"	gl_FragColor = vec4(texture2D(ramp, vec2(at.r, 0.5)).r, texture2D(ramp, vec2(at.g, 0.5)).g,\n"
	"		texture2D(ramp, vec2(at.b, 0.5)).b, 1.0);\n"
	"}\n";

static qboolean GammaInit( void ) {
	const char	*source = gammashader;
	GLuint		shader;
	GLint		linked = 0;

	if ( gammapass.program ) {
		return qtrue;
	}
	if ( atof( (const char *)qglGetString( GL_VERSION ) ) < 2 ) {
		return qfalse;
	}
	pCreateShader = q3host->GLFunction( "glCreateShader" );
	pShaderSource = q3host->GLFunction( "glShaderSource" );
	pCompileShader = q3host->GLFunction( "glCompileShader" );
	pCreateProgram = q3host->GLFunction( "glCreateProgram" );
	pAttachShader = q3host->GLFunction( "glAttachShader" );
	pLinkProgram = q3host->GLFunction( "glLinkProgram" );
	pGetProgramiv = q3host->GLFunction( "glGetProgramiv" );
	pUseProgram = q3host->GLFunction( "glUseProgram" );
	pGetUniformLocation = q3host->GLFunction( "glGetUniformLocation" );
	pUniform1i = q3host->GLFunction( "glUniform1i" );
	if ( !pCreateShader || !pShaderSource || !pCompileShader || !pCreateProgram || !pAttachShader
		|| !pLinkProgram || !pGetProgramiv || !pUseProgram || !pGetUniformLocation || !pUniform1i || !qglActiveTextureARB ) {
		return qfalse;
	}
	shader = pCreateShader( FRAGMENT_SHADER );
	pShaderSource( shader, 1, &source, NULL );
	pCompileShader( shader );
	gammapass.program = pCreateProgram();
	pAttachShader( gammapass.program, shader );
	pLinkProgram( gammapass.program );
	pGetProgramiv( gammapass.program, LINK_STATUS, &linked );
	if ( !linked ) {
		gammapass.program = 0;
		return qfalse;
	}
	pUseProgram( gammapass.program );
	pUniform1i( pGetUniformLocation( gammapass.program, "screen" ), 0 );
	pUniform1i( pGetUniformLocation( gammapass.program, "ramp" ), 1 );
	pUseProgram( 0 );
	qglGenTextures( 1, &gammapass.screen );
	qglGenTextures( 1, &gammapass.ramp );
	gammapass.identity = qtrue;
	return qtrue;
}

static void GammaTexture( GLuint texture, int filter ) {
	qglBindTexture( GL_TEXTURE_2D, texture );
	qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter );
	qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter );
	qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE );
	qglTexParameteri( GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE );
}

void GLimp_SetGamma( unsigned char red[256], unsigned char green[256], unsigned char blue[256] ) {
	byte	ramp[256][4];
	int		i;

	if ( !gammapass.program ) {
		return;
	}
	gammapass.identity = qtrue;
	for ( i = 0 ; i < 256 ; i++ ) {
		ramp[i][0] = red[i];
		ramp[i][1] = green[i];
		ramp[i][2] = blue[i];
		ramp[i][3] = 255;
		if ( red[i] != i || green[i] != i || blue[i] != i ) {
			gammapass.identity = qfalse;
		}
	}
	qglPushAttrib( GL_TEXTURE_BIT );
	GammaTexture( gammapass.ramp, GL_NEAREST );
	qglTexImage2D( GL_TEXTURE_2D, 0, GL_RGBA, 256, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, ramp );
	qglPopAttrib();
}

static void GammaDraw( void ) {
	qglPushAttrib( GL_ALL_ATTRIB_BITS );
	qglMatrixMode( GL_PROJECTION );
	qglPushMatrix();
	qglLoadIdentity();
	qglMatrixMode( GL_MODELVIEW );
	qglPushMatrix();
	qglLoadIdentity();
	qglViewport( 0, 0, glConfig.vidWidth, glConfig.vidHeight );
	qglDisable( GL_SCISSOR_TEST );
	qglDisable( GL_DEPTH_TEST );
	qglDisable( GL_STENCIL_TEST );
	qglDisable( GL_ALPHA_TEST );
	qglDisable( GL_CULL_FACE );
	qglDisable( GL_BLEND );
	qglDisable( GL_CLIP_PLANE0 );
	qglPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
	qglColorMask( GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE );
	qglReadBuffer( GL_BACK );

	qglActiveTextureARB( GL_TEXTURE1_ARB );
	qglBindTexture( GL_TEXTURE_2D, gammapass.ramp );
	qglActiveTextureARB( GL_TEXTURE0_ARB );
	if ( gammapass.width != glConfig.vidWidth || gammapass.height != glConfig.vidHeight ) {
		GammaTexture( gammapass.screen, GL_NEAREST );
		qglTexImage2D( GL_TEXTURE_2D, 0, GL_RGB, glConfig.vidWidth, glConfig.vidHeight, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL );
		gammapass.width = glConfig.vidWidth;
		gammapass.height = glConfig.vidHeight;
	}
	qglBindTexture( GL_TEXTURE_2D, gammapass.screen );
	qglCopyTexSubImage2D( GL_TEXTURE_2D, 0, 0, 0, 0, 0, glConfig.vidWidth, glConfig.vidHeight );

	pUseProgram( gammapass.program );
	qglBegin( GL_QUADS );
	qglTexCoord2f( 0, 0 );
	qglVertex2f( -1, -1 );
	qglTexCoord2f( 1, 0 );
	qglVertex2f( 1, -1 );
	qglTexCoord2f( 1, 1 );
	qglVertex2f( 1, 1 );
	qglTexCoord2f( 0, 1 );
	qglVertex2f( -1, 1 );
	qglEnd();
	pUseProgram( 0 );

	qglMatrixMode( GL_PROJECTION );
	qglPopMatrix();
	qglMatrixMode( GL_MODELVIEW );
	qglPopMatrix();
	qglPopAttrib();
}

static qboolean Extension( const char *name ) {
	const char	*at = (const char *)qglGetString( GL_EXTENSIONS );
	int			length = strlen( name );

	for ( ; at && ( at = strstr( at, name ) ) != NULL ; at += length ) {
		if ( at[length] == ' ' || at[length] == 0 ) {
			return qtrue;
		}
	}
	return qfalse;
}

static void InitExtensions( void ) {
	qglMultiTexCoord2fARB = NULL;
	qglActiveTextureARB = NULL;
	qglClientActiveTextureARB = NULL;
	qglLockArraysEXT = NULL;
	qglUnlockArraysEXT = NULL;
	glConfig.textureCompression = TC_NONE;
	glConfig.textureEnvAddAvailable = qfalse;
	glConfig.maxActiveTextures = 1;
	if ( !r_allowExtensions->integer ) {
		ri.Printf( PRINT_ALL, "*** IGNORING OPENGL EXTENSIONS ***\n" );
		return;
	}
	if ( r_ext_compressed_textures->integer && Extension( "GL_S3_s3tc" ) ) {
		glConfig.textureCompression = TC_S3TC;
	}
	if ( r_ext_texture_env_add->integer && ( Extension( "GL_EXT_texture_env_add" ) || Extension( "GL_ARB_texture_env_add" ) ) ) {
		glConfig.textureEnvAddAvailable = qtrue;
	}
	if ( r_ext_multitexture->integer && Extension( "GL_ARB_multitexture" ) ) {
		qglMultiTexCoord2fARB = q3host->GLFunction( "glMultiTexCoord2fARB" );
		qglActiveTextureARB = q3host->GLFunction( "glActiveTextureARB" );
		qglClientActiveTextureARB = q3host->GLFunction( "glClientActiveTextureARB" );
		if ( qglMultiTexCoord2fARB && qglActiveTextureARB && qglClientActiveTextureARB ) {
			qglGetIntegerv( GL_MAX_ACTIVE_TEXTURES_ARB, (GLint *)&glConfig.maxActiveTextures );
		}
		if ( glConfig.maxActiveTextures < 2 ) {
			glConfig.maxActiveTextures = 1;
			qglMultiTexCoord2fARB = NULL;
			qglActiveTextureARB = NULL;
			qglClientActiveTextureARB = NULL;
		}
	}
	if ( r_ext_compiled_vertex_array->integer && Extension( "GL_EXT_compiled_vertex_array" ) ) {
		qglLockArraysEXT = q3host->GLFunction( "glLockArraysEXT" );
		qglUnlockArraysEXT = q3host->GLFunction( "glUnlockArraysEXT" );
		if ( !qglLockArraysEXT || !qglUnlockArraysEXT ) {
			qglLockArraysEXT = NULL;
			qglUnlockArraysEXT = NULL;
		}
	}
}

/*
================
GLimp_Init

r_mode -2 is the window as it stands, which a first start gets
================
*/
void GLimp_Init( void ) {
	q3window_t	window;
	const char	*why;
	float		aspect;

	Com_Memset( &window, 0, sizeof( window ) );
	if ( r_mode->integer != -2 && !R_GetModeInfo( &window.width, &window.height, &aspect, r_mode->integer ) ) {
		window.width = window.height = 0;
	}
	window.fullscreen = r_fullscreen->integer != 0;
	why = q3host->OpenWindow( &window );
	if ( why ) {
		ri.Error( ERR_FATAL, "There's no window for Quake III Arena: %s", why );
	}
	glConfig.vidWidth = window.width;
	glConfig.vidHeight = window.height;
	glConfig.windowAspect = (float)window.width / window.height;
	glConfig.colorBits = window.colorbits;
	glConfig.depthBits = window.depthbits;
	glConfig.stencilBits = window.stencilbits;
	glConfig.displayFrequency = window.refresh;
	glConfig.isFullscreen = window.fullscreen;
	glConfig.stereoEnabled = qfalse;
	glConfig.smpActive = qfalse;
	glConfig.driverType = GLDRV_ICD;
	glConfig.hardwareType = GLHW_GENERIC;
	if ( window.fullscreen != ( r_fullscreen->integer != 0 ) ) {
		ri.Cvar_Set( "r_fullscreen", window.fullscreen ? "1" : "0" );
		r_fullscreen->modified = qfalse;
	}

	Q_strncpyz( glConfig.vendor_string, (const char *)qglGetString( GL_VENDOR ), sizeof( glConfig.vendor_string ) );
	Q_strncpyz( glConfig.renderer_string, (const char *)qglGetString( GL_RENDERER ), sizeof( glConfig.renderer_string ) );
	Q_strncpyz( glConfig.version_string, (const char *)qglGetString( GL_VERSION ), sizeof( glConfig.version_string ) );
	Q_strncpyz( glConfig.extensions_string, (const char *)qglGetString( GL_EXTENSIONS ), sizeof( glConfig.extensions_string ) );

	InitExtensions();
	glConfig.deviceSupportsGamma = !r_ignorehwgamma->integer && GammaInit();
}

// the window and its context stay for the next GLimp_Init, or the program's end
void GLimp_Shutdown( void ) {
	Com_Memset( &glConfig, 0, sizeof( glConfig ) );
	Com_Memset( &glState, 0, sizeof( glState ) );
}

void GLimp_EndFrame( void ) {
	if ( r_swapInterval->modified ) {
		r_swapInterval->modified = qfalse;
		q3host->SwapInterval( r_swapInterval->integer );
	}
	if ( glConfig.deviceSupportsGamma && !gammapass.identity ) {
		GammaDraw();
	}
	q3host->Swap();
}

void GLimp_LogComment( char *comment ) {
}

// the renderer's second thread: there's none
qboolean GLimp_SpawnRenderThread( void ( *function )( void ) ) {
	return qfalse;
}

void *GLimp_RendererSleep( void ) {
	return NULL;
}

void GLimp_FrontEndSleep( void ) {
}

void GLimp_WakeRenderer( void *data ) {
}

/*
================
R_LoadImage

A .tga that isn't there is looked for as a .jpg.  The pixels are freed by
R_FreeImage: they can be larger than id's memory for small things.
================
*/
static void LoadPicture( const char *name, byte **pic, int *width, int *height ) {
	byte	*file, *top, *bottom, swap;
	int		length, x;

	length = ri.FS_ReadFile( name, (void **)&file );
	if ( !file ) {
		return;
	}
	*pic = q3host->DecodeImage( file, length, width, height );
	// id's reader takes no notice of a Targa that says its top row is first,
	// and the few that do in its paks were drawn to be read so
	if ( *pic && length > 17 && ( file[17] & 0x20 ) && !Q_stricmp( name + strlen( name ) - 4, ".tga" ) ) {
		for ( top = *pic, bottom = *pic + ( *height - 1 ) * *width * 4 ; top < bottom ; top += *width * 4, bottom -= *width * 4 ) {
			for ( x = 0 ; x < *width * 4 ; x++ ) {
				swap = top[x];
				top[x] = bottom[x];
				bottom[x] = swap;
			}
		}
	}
	if ( !*pic ) {
		ri.Printf( PRINT_WARNING, "WARNING: '%s' can't be read\n", name );
	}
	ri.FS_FreeFile( file );
}

void R_LoadImage( const char *name, byte **pic, int *width, int *height ) {
	char	other[MAX_QPATH];
	int		length;

	*pic = NULL;
	*width = 0;
	*height = 0;
	length = strlen( name );
	if ( length < 5 || length >= MAX_QPATH ) {
		return;
	}
	if ( !Q_stricmp( name + length - 4, ".tga" ) ) {
		LoadPicture( name, pic, width, height );
		if ( !*pic ) {
			strcpy( other, name );
			strcpy( other + length - 3, "jpg" );
			LoadPicture( other, pic, width, height );
		}
	} else if ( !Q_stricmp( name + length - 4, ".jpg" ) ) {
		LoadPicture( name, pic, width, height );
	}
}

void R_FreeImage( byte *pic ) {
	q3host->FreeImage( pic );
}

// a map's enhanced light, worked out by the program (tr_bsp.c)
void R_BeginRelight( const void *bsp, int length, float mix ) {
	q3host->Relight( bsp, length, mix );
}

const q3relit_t *R_Relit( void ) {
	return q3host->Relit();
}

void R_FollowLamps( float time, float swing, const int *surfaces, int num,
		void (*patch)( int surface, int page, int s, int t, int width, int height, const byte *light ) ) {
	q3host->FollowLamps( time, swing, surfaces, num, patch );
}

void R_FollowGrid( const vec3_t at, void (*patch)( int place, const byte *light ) ) {
	q3host->FollowGrid( at, patch );
}

// the players' bodies, for tr_body.c
int R_BodyShape( const char *const names[3], const void *const files[3], const int lengths[3], const int *first, const int *num, int count ) {
	return q3host->BodyShape( names, files, lengths, first, num, count );
}

const q3bodymesh_t *R_BodyMesh( int body ) {
	return q3host->BodyMesh( body );
}

// Only replace visible planar faces that the host can draw in this view.
// Keep the original ordering within the world and foreground passes.
static int waterFaces[MAX_DRAWSURFS], waterCount;
static const byte *waterMask;

static float WaterSetting( const char *name, const char *initial, int archive ) {
	return ri.Cvar_Get( name, initial, archive ? CVAR_ARCHIVE : 0 )->value;
}

// Borrow the live texture. Arena updates it in place for fades and pulses.
static unsigned WaterLightmap( int page, float *scale ) {
	if ( page < 0 || page >= tr.numLightmaps || page >= MAX_LIGHTMAPS || !tr.lightmaps[page] ) {
		return 0;
	}
	// Undo the shift Arena reserves for its final overbright pass.
	*scale = 1.0f / tr.identityLight;
	return tr.lightmaps[page]->texnum;
}

int RB_CollectWater( drawSurf_t *surfs, int count, int *firstEffect ) {
	static drawSurf_t foreground[MAX_DRAWSURFS];
	int i, kept, index, later = 0, entity, fog, lit;
	shader_t *shader;

	*firstEffect = count;
	waterMask = NULL;
	if ( !r_enhanced->integer || !tr.world || glConfig.smpActive || backEnd.viewParms.isPortal
			|| (backEnd.refdef.rdflags & RDF_NOWORLDMODEL) || count > MAX_DRAWSURFS ) {
		return count;
	}
	GL_SelectTexture( 0 );
	waterMask = q3host->WaterFaces( tr.world->numsurfaces, WaterSetting, WaterLightmap );
	if ( !waterMask ) {
		return count;
	}
	waterCount = 0;
	for ( i = kept = 0; i < count; i++ ) {
		if ( *surfs[i].surface == SF_FACE ) {
			index = ((srfSurfaceFace_t *)surfs[i].surface)->worldIndex;
			if ( waterMask[index] ) {
				waterFaces[waterCount++] = index;
				continue;
			}
		}
		// The gun has opaque parts sorted with the world. Keep them with
		// its other stages, out of the scene copied for refraction.
		R_DecomposeSort( surfs[i].sort, &entity, &shader, &fog, &lit );
		if ( shader->sort >= SS_BLEND0 || (entity != ENTITYNUM_WORLD &&
				(backEnd.refdef.entities[entity].e.renderfx & (RF_DEPTHHACK | RF_FIRST_PERSON))) ) {
			foreground[later++] = surfs[i];
			continue;
		}
		if ( kept != i ) {
			surfs[kept] = surfs[i];
		}
		kept++;
	}
	*firstEffect = kept;
	if ( later ) {
		Com_Memcpy( surfs + kept, foreground, later * sizeof(*surfs) );
	}
	return kept + later;
}

void RB_DrawWater( void ) {
	q3waterview_t view;

	if ( !waterMask ) {
		return;
	}
	VectorCopy( backEnd.refdef.vieworg, view.origin );
	AxisCopy( backEnd.refdef.viewaxis, view.axis );
	view.fovx = backEnd.refdef.fov_x;
	view.fovy = backEnd.refdef.fov_y;
	view.farclip = backEnd.viewParms.zFar;
	view.time = backEnd.refdef.floatTime;
	view.frame = tr.frameCount;
	view.identityLight = tr.identityLight;
	view.lightFade = R_RelightFade();
	Q3_WaterPlayers( &view );
	GL_SelectTexture( 0 );
	q3host->DrawWater( &view, waterFaces, waterCount );
}

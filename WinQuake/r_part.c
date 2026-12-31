/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-01, 2026-12-03,
2026-12-09, 2026-12-13, 2026-12-17, 2026-12-29, 2026-12-30.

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

#include "quakedef.h"
#include "r_local.h"

#define MAX_PARTICLES			2048	// default max # of particles at one
										//  time
#define ABSOLUTE_MIN_PARTICLES	512		// no fewer than this no matter what's
										//  on the command line

int		ramp1[8] = {0x6f, 0x6d, 0x6b, 0x69, 0x67, 0x65, 0x63, 0x61};
int		ramp2[8] = {0x6f, 0x6e, 0x6d, 0x6c, 0x6b, 0x6a, 0x68, 0x66};
int		ramp3[8] = {0x6d, 0x6b, 6, 5, 4, 3};

particle_t	*active_particles, *free_particles;

#ifdef GLQUAKE
static qboolean	bloodshot;		// the puff of a shot's blood: it drifts the way the shot went
static qboolean	bloodquad;		// and the shot was fired with the Quad
static vec3_t	blooddrift;
static float	*bloodskin;		// and the skin it's let out of faces this way, if it's on a body
#endif

particle_t	*particles;
int			r_numparticles;

vec3_t			r_pright, r_pup, r_ppn;


/*
===============
R_InitParticles
===============
*/
void R_InitParticles (void)
{
	int		i;

	i = COM_CheckParm ("-particles");

	if (i)
	{
		r_numparticles = (int)(Q_atoi(com_argv[i+1]));
		if (r_numparticles < ABSOLUTE_MIN_PARTICLES)
			r_numparticles = ABSOLUTE_MIN_PARTICLES;
	}
	else
	{
		r_numparticles = MAX_PARTICLES;
	}

	particles = (particle_t *)
			Hunk_AllocName (r_numparticles * sizeof(particle_t), "particles");
#ifdef GLQUAKE
	R_PartInit ();
#endif
}

#ifdef QUAKE2
void R_DarkFieldParticles (entity_t *ent)
{
	int			i, j, k;
	particle_t	*p;
	float		vel;
	vec3_t		dir;
	vec3_t		org;

	org[0] = ent->origin[0];
	org[1] = ent->origin[1];
	org[2] = ent->origin[2];
	for (i=-16 ; i<16 ; i+=8)
		for (j=-16 ; j<16 ; j+=8)
			for (k=0 ; k<32 ; k+=8)
			{
				if (!free_particles)
					return;
				p = free_particles;
				free_particles = p->next;
				p->next = active_particles;
				active_particles = p;
		
				p->die = cl.time + 0.2 + (rand()&7) * 0.02;
				p->color = 150 + rand()%6;
				p->type = pt_slowgrav;
				
				dir[0] = j*8;
				dir[1] = i*8;
				dir[2] = k*8;
	
				p->org[0] = org[0] + i + (rand()&3);
				p->org[1] = org[1] + j + (rand()&3);
				p->org[2] = org[2] + k + (rand()&3);
	
				VectorNormalize (dir);						
				vel = 50 + (rand()&63);
				VectorScale (dir, vel, p->vel);
			}
}
#endif


/*
===============
R_EntityParticles
===============
*/

#define NUMVERTEXNORMALS	162
extern	float	r_avertexnormals[NUMVERTEXNORMALS][3];
vec3_t	avelocities[NUMVERTEXNORMALS];
float	beamlength = 16;
vec3_t	avelocity = {23, 7, 3};
float	partstep = 0.01;
float	timescale = 0.01;

void R_EntityParticles (entity_t *ent)
{
	int			count;
	int			i;
	particle_t	*p;
	float		angle;
	float		sr, sp, sy, cr, cp, cy;
	vec3_t		forward;
	float		dist;
	
	dist = 64;
	count = 50;

if (!avelocities[0][0])
{
for (i=0 ; i<NUMVERTEXNORMALS ; i++)
{
	avelocities[i][0] = (rand()&255) * 0.01;
	avelocities[i][1] = (rand()&255) * 0.01;
	avelocities[i][2] = (rand()&255) * 0.01;
}
}


	for (i=0 ; i<NUMVERTEXNORMALS ; i++)
	{
		angle = cl.time * avelocities[i][0];
		sy = sin(angle);
		cy = cos(angle);
		angle = cl.time * avelocities[i][1];
		sp = sin(angle);
		cp = cos(angle);
		angle = cl.time * avelocities[i][2];
		sr = sin(angle);
		cr = cos(angle);
	
		forward[0] = cp*cy;
		forward[1] = cp*sy;
		forward[2] = -sp;

		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->die = cl.time + 0.01;
		p->color = 0x6f;
		p->type = pt_explode;
		
		p->org[0] = ent->origin[0] + r_avertexnormals[i][0]*dist + forward[0]*beamlength;			
		p->org[1] = ent->origin[1] + r_avertexnormals[i][1]*dist + forward[1]*beamlength;			
		p->org[2] = ent->origin[2] + r_avertexnormals[i][2]*dist + forward[2]*beamlength;			
	}
}


/*
===============
R_ClearParticles
===============
*/
void R_ClearParticles (void)
{
	int		i;
	
	free_particles = &particles[0];
	active_particles = NULL;

	for (i=0 ;i<r_numparticles ; i++)
	{
		particles[i].next = &particles[i+1];
#ifdef GLQUAKE
		R_PartFreed (&particles[i]);
#endif
	}
	particles[r_numparticles-1].next = NULL;
}


void R_ReadPointFile_f (void)
{
	FILE	*f;
	vec3_t	org;
	int		r;
	int		c;
	particle_t	*p;
	char	name[MAX_OSPATH];
	
	sprintf (name,"maps/%s.pts", sv.name);

	COM_FOpenFile (name, &f);
	if (!f)
	{
		Con_Printf ("couldn't open %s\n", name);
		return;
	}
	
	Con_Printf ("Reading %s...\n", name);
	c = 0;
	for ( ;; )
	{
		r = fscanf (f,"%f %f %f\n", &org[0], &org[1], &org[2]);
		if (r != 3)
			break;
		c++;
		
		if (!free_particles)
		{
			Con_Printf ("Not enough free particles\n");
			break;
		}
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		
		p->die = 99999;
		p->color = (-c)&15;
		p->type = pt_static;
		VectorCopy (vec3_origin, p->vel);
		VectorCopy (org, p->org);
	}

	fclose (f);
	Con_Printf ("%i points read\n", c);
}

/*
===============
R_ParseParticleEffect

Parse an effect out of the server message
===============
*/
void R_ParseParticleEffect (void)
{
	vec3_t		org, dir;
	int			i, count, msgcount, color;
	
	for (i=0 ; i<3 ; i++)
		org[i] = MSG_ReadCoord (cl.protocolflags);
	for (i=0 ; i<3 ; i++)
		dir[i] = MSG_ReadChar () * (1.0/16);
	msgcount = MSG_ReadByte ();
	color = MSG_ReadByte ();

if (msgcount == 255)
	count = 1024;
else
	count = msgcount;

#ifdef GLQUAKE
	// a shotgun pellet's blood (SpawnBlood, for its 4 damage): its way
	// into a liquid splashes
	if (color == 73 && msgcount == 8)
		R_LiquidShotHit (org, DAMAGE_PELLET);
	// a shot's blood throws drops on the way it went (gl_marks.c)
	bloodquad = false;
	bloodshot = color == 73 && count != 1024 && R_BloodShot (org, count, blooddrift, &bloodquad);
	// the lightning striking a body: it bleeds (gl_marks.c)
	if (color == 225 && count != 1024)
		R_BloodBeam (org, count);
	// blood comes out of the wounds (gl_wounds.c)
	if (color == 73 && count != 1024 && R_WoundsBlood (org, dir, count))
	{
		bloodshot = bloodquad = false;
		return;
	}
#endif
	R_RunParticleEffect (org, dir, color, count);
#ifdef GLQUAKE
	bloodshot = bloodquad = false;
#endif
}
	
/*
===============
R_ParticleExplosion

===============
*/
void R_ParticleExplosion (vec3_t org)
{
	int			i, j;
	particle_t	*p;
	
	for (i=0 ; i<1024 ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->die = cl.time + 5;
		p->color = ramp1[0];
		p->ramp = rand()&3;
		if (i & 1)
		{
			p->type = pt_explode;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()%32)-16);
				p->vel[j] = (rand()%512)-256;
			}
		}
		else
		{
			p->type = pt_explode2;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()%32)-16);
				p->vel[j] = (rand()%512)-256;
			}
		}
	}
}

/*
===============
R_ParticleExplosion2

===============
*/
void R_ParticleExplosion2 (vec3_t org, int colorStart, int colorLength)
{
	int			i, j;
	particle_t	*p;
	int			colorMod = 0;

	for (i=0; i<512; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->die = cl.time + 0.3;
		p->color = colorStart + (colorMod % colorLength);
		colorMod++;

		p->type = pt_blob;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + ((rand()%32)-16);
			p->vel[j] = (rand()%512)-256;
		}
	}
}

/*
===============
R_BlobExplosion

===============
*/
void R_BlobExplosion (vec3_t org)
{
	int			i, j;
	particle_t	*p;
	
	for (i=0 ; i<1024 ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->die = cl.time + 1 + (rand()&8)*0.05;

		if (i & 1)
		{
			p->type = pt_blob;
			p->color = 66 + rand()%6;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()%32)-16);
				p->vel[j] = (rand()%512)-256;
			}
		}
		else
		{
			p->type = pt_blob2;
			p->color = 150 + rand()%6;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()%32)-16);
				p->vel[j] = (rand()%512)-256;
			}
		}
	}
}

#ifdef GLQUAKE
/*
===============
R_SkinBlood

QuakeC's blood let out of a body's skin at org, which faces that way
(gl_wounds.c): a shot's puff starts just outside it and drifts out of it
===============
*/
void R_SkinBlood (vec3_t org, vec3_t facing, vec3_t dir, int count)
{
	bloodskin = DotProduct (facing, facing) > 0.5f ? facing : NULL;
	R_RunParticleEffect (org, dir, 73, count);
	bloodskin = NULL;
}
#endif

/*
===============
R_RunParticleEffect

===============
*/
void R_RunParticleEffect (vec3_t org, vec3_t dir, int color, int count)
{
	int			i, j;
	particle_t	*p;
#ifdef GLQUAKE
	int			falling = 0, row = 0;
	qboolean	blood = count != 1024 && (color & ~15) == 64;
	qboolean	enhanced = R_PartEnhanced () && count != 1024;
	vec3_t		drift;
	float		into, depth;
#endif

#ifdef GLQUAKE
	// blood spatters the walls and floor about it (gl_marks.c), four
	// times as much from a shot fired with the Quad, which hit as hard
	if (color == 73 && count != 1024)
		R_MarkBlood (org, dir, bloodquad ? count * 4 : count);
	// and clouds water or slime, spreading through it (gl_waterblood.c)
	if (color == 73 && count != 1024)
		R_WaterBloodWound (org, count);
	// blood let into a liquid spreads in a cloud instead (gl_liquidfx.c)
	if (count != 1024 && R_LiquidBlood (org, dir, color, count))
		return;
	// a shot's puff off a wall: chips and dust (gl_part.c)
	if (R_PartPuff (org, color, count))
		return;
	// blood whose way isn't told flies along QuakeC's own (gl_marks.c)
	if (enhanced && blood && !bloodshot)
		R_BloodLoose (org, dir, count);
	if (enhanced && blood)
		row = R_PartRow (org);
	// a few of a hit's drops fall to the floor, marking it (gl_marks.c)
	if (blood && !bloodshot)
		falling = R_BloodFalling ();
	if (bloodshot)
	{
		VectorCopy (blooddrift, drift);
		if (bloodskin)
		{	// off a body it drifts out, a little, never in
			into = DotProduct (drift, bloodskin);
			VectorMA (drift, (-0.35f * into > 3 ? -0.35f * into : 3) - into, bloodskin, drift);
		}
	}
#endif

	for (i=0 ; i<count ; i++)
	{
		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		if (count == 1024)
		{	// rocket explosion
			p->die = cl.time + 5;
			p->color = ramp1[0];
			p->ramp = rand()&3;
			if (i & 1)
			{
				p->type = pt_explode;
				for (j=0 ; j<3 ; j++)
				{
					p->org[j] = org[j] + ((rand()%32)-16);
					p->vel[j] = (rand()%512)-256;
				}
			}
			else
			{
				p->type = pt_explode2;
				for (j=0 ; j<3 ; j++)
				{
					p->org[j] = org[j] + ((rand()%32)-16);
					p->vel[j] = (rand()%512)-256;
				}
			}
		}
		else
		{
			p->die = cl.time + 0.1*(rand()%5);
			p->color = (color&~7) + (rand()&7);
			p->type = pt_slowgrav;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()&15)-8);
				p->vel[j] = dir[j]*15;// + (rand()%300)-150;
			}
#ifdef GLQUAKE
			R_PartFreed (p);
			if (enhanced && blood)
			{	// a puff that hangs a moment, lit where it is
				p->style = ps_mist;
				p->die += 0.1f;
				R_PartLight (p, row);
			}
			else if (enhanced && color >= 224 && R_UpWeapons ())
			{	// sparks, thrown out and falling (the lightning's, a hell knight's spike)
				p->style = ps_spark;
				p->die += 0.2f;
				for (j=0 ; j<3 ; j++)
					p->vel[j] += (rand () % 241) - 120;
			}
			if (bloodshot)
			{
				VectorCopy (drift, p->vel);
				if (bloodskin)
				{	// starting just outside the skin, scattered across it
					depth = (p->org[0] - org[0]) * bloodskin[0] + (p->org[1] - org[1]) * bloodskin[1]
						+ (p->org[2] - org[2]) * bloodskin[2];
					VectorMA (p->org, 0.25f + fabs (depth) * 0.2f - depth, bloodskin, p->org);
				}
			}
			else if (blood)
				R_BloodFall (p, &falling);
#endif
		}
	}
}


/*
===============
R_LavaSplash

===============
*/
void R_LavaSplash (vec3_t org)
{
	int			i, j, k;
	particle_t	*p;
	float		vel;
	vec3_t		dir;

	for (i=-16 ; i<16 ; i++)
		for (j=-16 ; j<16 ; j++)
			for (k=0 ; k<1 ; k++)
			{
				if (!free_particles)
					return;
				p = free_particles;
				free_particles = p->next;
				p->next = active_particles;
				active_particles = p;
		
				p->die = cl.time + 2 + (rand()&31) * 0.02;
				p->color = 224 + (rand()&7);
				p->type = pt_slowgrav;
				
				dir[0] = j*8 + (rand()&7);
				dir[1] = i*8 + (rand()&7);
				dir[2] = 256;
	
				p->org[0] = org[0] + dir[0];
				p->org[1] = org[1] + dir[1];
				p->org[2] = org[2] + (rand()&63);
	
				VectorNormalize (dir);						
				vel = 50 + (rand()&63);
				VectorScale (dir, vel, p->vel);
			}
}

/*
===============
R_TeleportSplash

===============
*/
void R_TeleportSplash (vec3_t org)
{
	int			i, j, k;
	particle_t	*p;
	float		vel;
	vec3_t		dir;

	for (i=-16 ; i<16 ; i+=4)
		for (j=-16 ; j<16 ; j+=4)
			for (k=-24 ; k<32 ; k+=4)
			{
				if (!free_particles)
					return;
				p = free_particles;
				free_particles = p->next;
				p->next = active_particles;
				active_particles = p;
		
				p->die = cl.time + 0.2 + (rand()&7) * 0.02;
				p->color = 7 + (rand()&7);
				p->type = pt_slowgrav;
				
				dir[0] = j*8;
				dir[1] = i*8;
				dir[2] = k*8;
	
				p->org[0] = org[0] + i + (rand()&3);
				p->org[1] = org[1] + j + (rand()&3);
				p->org[2] = org[2] + k + (rand()&3);
	
				VectorNormalize (dir);						
				vel = 50 + (rand()&63);
				VectorScale (dir, vel, p->vel);
			}
}

void R_RocketTrail (vec3_t start, vec3_t end, int type)
{
	vec3_t		vec;
	float		len;
	int			j;
	particle_t	*p;
	int			dec;
	static int	tracercount;
#ifdef GLQUAKE
	int			falling = 0, row = -1;
	vec3_t		a, b;

	// The liquid pass takes the wet part. Clip copies, never the entity.
	if (type == 0)
	{
		VectorCopy (start, a);
		VectorCopy (end, b);
		if (R_WaterRocketTrail (a, b))
			return;
		start = a;
		end = b;
	}
	if ((type == 0 || type == 1) && R_UpWeapons ())
	{
		R_UpTrail (0, start, end, type ? 0.6f : 1);
		return;
	}
	// Keep the dry trail; submerged pieces leak at their own rate.
	if ((type & 127) == 2 || (type & 127) == 4)
	{
		R_MarkBloodTrail (start, end, (type & 127) == 4);
		if (R_WaterBloodTakesTrail (end))
			return;
		falling = R_BloodFalling ();
		if (R_PartEnhanced ())
			row = R_PartRow (start);
	}
#endif

	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);
	if (type < 128)
		dec = 3;
	else
	{
		dec = 1;
		type -= 128;
	}

	while (len > 0)
	{
		len -= dec;

		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;
		
		VectorCopy (vec3_origin, p->vel);
		p->die = cl.time + 2;

		switch (type)
		{
			case 0:	// rocket trail
				p->ramp = (rand()&3);
				p->color = ramp3[(int)p->ramp];
				p->type = pt_fire;
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()%6)-3);
				break;

			case 1:	// smoke smoke
				p->ramp = (rand()&3) + 2;
				p->color = ramp3[(int)p->ramp];
				p->type = pt_fire;
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()%6)-3);
				break;

			case 2:	// blood
				p->type = pt_grav;
				p->color = 67 + (rand()&3);
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()%6)-3);
#ifdef GLQUAKE
				R_PartFreed (p);
				if (row >= 0)
				{
					p->style = ps_trail;
					R_PartLight (p, row);
				}
				R_BloodFall (p, &falling);
#endif
				break;

			case 3:
			case 5:	// tracer
				p->die = cl.time + 0.5;
				p->type = pt_static;
				if (type == 3)
					p->color = 52 + ((tracercount&4)<<1);
				else
					p->color = 230 + ((tracercount&4)<<1);
			
				tracercount++;

				VectorCopy (start, p->org);
				if (tracercount & 1)
				{
					p->vel[0] = 30*vec[1];
					p->vel[1] = 30*-vec[0];
				}
				else
				{
					p->vel[0] = 30*-vec[1];
					p->vel[1] = 30*vec[0];
				}
				break;

			case 4:	// slight blood
				p->type = pt_grav;
				p->color = 67 + (rand()&3);
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()%6)-3);
				len -= 3;
#ifdef GLQUAKE
				R_PartFreed (p);
				if (row >= 0)
				{
					p->style = ps_trail;
					R_PartLight (p, row);
				}
				R_BloodFall (p, &falling);
#endif
				break;

			case 6:	// voor trail
				p->color = 9*16 + 8 + (rand()&3);
				p->type = pt_static;
				p->die = cl.time + 0.3;
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()&15)-8);
				break;
		}
		

		VectorAdd (start, vec, start);
	}
}


/*
===============
R_DrawParticles
===============
*/
extern	cvar_t	sv_gravity;

void R_DrawParticles (void)
{
	particle_t		*p, *kill;
	float			grav;
	int				i;
	float			time2, time3;
	float			time1;
	float			dvel;
	float			frametime;
	
#ifdef GLQUAKE
	vec3_t			up, right, from;
	float			scale;
	qboolean		dotonly = false, enhanced;

	// enhanced, each a square of solid colour, which dissolves (gl_part.c)
	enhanced = R_PartBegin ();
	if (!enhanced)
	{
    GL_Bind(particletexture);
	glEnable (GL_BLEND);
	glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	// The liquids are drawn after, where nothing nearer stands: only a
	// particle's dot may, not the rest of its triangle, which would keep
	// them from being drawn there and leave a hole in them its shape
	dotonly = ENHANCED (r_liquids) != 0;
	if (dotonly)
	{
		glEnable (GL_ALPHA_TEST);
		glAlphaFunc (GL_GREATER, 0.5);
	}
	glBegin (GL_TRIANGLES);
	}

	VectorScale (vup, 1.5, up);
	VectorScale (vright, 1.5, right);
#else
	D_StartParticles ();

	VectorScale (vright, xscaleshrink, r_pright);
	VectorScale (vup, yscaleshrink, r_pup);
	VectorCopy (vpn, r_ppn);
#endif
	frametime = cl.time - cl.oldtime;
	time3 = frametime * 15;
	time2 = frametime * 10; // 15;
	time1 = frametime * 5;
	grav = frametime * sv_gravity.value * 0.05;
	dvel = 4*frametime;
	
	for ( ;; ) 
	{
		kill = active_particles;
		if (kill && kill->die < cl.time)
		{
			active_particles = kill->next;
			kill->next = free_particles;
			free_particles = kill;
#ifdef GLQUAKE
			R_PartFreed (kill);
#endif
			continue;
		}
		break;
	}

	for (p=active_particles ; p ; p=p->next)
	{
		for ( ;; )
		{
			kill = p->next;
			if (kill && kill->die < cl.time)
			{
				p->next = kill->next;
				kill->next = free_particles;
				free_particles = kill;
#ifdef GLQUAKE
				R_PartFreed (kill);
#endif
				continue;
			}
			break;
		}

#ifdef GLQUAKE
		if (enhanced)
			R_PartDraw (p);
		else if (p->type != pt_bloodtrace)
		{
			// hack a scale up to keep particles from disapearing
			scale = (p->org[0] - r_origin[0])*vpn[0] + (p->org[1] - r_origin[1])*vpn[1]
				+ (p->org[2] - r_origin[2])*vpn[2];
			if (scale < 20)
				scale = 1;
			else
				scale = 1 + scale * 0.004;
			if (p->type == pt_waterbubble || p->type == pt_watergrit || p->type == pt_waterspray)
			{
				byte water[3];
				R_WaterParticleColor (p, water);
				R_FogVolumeTint (p->org, water, water);
				glColor3ubv (water);
			}
			else
			{
				byte *plain = (byte *)&d_8to24table[(int)p->color], fogged[3];
				glColor3ubv (R_FogVolumeTint (p->org, plain, fogged) ? fogged : plain);
			}
			glTexCoord2f (0,0);
			glVertex3fv (p->org);
			glTexCoord2f (1,0);
			glVertex3f (p->org[0] + up[0]*scale, p->org[1] + up[1]*scale, p->org[2] + up[2]*scale);
			glTexCoord2f (0,1);
			glVertex3f (p->org[0] + right[0]*scale, p->org[1] + right[1]*scale, p->org[2] + right[2]*scale);
		}
		if (p->type == pt_waterbubble || p->type == pt_watergrit)
		{
			R_MoveWaterParticle (p, frametime);
			continue;
		}
		VectorCopy (p->org, from);
#else
		D_DrawParticle (p);
#endif
		p->org[0] += p->vel[0]*frametime;
		p->org[1] += p->vel[1]*frametime;
		p->org[2] += p->vel[2]*frametime;
#ifdef GLQUAKE
		// one of a style of its own moves its own way (gl_part.c)
		if (enhanced && p->style)
		{
			R_PartMove (p, from, frametime);
			continue;
		}
#endif
		
		switch (p->type)
		{
		case pt_static:
			break;
		case pt_fire:
			p->ramp += time1;
			if (p->ramp >= 6)
				p->die = -1;
			else
				p->color = ramp3[(int)p->ramp];
			p->vel[2] += grav;
			break;

		case pt_explode:
			p->ramp += time2;
			if (p->ramp >=8)
				p->die = -1;
			else
				p->color = ramp1[(int)p->ramp];
			for (i=0 ; i<3 ; i++)
				p->vel[i] += p->vel[i]*dvel;
			p->vel[2] -= grav;
			break;

		case pt_explode2:
			p->ramp += time3;
			if (p->ramp >=8)
				p->die = -1;
			else
				p->color = ramp2[(int)p->ramp];
			for (i=0 ; i<3 ; i++)
				p->vel[i] -= p->vel[i]*frametime;
			p->vel[2] -= grav;
			break;

		case pt_blob:
			for (i=0 ; i<3 ; i++)
				p->vel[i] += p->vel[i]*dvel;
			p->vel[2] -= grav;
			break;

		case pt_blob2:
			for (i=0 ; i<2 ; i++)
				p->vel[i] -= p->vel[i]*dvel;
			p->vel[2] -= grav;
			break;

		case pt_grav:
#ifdef QUAKE2
			p->vel[2] -= grav * 20;
			break;
#endif
#ifdef GLQUAKE
		case pt_waterspray:
#endif
		case pt_slowgrav:
			p->vel[2] -= grav;
			break;

#ifdef GLQUAKE
		case pt_blooddrop:		// falling as anything does, till it lands (gl_marks.c)
		case pt_bloodtrace:
			VectorMA (p->org, -frametime, p->vel, from);
			if (R_BloodLands (from, p->org))
				p->die = -1;
			else
				p->vel[2] -= grav * 20;
			break;
#endif
		}
#ifdef GLQUAKE
		// Quake's own stop at a wall (gl_part.c)
		if (enhanced)
			R_PartMove (p, from, frametime);
#endif
	}

#ifdef GLQUAKE
	if (enhanced)
		R_PartEnd ();
	else
	{
	glEnd ();
	glDisable (GL_BLEND);
	if (dotonly)
	{
		glDisable (GL_ALPHA_TEST);
		glAlphaFunc (GL_GREATER, 0.666);
	}
	glTexEnvf(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	}
#else
	D_EndParticles ();
#endif
}


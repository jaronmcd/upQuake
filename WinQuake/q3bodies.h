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
q3bodies.h -- the players' bodies, between the program and Quake III Arena's own game: part of q3game.h

The dead fall, and the living move, as gl_ragdoll.c has them.  id's game says
who's hurt and who dies as it happens (BodyEvent), and its client game, once a
frame, how each player stands and where the doors and lifts are; it's told
what to draw in their place (Bodies), and the renderer the shape of each
(BodyMesh).  A body's shape is that of its legs', torso's and head's models
together, in that order, each surface's corners and triangles as its .md3 has
them.  Entities go by id's numbers.
*/

#ifndef Q3BODIES_H
#define Q3BODIES_H
#define	Q3B_MOST_STANCES	128
#define	Q3B_MOST_MOVERS		256
#define	Q3B_MOST_SHOWN		160
#define	Q3B_MOST_SIGNS		32
#define	Q3B_MOST_SHAPES		128		// up to 1.5 MB each, and none may be dropped

typedef enum
{
	Q3B_CLEAR,				// a level begins, or begins again: none of them are left
	Q3B_HURT,				// entity: by damage, and lives.  health: what it had
	Q3B_DIED,				// entity: velocity
	Q3B_GIBBED,				// entity: as it died, or since
	Q3B_LEFT,				// entity's body is other's from now on
	Q3B_SINKS,				// entity's body goes into the ground from now on
	Q3B_GONE,				// entity lives again, or its body's taken away
	Q3B_SHOT,				// from start to end
	Q3B_BLAST				// at start
} q3bodyeventtype_t;

typedef struct q3bodyevent_s
{
	int		type, entity, other;
	int		known, direct;		// what hurt it: whether point and way are told, and are where it struck
	float	damage, health;
	float	velocity[3], way[3], point[3];
	float	start[3], end[3];
} q3bodyevent_t;

typedef struct
{
	float	origin[3], axis[3][3];		// forward, left, up
} q3bodyplace_t;

// a player as id's client game would draw one
typedef struct
{
	int		entity, shape, look;		// shape: BodyShape's.  look: the game's own, given back with its body
	int		dead, ground, shoots, holds;
	int		unseen;						// it isn't in this view: your own, from inside it
	float	origin[3], yaw[2];			// degrees: the legs', the torso's
	int		frame[3][2];				// legs, torso, head: this one, and the one before
	float	back[3];					// how much of the one before
	q3bodyplace_t	place[3], hand;		// hand: where it holds its gun
} q3stance_t;

typedef struct
{
	int		entity, model;				// model: of the map's
	float	origin[3], angles[3];
} q3bodymover_t;

typedef struct q3bodiesin_s
{
	double	time;						// seconds, the level's
	float	step, gravity;				// step: since the last
	float	view[3];
	int		ragdolls, gibs, liverigs, reactions, corpsedamage, developer;
	float	corpsetime;
	int		numstances, nummovers;
	q3stance_t		stances[Q3B_MOST_STANCES];
	q3bodymover_t	movers[Q3B_MOST_MOVERS];
} q3bodiesin_t;

// one to draw: the whole of it, or one piece of a body that's been blown apart
typedef struct
{
	int		body, piece;				// piece: -1 for the whole
	int		live, look;
	float	middle[3];					// where its light's from
	int		holds;
	q3bodyplace_t	hand;
} q3bodyshown_t;

typedef enum {Q3S_KNOCK, Q3S_POOL, Q3S_TRAIL, Q3S_SPLASH, Q3S_BURST, Q3S_BLOOD} q3bodysigntype_t;

typedef struct
{
	int		type;
	float	at[3], way[3], size;
} q3bodysign_t;

typedef struct q3bodiesout_s
{
	int		hidden[Q3B_MOST_STANCES];	// each stance: a body stands in for it, so it isn't drawn
	int		shown[Q3B_MOST_STANCES];	// or it's drawn as this one of the bodies, -1 for as it is
	int		numbodies, numsigns;
	q3bodyshown_t	bodies[Q3B_MOST_SHOWN];
	q3bodysign_t	signs[Q3B_MOST_SIGNS];	// blood and noise that they leave
} q3bodiesout_t;

typedef struct q3bodymesh_s
{
	int			firstvert[3], firsttri[3];	// the legs', the torso's, the head's
	int			numverts, numtris;
	const float	*verts, *normals;		// a whole one's, in the map
	float		sunk;					// all of it's this much lower
	int			apart;					// but one blown apart has three corners to a triangle
	const float	*corners, *cornernormals;
	const unsigned char	*pieces;		// each triangle's piece, 255 for one that's gone
	int			numcaps;				// triangles that close it where it's cut
	const float	*caps, *capst, *capnormals;
	const unsigned char	*cappieces;
	float		mins[3], maxs[3];
} q3bodymesh_t;

#endif

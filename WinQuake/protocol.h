/*
Copyright (C) 1996-1997 Id Software, Inc.
Modified by the upQuake developers on 2026-12-13.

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
// protocol.h -- communications protocols

#define	PROTOCOL_VERSION	15		// id's: every map within its limits, and every demo
#define	PROTOCOL_FITZQUAKE	666		// larger limits in the same message shapes
#define	PROTOCOL_RMQ		999		// those, with a choice of coordinate sizes

// Original clients hold 600 entities. On protocol 15 a client that holds
// more says so before prespawn with the string command "maxedicts <n>".
#define	PROTOCOL15_MAX_EDICTS	600
#define	PROTOCOL15_MAX_STATICS	128		// and static entities

// protocol 999 sends these after its number in svc_serverinfo: what its
// coordinates and angles are made of
#define	PRFL_SHORTANGLE		(1<<1)	// angles in 16 bits
#define	PRFL_FLOATANGLE		(1<<2)	// angles as floats
#define	PRFL_24BITCOORD		(1<<3)	// coordinates in 24 bits
#define	PRFL_FLOATCOORD		(1<<4)	// coordinates as floats
#define	PRFL_EDICTSCALE		(1<<5)	// an entity's scale is sent
#define	PRFL_ALPHASANITY	(1<<6)	// not used
#define	PRFL_INT32COORD		(1<<7)	// coordinates in 32 bits, in sixteenths
#define	PRFL_MOREFLAGS		(1<<31)	// not used

// if the high bit of the servercmd is set, the low bits are fast update flags:
#define	U_MOREBITS	(1<<0)
#define	U_ORIGIN1	(1<<1)
#define	U_ORIGIN2	(1<<2)
#define	U_ORIGIN3	(1<<3)
#define	U_ANGLE2	(1<<4)
#define	U_NOLERP	(1<<5)		// don't interpolate movement
#define	U_FRAME		(1<<6)
#define U_SIGNAL	(1<<7)		// just differentiates from other updates

// svc_update can pass all of the fast update bits, plus more
#define	U_ANGLE1	(1<<8)
#define	U_ANGLE3	(1<<9)
#define	U_MODEL		(1<<10)
#define	U_COLORMAP	(1<<11)
#define	U_SKIN		(1<<12)
#define	U_EFFECTS	(1<<13)
#define	U_LONGENTITY	(1<<14)

// protocols 666 and 999
#define	U_EXTEND1		(1<<15)		// another byte of bits follows
#define	U_ALPHA			(1<<16)		// a byte: 0 the default, 1 invisible, 255 opaque
#define	U_FRAME2		(1<<17)		// a byte: the frame's high bits
#define	U_MODEL2		(1<<18)		// a byte: the model's high bits
#define	U_LERPFINISH	(1<<19)		// a byte: when the move ends, in 255ths of a second
#define	U_SCALE			(1<<20)		// a byte, with PRFL_EDICTSCALE
#define	U_UNUSED21		(1<<21)
#define	U_UNUSED22		(1<<22)
#define	U_EXTEND2		(1<<23)		// another byte of bits follows


#define	SU_VIEWHEIGHT	(1<<0)
#define	SU_IDEALPITCH	(1<<1)
#define	SU_PUNCH1		(1<<2)
#define	SU_PUNCH2		(1<<3)
#define	SU_PUNCH3		(1<<4)
#define	SU_VELOCITY1	(1<<5)
#define	SU_VELOCITY2	(1<<6)
#define	SU_VELOCITY3	(1<<7)
//define	SU_AIMENT		(1<<8)  AVAILABLE BIT
#define	SU_ITEMS		(1<<9)
#define	SU_ONGROUND		(1<<10)		// no data follows, the bit is it
#define	SU_INWATER		(1<<11)		// no data follows, the bit is it
#define	SU_WEAPONFRAME	(1<<12)
#define	SU_ARMOR		(1<<13)
#define	SU_WEAPON		(1<<14)

// protocols 666 and 999: the high bytes of what's sent as a byte above
#define	SU_EXTEND1		(1<<15)		// another byte of bits follows
#define	SU_WEAPON2		(1<<16)
#define	SU_ARMOR2		(1<<17)
#define	SU_AMMO2		(1<<18)
#define	SU_SHELLS2		(1<<19)
#define	SU_NAILS2		(1<<20)
#define	SU_ROCKETS2		(1<<21)
#define	SU_CELLS2		(1<<22)
#define	SU_EXTEND2		(1<<23)		// another byte of bits follows
#define	SU_WEAPONFRAME2	(1<<24)
#define	SU_WEAPONALPHA	(1<<25)		// a byte: the view weapon's alpha
#define	SU_UNUSED26		(1<<26)
#define	SU_UNUSED27		(1<<27)
#define	SU_UNUSED28		(1<<28)
#define	SU_UNUSED29		(1<<29)
#define	SU_UNUSED30		(1<<30)
#define	SU_EXTEND3		(1<<31)

// a sound with no channel is a local only sound
#define	SND_VOLUME		(1<<0)		// a byte
#define	SND_ATTENUATION	(1<<1)		// a byte
#define	SND_LOOPING		(1<<2)		// a long

// protocols 666 and 999
#define	SND_LARGEENTITY	(1<<3)		// the entity as a short, the channel as a byte
#define	SND_LARGESOUND	(1<<4)		// the sound as a short

// protocols 666 and 999: what's in svc_spawnbaseline2 and svc_spawnstatic2
#define	B_LARGEMODEL	(1<<0)		// the model as a short
#define	B_LARGEFRAME	(1<<1)		// the frame as a short
#define	B_ALPHA			(1<<2)		// a byte of alpha follows

// an entity's alpha as sent: 0 the default (opaque), 1 invisible, 255 opaque
#define	ENTALPHA_DEFAULT	0
#define	ENTALPHA_ZERO		1
#define	ENTALPHA_ONE		255
#define	ENTALPHA_DECODE(a)	(((a)==ENTALPHA_DEFAULT)?1.0f:((float)(a)-1)/(254))


// defaults for clientinfo messages
#define	DEFAULT_VIEWHEIGHT	22


// game types sent by serverinfo
// these determine which intermission screen plays
#define	GAME_COOP			0
#define	GAME_DEATHMATCH		1

//==================
// note that there are some defs.qc that mirror to these numbers
// also related to svc_strings[] in cl_parse
//==================

//
// server to client
//
#define	svc_bad				0
#define	svc_nop				1
#define	svc_disconnect		2
#define	svc_updatestat		3	// [byte] [long]
#define	svc_version			4	// [long] server version
#define	svc_setview			5	// [short] entity number
#define	svc_sound			6	// <see code>
#define	svc_time			7	// [float] server time
#define	svc_print			8	// [string] null terminated string
#define	svc_stufftext		9	// [string] stuffed into client's console buffer
								// the string should be \n terminated
#define	svc_setangle		10	// [angle3] set the view angle to this absolute value
	
#define	svc_serverinfo		11	// [long] version
						// [string] signon string
						// [string]..[0]model cache
						// [string]...[0]sounds cache
#define	svc_lightstyle		12	// [byte] [string]
#define	svc_updatename		13	// [byte] [string]
#define	svc_updatefrags		14	// [byte] [short]
#define	svc_clientdata		15	// <shortbits + data>
#define	svc_stopsound		16	// <see code>
#define	svc_updatecolors	17	// [byte] [byte]
#define	svc_particle		18	// [vec3] <variable>
#define	svc_damage			19
	
#define	svc_spawnstatic		20
//	svc_spawnbinary		21
#define	svc_spawnbaseline	22
	
#define	svc_temp_entity		23

#define	svc_setpause		24	// [byte] on / off
#define	svc_signonnum		25	// [byte]  used for the signon sequence

#define	svc_centerprint		26	// [string] to put in center of the screen

#define	svc_killedmonster	27
#define	svc_foundsecret		28

#define	svc_spawnstaticsound	29	// [coord3] [byte] samp [byte] vol [byte] aten

#define	svc_intermission	30		// [string] music
#define	svc_finale			31		// [string] music [string] text

#define	svc_cdtrack			32		// [byte] track [byte] looptrack
#define svc_sellscreen		33

#define svc_cutscene		34

// protocols 666 and 999
#define	svc_skybox			37		// [string] the sky's name
#define	svc_bf				40		// the bonus flash
#define	svc_fog				41		// [byte] density [byte] red, green, blue [short] time, in 100ths
#define	svc_spawnbaseline2	42		// svc_spawnbaseline with a byte of B_ bits
#define	svc_spawnstatic2	43		// svc_spawnstatic with a byte of B_ bits
#define	svc_spawnstaticsound2	44	// [coord3] [short] samp [byte] vol [byte] aten
#define	svc_achievement		52		// [string] its name: the rerelease's game code sends it

//
// client to server
//
#define	clc_bad			0
#define	clc_nop 		1
#define	clc_disconnect	2
#define	clc_move		3			// [usercmd_t]
#define	clc_stringcmd	4		// [string] message


//
// temp entity events
//
#define	TE_SPIKE			0
#define	TE_SUPERSPIKE		1
#define	TE_GUNSHOT			2
#define	TE_EXPLOSION		3
#define	TE_TAREXPLOSION		4
#define	TE_LIGHTNING1		5
#define	TE_LIGHTNING2		6
#define	TE_WIZSPIKE			7
#define	TE_KNIGHTSPIKE		8
#define	TE_LIGHTNING3		9
#define	TE_LAVASPLASH		10
#define	TE_TELEPORT			11
#define TE_EXPLOSION2		12

// PGM 01/21/97 
#define TE_BEAM				13
// PGM 01/21/97 

#ifdef QUAKE2
#define TE_IMPLOSION		14
#define TE_RAILTRAIL		15
#endif

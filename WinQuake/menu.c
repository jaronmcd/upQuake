/*
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 the upQuake developers
Modified by the upQuake developers on 2026-12-03, 2026-12-09,
2026-12-13, 2026-12-15, 2026-12-18, 2026-12-19, 2026-12-20,
2026-12-27, 2026-12-28, 2026-12-29, 2026-12-30, 2026-12-31.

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
#include "gameplay.h"
#include "q2native.h"
#include "sv_bots.h"

void (*vid_menudrawfn)(void);
void (*vid_menukeyfn)(int key);

enum {m_none, m_main, m_quake2, m_singleplayer, m_load, m_save, m_multiplayer, m_setup, m_net, m_options, m_video, m_keys, m_help, m_quit, m_serialconfig, m_modemconfig, m_lanconfig, m_gameoptions, m_search, m_slist, m_enhanced, m_training, m_controller} m_state;

void M_Menu_Main_f (void);
	void M_Menu_SinglePlayer_f (void);
		void M_Menu_Load_f (void);
		void M_Menu_Save_f (void);
	void M_Menu_MultiPlayer_f (void);
		void M_Menu_Setup_f (void);
		void M_Menu_Net_f (void);
	void M_Menu_Options_f (void);
		void M_Menu_Keys_f (void);
		void M_Menu_Video_f (void);
	void M_Menu_Help_f (void);
	void M_Menu_Quit_f (void);
void M_Menu_SerialConfig_f (void);
	void M_Menu_ModemConfig_f (void);
void M_Menu_LanConfig_f (void);
void M_Menu_GameOptions_f (void);
void M_Menu_BotMatch_f (void);
void M_Menu_Training_f (void);
void M_Menu_Search_f (void);
void M_Menu_ServerList_f (void);

void M_Main_Draw (void);
	void M_SinglePlayer_Draw (void);
		void M_Load_Draw (void);
		void M_Save_Draw (void);
	void M_MultiPlayer_Draw (void);
		void M_Setup_Draw (void);
		void M_Net_Draw (void);
	void M_Options_Draw (void);
		void M_Keys_Draw (void);
		void M_Video_Draw (void);
	void M_Help_Draw (void);
	void M_Quit_Draw (void);
void M_SerialConfig_Draw (void);
	void M_ModemConfig_Draw (void);
void M_LanConfig_Draw (void);
void M_GameOptions_Draw (void);
void M_Search_Draw (void);
void M_ServerList_Draw (void);

void M_Main_Key (int key);
	void M_SinglePlayer_Key (int key);
		void M_Load_Key (int key);
		void M_Save_Key (int key);
	void M_MultiPlayer_Key (int key);
		void M_Setup_Key (int key);
		void M_Net_Key (int key);
	void M_Options_Key (int key, qboolean controller);
		void M_Keys_Key (int key, qboolean controller);
		void M_Video_Key (int key);
	void M_Help_Key (int key);
	void M_Quit_Key (int key);
void M_SerialConfig_Key (int key);
	void M_ModemConfig_Key (int key);
void M_LanConfig_Key (int key);
void M_GameOptions_Key (int key);
void M_Search_Key (int key);
void M_ServerList_Key (int key);

qboolean	m_entersound;		// play after drawing a frame, so caching
								// won't disrupt the sound
qboolean	m_recursiveDraw;

int			m_return_state;
qboolean	m_return_onerror;
char		m_return_reason [32];

#define StartingGame	(m_multiplayer_cursor == 1)
#define JoiningGame		(m_multiplayer_cursor == 0)
#define SerialConfig	(m_net_cursor == 0)
#define DirectConfig	(m_net_cursor == 1)
#define	IPXConfig		(m_net_cursor == 2)
#define	TCPIPConfig		(m_net_cursor == 3)

void M_ConfigureNetSubsystem(void);

/*
================
M_DrawCharacter

Draws one solid graphics character
================
*/
void M_DrawCharacter (int cx, int line, int num)
{
	Draw_Character ( cx + ((vid.width - 320)>>1), line, num);
}

void M_Print (int cx, int cy, char *str)
{
	while (*str)
	{
		M_DrawCharacter (cx, cy, (*str)+128);
		str++;
		cx += 8;
	}
}

void M_PrintWhite (int cx, int cy, char *str)
{
	while (*str)
	{
		M_DrawCharacter (cx, cy, *str);
		str++;
		cx += 8;
	}
}

void M_DrawTransPic (int x, int y, qpic_t *pic)
{
	Draw_TransPic (x + ((vid.width - 320)>>1), y, pic);
}

void M_DrawPic (int x, int y, qpic_t *pic)
{
	Draw_Pic (x + ((vid.width - 320)>>1), y, pic);
}

byte identityTable[256];
byte translationTable[256];

void M_BuildTranslationTable(int top, int bottom)
{
	int		j;
	byte	*dest, *source;

	for (j = 0; j < 256; j++)
		identityTable[j] = j;
	dest = translationTable;
	source = identityTable;
	memcpy (dest, source, 256);

	if (top < 128)	// the artists made some backwards ranges.  sigh.
		memcpy (dest + TOP_RANGE, source + top, 16);
	else
		for (j=0 ; j<16 ; j++)
			dest[TOP_RANGE+j] = source[top+15-j];

	if (bottom < 128)
		memcpy (dest + BOTTOM_RANGE, source + bottom, 16);
	else
		for (j=0 ; j<16 ; j++)
			dest[BOTTOM_RANGE+j] = source[bottom+15-j];
}


void M_DrawTransPicTranslate (int x, int y, qpic_t *pic)
{
	Draw_TransPicTranslate (x + ((vid.width - 320)>>1), y, pic, translationTable);
}


void M_DrawTextBox (int x, int y, int width, int lines)
{
	qpic_t	*p;
	int		cx, cy;
	int		n;

	// draw left side
	cx = x;
	cy = y;
	p = Draw_CachePic ("gfx/box_tl.lmp");
	M_DrawTransPic (cx, cy, p);
	p = Draw_CachePic ("gfx/box_ml.lmp");
	for (n = 0; n < lines; n++)
	{
		cy += 8;
		M_DrawTransPic (cx, cy, p);
	}
	p = Draw_CachePic ("gfx/box_bl.lmp");
	M_DrawTransPic (cx, cy+8, p);

	// draw middle
	cx += 8;
	while (width > 0)
	{
		cy = y;
		p = Draw_CachePic ("gfx/box_tm.lmp");
		M_DrawTransPic (cx, cy, p);
		p = Draw_CachePic ("gfx/box_mm.lmp");
		for (n = 0; n < lines; n++)
		{
			cy += 8;
			if (n == 1)
				p = Draw_CachePic ("gfx/box_mm2.lmp");
			M_DrawTransPic (cx, cy, p);
		}
		p = Draw_CachePic ("gfx/box_bm.lmp");
		M_DrawTransPic (cx, cy+8, p);
		width -= 2;
		cx += 16;
	}

	// draw right side
	cy = y;
	p = Draw_CachePic ("gfx/box_tr.lmp");
	M_DrawTransPic (cx, cy, p);
	p = Draw_CachePic ("gfx/box_mr.lmp");
	for (n = 0; n < lines; n++)
	{
		cy += 8;
		M_DrawTransPic (cx, cy, p);
	}
	p = Draw_CachePic ("gfx/box_br.lmp");
	M_DrawTransPic (cx, cy+8, p);
}

//=============================================================================

int m_save_demonum;

/*
================
M_ToggleMenu_f
================
*/
void M_ToggleMenu_f (void)
{
	m_entersound = true;

	if (key_dest == key_menu)
	{
		if (m_state != m_main)
		{
			M_Menu_Main_f ();
			return;
		}
		key_dest = key_game;
		m_state = m_none;
		return;
	}
	if (key_dest == key_console)
	{
		Con_ToggleConsole_f ();
	}
	else
	{
		M_Menu_Main_f ();
	}
}


//=============================================================================
/* MAIN MENU */

int	m_main_cursor;
#define	MAIN_ITEMS	5


void M_Menu_Main_f (void)
{
	if (key_dest != key_menu)
	{
		m_save_demonum = cls.demonum;
		cls.demonum = -1;
	}
	key_dest = key_menu;
	m_state = m_main;
	m_entersound = true;
}


#ifdef GLQUAKE
/*
Quake II's own, in its pictures, where there's no Quake.  And what to begin
its campaign with, which Quake's Single Player menu leads to as well
*/
static const char	*const q2main[] = {"game", "options", "quit"};
#define	Q2MAIN_ITEMS	3
#define	Q2MAIN_X		110

static void M_Quake2Main_Draw (void)
{
	int		i, left = ((int)vid.width - 320) >> 1;

	CL_Q2Picture (left + 40, 14, "m_main_plaque");
	CL_Q2Picture (left + 41, 184, "m_main_logo");
	for (i=0 ; i<Q2MAIN_ITEMS ; i++)
		CL_Q2Picture (left + Q2MAIN_X, 27 + i*40, va ("m_main_%s%s", q2main[i], i == m_main_cursor ? "_sel" : ""));
	CL_Q2Picture (left + Q2MAIN_X - 25, 25 + m_main_cursor*40, va ("m_cursor%i", (int)(realtime * 10) % 15));
}

static const char	*const q2levels[] = {"Easy", "Medium", "Hard", "Nightmare"};
#define	Q2LEVELS		4
#define	QUAKE2_ITEMS	(com_quake2alone ? Q2LEVELS + 2 : Q2LEVELS)		// Quake's menu has the other two itself
static int	m_quake2_cursor = 1;

void M_Menu_Quake2_f (void)
{
	key_dest = key_menu;
	m_state = m_quake2;
	m_entersound = true;
}

static void M_Quake2_Draw (void)
{
	int		i;

	CL_Q2Picture ((int)(vid.width - 275) / 2, 4, "m_banner_game");
	M_PrintWhite (104, 48, "New campaign");
	for (i=0 ; i<Q2LEVELS ; i++)
		M_Print (120, 62 + i*10, (char *)q2levels[i]);
	if (com_quake2alone)
	{
		M_PrintWhite (104, 112, "Load game");
		M_PrintWhite (104, 126, "Save game");
	}
	M_DrawCharacter (m_quake2_cursor < Q2LEVELS ? 106 : 90, m_quake2_cursor < Q2LEVELS ? 62 + m_quake2_cursor*10
		: 112 + (m_quake2_cursor - Q2LEVELS)*14, 12+((int)(realtime*4)&1));
}

static void M_Quake2_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		if (com_quake2alone)
			M_Menu_Main_f ();
		else
			M_Menu_SinglePlayer_f ();
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		m_quake2_cursor = (m_quake2_cursor + 1) % QUAKE2_ITEMS;
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		m_quake2_cursor = (m_quake2_cursor + QUAKE2_ITEMS - 1) % QUAKE2_ITEMS;
		break;

	case K_ENTER:
		m_entersound = true;
		if (m_quake2_cursor == Q2LEVELS)
			M_Menu_Load_f ();
		else if (m_quake2_cursor == Q2LEVELS + 1)
			M_Menu_Save_f ();
		else
		{
			if (sv.active && !SCR_ModalMessage ("Are you sure you want to\nstart a new game?\n"))
				break;
			Cbuf_AddText (va ("campaign %i\n", m_quake2_cursor));
		}
		break;
	}
}

// Where nothing's been begun by the time the configs and the command line have been read
static void M_First_f (void)
{
	if (!sv.active && cls.state == ca_disconnected && !CL_FilmShowing ())
		M_Menu_Main_f ();
}
#endif

#ifdef GLQUAKE
#define	NUM_MAIN	(com_quake2alone ? Q2MAIN_ITEMS : MAIN_ITEMS)
#else
#define	NUM_MAIN	MAIN_ITEMS
#endif

void M_Main_Draw (void)
{
	int		f;
	qpic_t	*p;

#ifdef GLQUAKE
	if (com_quake2alone)
	{
		M_Quake2Main_Draw ();
		return;
	}
#endif

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/ttl_main.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);
	M_DrawTransPic (72, 32, Draw_CachePic ("gfx/mainmenu.lmp") );

	f = (int)(host_time * 10)%6;

	M_DrawTransPic (54, 32 + m_main_cursor * 20,Draw_CachePic( va("gfx/menudot%i.lmp", f+1 ) ) );
}


void M_Main_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		key_dest = key_game;
		m_state = m_none;
		cls.demonum = m_save_demonum;
		if (cls.demonum != -1 && !cls.demoplayback && cls.state != ca_connected)
			CL_NextDemo ();
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		if (++m_main_cursor >= NUM_MAIN)
			m_main_cursor = 0;
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		if (--m_main_cursor < 0)
			m_main_cursor = NUM_MAIN - 1;
		break;

	case K_ENTER:
		m_entersound = true;

#ifdef GLQUAKE
		if (com_quake2alone)
		{
			if (!m_main_cursor)
				M_Menu_Quake2_f ();
			else if (m_main_cursor == 1)
				M_Menu_Options_f ();
			else
				M_Menu_Quit_f ();
			break;
		}
#endif
		switch (m_main_cursor)
		{
		case 0:
			M_Menu_SinglePlayer_f ();
			break;

		case 1:
			M_Menu_MultiPlayer_f ();
			break;

		case 2:
			M_Menu_Options_f ();
			break;

		case 3:
			M_Menu_Help_f ();
			break;

		case 4:
			M_Menu_Quit_f ();
			break;
		}
	}
}

//=============================================================================
/* SINGLE PLAYER MENU */

int	m_singleplayer_cursor;
#define	SINGLEPLAYER_ITEMS	3

// Under New Game, Load and Save, a row for each other game found to play
// through alone (a game folder with a start map: the mission packs, the
// rerelease's, and Quake's own from within one), which starts Quake again
// in it, at its start
#define	MAX_PACKS		8
#define	PACKS_Y			104		// under sp_menu.lmp's three rows
static char	packs[MAX_PACKS][32];
static int	numpacks;

// whose the next game is, under them.  Only glquake has more than one
#ifdef GLQUAKE
#define	HAVE_GAMEPLAY	1
#else
#define	HAVE_GAMEPLAY	0
#endif
#define	GAMEPLAY_ROW	(numpacks + (havecampaign ? 1 : 0))

// Quake II's campaign, if it's here, comes after the packs
#ifdef GLQUAKE
static qboolean	havecampaign;
#else
#define	havecampaign	false
#endif
#define	CAMPAIGN_ROW	numpacks

static char *M_GameplayTitle (void)
{
	return !Q_strcasecmp (gameplay.string, "quake") ? "Quake"
		: !Q_strcasecmp (gameplay.string, "quake2") ? Gameplay_Lacks ("quake2") ? "Quake II (missing)" : "Quake II"
		: !Q_strcasecmp (gameplay.string, "quake3") ? Gameplay_Lacks ("quake3") ? "Quake III (missing)" : "Quake III"
		: "as each map's own";
}

static char *M_BotGameplayTitle (void)
{
	char	*choice = sv_botgameplay.string;

	return !Q_strcasecmp (choice, "same") ? "the same"
		: !Q_strcasecmp (choice, "mixed") ? "balanced random mix"
		: !Q_strcasecmp (choice, "quake") ? "Quake"
		: !Q_strcasecmp (choice, "quake2") ? Gameplay_Lacks ("quake2") ? "Quake II (missing)" : "Quake II"
		: !Q_strcasecmp (choice, "quake3") ? Gameplay_Lacks ("quake3") ? "Quake III (missing)" : "Quake III"
		: "a list of games";
}

static const struct
{
	const char	*folder, *title;
} packtitles[] = {	// in the order they came out, as the rerelease names them
	{GAMENAME, "Quake"},
	{"hipnotic", "Scourge of Armagon"},
	{"rogue", "Dissolution of Eternity"},
	{"dopa", "Dimension of the Past"},
	{"mg1", "Dimension of the Machine"},
	{"mg3", "Dawn of the Machine"},
	{"ctf", "Capture the Flag"},
};
#define	NUM_PACKTITLES	(sizeof(packtitles) / sizeof(packtitles[0]))

// where a folder comes in the list: those named above in their order,
// then the rest by name
static int M_PackOrder (const char *folder)
{
	int		i;

	for (i=0 ; i<NUM_PACKTITLES ; i++)
		if (!Q_strcasecmp ((char *)folder, (char *)packtitles[i].folder))
			return i;
	return NUM_PACKTITLES;
}

static const char *M_PackTitle (const char *folder)
{
	int		i;

	i = M_PackOrder (folder);
	return i < NUM_PACKTITLES ? packtitles[i].title : folder;
}

static void M_FoundPack (const char *name, void *context)
{
	int		i, order, existing;

	if (strlen (name) >= sizeof(packs[0])
		|| !Q_strcasecmp ((char *)name, (char *)COM_GameFolder ()) || !COM_GameHasMap (name, "start"))
		return;
	order = M_PackOrder (name);
	for (i=0 ; i<numpacks ; i++)
	{
		existing = M_PackOrder (packs[i]);
		if (order < existing || (order == existing
			&& Q_strcasecmp ((char *)name, packs[i]) < 0))
			break;
	}
	if (i == MAX_PACKS)
		return;
	if (numpacks < MAX_PACKS)
		numpacks++;
	if (i + 1 < numpacks)
		memmove (packs + i + 1, packs + i, (numpacks - i - 1) * sizeof(packs[0]));
	Q_strcpy (packs[i], (char *)name);
}

void M_Menu_SinglePlayer_f (void)
{
#ifdef GLQUAKE
	if (com_quake2alone)
	{	// Quake's, and there's none
		M_Menu_Quake2_f ();
		return;
	}
#endif
	key_dest = key_menu;
	m_state = m_singleplayer;
	m_entersound = true;

	numpacks = 0;
	COM_ListGameFolders (M_FoundPack, NULL);
#ifdef GLQUAKE
	Host_FindGames ();
	havecampaign = Q2N_IsCampaign ("q2:base1");
#endif
	if (m_singleplayer_cursor >= SINGLEPLAYER_ITEMS + GAMEPLAY_ROW + HAVE_GAMEPLAY)
		m_singleplayer_cursor = 0;
}


void M_SinglePlayer_Draw (void)
{
	int		f, i;
	qpic_t	*p;
	const char	*lacks;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/ttl_sgl.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);
	M_DrawTransPic (72, 32, Draw_CachePic ("gfx/sp_menu.lmp") );

	for (i=0 ; i<numpacks ; i++)
		M_Print (74, PACKS_Y + i*10, (char *)M_PackTitle (packs[i]));
	if (havecampaign)
		M_Print (74, PACKS_Y + CAMPAIGN_ROW*10, "Quake II");

	if (HAVE_GAMEPLAY)
	{
		M_Print (74, PACKS_Y + GAMEPLAY_ROW*10, "Gameplay");
		M_PrintWhite (154, PACKS_Y + GAMEPLAY_ROW*10, M_GameplayTitle ());
		lacks = Gameplay_Lacks (gameplay.string);
		if (lacks)
			M_Print (48, PACKS_Y + GAMEPLAY_ROW*10 + 12, va ("Needs %s", lacks));
	}

	if (m_singleplayer_cursor >= SINGLEPLAYER_ITEMS)
	{
		M_DrawCharacter (60, PACKS_Y + (m_singleplayer_cursor - SINGLEPLAYER_ITEMS)*10,
			12+((int)(realtime*4)&1));
		return;
	}
	f = (int)(host_time * 10)%6;

	M_DrawTransPic (54, 32 + m_singleplayer_cursor * 20,Draw_CachePic( va("gfx/menudot%i.lmp", f+1 ) ) );
}


void M_SinglePlayer_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		if (++m_singleplayer_cursor >= SINGLEPLAYER_ITEMS + GAMEPLAY_ROW + HAVE_GAMEPLAY)
			m_singleplayer_cursor = 0;
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		if (--m_singleplayer_cursor < 0)
			m_singleplayer_cursor = SINGLEPLAYER_ITEMS + GAMEPLAY_ROW + HAVE_GAMEPLAY - 1;
		break;

	case K_LEFTARROW:
	case K_RIGHTARROW:
		if (!HAVE_GAMEPLAY || m_singleplayer_cursor != SINGLEPLAYER_ITEMS + GAMEPLAY_ROW)
			break;
		S_LocalSound ("misc/menu3.wav");
		Cvar_Set ("gameplay", (char *)Gameplay_Next (gameplay.string, key == K_LEFTARROW ? -1 : 1));
		break;

	case K_ENTER:
		m_entersound = true;

		if (HAVE_GAMEPLAY && m_singleplayer_cursor == SINGLEPLAYER_ITEMS + GAMEPLAY_ROW)
		{
			Cvar_Set ("gameplay", (char *)Gameplay_Next (gameplay.string, 1));
			break;
		}
#ifdef GLQUAKE
		if (havecampaign && m_singleplayer_cursor == SINGLEPLAYER_ITEMS + CAMPAIGN_ROW)
		{
			M_Menu_Quake2_f ();
			break;
		}
#endif
		if (m_singleplayer_cursor >= SINGLEPLAYER_ITEMS)
		{
			if (sv.active)
				if (!SCR_ModalMessage("Are you sure you want to\nstart a new game?\n"))
					break;
			Host_RestartIn (packs[m_singleplayer_cursor - SINGLEPLAYER_ITEMS], "map start");
			break;
		}
		switch (m_singleplayer_cursor)
		{
		case 0:
			if (sv.active)
				if (!SCR_ModalMessage("Are you sure you want to\nstart a new game?\n"))
					break;
			key_dest = key_game;
			if (sv.active)
				Cbuf_AddText ("disconnect\n");
			Cbuf_AddText ("maxplayers 1\n");
			Cbuf_AddText ("map start\n");
			break;

		case 1:
			M_Menu_Load_f ();
			break;

		case 2:
			M_Menu_Save_f ();
			break;
		}
	}
}

//=============================================================================
/* LOAD/SAVE MENU */

int		load_cursor;		// 0 < load_cursor < MAX_SAVEGAMES

#define	MAX_SAVEGAMES		12
char	m_filenames[MAX_SAVEGAMES][SAVEGAME_COMMENT_LENGTH+1];
int		loadable[MAX_SAVEGAMES];

void M_ScanSaves (void)
{
	int		i, j;
	char	name[MAX_OSPATH];
	FILE	*f;
	int		version;

	for (i=0 ; i<MAX_SAVEGAMES ; i++)
	{
		strcpy (m_filenames[i], "--- UNUSED SLOT ---");
		loadable[i] = false;
		sprintf (name, "%s/s%i.sav", com_writedir, i);
		f = fopen (name, "r");
		if (!f)
			continue;
		fscanf (f, "%i\n", &version);
		fscanf (f, "%79s\n", name);
		strncpy (m_filenames[i], name, sizeof(m_filenames[i])-1);

	// change _ back to space
		for (j=0 ; j<SAVEGAME_COMMENT_LENGTH ; j++)
			if (m_filenames[i][j] == '_')
				m_filenames[i][j] = ' ';
		loadable[i] = true;
		fclose (f);
	}
}

void M_Menu_Load_f (void)
{
	m_entersound = true;
	m_state = m_load;
	key_dest = key_menu;
	M_ScanSaves ();
}


void M_Menu_Save_f (void)
{
	if (!sv.active)
		return;
	if (cl.intermission)
		return;
	if (svs.maxclients != 1)
		return;
	m_entersound = true;
	m_state = m_save;
	key_dest = key_menu;
	M_ScanSaves ();
}


void M_Load_Draw (void)
{
	int		i;
	qpic_t	*p;

	p = Draw_CachePic ("gfx/p_load.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);

	for (i=0 ; i< MAX_SAVEGAMES; i++)
		M_Print (16, 32 + 8*i, m_filenames[i]);

// line cursor
	M_DrawCharacter (8, 32 + load_cursor*8, 12+((int)(realtime*4)&1));
}


void M_Save_Draw (void)
{
	int		i;
	qpic_t	*p;

	p = Draw_CachePic ("gfx/p_save.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);

	for (i=0 ; i<MAX_SAVEGAMES ; i++)
		M_Print (16, 32 + 8*i, m_filenames[i]);

// line cursor
	M_DrawCharacter (8, 32 + load_cursor*8, 12+((int)(realtime*4)&1));
}


void M_Load_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_SinglePlayer_f ();
		break;

	case K_ENTER:
		S_LocalSound ("misc/menu2.wav");
		if (!loadable[load_cursor])
			return;
		m_state = m_none;
		key_dest = key_game;

	// Host_Loadgame_f can't bring up the loading plaque because too much
	// stack space has been used, so do it now
		SCR_BeginLoadingPlaque ();

	// issue the load command
		Cbuf_AddText (va ("load s%i\n", load_cursor) );
		return;

	case K_UPARROW:
	case K_LEFTARROW:
		S_LocalSound ("misc/menu1.wav");
		load_cursor--;
		if (load_cursor < 0)
			load_cursor = MAX_SAVEGAMES-1;
		break;

	case K_DOWNARROW:
	case K_RIGHTARROW:
		S_LocalSound ("misc/menu1.wav");
		load_cursor++;
		if (load_cursor >= MAX_SAVEGAMES)
			load_cursor = 0;
		break;
	}
}


void M_Save_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_SinglePlayer_f ();
		break;

	case K_ENTER:
		m_state = m_none;
		key_dest = key_game;
		Cbuf_AddText (va("save s%i\n", load_cursor));
		return;

	case K_UPARROW:
	case K_LEFTARROW:
		S_LocalSound ("misc/menu1.wav");
		load_cursor--;
		if (load_cursor < 0)
			load_cursor = MAX_SAVEGAMES-1;
		break;

	case K_DOWNARROW:
	case K_RIGHTARROW:
		S_LocalSound ("misc/menu1.wav");
		load_cursor++;
		if (load_cursor >= MAX_SAVEGAMES)
			load_cursor = 0;
		break;
	}
}

//=============================================================================
/* MULTIPLAYER MENU */

int	m_multiplayer_cursor;
#define	MULTIPLAYER_ITEMS	4		// id's three, and Bot Match


void M_Menu_MultiPlayer_f (void)
{
#ifdef GLQUAKE
	if (com_quake2alone)
	{	// Quake's, and there's none
		M_Menu_Quake2_f ();
		return;
	}
#endif
	key_dest = key_menu;
	m_state = m_multiplayer;
	m_entersound = true;
}


// The large menu type is baked into pictures. Read the indexed originals
// before the GL renderer replaces their pixels with texture coordinates.
static qpic_t *M_MenuSource (char *path, int width, int height)
{
	qpic_t *src = (qpic_t *)COM_LoadTempFile (path);
	if (!src || com_filesize < 8 + width * height)
		return NULL;
	SwapPic (src);
	return src->width == width && src->height == height ? src : NULL;
}

enum { BOT_LABEL_WIDTH = 168, BOT_LABEL_HEIGHT = 20 };
typedef struct
{
	int width, height;
	byte data[BOT_LABEL_WIDTH * BOT_LABEL_HEIGHT];
} botlabel_t;

static void M_Letter (botlabel_t *dst, int x, int y, qpic_t *src,
                      int sx, int sy, int width, int height)
{
	int i;
	for (i = 0; i < height; i++)
		memcpy (dst->data + (y+i)*dst->width + x,
		        src->data + (sy+i)*src->width + sx, width);
}

static qpic_t *M_BotMatchPic (void)
{
	static botlabel_t label = {BOT_LABEL_WIDTH, BOT_LABEL_HEIGHT, {0}};
	static qboolean tried;
	static qpic_t *cached;
	botlabel_t *p = &label;
	qpic_t *src;

	if (tried)
		return cached;
	tried = true; // use plain text for incompatible replacement menus
	src = M_MenuSource ("gfx/mainmenu.lmp", 240, 112);
	if (!src)
		return NULL;
	memset (p->data, 255, sizeof(p->data));
	M_Letter (p, 1, 0, src, 1, 61, 9, 16); // continuous B stem from Help
	M_Letter (p, 70, 0, src, 1, 21, 22, 17); // M from Multiplayer
	M_Letter (p, 143, 2, src, 1, 61, 21, 3); // H from Help, in small caps
	M_Letter (p, 143, 5, src, 1, 66, 21, 6);
	M_Letter (p, 143, 11, src, 1, 73, 21, 4);

	src = M_MenuSource ("gfx/mp_menu.lmp", 232, 64);
	if (!src)
		return NULL;

	// Shape the B around the stem's crossbar. The upper curve is
	// shorter and one pixel narrower than the lower curve.
	M_Letter (p, 10, 0, src, 88, 43, 9, 3);
	M_Letter (p, 11, 3, src, 90, 47, 8, 2);
	M_Letter (p, 10, 5, src, 89, 50, 9, 2);
	M_Letter (p, 9, 7, src, 88, 44, 10, 1);
	M_Letter (p, 7, 7, src, 42, 44, 5, 1);
	M_Letter (p, 10, 8, src, 88, 45, 10, 8);
	M_Letter (p, 7, 0, src, 42, 43, 6, 2);
	M_Letter (p, 7, 14, src, 89, 51, 6, 2);

	M_Letter (p, 21, 2, src, 14, 2, 21, 13); // O from Join
	M_Letter (p, 43, 2, src, 40, 43, 18, 16); // T from Setup
	M_Letter (p, 92, 1, src, 71, 1, 19, 14); // A from Join a Game
	M_Letter (p, 109, 2, src, 40, 43, 18, 16);
	// Match the O's weight and use the open terminals of the TCP/IP C.
	M_Letter (p, 126, 2, src, 14, 2, 11, 13);
	src = M_MenuSource ("gfx/netmen4.lmp", 176, 19);
	if (!src)
		return NULL;
	M_Letter (p, 136, 2, src, 25, 6, 5, 4);
	M_Letter (p, 136, 11, src, 25, 14, 5, 4);
	cached = (qpic_t *)p;
#ifdef GLQUAKE
	Draw_UploadPic (cached);
#endif
	return cached;
}

void M_MultiPlayer_Draw (void)
{
	int		f;
	qpic_t	*p;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_multi.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);
	M_DrawTransPic (72, 32, Draw_CachePic ("gfx/mp_menu.lmp") );

	f = (int)(host_time * 10)%6;

	M_DrawTransPic (54, 32 + m_multiplayer_cursor * 20,Draw_CachePic( va("gfx/menudot%i.lmp", f+1 ) ) );

	p = M_BotMatchPic ();
	if (p)
		M_DrawTransPic (72, 92, p);
	else
		M_Print (74, 96, "Bot Match");

	if (serialAvailable || ipxAvailable || tcpipAvailable)
		return;
	M_PrintWhite ((320/2) - ((27*8)/2), 148, "No Communications Available");
}


void M_MultiPlayer_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		if (++m_multiplayer_cursor >= MULTIPLAYER_ITEMS)
			m_multiplayer_cursor = 0;
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		if (--m_multiplayer_cursor < 0)
			m_multiplayer_cursor = MULTIPLAYER_ITEMS - 1;
		break;

	case K_ENTER:
		m_entersound = true;
		switch (m_multiplayer_cursor)
		{
		case 0:
			if (serialAvailable || ipxAvailable || tcpipAvailable)
				M_Menu_Net_f ();
			break;

		case 1:
			if (serialAvailable || ipxAvailable || tcpipAvailable)
				M_Menu_Net_f ();
			break;

		case 2:
			M_Menu_Setup_f ();
			break;

		case 3:		// played here, so it needs no network
			M_Menu_BotMatch_f ();
			break;
		}
	}
}

//=============================================================================
/* SETUP MENU */

int		setup_cursor = 4;
int		setup_cursor_table[] = {40, 56, 80, 104, 140};

char	setup_hostname[16];
char	setup_myname[16];
int		setup_oldtop;
int		setup_oldbottom;
int		setup_top;
int		setup_bottom;

#define	NUM_SETUP_CMDS	5

void M_Menu_Setup_f (void)
{
	key_dest = key_menu;
	m_state = m_setup;
	m_entersound = true;
	Q_strcpy(setup_myname, cl_name.string);
	Q_strcpy(setup_hostname, hostname.string);
	setup_top = setup_oldtop = ((int)cl_color.value) >> 4;
	setup_bottom = setup_oldbottom = ((int)cl_color.value) & 15;
}


void M_Setup_Draw (void)
{
	qpic_t	*p;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_multi.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);

	M_Print (64, 40, "Hostname");
	M_DrawTextBox (160, 32, 16, 1);
	M_Print (168, 40, setup_hostname);

	M_Print (64, 56, "Your name");
	M_DrawTextBox (160, 48, 16, 1);
	M_Print (168, 56, setup_myname);

	M_Print (64, 80, "Shirt color");
	M_Print (64, 104, "Pants color");

	M_DrawTextBox (64, 140-8, 14, 1);
	M_Print (72, 140, "Accept Changes");

	p = Draw_CachePic ("gfx/bigbox.lmp");
	M_DrawTransPic (160, 64, p);
	p = Draw_CachePic ("gfx/menuplyr.lmp");
	M_BuildTranslationTable(setup_top*16, setup_bottom*16);
	M_DrawTransPicTranslate (172, 72, p);

	M_DrawCharacter (56, setup_cursor_table [setup_cursor], 12+((int)(realtime*4)&1));

	if (setup_cursor == 0)
		M_DrawCharacter (168 + 8*strlen(setup_hostname), setup_cursor_table [setup_cursor], 10+((int)(realtime*4)&1));

	if (setup_cursor == 1)
		M_DrawCharacter (168 + 8*strlen(setup_myname), setup_cursor_table [setup_cursor], 10+((int)(realtime*4)&1));
}


void M_Setup_Key (int k)
{
	int			l;

	switch (k)
	{
	case K_ESCAPE:
		M_Menu_MultiPlayer_f ();
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		setup_cursor--;
		if (setup_cursor < 0)
			setup_cursor = NUM_SETUP_CMDS-1;
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		setup_cursor++;
		if (setup_cursor >= NUM_SETUP_CMDS)
			setup_cursor = 0;
		break;

	case K_LEFTARROW:
		if (setup_cursor < 2)
			return;
		S_LocalSound ("misc/menu3.wav");
		if (setup_cursor == 2)
			setup_top = setup_top - 1;
		if (setup_cursor == 3)
			setup_bottom = setup_bottom - 1;
		break;
	case K_RIGHTARROW:
		if (setup_cursor < 2)
			return;
forward:
		S_LocalSound ("misc/menu3.wav");
		if (setup_cursor == 2)
			setup_top = setup_top + 1;
		if (setup_cursor == 3)
			setup_bottom = setup_bottom + 1;
		break;

	case K_ENTER:
		if (setup_cursor == 0 || setup_cursor == 1)
			return;

		if (setup_cursor == 2 || setup_cursor == 3)
			goto forward;

		// setup_cursor == 4 (OK)
		if (Q_strcmp(cl_name.string, setup_myname) != 0)
			Cbuf_AddText ( va ("name \"%s\"\n", setup_myname) );
		if (Q_strcmp(hostname.string, setup_hostname) != 0)
			Cvar_Set("hostname", setup_hostname);
		if (setup_top != setup_oldtop || setup_bottom != setup_oldbottom)
			Cbuf_AddText( va ("color %i %i\n", setup_top, setup_bottom) );
		m_entersound = true;
		M_Menu_MultiPlayer_f ();
		break;

	case K_BACKSPACE:
		if (setup_cursor == 0)
		{
			if (strlen(setup_hostname))
				setup_hostname[strlen(setup_hostname)-1] = 0;
		}

		if (setup_cursor == 1)
		{
			if (strlen(setup_myname))
				setup_myname[strlen(setup_myname)-1] = 0;
		}
		break;

	default:
		if (k < 32 || k > 127)
			break;
		if (setup_cursor == 0)
		{
			l = strlen(setup_hostname);
			if (l < 15)
			{
				setup_hostname[l+1] = 0;
				setup_hostname[l] = k;
			}
		}
		if (setup_cursor == 1)
		{
			l = strlen(setup_myname);
			if (l < 15)
			{
				setup_myname[l+1] = 0;
				setup_myname[l] = k;
			}
		}
	}

	if (setup_top > 13)
		setup_top = 0;
	if (setup_top < 0)
		setup_top = 13;
	if (setup_bottom > 13)
		setup_bottom = 0;
	if (setup_bottom < 0)
		setup_bottom = 13;
}

//=============================================================================
/* NET MENU */

int	m_net_cursor;
int m_net_items;
int m_net_saveHeight;

char *net_helpMessage [] =
{
/* .........1.........2.... */
  "                        ",
  " Two computers connected",
  "   through two modems.  ",
  "                        ",

  "                        ",
  " Two computers connected",
  " by a null-modem cable. ",
  "                        ",

  " Novell network LANs    ",
  " or Windows 95 DOS-box. ",
  "                        ",
  "(LAN=Local Area Network)",

  " Commonly used to play  ",
  " over the Internet, but ",
  " also used on a Local   ",
  " Area Network.          "
};

void M_Menu_Net_f (void)
{
	key_dest = key_menu;
	m_state = m_net;
	m_entersound = true;
	m_net_items = 4;

	if (m_net_cursor >= m_net_items)
		m_net_cursor = 0;
	m_net_cursor--;
	M_Net_Key (K_DOWNARROW);
}


void M_Net_Draw (void)
{
	int		f;
	qpic_t	*p;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_multi.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);

	f = 32;

	if (serialAvailable)
	{
		p = Draw_CachePic ("gfx/netmen1.lmp");
	}
	else
	{
#ifdef _WIN32
		p = NULL;
#else
		p = Draw_CachePic ("gfx/dim_modm.lmp");
#endif
	}

	if (p)
		M_DrawTransPic (72, f, p);

	f += 19;

	if (serialAvailable)
	{
		p = Draw_CachePic ("gfx/netmen2.lmp");
	}
	else
	{
#ifdef _WIN32
		p = NULL;
#else
		p = Draw_CachePic ("gfx/dim_drct.lmp");
#endif
	}

	if (p)
		M_DrawTransPic (72, f, p);

	f += 19;
	if (ipxAvailable)
		p = Draw_CachePic ("gfx/netmen3.lmp");
	else
		p = Draw_CachePic ("gfx/dim_ipx.lmp");
	M_DrawTransPic (72, f, p);

	f += 19;
	if (tcpipAvailable)
		p = Draw_CachePic ("gfx/netmen4.lmp");
	else
		p = Draw_CachePic ("gfx/dim_tcp.lmp");
	M_DrawTransPic (72, f, p);

	if (m_net_items == 5)	// JDC, could just be removed
	{
		f += 19;
		p = Draw_CachePic ("gfx/netmen5.lmp");
		M_DrawTransPic (72, f, p);
	}

	f = (320-26*8)/2;
	M_DrawTextBox (f, 134, 24, 4);
	f += 8;
	M_Print (f, 142, net_helpMessage[m_net_cursor*4+0]);
	M_Print (f, 150, net_helpMessage[m_net_cursor*4+1]);
	M_Print (f, 158, net_helpMessage[m_net_cursor*4+2]);
	M_Print (f, 166, net_helpMessage[m_net_cursor*4+3]);

	f = (int)(host_time * 10)%6;
	M_DrawTransPic (54, 32 + m_net_cursor * 20,Draw_CachePic( va("gfx/menudot%i.lmp", f+1 ) ) );
}


void M_Net_Key (int k)
{
again:
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_MultiPlayer_f ();
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		if (++m_net_cursor >= m_net_items)
			m_net_cursor = 0;
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		if (--m_net_cursor < 0)
			m_net_cursor = m_net_items - 1;
		break;

	case K_ENTER:
		m_entersound = true;

		switch (m_net_cursor)
		{
		case 0:
			M_Menu_SerialConfig_f ();
			break;

		case 1:
			M_Menu_SerialConfig_f ();
			break;

		case 2:
			M_Menu_LanConfig_f ();
			break;

		case 3:
			M_Menu_LanConfig_f ();
			break;

		case 4:
// multiprotocol
			break;
		}
	}

	if (m_net_cursor == 0 && !serialAvailable)
		goto again;
	if (m_net_cursor == 1 && !serialAvailable)
		goto again;
	if (m_net_cursor == 2 && !ipxAvailable)
		goto again;
	if (m_net_cursor == 3 && !tcpipAvailable)
		goto again;
}

//=============================================================================
/* OPTIONS MENU */

// Quake's own rows, then a section of this engine's settings
#ifdef M_MOUSE_OPTION
#define	MOUSE_OPTION	13
#define	FIRST_MORE_OPTION	14
#else
#define	FIRST_MORE_OPTION	13
#endif
#define	FOV_OPTION			(FIRST_MORE_OPTION)
#define	WIDESCREEN_OPTION	(FIRST_MORE_OPTION+1)
#define	FREELOOK_OPTION		(FIRST_MORE_OPTION+2)
#define	ENHANCED_OPTION		(FIRST_MORE_OPTION+3)
#define	CONTROLLER_OPTION	(FIRST_MORE_OPTION+4)

// the section stands apart from Quake's rows
#define	M_OptionY(i)	(32 + (i)*8 + ((i) >= FIRST_MORE_OPTION ? 16 : 0))

extern cvar_t	scr_fov, scr_fov_adapt;

void M_Menu_Enhanced_f (void);
static void M_Menu_Controller_f (void);
static void M_OpenKeys (qboolean controller);

#define	SLIDER_RANGE	10

int		options_cursor;

static int M_OptionsItems (void)
{
	return CONTROLLER_OPTION + (Cvar_FindVar ("joytwinstick") != NULL);
}

void M_Menu_Options_f (void)
{
	key_dest = key_menu;
	m_state = m_options;
	m_entersound = true;

#ifdef M_MOUSE_OPTION
	if ((options_cursor == MOUSE_OPTION) && !M_WINDOWED)
	{
		options_cursor = 0;
	}
#endif
}

// the brightness the slider moves: in the GL renderer the classic look and
// the enhanced one each keep their own
static cvar_t *M_Gamma (void)
{
#ifdef GLQUAKE
	if (!r_enhanced.value)
		return &r_classicgamma;
#endif
	return &v_gamma;
}

static void M_ToggleEnhanced_f (void)
{
	Cvar_SetValue ("r_enhanced", !r_enhanced.value);
}

void M_AdjustSliders (int dir)
{
	S_LocalSound ("misc/menu3.wav");

	switch (options_cursor)
	{
	case 3:	// screen size
		scr_viewsize.value += dir * 10;
		if (scr_viewsize.value < 30)
			scr_viewsize.value = 30;
		if (scr_viewsize.value > 120)
			scr_viewsize.value = 120;
		Cvar_SetValue ("viewsize", scr_viewsize.value);
		break;
	case 4:	// gamma
		{
			cvar_t	*g = M_Gamma ();
			float	v = g->value - dir * 0.05;

			if (v < 0.5)
				v = 0.5;
			if (v > 1)
				v = 1;
			Cvar_SetValue (g->name, v);
		}
		break;
	case 5:	// mouse speed
		sensitivity.value += dir * 0.5;
		if (sensitivity.value < 1)
			sensitivity.value = 1;
		if (sensitivity.value > 11)
			sensitivity.value = 11;
		Cvar_SetValue ("sensitivity", sensitivity.value);
		break;
	case 6:	// music volume
#ifdef _WIN32
		bgmvolume.value += dir * 1.0;
#else
		bgmvolume.value += dir * 0.1;
#endif
		if (bgmvolume.value < 0)
			bgmvolume.value = 0;
		if (bgmvolume.value > 1)
			bgmvolume.value = 1;
		Cvar_SetValue ("bgmvolume", bgmvolume.value);
		break;
	case 7:	// sfx volume
		volume.value += dir * 0.1;
		if (volume.value < 0)
			volume.value = 0;
		if (volume.value > 1)
			volume.value = 1;
		Cvar_SetValue ("volume", volume.value);
		break;

	case 8:	// allways run
		if (cl_forwardspeed.value > 200)
		{
			Cvar_SetValue ("cl_forwardspeed", 200);
			Cvar_SetValue ("cl_backspeed", 200);
		}
		else
		{
			Cvar_SetValue ("cl_forwardspeed", 400);
			Cvar_SetValue ("cl_backspeed", 400);
		}
		break;

	case 9:	// invert mouse
		Cvar_SetValue ("m_pitch", -m_pitch.value);
		break;

	case 10:	// lookspring
		Cvar_SetValue ("lookspring", !lookspring.value);
		break;

	case 11:	// lookstrafe
		Cvar_SetValue ("lookstrafe", !lookstrafe.value);
		break;

#ifdef M_MOUSE_OPTION
	case MOUSE_OPTION:	// _windowed_mouse
		Cvar_SetValue ("_windowed_mouse", !_windowed_mouse.value);
		break;
#endif

	case FOV_OPTION:	// field of view, in steps of 5
		{
			float	v = floor (scr_fov.value / 5 + 0.5) * 5 + dir * 5;

			if (v < 50)
				v = 50;
			if (v > 130)
				v = 130;
			Cvar_SetValue ("fov", v);
		}
		break;

	case WIDESCREEN_OPTION:	// wide screens see more to the sides
		Cvar_SetValue ("fov_adapt", !scr_fov_adapt.value);
		break;

	case FREELOOK_OPTION:	// the mouse looks without +mlook
		Cvar_SetValue ("freelook", !freelook.value);
		break;

	case ENHANCED_OPTION:	// classic or enhanced
		M_ToggleEnhanced_f ();
		break;
	}
}


static void DrawSliderBar (int x, int y, float range, int width)
{
	int	i;

	if (range < 0)
		range = 0;
	if (range > 1)
		range = 1;
	M_DrawCharacter (x-8, y, 128);
	for (i=0 ; i<width ; i++)
		M_DrawCharacter (x + i*8, y, 129);
	M_DrawCharacter (x+i*8, y, 130);
	M_DrawCharacter (x + (width-1)*8 * range, y, 131);
}

void M_DrawSlider (int x, int y, float range)
{
	DrawSliderBar (x, y, range, SLIDER_RANGE);
}

void M_DrawCheckbox (int x, int y, int on)
{
#if 0
	if (on)
		M_DrawCharacter (x, y, 131);
	else
		M_DrawCharacter (x, y, 129);
#endif
	if (on)
		M_Print (x, y, "on");
	else
		M_Print (x, y, "off");
}

void M_Options_Draw (void)
{
	float		r;
	qpic_t	*p;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_option.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);

	M_Print (16, 32, "    Customize controls");
	M_Print (16, 40, "         Go to console");
	M_Print (16, 48, "     Reset to defaults");

	M_Print (16, 56, "           Screen size");
	r = (scr_viewsize.value - 30) / (120 - 30);
	M_DrawSlider (220, 56, r);

	M_Print (16, 64, "            Brightness");
	r = (1.0 - M_Gamma ()->value) / 0.5;
	M_DrawSlider (220, 64, r);

	M_Print (16, 72, "           Mouse Speed");
	r = (sensitivity.value - 1)/10;
	M_DrawSlider (220, 72, r);

	M_Print (16, 80, "       CD Music Volume");
	r = bgmvolume.value;
	M_DrawSlider (220, 80, r);

	M_Print (16, 88, "          Sound Volume");
	r = volume.value;
	M_DrawSlider (220, 88, r);

	M_Print (16, 96,  "            Always Run");
	M_DrawCheckbox (220, 96, cl_forwardspeed.value > 200);

	M_Print (16, 104, "          Invert Mouse");
	M_DrawCheckbox (220, 104, m_pitch.value < 0);

	M_Print (16, 112, "            Lookspring");
	M_DrawCheckbox (220, 112, lookspring.value);

	M_Print (16, 120, "            Lookstrafe");
	M_DrawCheckbox (220, 120, lookstrafe.value);

	if (vid_menudrawfn)
		M_Print (16, 128, "         Video Options");

#ifdef M_MOUSE_OPTION
	if (M_WINDOWED)
	{
		M_Print (16, M_OptionY(MOUSE_OPTION), "             Use Mouse");
		M_DrawCheckbox (220, M_OptionY(MOUSE_OPTION), _windowed_mouse.value);
	}
#endif

	M_PrintWhite (16, M_OptionY(FIRST_MORE_OPTION) - 12, "         More settings");

	M_Print (16, M_OptionY(FOV_OPTION), "         Field of view");
	M_Print (220, M_OptionY(FOV_OPTION), va("%g", scr_fov.value));

	M_Print (16, M_OptionY(WIDESCREEN_OPTION), "            Widescreen");
	M_Print (220, M_OptionY(WIDESCREEN_OPTION), scr_fov_adapt.value ? "expand" : "classic");

	M_Print (16, M_OptionY(FREELOOK_OPTION), "             Free look");
	M_DrawCheckbox (220, M_OptionY(FREELOOK_OPTION), freelook.value);

	M_Print (16, M_OptionY(ENHANCED_OPTION), "        Enhanced video");
	M_DrawCheckbox (220, M_OptionY(ENHANCED_OPTION), r_enhanced.value);

	if (M_OptionsItems () > CONTROLLER_OPTION)
		M_Print (16, M_OptionY(CONTROLLER_OPTION), "            Controller");

// cursor
	M_DrawCharacter (200, M_OptionY(options_cursor), 12+((int)(realtime*4)&1));
}


void M_Options_Key (int k, qboolean controller)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_ENTER:
		m_entersound = true;
		switch (options_cursor)
		{
		case 0:
			M_OpenKeys (controller);
			break;
		case 1:
			m_state = m_none;
			Con_ToggleConsole_f ();
			break;
		case 2:
			Cbuf_AddText ("exec default.cfg\n");
#ifdef GLQUAKE
			Cbuf_AddText ("r_classicgamma 1\n");		// default.cfg doesn't know it
#endif
			Cbuf_AddText ("defaultkeys reset\n");	// refill wheel and bot path bindings
			break;
		case 12:
			M_Menu_Video_f ();
			break;
		case ENHANCED_OPTION:
			M_Menu_Enhanced_f ();
			break;
		case CONTROLLER_OPTION:
			M_Menu_Controller_f ();
			break;
		default:
			M_AdjustSliders (1);
			break;
		}
		return;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		options_cursor--;
		if (options_cursor < 0)
			options_cursor = M_OptionsItems () - 1;
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		options_cursor++;
		if (options_cursor >= M_OptionsItems ())
			options_cursor = 0;
		break;

	case K_LEFTARROW:
		M_AdjustSliders (-1);
		break;

	case K_RIGHTARROW:
		M_AdjustSliders (1);
		break;
	}

	if (options_cursor == 12 && vid_menudrawfn == NULL)
	{
		if (k == K_UPARROW)
			options_cursor = 11;
		else
			options_cursor = 13;
	}

#ifdef M_MOUSE_OPTION
	if ((options_cursor == MOUSE_OPTION) && !M_WINDOWED)
	{
		if (k == K_UPARROW)
			options_cursor = 12;
		else
			options_cursor = MOUSE_OPTION + 1;
	}
#endif
}

//=============================================================================
/* CONTROLLER MENU */

enum {PAD_LAYOUT, PAD_YAW, PAD_PITCH, PAD_INVERT, PAD_DEADZONE, PAD_CURVE, PAD_ENABLED, PAD_OPTIONS};
enum {PAD_TWIN_STICK, PAD_WALK_AND_TURN, PAD_CUSTOM_LAYOUT, PAD_LAYOUTS};
static int controller_cursor;

static void M_Menu_Controller_f (void)
{
	if (!Cvar_FindVar ("joytwinstick"))
		return;
	key_dest = key_menu;
	m_state = m_controller;
	m_entersound = true;
}

static int M_ControllerLayout (void)
{
	if (Cvar_VariableValue ("joyadvanced"))
		return PAD_CUSTOM_LAYOUT;
	return Cvar_VariableValue ("joytwinstick") ? PAD_TWIN_STICK : PAD_WALK_AND_TURN;
}

static void M_Controller_Draw (void)
{
	static char *labels[PAD_OPTIONS] = {"Stick layout", "Horizontal speed", "Vertical speed",
		"Invert Y", "Look dead zone", "Twin-stick curve", "Enabled"};
	static char *layouts[PAD_LAYOUTS] = {"Twin-stick", "Walk and turn", "Custom"};
	float yawzone = Cvar_VariableValue ("joyyawthreshold");
	float pitchzone = Cvar_VariableValue ("joypitchthreshold");
	int i, y;

	M_PrintWhite (120, 16, "Controller");
	for (i=0, y=40 ; i<PAD_OPTIONS ; i++, y+=12)
		M_Print (32, y, labels[i]);

	M_Print (176, 40, layouts[M_ControllerLayout ()]);
	M_Print (176, 52, va ("%.2fx", fabsf (Cvar_VariableValue ("joyyawsensitivity"))));
	M_Print (176, 64, va ("%.2fx", fabsf (Cvar_VariableValue ("joypitchsensitivity"))));
	M_DrawCheckbox (176, 76, Cvar_VariableValue ("joypitchsensitivity") < 0);
	if (yawzone == pitchzone)
		M_Print (176, 88, va ("%.0f%%", yawzone * 100));
	else
		M_Print (176, 88, va ("%.0f%% / %.0f%%", yawzone * 100, pitchzone * 100));
	M_Print (176, 100, va ("%.0f%%", Cvar_VariableValue ("joylookcurve") * 100));
	M_DrawCheckbox (176, 112, Cvar_VariableValue ("joystick") != 0);
	M_DrawCharacter (16, 40 + 12 * controller_cursor, 12+((int)(realtime*4)&1));
}

static void M_ControllerSpeed (char *name, int dir, float default_sign)
{
	float value = Cvar_VariableValue (name);
	float magnitude = fminf (4, fmaxf (0.25f, fabsf (value) + dir * 0.25f));

	Cvar_SetValue (name, copysignf (magnitude, value ? value : default_sign));
}

static void M_Controller_Key (int k)
{
	float value;
	int layout, dir = k == K_LEFTARROW ? -1 : 1;

	switch (k)
	{
	case K_ESCAPE:
		M_Menu_Options_f ();
		return;
	case K_UPARROW:
	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		controller_cursor = (controller_cursor + (k == K_UPARROW ? -1 : 1) + PAD_OPTIONS) % PAD_OPTIONS;
		return;
	case K_LEFTARROW:
	case K_RIGHTARROW:
	case K_ENTER:
		S_LocalSound ("misc/menu3.wav");
		break;
	default:
		return;
	}

	switch (controller_cursor)
	{
	case PAD_LAYOUT:
		layout = (M_ControllerLayout () + dir + PAD_LAYOUTS) % PAD_LAYOUTS;
		Cvar_SetValue ("joytwinstick", layout == PAD_TWIN_STICK);
		Cvar_SetValue ("joyadvanced", layout == PAD_CUSTOM_LAYOUT);
		Cbuf_AddText ("joyadvancedupdate\n");
		break;
	case PAD_YAW:
		M_ControllerSpeed ("joyyawsensitivity", dir, -1);
		break;
	case PAD_PITCH:
		M_ControllerSpeed ("joypitchsensitivity", dir, 1);
		break;
	case PAD_INVERT:
		value = Cvar_VariableValue ("joypitchsensitivity");
		Cvar_SetValue ("joypitchsensitivity", value ? -value : -1);
		break;
	case PAD_DEADZONE:
		value = (Cvar_VariableValue ("joyyawthreshold") + Cvar_VariableValue ("joypitchthreshold")) * 0.5f;
		value = fminf (0.95f, fmaxf (0, roundf (value * 20 + dir) / 20));
		Cvar_SetValue ("joyyawthreshold", value);
		Cvar_SetValue ("joypitchthreshold", value);
		break;
	case PAD_CURVE:
		value = Cvar_VariableValue ("joylookcurve");
		value = fminf (1, fmaxf (0, roundf (value * 20 + dir) / 20));
		Cvar_SetValue ("joylookcurve", value);
		break;
	case PAD_ENABLED:
		Cvar_SetValue ("joystick", !Cvar_VariableValue ("joystick"));
		break;
	}
}

//=============================================================================
/* ENHANCED VIDEO MENU

Classic or enhanced, and each enhancement over classic Quake: on, off or
how much.  Settings this build doesn't have (the software renderer's) are
left off the list. */

typedef struct
{
	char	*label;
	char	*cvar;
	int		numsteps;		// 0: off and on
	float	steps[9];
	char	*names[9];		// shown for each step, else a slider
	char	*suffix;		// show the current value with this suffix
} enhancedrow_t;

static enhancedrow_t	enhancedrows[] =
{
	{"Enhanced video", "r_enhanced"},
#ifdef GLQUAKE
	{"Graphics preset", NULL},
#endif
	{"Lighting", "r_enhancedlighting"},
	{"Auto Color", "r_lamphue", 7, {0, 0.2f, 0.4f, 0.6f, 0.8f, 1, 1.2f}},
	{"Fire flicker", "r_fireflicker", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Pulsing lamps", "r_lamppulse", 5, {0, 0.25f, 0.5f, 0.75f, 1}},
	{"Sunlight", "r_sun", 5, {0, 0.4f, 0.8f, 1.2f, 1.6f}},
	{"Sky light", "r_skylight", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Light on models", "r_modellight"},
	{"Smooth model light", "r_modelblend"},
	{"Shadows", "r_dynshadows", 3, {0, 1, 2}, {"off", "on", "finer"}},
#ifdef __APPLE__
	{"Shadowed lights", "r_shadowlights", 3, {0, 1, 2}, {"none", "1", "2"}},
#else
	{"Shadowed lights", "r_shadowlights", 5, {0, 2, 4, 6, 8}, {"none", "2", "4", "6", "8"}},
	{"Every light live", "r_livelights"},
	{"Light once a texel", "r_texellight"},
#endif
	{"Contact shadows", "r_contactshadows", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Shadows of flashes", "r_flashshadows"},
	{"Bounce of flashes", "r_flashbounce", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Bounce off doors", "r_bouncemovers"},
	{"Sun shafts", "r_sunshafts", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Relief", "r_relief", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Joint relief", "r_reliefjoints", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Worn edges", "r_wornedges", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Roundness", "r_reliefround", 4, {0, 1, 2, 3}, {"square", "round", "rounder", "roundest"}},
	{"Teleporter layers", "r_teleportlayers", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Quake III's fog", "r_fogvolumes"},
	{"Glow round lamps", "r_lightflares", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Mirrors and portals", "r_reflections", 3, {0, 1, 2}, {"off", "low", "high"}},
	{"Mist over pools", "r_poolmist", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Water", "r_liquids"},
	{"Water Quality", "r_waterquality", 4, {0, 1, 2, 3}, {"Low", "Medium", "High", "Ultra"}},
	{"Caustics", "r_caustics", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Light in water", "r_waterlight", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Blood in water", "r_waterblood", 5, {0, 0.5f, 1, 1.5f, 2}},
#ifndef __APPLE__
	{"Glints", "r_glints", 5, {0, 0.5f, 1, 1.5f, 2}},
#endif
	{"Splashes", "r_splashes"},
	{"Particles", "r_particles"},
	{"Particle size", "r_particlescale", 5, {0.25f, 0.5f, 1, 1.5f, 2}, .suffix = "x"},
	{"Slowed in liquids", "sv_liquiddrag"},
	{"Weapon effects", "r_weaponfx", 2, {0, 1}, {"id's own", "upQuake"}},
	{"Weapon marks", "r_marks", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Pellet mark size", "r_impactmarkscale", 5, {0.25f, 0.5f, 1, 1.5f, 2}, .suffix = "x"},
	{"Blood amount", "r_blood", 9, {0, 0.25f, 0.5f, 0.75f, 1, 1.25f, 1.5f, 1.75f, 2}},
	{"Blood stays", "r_bloodtime", 5, {60, 120, 300, 600, 0}, {"1 min", "2 min", "5 min", "10 min", "always"}},
	{"Wounds", "r_wounds"},
	{"Nails left", "r_nails"},
	{"Spent shells", "r_shells"},
	{"Blast moves litter", "r_litterblast"},
	{"Rocket wake", "r_litterrockets"},
	{"Bodies move litter", "r_litterland"},
	{"Steps move litter", "r_littersteps"},
	{"Doors and lifts", "r_litterbrush"},
	{"Ragdolls", "cl_ragdolls"},
	{"Hit reactions", "cl_hitreactions"},
	{"Living bodies", "cl_liverigs", 5, {0, 4, 8, 12, 16}, {"when hit", "4", "8", "12", "16"}},
	{"Kill cam", "cl_killcam"},
	{"Smooth animation", "r_lerpmodels"},
	{"Smooth movement", "r_lerpmove"},
	{"Sound voices", "snd_voices", 4, {8, 16, 32, 64}, {"8", "16", "32", "64"}},
	{"Sounds follow", "snd_follow"},
	{"Muffled by walls", "snd_occlusion", 5, {0, 0.25f, 0.5f, 0.75f, 1}},
	{"Dulled by water", "snd_underwater", 5, {0, 0.25f, 0.5f, 0.75f, 1}},
	{"Room reverb", "snd_reverb", 5, {0, 0.5f, 1, 1.5f, 2}},
	{"Doppler", "snd_doppler", 5, {0, 0.5f, 1, 2, 4}},
	{"Rocket motors", "snd_rockets", 5, {0, 0.25f, 0.5f, 0.75f, 1}},
	{"Splash sounds", "snd_splashes"},
};

#define	ENHANCED_ROWS	(int)(sizeof(enhancedrows) / sizeof(enhancedrows[0]))
#define	ENHANCED_TOP	32

static int	enhanced_cursor, enhanced_first;

#ifdef GLQUAKE
enum {PRESET_CLASSIC, PRESET_BALANCED, PRESET_FULL, PRESET_CUSTOM};

static char	*presetnames[] = {"Classic", "Balanced", "Full", "Custom"};

// Classic only turns everything off: the settings stay for when it's left.
// Full uses the default quality levels. Balanced keeps enhanced rendering
// and reduces the cost of water, lighting and living rigs.
static const struct
{
	char	*cvar;
	float	balanced, full;
} presetsettings[] = {
	{"r_enhancedlighting", 1, 1},
	{"r_dynshadows", 1, 1},
	{"r_shadowlights", SHADOW_SLOTS / 2, SHADOW_SLOTS},
	{"r_livelights", 0, 1},
	{"r_contactshadows", 0, 1},
	{"r_flashshadows", 0, 1},
	{"r_sunshafts", 0, 1},
	{"r_relief", 1, 1},
	{"r_reliefjoints", 0.5f, 1},
	{"r_liquids", 1, 1},
	{"r_waterquality", 1, 2},
	{"r_caustics", 0.5f, 1},
	{"r_waterlight", 0, 1},
	{"r_waterblood", 0, 1},
	{"r_poolmist", 0, 1},
	{"r_lightflares", 0, 1},
	{"r_reflections", 1, 2},
	{"r_particles", 1, 1},
	{"cl_ragdolls", 1, 1},
	{"cl_liverigs", 4, 8},
};

#define	PRESET_SETTINGS	(int)(sizeof(presetsettings) / sizeof(presetsettings[0]))

// what the settings come to, or Classic if that counts and nothing's on
static int EnhancedPreset (qboolean classic)
{
	qboolean	balanced = true, full = true;
	float		value;
	int		i;

	if (classic && !r_enhanced.value)
		return PRESET_CLASSIC;
	for (i=0 ; i<PRESET_SETTINGS ; i++)
	{
		value = Cvar_VariableValue (presetsettings[i].cvar);
		balanced = balanced && value == presetsettings[i].balanced;
		full = full && value == presetsettings[i].full;
	}
	if (balanced)
		return PRESET_BALANCED;
	if (full)
		return PRESET_FULL;
	return PRESET_CUSTOM;
}

static void EnhancedChangePreset (int dir)
{
	int	preset = EnhancedPreset (true), i;

	if (preset == PRESET_CLASSIC)
	{
		Cvar_SetValue ("r_enhanced", 1);
		if (EnhancedPreset (false) == PRESET_CUSTOM)
			return;				// the player's own are as they were
		preset = dir < 0 ? PRESET_FULL : PRESET_BALANCED;
	}
	else if (preset == PRESET_CUSTOM)
		preset = dir < 0 ? PRESET_BALANCED : PRESET_FULL;
	else
		preset = preset == PRESET_BALANCED ? (dir < 0 ? PRESET_CLASSIC : PRESET_FULL) : dir < 0 ? PRESET_BALANCED : PRESET_CLASSIC;
	if (preset == PRESET_CLASSIC)
	{
		Cvar_SetValue ("r_enhanced", 0);
		return;
	}
	for (i=0 ; i<PRESET_SETTINGS ; i++)
		Cvar_SetValue (presetsettings[i].cvar,
			preset == PRESET_BALANCED ? presetsettings[i].balanced : presetsettings[i].full);
}
#endif

static qboolean EnhancedRowHere (int row)
{
	return !enhancedrows[row].cvar || Cvar_FindVar (enhancedrows[row].cvar) != NULL;
}

// the step a setting is nearest
static int EnhancedStep (enhancedrow_t *row)
{
	float	v = Cvar_VariableValue (row->cvar), d, best = 1e9;
	int		i, step = 0;

	for (i=0 ; i<row->numsteps ; i++)
	{
		d = fabs (v - row->steps[i]);
		if (d < best)
		{
			best = d;
			step = i;
		}
	}
	return step;
}

void M_Menu_Enhanced_f (void)
{
	key_dest = key_menu;
	m_state = m_enhanced;
	m_entersound = true;
	if (!EnhancedRowHere (enhanced_cursor))
		enhanced_cursor = 0;
}

static void M_Enhanced_Draw (void)
{
	enhancedrow_t	*row;
	qpic_t	*p;
	int		rows[ENHANCED_ROWS], count = 0, selected = 0;
	int		visible, last, i, y, step;
	float		value;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_option.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);

	for (i=0 ; i<ENHANCED_ROWS ; i++)
	{
		if (!EnhancedRowHere (i))
			continue;
		if (i == enhanced_cursor)
			selected = count;
		rows[count++] = i;
	}
	visible = (vid.height - ENHANCED_TOP) / 8;
	if (visible < 1)
		return;
	if (selected < enhanced_first)
		enhanced_first = selected;
	else if (selected >= enhanced_first + visible)
		enhanced_first = selected - visible + 1;
	last = count > visible ? count - visible : 0;
	if (enhanced_first > last)
		enhanced_first = last;
	if (enhanced_first > 0)
		M_DrawCharacter (312, ENHANCED_TOP, '^');
	if (enhanced_first + visible < count)
		M_DrawCharacter (312, ENHANCED_TOP + (visible - 1) * 8, 'v');

	for (i=enhanced_first, y=ENHANCED_TOP ; i<count && i<enhanced_first+visible ; i++, y+=8)
	{
		row = &enhancedrows[rows[i]];
		M_Print (192 - 8 * strlen (row->label), y, row->label);
#ifdef GLQUAKE
		if (!row->cvar)
			M_Print (220, y, presetnames[EnhancedPreset (true)]);
		else
#endif
		if (!row->numsteps)
		{
			if (!strcmp (row->cvar, "r_enhanced") && !r_enhanced.value)
				M_Print (220, y, "off (classic)");
			else
				M_DrawCheckbox (220, y, Cvar_VariableValue (row->cvar) != 0);
		}
		else if (row->suffix)
		{
			value = Cvar_VariableValue (row->cvar);
			value = fminf (row->steps[row->numsteps - 1], fmaxf (row->steps[0], value));
			M_Print (220, y, va ("%g%s", value, row->suffix));
		}
		else
		{
			step = EnhancedStep (row);
			if (!strcmp (row->cvar, "r_waterquality"))
			{
				DrawSliderBar (220, y, (float)step / (row->numsteps - 1), row->numsteps);
				M_Print (260, y, row->names[step]);
			}
			else if (row->names[step])
				M_Print (220, y, row->names[step]);
			else
				M_DrawSlider (220, y, (float)step / (row->numsteps - 1));
		}
		if (i == selected)
			M_DrawCharacter (200, y, 12+((int)(realtime*4)&1));
	}
}

static void M_Enhanced_Change (int dir)
{
	enhancedrow_t	*row = &enhancedrows[enhanced_cursor];
	int		step;

	S_LocalSound ("misc/menu3.wav");
#ifdef GLQUAKE
	if (!row->cvar)
	{
		EnhancedChangePreset (dir);
		return;
	}
#endif
	if (!row->numsteps)
	{
		Cvar_SetValue (row->cvar, Cvar_VariableValue (row->cvar) == 0);
		return;
	}
	step = EnhancedStep (row) + dir;
	if (step < 0)
		step = 0;
	if (step >= row->numsteps)
		step = row->numsteps - 1;
	Cvar_SetValue (row->cvar, row->steps[step]);
}

static void M_Enhanced_Key (int k)
{
	int		i, dir;

	switch (k)
	{
	case K_ESCAPE:
		M_Menu_Options_f ();
		return;
	case K_ENTER:
	case K_RIGHTARROW:
		M_Enhanced_Change (1);
		return;
	case K_LEFTARROW:
		M_Enhanced_Change (-1);
		return;
	case K_UPARROW:
	case K_DOWNARROW:
	case K_MWHEELUP:
	case K_MWHEELDOWN:
		S_LocalSound ("misc/menu1.wav");
		dir = k == K_UPARROW || k == K_MWHEELUP ? -1 : 1;
		for (i=0 ; i<ENHANCED_ROWS ; i++)
		{
			enhanced_cursor = (enhanced_cursor + dir + ENHANCED_ROWS) % ENHANCED_ROWS;
			if (EnhancedRowHere (enhanced_cursor))
				break;
		}
		return;
	}
}

//=============================================================================
/* KEYS MENU */

static char *bindnames[][2] =
{
	{"+attack", "attack"},
	{"impulse 10", "next weapon"},
	{"impulse 12", "previous weapon"},
	{"+jump", "jump / swim up"},
	{"+forward", "walk forward"},
	{"+back", "backpedal"},
	{"+left", "turn left"},
	{"+right", "turn right"},
	{"+speed", "run"},
	{"+moveleft", "step left"},
	{"+moveright", "step right"},
	{"+strafe", "sidestep"},
	{"+lookup", "look up"},
	{"+lookdown", "look down"},
	{"centerview", "center view"},
	{"+mlook", "mouse look"},
	{"+klook", "keyboard look"},
	{"+moveup", "swim up"},
	{"+movedown", "swim down"},
	{"+showscores", "show scores"},
	{"toggleenhanced", "enhanced video"},
	{"togglemenu", "open menu"}
};

#define NUMCOMMANDS (int)(sizeof(bindnames)/sizeof(bindnames[0]))
#define KEYS_TOP 56

static int keys_cursor, keys_first, keys_slot;
static qboolean keys_controller, bind_grab;

static void M_OpenKeys (qboolean controller)
{
	key_dest = key_menu;
	m_state = m_keys;
	m_entersound = true;
	keys_controller = controller;
	keys_slot = 0;
	bind_grab = false;
}

void M_Menu_Keys_f (void)
{
	M_OpenKeys (false);
}

qboolean M_BindingCapture (void)
{
	return m_state == m_keys && bind_grab;
}

static qboolean M_BindingMatches (const char *binding, const char *command, size_t length)
{
	return binding && !strncmp (binding, command, length)
		&& ((unsigned char)binding[length] <= ' ' || binding[length] == ';');
}

static int M_FindKeysForCommand (const char *command, int *keys)
{
	int j, count = 0;
	size_t length = strlen (command);

	for (j=0 ; j<256 ; j++)
	{
		// Escape is fixed. Keypad 5 and D-pad Right share an engine key.
		if (j == K_ESCAPE || (j != K_AUX30 && Key_IsControllerKey (j) != keys_controller))
			continue;
		if (M_BindingMatches (keybindings[j], command, length))
			keys[count++] = j;
	}
	return count;
}

static char *M_BindingName (int key)
{
	switch (key)
	{
	case K_JOY1:	return "Pad A";
	case K_JOY2:	return "Pad B";
	case K_JOY3:	return "Pad X";
	case K_JOY4:	return "Pad Y";
	case K_AUX5:	return "LB";
	case K_AUX6:	return "RB";
	case K_AUX7:	return "Back";
	case K_AUX8:	return "Start";
	case K_AUX9:	return "L3";
	case K_AUX10:	return "R3";
	case K_AUX11:	return "LT";
	case K_AUX12:	return "RT";
	case K_AUX29:	return "D-pad Up";
	case K_AUX30:	return "D-pad Right/KP5";
	case K_AUX31:	return "D-pad Down";
	case K_AUX32:	return "D-pad Left";
	default:	return Key_KeynumToString (key);
	}
}

void M_Keys_Draw (void)
{
	int i, y, visible, count, slot, keys[256];
	qpic_t *p = Draw_CachePic ("gfx/ttl_cstm.lmp");

	M_DrawPic ((320-p->width)/2, 4, p);
	M_PrintWhite (16, 28, keys_controller ? "Controller" : "Keyboard/Mouse");
	if (bind_grab)
		M_Print (16, 40, keys_controller ? "Press a button  Hold Start to cancel" : "Press a key  Esc cancels");
	else
	{
		M_Print (136, 28, "Tab/Y switch device");
		M_Print (16, 40, keys_controller ? "A bind  X clear  Left/Right select" : "Enter bind  Del/Backspace clear");
		if (!keys_controller)
			M_Print (16, 48, "Left/Right select binding");
	}

	visible = (vid.height - KEYS_TOP) / 8;
	if (visible <= 0)
		return;
	if (keys_cursor < keys_first)
		keys_first = keys_cursor;
	else if (keys_cursor >= keys_first + visible)
		keys_first = keys_cursor - visible + 1;
	if (keys_first > NUMCOMMANDS - visible)
		keys_first = NUMCOMMANDS > visible ? NUMCOMMANDS - visible : 0;
	if (keys_first > 0)
		M_DrawCharacter (312, KEYS_TOP, '^');
	if (keys_first + visible < NUMCOMMANDS)
		M_DrawCharacter (312, KEYS_TOP + (visible - 1) * 8, 'v');

	for (i=keys_first, y=KEYS_TOP ; i<NUMCOMMANDS && i<keys_first+visible ; i++, y+=8)
	{
		M_Print (16, y, bindnames[i][1]);
		count = M_FindKeysForCommand (bindnames[i][0], keys);
		slot = i == keys_cursor ? keys_slot : 0;
		if (slot >= count)
			M_Print (160, y, count ? "Add binding" : "---");
		else
		{
			M_Print (160, y, M_BindingName (keys[slot]));
			if (count > 1 && i != keys_cursor)
				M_Print (288, y, "+");
		}
		if (i == keys_cursor)
		{
			M_DrawCharacter (144, y, bind_grab ? '=' : 12+((int)(realtime*4)&1));
			if (!bind_grab && count > 1 && slot < count)
				M_Print (240, 48, va ("%d/%d", slot + 1, count));
		}
	}
}

void M_Keys_Key (int k, qboolean controller)
{
	char *command = bindnames[keys_cursor][0];
	int keys[256], count, selected;

	count = M_FindKeysForCommand (command, keys);
	if (keys_slot > count)
		keys_slot = count;
	selected = keys_slot < count ? keys[keys_slot] : -1;

	if (bind_grab)
	{
		if (k != K_ESCAPE && (controller != keys_controller || k == '`'))
			return;

		S_LocalSound ("misc/menu1.wav");
		if (k != K_ESCAPE && !M_BindingMatches (keybindings[k], command, strlen (command)))
		{
			if (selected != -1)
				Key_SetBinding (selected, "");
			Key_SetBinding (k, command);

			// Keep the new key selected even when it sorts before the old one.
			count = M_FindKeysForCommand (command, keys);
			for (keys_slot=0 ; keys_slot<count && keys[keys_slot]!=k ; keys_slot++)
				;
		}
		bind_grab = false;
		return;
	}

	switch (k)
	{
	case K_ESCAPE:
		M_Menu_Options_f ();
		break;
	case K_UPARROW:
	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		keys_cursor = (keys_cursor + (k == K_UPARROW ? -1 : 1) + NUMCOMMANDS) % NUMCOMMANDS;
		keys_slot = 0;
		break;
	case K_LEFTARROW:
	case K_RIGHTARROW:
		S_LocalSound ("misc/menu1.wav");
		keys_slot = (keys_slot + (k == K_LEFTARROW ? -1 : 1) + count + 1) % (count + 1);
		break;
	case K_TAB:
	case K_JOY4:
		S_LocalSound ("misc/menu1.wav");
		keys_controller = !keys_controller;
		keys_slot = 0;
		break;
	case K_ENTER:
		S_LocalSound ("misc/menu2.wav");
		bind_grab = true;
		break;
	case K_JOY3:
		if (!keys_controller)
			break;
		// fall through
	case K_BACKSPACE:
	case K_DEL:
		S_LocalSound ("misc/menu2.wav");
		if (selected != -1)
			Key_SetBinding (selected, "");
		break;
	}
}

//=============================================================================
/* VIDEO MENU */

void M_Menu_Video_f (void)
{
	key_dest = key_menu;
	m_state = m_video;
	m_entersound = true;
}


void M_Video_Draw (void)
{
	(*vid_menudrawfn) ();
}


void M_Video_Key (int key)
{
	(*vid_menukeyfn) (key);
}

//=============================================================================
/* HELP MENU */

int		help_page;
#define	NUM_HELP_PAGES	6


void M_Menu_Help_f (void)
{
	key_dest = key_menu;
	m_state = m_help;
	m_entersound = true;
	help_page = 0;
}



void M_Help_Draw (void)
{
	M_DrawPic (0, 0, Draw_CachePic ( va("gfx/help%i.lmp", help_page)) );
}


void M_Help_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Main_f ();
		break;

	case K_UPARROW:
	case K_RIGHTARROW:
		m_entersound = true;
		if (++help_page >= NUM_HELP_PAGES)
			help_page = 0;
		break;

	case K_DOWNARROW:
	case K_LEFTARROW:
		m_entersound = true;
		if (--help_page < 0)
			help_page = NUM_HELP_PAGES-1;
		break;
	}

}

//=============================================================================
/* QUIT MENU */

int		msgNumber;
int		m_quit_prevstate;
qboolean	wasInMenus;

#ifndef	_WIN32
char *quitMessage [] = 
{
/* .........1.........2.... */
  "  Are you gonna quit    ",
  "  this game just like   ",
  "   everything else?     ",
  "                        ",
 
  " Milord, methinks that  ",
  "   thou art a lowly     ",
  " quitter. Is this true? ",
  "                        ",

  " Do I need to bust your ",
  "  face open for trying  ",
  "        to quit?        ",
  "                        ",

  " Man, I oughta smack you",
  "   for trying to quit!  ",
  "     Press Y to get     ",
  "      smacked out.      ",
 
  " Press Y to quit like a ",
  "   big loser in life.   ",
  "  Press N to stay proud ",
  "    and successful!     ",
 
  "   If you press Y to    ",
  "  quit, I will summon   ",
  "  Satan all over your   ",
  "      hard drive!       ",
 
  "  Um, Asmodeus dislikes ",
  " his children trying to ",
  " quit. Press Y to return",
  "   to your Tinkertoys.  ",
 
  "  If you quit now, I'll ",
  "  throw a blanket-party ",
  "   for you next time!   ",
  "                        "
};
#endif

void M_Menu_Quit_f (void)
{
	if (m_state == m_quit)
		return;
	wasInMenus = (key_dest == key_menu);
	key_dest = key_menu;
	m_quit_prevstate = m_state;
	m_state = m_quit;
	m_entersound = true;
	msgNumber = rand()&7;
}


void M_Quit_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
	case 'n':
	case 'N':
		if (wasInMenus)
		{
			m_state = m_quit_prevstate;
			m_entersound = true;
		}
		else
		{
			key_dest = key_game;
			m_state = m_none;
		}
		break;

	case 'Y':
	case 'y':
		key_dest = key_console;
		Host_Quit_f ();
		break;

	default:
		break;
	}

}


void M_Quit_Draw (void)
{
	if (wasInMenus)
	{
		m_state = m_quit_prevstate;
		m_recursiveDraw = true;
		M_Draw ();
		m_state = m_quit;
	}

#ifdef _WIN32
	M_DrawTextBox (0, 0, 38, 23);
	M_PrintWhite (16, 12,  "  Quake version 1.09 by id Software\n\n");
	M_PrintWhite (16, 28,  "Programming        Art \n");
	M_Print (16, 36,  " John Carmack       Adrian Carmack\n");
	M_Print (16, 44,  " Michael Abrash     Kevin Cloud\n");
	M_Print (16, 52,  " John Cash          Paul Steed\n");
	M_Print (16, 60,  " Dave 'Zoid' Kirsch\n");
	M_PrintWhite (16, 68,  "Design             Biz\n");
	M_Print (16, 76,  " John Romero        Jay Wilbur\n");
	M_Print (16, 84,  " Sandy Petersen     Mike Wilson\n");
	M_Print (16, 92,  " American McGee     Donna Jackson\n");
	M_Print (16, 100,  " Tim Willits        Todd Hollenshead\n");
	M_PrintWhite (16, 108, "Support            Projects\n");
	M_Print (16, 116, " Barrett Alexander  Shawn Green\n");
	M_PrintWhite (16, 124, "Sound Effects\n");
	M_Print (16, 132, " Trent Reznor and Nine Inch Nails\n\n");
	M_PrintWhite (16, 140, "Quake is a trademark of Id Software,\n");
	M_PrintWhite (16, 148, "inc., (c)1996 Id Software, inc. All\n");
	M_PrintWhite (16, 156, "rights reserved. NIN logo is a\n");
	M_PrintWhite (16, 164, "registered trademark licensed to\n");
	M_PrintWhite (16, 172, "Nothing Interactive, Inc. All rights\n");
	M_PrintWhite (16, 180, "reserved. Press y to exit\n");
#else
	M_DrawTextBox (56, 76, 24, 4);
	M_Print (64, 84,  quitMessage[msgNumber*4+0]);
	M_Print (64, 92,  quitMessage[msgNumber*4+1]);
	M_Print (64, 100, quitMessage[msgNumber*4+2]);
	M_Print (64, 108, quitMessage[msgNumber*4+3]);
#endif
}

//=============================================================================

/* SERIAL CONFIG MENU */

int		serialConfig_cursor;
int		serialConfig_cursor_table[] = {48, 64, 80, 96, 112, 132};
#define	NUM_SERIALCONFIG_CMDS	6

static int ISA_uarts[]	= {0x3f8,0x2f8,0x3e8,0x2e8};
static int ISA_IRQs[]	= {4,3,4,3};
int serialConfig_baudrate[] = {9600,14400,19200,28800,38400,57600};

int		serialConfig_comport;
int		serialConfig_irq ;
int		serialConfig_baud;
char	serialConfig_phone[16];

void M_Menu_SerialConfig_f (void)
{
	int		n;
	int		port;
	int		baudrate;
	qboolean	useModem;

	key_dest = key_menu;
	m_state = m_serialconfig;
	m_entersound = true;
	if (JoiningGame && SerialConfig)
		serialConfig_cursor = 4;
	else
		serialConfig_cursor = 5;

	(*GetComPortConfig) (0, &port, &serialConfig_irq, &baudrate, &useModem);

	// map uart's port to COMx
	for (n = 0; n < 4; n++)
		if (ISA_uarts[n] == port)
			break;
	if (n == 4)
	{
		n = 0;
		serialConfig_irq = 4;
	}
	serialConfig_comport = n + 1;

	// map baudrate to index
	for (n = 0; n < 6; n++)
		if (serialConfig_baudrate[n] == baudrate)
			break;
	if (n == 6)
		n = 5;
	serialConfig_baud = n;

	m_return_onerror = false;
	m_return_reason[0] = 0;
}


void M_SerialConfig_Draw (void)
{
	qpic_t	*p;
	int		basex;
	char	*startJoin;
	char	*directModem;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_multi.lmp");
	basex = (320-p->width)/2;
	M_DrawPic (basex, 4, p);

	if (StartingGame)
		startJoin = "New Game";
	else
		startJoin = "Join Game";
	if (SerialConfig)
		directModem = "Modem";
	else
		directModem = "Direct Connect";
	M_Print (basex, 32, va ("%s - %s", startJoin, directModem));
	basex += 8;

	M_Print (basex, serialConfig_cursor_table[0], "Port");
	M_DrawTextBox (160, 40, 4, 1);
	M_Print (168, serialConfig_cursor_table[0], va("COM%u", serialConfig_comport));

	M_Print (basex, serialConfig_cursor_table[1], "IRQ");
	M_DrawTextBox (160, serialConfig_cursor_table[1]-8, 1, 1);
	M_Print (168, serialConfig_cursor_table[1], va("%u", serialConfig_irq));

	M_Print (basex, serialConfig_cursor_table[2], "Baud");
	M_DrawTextBox (160, serialConfig_cursor_table[2]-8, 5, 1);
	M_Print (168, serialConfig_cursor_table[2], va("%u", serialConfig_baudrate[serialConfig_baud]));

	if (SerialConfig)
	{
		M_Print (basex, serialConfig_cursor_table[3], "Modem Setup...");
		if (JoiningGame)
		{
			M_Print (basex, serialConfig_cursor_table[4], "Phone number");
			M_DrawTextBox (160, serialConfig_cursor_table[4]-8, 16, 1);
			M_Print (168, serialConfig_cursor_table[4], serialConfig_phone);
		}
	}

	if (JoiningGame)
	{
		M_DrawTextBox (basex, serialConfig_cursor_table[5]-8, 7, 1);
		M_Print (basex+8, serialConfig_cursor_table[5], "Connect");
	}
	else
	{
		M_DrawTextBox (basex, serialConfig_cursor_table[5]-8, 2, 1);
		M_Print (basex+8, serialConfig_cursor_table[5], "OK");
	}

	M_DrawCharacter (basex-8, serialConfig_cursor_table [serialConfig_cursor], 12+((int)(realtime*4)&1));

	if (serialConfig_cursor == 4)
		M_DrawCharacter (168 + 8*strlen(serialConfig_phone), serialConfig_cursor_table [serialConfig_cursor], 10+((int)(realtime*4)&1));

	if (*m_return_reason)
		M_PrintWhite (basex, 148, m_return_reason);
}


void M_SerialConfig_Key (int key)
{
	int		l;

	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Net_f ();
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		serialConfig_cursor--;
		if (serialConfig_cursor < 0)
			serialConfig_cursor = NUM_SERIALCONFIG_CMDS-1;
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		serialConfig_cursor++;
		if (serialConfig_cursor >= NUM_SERIALCONFIG_CMDS)
			serialConfig_cursor = 0;
		break;

	case K_LEFTARROW:
		if (serialConfig_cursor > 2)
			break;
		S_LocalSound ("misc/menu3.wav");

		if (serialConfig_cursor == 0)
		{
			serialConfig_comport--;
			if (serialConfig_comport == 0)
				serialConfig_comport = 4;
			serialConfig_irq = ISA_IRQs[serialConfig_comport-1];
		}

		if (serialConfig_cursor == 1)
		{
			serialConfig_irq--;
			if (serialConfig_irq == 6)
				serialConfig_irq = 5;
			if (serialConfig_irq == 1)
				serialConfig_irq = 7;
		}

		if (serialConfig_cursor == 2)
		{
			serialConfig_baud--;
			if (serialConfig_baud < 0)
				serialConfig_baud = 5;
		}

		break;

	case K_RIGHTARROW:
		if (serialConfig_cursor > 2)
			break;
forward:
		S_LocalSound ("misc/menu3.wav");

		if (serialConfig_cursor == 0)
		{
			serialConfig_comport++;
			if (serialConfig_comport > 4)
				serialConfig_comport = 1;
			serialConfig_irq = ISA_IRQs[serialConfig_comport-1];
		}

		if (serialConfig_cursor == 1)
		{
			serialConfig_irq++;
			if (serialConfig_irq == 6)
				serialConfig_irq = 7;
			if (serialConfig_irq == 8)
				serialConfig_irq = 2;
		}

		if (serialConfig_cursor == 2)
		{
			serialConfig_baud++;
			if (serialConfig_baud > 5)
				serialConfig_baud = 0;
		}

		break;

	case K_ENTER:
		if (serialConfig_cursor < 3)
			goto forward;

		m_entersound = true;

		if (serialConfig_cursor == 3)
		{
			(*SetComPortConfig) (0, ISA_uarts[serialConfig_comport-1], serialConfig_irq, serialConfig_baudrate[serialConfig_baud], SerialConfig);

			M_Menu_ModemConfig_f ();
			break;
		}

		if (serialConfig_cursor == 4)
		{
			serialConfig_cursor = 5;
			break;
		}

		// serialConfig_cursor == 5 (OK/CONNECT)
		(*SetComPortConfig) (0, ISA_uarts[serialConfig_comport-1], serialConfig_irq, serialConfig_baudrate[serialConfig_baud], SerialConfig);

		M_ConfigureNetSubsystem ();

		if (StartingGame)
		{
			M_Menu_GameOptions_f ();
			break;
		}

		m_return_state = m_state;
		m_return_onerror = true;
		key_dest = key_game;
		m_state = m_none;

		if (SerialConfig)
			Cbuf_AddText (va ("connect \"%s\"\n", serialConfig_phone));
		else
			Cbuf_AddText ("connect\n");
		break;

	case K_BACKSPACE:
		if (serialConfig_cursor == 4)
		{
			if (strlen(serialConfig_phone))
				serialConfig_phone[strlen(serialConfig_phone)-1] = 0;
		}
		break;

	default:
		if (key < 32 || key > 127)
			break;
		if (serialConfig_cursor == 4)
		{
			l = strlen(serialConfig_phone);
			if (l < 15)
			{
				serialConfig_phone[l+1] = 0;
				serialConfig_phone[l] = key;
			}
		}
	}

	if (DirectConfig && (serialConfig_cursor == 3 || serialConfig_cursor == 4))
		if (key == K_UPARROW)
			serialConfig_cursor = 2;
		else
			serialConfig_cursor = 5;

	if (SerialConfig && StartingGame && serialConfig_cursor == 4)
		if (key == K_UPARROW)
			serialConfig_cursor = 3;
		else
			serialConfig_cursor = 5;
}

//=============================================================================
/* MODEM CONFIG MENU */

int		modemConfig_cursor;
int		modemConfig_cursor_table [] = {40, 56, 88, 120, 156};
#define NUM_MODEMCONFIG_CMDS	5

char	modemConfig_dialing;
char	modemConfig_clear [16];
char	modemConfig_init [32];
char	modemConfig_hangup [16];

void M_Menu_ModemConfig_f (void)
{
	key_dest = key_menu;
	m_state = m_modemconfig;
	m_entersound = true;
	(*GetModemConfig) (0, &modemConfig_dialing, modemConfig_clear, modemConfig_init, modemConfig_hangup);
}


void M_ModemConfig_Draw (void)
{
	qpic_t	*p;
	int		basex;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_multi.lmp");
	basex = (320-p->width)/2;
	M_DrawPic (basex, 4, p);
	basex += 8;

	if (modemConfig_dialing == 'P')
		M_Print (basex, modemConfig_cursor_table[0], "Pulse Dialing");
	else
		M_Print (basex, modemConfig_cursor_table[0], "Touch Tone Dialing");

	M_Print (basex, modemConfig_cursor_table[1], "Clear");
	M_DrawTextBox (basex, modemConfig_cursor_table[1]+4, 16, 1);
	M_Print (basex+8, modemConfig_cursor_table[1]+12, modemConfig_clear);
	if (modemConfig_cursor == 1)
		M_DrawCharacter (basex+8 + 8*strlen(modemConfig_clear), modemConfig_cursor_table[1]+12, 10+((int)(realtime*4)&1));

	M_Print (basex, modemConfig_cursor_table[2], "Init");
	M_DrawTextBox (basex, modemConfig_cursor_table[2]+4, 30, 1);
	M_Print (basex+8, modemConfig_cursor_table[2]+12, modemConfig_init);
	if (modemConfig_cursor == 2)
		M_DrawCharacter (basex+8 + 8*strlen(modemConfig_init), modemConfig_cursor_table[2]+12, 10+((int)(realtime*4)&1));

	M_Print (basex, modemConfig_cursor_table[3], "Hangup");
	M_DrawTextBox (basex, modemConfig_cursor_table[3]+4, 16, 1);
	M_Print (basex+8, modemConfig_cursor_table[3]+12, modemConfig_hangup);
	if (modemConfig_cursor == 3)
		M_DrawCharacter (basex+8 + 8*strlen(modemConfig_hangup), modemConfig_cursor_table[3]+12, 10+((int)(realtime*4)&1));

	M_DrawTextBox (basex, modemConfig_cursor_table[4]-8, 2, 1);
	M_Print (basex+8, modemConfig_cursor_table[4], "OK");

	M_DrawCharacter (basex-8, modemConfig_cursor_table [modemConfig_cursor], 12+((int)(realtime*4)&1));
}


void M_ModemConfig_Key (int key)
{
	int		l;

	switch (key)
	{
	case K_ESCAPE:
		M_Menu_SerialConfig_f ();
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		modemConfig_cursor--;
		if (modemConfig_cursor < 0)
			modemConfig_cursor = NUM_MODEMCONFIG_CMDS-1;
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		modemConfig_cursor++;
		if (modemConfig_cursor >= NUM_MODEMCONFIG_CMDS)
			modemConfig_cursor = 0;
		break;

	case K_LEFTARROW:
	case K_RIGHTARROW:
		if (modemConfig_cursor == 0)
		{
			if (modemConfig_dialing == 'P')
				modemConfig_dialing = 'T';
			else
				modemConfig_dialing = 'P';
			S_LocalSound ("misc/menu1.wav");
		}
		break;

	case K_ENTER:
		if (modemConfig_cursor == 0)
		{
			if (modemConfig_dialing == 'P')
				modemConfig_dialing = 'T';
			else
				modemConfig_dialing = 'P';
			m_entersound = true;
		}

		if (modemConfig_cursor == 4)
		{
			(*SetModemConfig) (0, va ("%c", modemConfig_dialing), modemConfig_clear, modemConfig_init, modemConfig_hangup);
			m_entersound = true;
			M_Menu_SerialConfig_f ();
		}
		break;

	case K_BACKSPACE:
		if (modemConfig_cursor == 1)
		{
			if (strlen(modemConfig_clear))
				modemConfig_clear[strlen(modemConfig_clear)-1] = 0;
		}

		if (modemConfig_cursor == 2)
		{
			if (strlen(modemConfig_init))
				modemConfig_init[strlen(modemConfig_init)-1] = 0;
		}

		if (modemConfig_cursor == 3)
		{
			if (strlen(modemConfig_hangup))
				modemConfig_hangup[strlen(modemConfig_hangup)-1] = 0;
		}
		break;

	default:
		if (key < 32 || key > 127)
			break;

		if (modemConfig_cursor == 1)
		{
			l = strlen(modemConfig_clear);
			if (l < 15)
			{
				modemConfig_clear[l+1] = 0;
				modemConfig_clear[l] = key;
			}
		}

		if (modemConfig_cursor == 2)
		{
			l = strlen(modemConfig_init);
			if (l < 29)
			{
				modemConfig_init[l+1] = 0;
				modemConfig_init[l] = key;
			}
		}

		if (modemConfig_cursor == 3)
		{
			l = strlen(modemConfig_hangup);
			if (l < 15)
			{
				modemConfig_hangup[l+1] = 0;
				modemConfig_hangup[l] = key;
			}
		}
	}
}

//=============================================================================
/* LAN CONFIG MENU */

int		lanConfig_cursor = -1;
int		lanConfig_cursor_table [] = {72, 92, 124};
#define NUM_LANCONFIG_CMDS	3

int 	lanConfig_port;
char	lanConfig_portname[6];
char	lanConfig_joinname[22];

void M_Menu_LanConfig_f (void)
{
	key_dest = key_menu;
	m_state = m_lanconfig;
	m_entersound = true;
	if (lanConfig_cursor == -1)
	{
		if (JoiningGame && TCPIPConfig)
			lanConfig_cursor = 2;
		else
			lanConfig_cursor = 1;
	}
	if (StartingGame && lanConfig_cursor == 2)
		lanConfig_cursor = 1;
	lanConfig_port = DEFAULTnet_hostport;
	sprintf(lanConfig_portname, "%u", lanConfig_port);

	m_return_onerror = false;
	m_return_reason[0] = 0;
}


void M_LanConfig_Draw (void)
{
	qpic_t	*p;
	int		basex;
	char	*startJoin;
	char	*protocol;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_multi.lmp");
	basex = (320-p->width)/2;
	M_DrawPic (basex, 4, p);

	if (StartingGame)
		startJoin = "New Game";
	else
		startJoin = "Join Game";
	if (IPXConfig)
		protocol = "IPX";
	else
		protocol = "TCP/IP";
	M_Print (basex, 32, va ("%s - %s", startJoin, protocol));
	basex += 8;

	M_Print (basex, 52, "Address:");
	if (IPXConfig)
		M_Print (basex+9*8, 52, my_ipx_address);
	else
		M_Print (basex+9*8, 52, my_tcpip_address);

	M_Print (basex, lanConfig_cursor_table[0], "Port");
	M_DrawTextBox (basex+8*8, lanConfig_cursor_table[0]-8, 6, 1);
	M_Print (basex+9*8, lanConfig_cursor_table[0], lanConfig_portname);

	if (JoiningGame)
	{
		M_Print (basex, lanConfig_cursor_table[1], "Search for local games...");
		M_Print (basex, 108, "Join game at:");
		M_DrawTextBox (basex+8, lanConfig_cursor_table[2]-8, 22, 1);
		M_Print (basex+16, lanConfig_cursor_table[2], lanConfig_joinname);
	}
	else
	{
		M_DrawTextBox (basex, lanConfig_cursor_table[1]-8, 2, 1);
		M_Print (basex+8, lanConfig_cursor_table[1], "OK");
	}

	M_DrawCharacter (basex-8, lanConfig_cursor_table [lanConfig_cursor], 12+((int)(realtime*4)&1));

	if (lanConfig_cursor == 0)
		M_DrawCharacter (basex+9*8 + 8*strlen(lanConfig_portname), lanConfig_cursor_table [0], 10+((int)(realtime*4)&1));

	if (lanConfig_cursor == 2)
		M_DrawCharacter (basex+16 + 8*strlen(lanConfig_joinname), lanConfig_cursor_table [2], 10+((int)(realtime*4)&1));

	if (*m_return_reason)
		M_PrintWhite (basex, 148, m_return_reason);
}


void M_LanConfig_Key (int key)
{
	int		l;

	switch (key)
	{
	case K_ESCAPE:
		M_Menu_Net_f ();
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		lanConfig_cursor--;
		if (lanConfig_cursor < 0)
			lanConfig_cursor = NUM_LANCONFIG_CMDS-1;
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		lanConfig_cursor++;
		if (lanConfig_cursor >= NUM_LANCONFIG_CMDS)
			lanConfig_cursor = 0;
		break;

	case K_ENTER:
		if (lanConfig_cursor == 0)
			break;

		m_entersound = true;

		M_ConfigureNetSubsystem ();

		if (lanConfig_cursor == 1)
		{
			if (StartingGame)
			{
				M_Menu_GameOptions_f ();
				break;
			}
			M_Menu_Search_f();
			break;
		}

		if (lanConfig_cursor == 2)
		{
			m_return_state = m_state;
			m_return_onerror = true;
			key_dest = key_game;
			m_state = m_none;
			Cbuf_AddText ( va ("connect \"%s\"\n", lanConfig_joinname) );
			break;
		}

		break;

	case K_BACKSPACE:
		if (lanConfig_cursor == 0)
		{
			if (strlen(lanConfig_portname))
				lanConfig_portname[strlen(lanConfig_portname)-1] = 0;
		}

		if (lanConfig_cursor == 2)
		{
			if (strlen(lanConfig_joinname))
				lanConfig_joinname[strlen(lanConfig_joinname)-1] = 0;
		}
		break;

	default:
		if (key < 32 || key > 127)
			break;

		if (lanConfig_cursor == 2)
		{
			l = strlen(lanConfig_joinname);
			if (l < 21)
			{
				lanConfig_joinname[l+1] = 0;
				lanConfig_joinname[l] = key;
			}
		}

		if (key < '0' || key > '9')
			break;
		if (lanConfig_cursor == 0)
		{
			l = strlen(lanConfig_portname);
			if (l < 5)
			{
				lanConfig_portname[l+1] = 0;
				lanConfig_portname[l] = key;
			}
		}
	}

	if (StartingGame && lanConfig_cursor == 2)
		if (key == K_UPARROW)
			lanConfig_cursor = 1;
		else
			lanConfig_cursor = 0;

	l =  Q_atoi(lanConfig_portname);
	if (l > 65535)
		l = lanConfig_port;
	else
		lanConfig_port = l;
	sprintf(lanConfig_portname, "%u", lanConfig_port);
}

//=============================================================================
/* GAME OPTIONS MENU */

typedef struct
{
	char	*name;
	char	*description;
} level_t;

level_t		levels[] =
{
	{"start", "Entrance"},	// 0

	{"e1m1", "Slipgate Complex"},				// 1
	{"e1m2", "Castle of the Damned"},
	{"e1m3", "The Necropolis"},
	{"e1m4", "The Grisly Grotto"},
	{"e1m5", "Gloom Keep"},
	{"e1m6", "The Door To Chthon"},
	{"e1m7", "The House of Chthon"},
	{"e1m8", "Ziggurat Vertigo"},

	{"e2m1", "The Installation"},				// 9
	{"e2m2", "Ogre Citadel"},
	{"e2m3", "Crypt of Decay"},
	{"e2m4", "The Ebon Fortress"},
	{"e2m5", "The Wizard's Manse"},
	{"e2m6", "The Dismal Oubliette"},
	{"e2m7", "Underearth"},

	{"e3m1", "Termination Central"},			// 16
	{"e3m2", "The Vaults of Zin"},
	{"e3m3", "The Tomb of Terror"},
	{"e3m4", "Satan's Dark Delight"},
	{"e3m5", "Wind Tunnels"},
	{"e3m6", "Chambers of Torment"},
	{"e3m7", "The Haunted Halls"},

	{"e4m1", "The Sewage System"},				// 23
	{"e4m2", "The Tower of Despair"},
	{"e4m3", "The Elder God Shrine"},
	{"e4m4", "The Palace of Hate"},
	{"e4m5", "Hell's Atrium"},
	{"e4m6", "The Pain Maze"},
	{"e4m7", "Azure Agony"},
	{"e4m8", "The Nameless City"},

	{"end", "Shub-Niggurath's Pit"},			// 31

	{"dm1", "Place of Two Deaths"},				// 32
	{"dm2", "Claustrophobopolis"},
	{"dm3", "The Abandoned Base"},
	{"dm4", "The Bad Place"},
	{"dm5", "The Cistern"},
	{"dm6", "The Dark Zone"}
};

//MED 01/06/97 added hipnotic levels
level_t     hipnoticlevels[] =
{
   {"start", "Command HQ"},  // 0

   {"hip1m1", "The Pumping Station"},          // 1
   {"hip1m2", "Storage Facility"},
   {"hip1m3", "The Lost Mine"},
   {"hip1m4", "Research Facility"},
   {"hip1m5", "Military Complex"},

   {"hip2m1", "Ancient Realms"},          // 6
   {"hip2m2", "The Black Cathedral"},
   {"hip2m3", "The Catacombs"},
   {"hip2m4", "The Crypt"},
   {"hip2m5", "Mortum's Keep"},
   {"hip2m6", "The Gremlin's Domain"},

   {"hip3m1", "Tur Torment"},       // 12
   {"hip3m2", "Pandemonium"},
   {"hip3m3", "Limbo"},
   {"hip3m4", "The Gauntlet"},

   {"hipend", "Armagon's Lair"},       // 16

   {"hipdm1", "The Edge of Oblivion"}           // 17
};

//PGM 01/07/97 added rogue levels
//PGM 03/02/97 added dmatch level
level_t		roguelevels[] =
{
	{"start",	"Split Decision"},
	{"r1m1",	"Deviant's Domain"},
	{"r1m2",	"Dread Portal"},
	{"r1m3",	"Judgement Call"},
	{"r1m4",	"Cave of Death"},
	{"r1m5",	"Towers of Wrath"},
	{"r1m6",	"Temple of Pain"},
	{"r1m7",	"Tomb of the Overlord"},
	{"r2m1",	"Tempus Fugit"},
	{"r2m2",	"Elemental Fury I"},
	{"r2m3",	"Elemental Fury II"},
	{"r2m4",	"Curse of Osiris"},
	{"r2m5",	"Wizard's Keep"},
	{"r2m6",	"Blood Sacrifice"},
	{"r2m7",	"Last Bastion"},
	{"r2m8",	"Source of Evil"},
	{"ctf1",    "Division of Change"}
};

typedef struct
{
	char	*description;
	int		firstLevel;
	int		levels;
} episode_t;

episode_t	episodes[] =
{
	{"Welcome to Quake", 0, 1},
	{"Doomed Dimension", 1, 8},
	{"Realm of Black Magic", 9, 7},
	{"Netherworld", 16, 7},
	{"The Elder World", 23, 8},
	{"Final Level", 31, 1},
	{"Deathmatch Arena", 32, 6}
};

//MED 01/06/97  added hipnotic episodes
episode_t   hipnoticepisodes[] =
{
   {"Scourge of Armagon", 0, 1},
   {"Fortress of the Dead", 1, 5},
   {"Dominion of Darkness", 6, 6},
   {"The Rift", 12, 4},
   {"Final Level", 16, 1},
   {"Deathmatch Arena", 17, 1}
};

//PGM 01/07/97 added rogue episodes
//PGM 03/02/97 added dmatch episode
episode_t	rogueepisodes[] =
{
	{"Introduction", 0, 1},
	{"Hell's Fortress", 1, 7},
	{"Corridors of Time", 8, 8},
	{"Deathmatch Arena", 16, 1}
};

int	startepisode;
int	startlevel;
int maxplayers;
int	startbots;			// a botmatch's bots (botmatch), none for a game of players only
qboolean m_serverInfoMessage = false;
double m_serverInfoMessageTime;
static const char	*m_serverInfoLines[4];	// what the box says, 24 across

#define	MAX_MENUBOTS		15		// a botmatch has 16 players
#define	MAX_GAMEFOLDERS		32
#define	BOTMAP_NAME_SIZE	(MAX_QPATH - (sizeof("maps/.bsp") - 1))
#define	BOTMAP_TITLE_WIDTH	36
typedef struct
{
	char	name[BOTMAP_NAME_SIZE];
	char	title[BOTMAP_TITLE_WIDTH + 1];
	game_t	game;
} botmap_t;

static char	gamefolders[MAX_GAMEFOLDERS][32];	// the base folder's games, for Game folder
static int	numgamefolders, gamefolder;			// and the one chosen
static botmap_t	*botmaps;
static char	botmatchmapname[BOTMAP_NAME_SIZE];
static int	botmapsof[3];						// how many of each game's
static int	numbotmaps, maxbotmaps, defaultbotmap, botmatchmap;
static qboolean	botmapsloaded;

static void M_FoundGameFolder (const char *name, void *context)
{
	int		i;

	if (numgamefolders == MAX_GAMEFOLDERS || strlen (name) >= sizeof(gamefolders[0]))
		return;
	// in order, whatever order the folder gives them in
	for (i=numgamefolders ; i>0 && Q_strcasecmp (gamefolders[i-1], (char *)name) > 0 ; i--)
		Q_strcpy (gamefolders[i], gamefolders[i-1]);
	Q_strcpy (gamefolders[i], (char *)name);
	numgamefolders++;
}

static void M_GameOptionsMessage (const char *a, const char *b, const char *c, const char *d)
{
	m_serverInfoLines[0] = a;
	m_serverInfoLines[1] = b;
	m_serverInfoLines[2] = c;
	m_serverInfoLines[3] = d;
	m_serverInfoMessage = true;
	m_serverInfoMessageTime = realtime;
}

// the page's rows, in New Game's order
enum {GO_BEGIN, GO_MAXPLAYERS, GO_GAMETYPE, GO_TEAMPLAY, GO_SKILL, GO_FRAGLIMIT,
	GO_TIMELIMIT, GO_BOTS, GO_EPISODE, GO_LEVEL, GO_FOLDER, GO_SPECTATE, GO_TRAINING,
	GO_GAMEPLAY, GO_BOTGAMEPLAY, GO_ROTATION};

typedef struct
{
	int		row;		// GO_
	int		y;			// its line, the level's name on the next
} gameoption_t;

// New Game: a game of players, or with bots a botmatch
static const gameoption_t newgame_options[] =
{
	{GO_BEGIN, 40}, {GO_MAXPLAYERS, 56}, {GO_GAMETYPE, 64}, {GO_TEAMPLAY, 72},
	{GO_SKILL, 80}, {GO_FRAGLIMIT, 88}, {GO_TIMELIMIT, 96}, {GO_BOTS, 104},
	{GO_EPISODE, 112}, {GO_LEVEL, 120}, {GO_FOLDER, 144}
};

static const level_t ctf_levels[] =
{
	{"ctf1", "McKinley Base"}, {"ctf2", "McKinley Station"},
	{"ctf3", "Spill the Blood"}, {"ctf4", "Gloom Castles"},
	{"ctf5", "Capturephobopolis"}, {"ctf6", "Vertigo"},
	{"ctf7", "The Strongbox"}, {"ctf8", "Chthon's Capture House"},
	{"ctf9", "Da Ancient War Grounds"}
};
#define CTF_LEVELS (sizeof(ctf_levels) / sizeof(ctf_levels[0]))

static const gameoption_t ctf_options[] =
{
	{GO_BEGIN, 40}, {GO_MAXPLAYERS, 56}, {GO_FRAGLIMIT, 64},
	{GO_TIMELIMIT, 72}, {GO_LEVEL, 88}, {GO_FOLDER, 112}
};

// Bot Match: always bots, every one for themselves, so no count of
// players, game type or teams; and it can be watched, or trained
static const gameoption_t botmatch_options[] =
{
	{GO_BEGIN, 40}, {GO_BOTS, 56}, {GO_SPECTATE, 64}, {GO_SKILL, 72},
	{GO_FRAGLIMIT, 80}, {GO_TIMELIMIT, 88}, {GO_GAMEPLAY, 96}, {GO_BOTGAMEPLAY, 104},
	{GO_ROTATION, 112}, {GO_LEVEL, 120}, {GO_FOLDER, 136}, {GO_TRAINING, 152}
};

static qboolean	startspectate;		// Bot Match watched, not played

static qboolean				m_botmatchpage;		// opened from Bot Match
static const gameoption_t	*gameoptions = newgame_options;
static int					numgameoptions = sizeof(newgame_options) / sizeof(newgame_options[0]);
int		gameoptions_cursor;

static void M_FindGameFolders (void);
static int M_FindBotMaps (const char *preferred);

static int M_Wrap (int value, int count)
{
	return count > 0 ? ((value % count) + count) % count : 0;
}

static qboolean M_IsCTF (void)
{
	return !Q_strcasecmp ((char *)COM_GameFolder (), "ctf");
}

static void M_GameOptions_Open (qboolean botmatch)
{
	int		i;

	key_dest = key_menu;
	m_state = m_gameoptions;
	m_entersound = true;
	if (M_IsCTF ())
		botmatch = false;
	if (botmatch != m_botmatchpage)
	{	// the other page's rows, and its own count of bots
		static int	otherbots = 8;	// Bot Match's at first: botmatch's own

		i = startbots;
		startbots = otherbots;
		otherbots = i;
		gameoptions_cursor = 0;
	}
	m_botmatchpage = botmatch;
	if (M_IsCTF ())
	{
		gameoptions = ctf_options;
		numgameoptions = sizeof(ctf_options) / sizeof(ctf_options[0]);
		if (startlevel >= CTF_LEVELS)
			startlevel = 0;
	}
	else if (botmatch)
	{
		gameoptions = botmatch_options;
		numgameoptions = sizeof(botmatch_options) / sizeof(botmatch_options[0]);
		botmatchmap = M_FindBotMaps (botmatchmapname);
	}
	else
	{
		gameoptions = newgame_options;
		numgameoptions = sizeof(newgame_options) / sizeof(newgame_options[0]);
	}
	if (gameoptions_cursor >= numgameoptions)
		gameoptions_cursor = 0;
	if (maxplayers == 0)
		maxplayers = svs.maxclients;
	if (maxplayers < 2)
		maxplayers = svs.maxclientslimit;
	M_FindGameFolders ();
}

// the game's folders, the one it's in chosen
static void M_FindGameFolders (void)
{
	int		i;

	numgamefolders = 0;
	COM_ListGameFolders (M_FoundGameFolder, NULL);
	gamefolder = -1;
	for (i=0 ; i<numgamefolders ; i++)
		if (!Q_strcasecmp (gamefolders[i], (char *)COM_GameFolder ()))
			gamefolder = i;
	if (gamefolder < 0 && numgamefolders < MAX_GAMEFOLDERS)
	{
		M_FoundGameFolder (COM_GameFolder (), NULL);
		for (i=0 ; i<numgamefolders ; i++)
			if (!Q_strcasecmp (gamefolders[i], (char *)COM_GameFolder ()))
				gamefolder = i;
	}
}

// New Game's page, from the network chosen (and menu_newgame)
void M_Menu_GameOptions_f (void)
{
	M_GameOptions_Open (false);
}

// Bot Match's page, from the Multiplayer menu (and menu_botmatch)
void M_Menu_BotMatch_f (void)
{
	M_GameOptions_Open (true);
}

// what the game folder's row starts again in, to come back to this page
static const char *M_GameOptionsCommand (void)
{
	return m_botmatchpage ? "menu_botmatch" : "menu_newgame";
}

// whether the folder chosen is another than the game's: starting the
// game, or Enter on the row, starts it again there
static qboolean M_OtherGameFolder (void)
{
	return gamefolder >= 0 && Q_strcasecmp (gamefolders[gamefolder], (char *)COM_GameFolder ());
}

static char *M_StartLevelName (void)
{
	if (m_botmatchpage)
		return numbotmaps ? botmaps[botmatchmap].name : NULL;
	if (M_IsCTF ())
		return ctf_levels[startlevel].name;
	if (hipnotic)
		return hipnoticlevels[hipnoticepisodes[startepisode].firstLevel + startlevel].name;
	if (rogue)
		return roguelevels[rogueepisodes[startepisode].firstLevel + startlevel].name;
	return levels[episodes[startepisode].firstLevel + startlevel].name;
}

static void M_DrawBotMap (int index, int y)
{
	botmap_t	*map;

	if (M_OtherGameFolder ())
		M_Print (160, y, "Change folder first");
	else if (!numbotmaps)
		M_Print (160, y, "No deathmatch maps");
	else
	{
		map = &botmaps[index];
		M_Print (160, y, va ("%.19s", map->name));
		if (map->title[0] && strcmp (map->name, map->title))
			M_PrintWhite (16, y + 8, map->title);
	}
}


// Bot Match's way from map to map (sv_maprotation)
typedef enum {ROTATE_NORMAL, ROTATE_RANDOM, ROTATE_MASHUP, NUM_ROTATIONS} rotation_t;
static char	*rotationnames[NUM_ROTATIONS] = {"normal", "random", "mashup"};
static char	*rotationtitles[NUM_ROTATIONS] = {"Normal", "Random", "Mash Up"};
static char	*rotationgames[3] = {"Quake", "Quake II", "Quake III"};

static rotation_t M_Rotation (void)
{
	int		i;

	for (i=NUM_ROTATIONS-1 ; i>0 && Q_strcasecmp (sv_maprotation.string, rotationnames[i]) ; i--)
		;
	return i;
}

// the maps a shuffled rotation has to choose from, in place of the one chosen
static void M_DrawRotationMaps (int y)
{
	char	games[64] = "";
	int		i, count;

	if (M_OtherGameFolder () || !numbotmaps)
		M_DrawBotMap (botmatchmap, y);
	else if (M_Rotation () == ROTATE_RANDOM)
	{
		i = botmaps[botmatchmap].game;
		count = botmapsof[i];
		M_Print (160, y, va ("%i %s map%s", count, rotationgames[i], count == 1 ? "" : "s"));
	}
	else
	{
		M_Print (160, y, va ("%i map%s", numbotmaps, numbotmaps == 1 ? "" : "s"));
		for (i=0 ; i<3 ; i++)
			if (botmapsof[i])
				snprintf (games + strlen (games), sizeof(games) - strlen (games), "%s%s %i", games[0] ? ", " : "", rotationgames[i], botmapsof[i]);
		M_PrintWhite (320 - 8 * (int)strlen (games), y + 8, games);	// clear of the plaque
	}
}

// A time limit's choices, in minutes
static const float timelimits[] = {0, 0.5, 1, 2, 5, 10, 15, 20, 25, 30, 35, 40, 45, 50, 55, 60};
#define	NUM_TIMELIMITS	((int)(sizeof(timelimits) / sizeof(timelimits[0])))

// the next of them, from whatever it is, and round from one end to the other
static float M_NextTimeLimit (float now, int dir)
{
	int		i;

	if (dir > 0)
	{
		for (i=0 ; i<NUM_TIMELIMITS && timelimits[i] <= now ; i++)
			;
		return timelimits[i % NUM_TIMELIMITS];
	}
	for (i=NUM_TIMELIMITS-1 ; i>=0 && timelimits[i] >= now ; i--)
		;
	return timelimits[i < 0 ? NUM_TIMELIMITS-1 : i];
}

// one of the page's rows, on its line
static void M_DrawGameOption (int row, int y)
{
	char	*msg;

	switch (row)
	{
	case GO_BEGIN:
		M_DrawTextBox (152, y - 8, 10, 1);
		M_Print (160, y, "begin game");
		break;

	case GO_MAXPLAYERS:
		M_Print (0, y, "      Max players");
		if (startbots && !M_IsCTF ())
			M_Print (160, y, "16 with the bots");
		else
			M_Print (160, y, va("%i", maxplayers) );
		break;

	case GO_GAMETYPE:
		M_Print (0, y, "        Game Type");
		if (coop.value)
			M_Print (160, y, "Cooperative");
		else
			M_Print (160, y, "Deathmatch");
		break;

	case GO_TEAMPLAY:
		M_Print (0, y, "        Teamplay");
		if (rogue)
		{
			switch((int)teamplay.value)
			{
				case 1: msg = "No Friendly Fire"; break;
				case 2: msg = "Friendly Fire"; break;
				case 3: msg = "Tag"; break;
				case 4: msg = "Capture the Flag"; break;
				case 5: msg = "One Flag CTF"; break;
				case 6: msg = "Three Team CTF"; break;
				default: msg = "Off"; break;
			}
		}
		else
		{
			switch((int)teamplay.value)
			{
				case 1: msg = "No Friendly Fire"; break;
				case 2: msg = "Friendly Fire"; break;
				default: msg = "Off"; break;
			}
		}
		M_Print (160, y, msg);
		break;

	case GO_SKILL:
		M_Print (0, y, "            Skill");
		if (skill.value == 0)
			M_Print (160, y, "Easy difficulty");
		else if (skill.value == 1)
			M_Print (160, y, "Normal difficulty");
		else if (skill.value == 2)
			M_Print (160, y, "Hard difficulty");
		else
			M_Print (160, y, "Nightmare difficulty");
		break;

	case GO_FRAGLIMIT:
		M_Print (0, y, "       Frag Limit");
		if (fraglimit.value == 0)
			M_Print (160, y, "none");
		else
			M_Print (160, y, va("%i frags", (int)fraglimit.value));
		break;

	case GO_TIMELIMIT:
		M_Print (0, y, "       Time Limit");
		if (timelimit.value == 0)
			M_Print (160, y, "none");
		else
		{
			if (timelimit.value < 1)
				M_Print (160, y, va("%g seconds", timelimit.value * 60));
			else
				M_Print (160, y, va("%g minute%s", timelimit.value, timelimit.value == 1 ? "" : "s"));
		}
		break;

	case GO_BOTS:
		M_Print (0, y, "             Bots");
		if (!startbots)
			M_Print (160, y, "none");
		else
			M_Print (160, y, va("%i bot%s", startbots, startbots == 1 ? "" : "s"));
		break;

	case GO_EPISODE:
		M_Print (0, y, "         Episode");
	   //MED 01/06/97 added hipnotic episodes
	   if (hipnotic)
	      M_Print (160, y, hipnoticepisodes[startepisode].description);
	   //PGM 01/07/97 added rogue episodes
	   else if (rogue)
	      M_Print (160, y, rogueepisodes[startepisode].description);
	   else
	      M_Print (160, y, episodes[startepisode].description);
		break;

	case GO_LEVEL:
		if (m_botmatchpage)
		{
			M_Print (0, y, M_Rotation () == ROTATE_NORMAL ? "              Map" : "             Maps");
			if (M_Rotation () == ROTATE_NORMAL)
				M_DrawBotMap (botmatchmap, y);
			else
				M_DrawRotationMaps (y);
			break;
		}
		M_Print (0, y, "           Level");
		if (M_IsCTF ())
		{
			M_Print (160, y, ctf_levels[startlevel].name);
			M_Print (128, y + 8, ctf_levels[startlevel].description);
			break;
		}
	   //MED 01/06/97 added hipnotic episodes
	   if (hipnotic)
	   {
	      M_Print (160, y, hipnoticlevels[hipnoticepisodes[startepisode].firstLevel + startlevel].description);
	      M_Print (160, y + 8, hipnoticlevels[hipnoticepisodes[startepisode].firstLevel + startlevel].name);
	   }
	   //PGM 01/07/97 added rogue episodes
	   else if (rogue)
	   {
	      M_Print (160, y, roguelevels[rogueepisodes[startepisode].firstLevel + startlevel].description);
	      M_Print (160, y + 8, roguelevels[rogueepisodes[startepisode].firstLevel + startlevel].name);
	   }
	   else
	   {
	      M_Print (160, y, levels[episodes[startepisode].firstLevel + startlevel].description);
	      M_Print (160, y + 8, levels[episodes[startepisode].firstLevel + startlevel].name);
	   }
		break;

	case GO_FOLDER:
		M_Print (0, y, "      Game folder");
		if (gamefolder >= 0)
			M_Print (160, y, !Q_strcasecmp (gamefolders[gamefolder], "ctf")
				? "Capture the Flag" : gamefolders[gamefolder]);
		break;

	case GO_SPECTATE:
		M_Print (0, y, "         Spectate");
		M_Print (160, y, startspectate ? "yes, fire to play" : "no, play");
		break;

	case GO_GAMEPLAY:
		M_Print (0, y, "         Gameplay");
		M_Print (160, y, M_GameplayTitle ());
		break;

	case GO_BOTGAMEPLAY:
		M_Print (0, y, "        Bots play");
		M_Print (160, y, M_BotGameplayTitle ());
		break;

	case GO_ROTATION:
		M_Print (0, y, "     Map rotation");
		M_Print (160, y, rotationtitles[M_Rotation ()]);
		break;

	case GO_TRAINING:
		M_DrawTextBox (152, y - 8, 12, 1);
		M_Print (160, y, "bot training");
		break;
	}
}

// a message over the page for a while: whether there's one
static qboolean M_DrawGameOptionsMessage (void)
{
	int		x;

	if (!m_serverInfoMessage)
		return false;
	if ((realtime - m_serverInfoMessageTime) >= 5.0)
	{
		m_serverInfoMessage = false;
		return false;
	}
	x = (320-26*8)/2;
	M_DrawTextBox (x, 152, 24, 4);
	x += 8;
	M_Print (x, 160, (char *)m_serverInfoLines[0]);
	M_Print (x, 168, (char *)m_serverInfoLines[1]);
	M_Print (x, 176, (char *)m_serverInfoLines[2]);
	M_Print (x, 184, (char *)m_serverInfoLines[3]);
	return true;
}

void M_GameOptions_Draw (void)
{
	qpic_t	*p;
	int		x, i;

	M_DrawTransPic (16, 4, Draw_CachePic ("gfx/qplaque.lmp") );
	p = Draw_CachePic ("gfx/p_multi.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);

	for (i=0 ; i<numgameoptions ; i++)
		M_DrawGameOption (gameoptions[i].row, gameoptions[i].y);

// line cursor
	M_DrawCharacter (144, gameoptions[gameoptions_cursor].y, 12+((int)(realtime*4)&1));

	if (M_DrawGameOptionsMessage ())
		return;
	if (M_OtherGameFolder ())
	{
		i = m_botmatchpage ? 176 : 160;		// below its last row
		M_PrintWhite (16, i, va("Quake starts again in %s", gamefolders[gamefolder]));
		M_PrintWhite (16, i + 8, "with begin game, or Enter on it");
	}
	else if (m_botmatchpage && fraglimit.value <= 0 && timelimit.value <= 0)
		M_PrintWhite (16, 176, "No frag or time limit: rounds don't end");
}


void M_NetStart_Change (int dir)
{
	int count, i;

	switch (gameoptions[gameoptions_cursor].row)
	{
	case GO_MAXPLAYERS:
		maxplayers += dir;
		if (maxplayers > svs.maxclientslimit)
		{
			static char	most[32];	// drawn for a while, so kept

			maxplayers = svs.maxclientslimit;
			snprintf (most, sizeof(most), "  %i players at most", svs.maxclientslimit);
			M_GameOptionsMessage ("", most, "", "");
		}
		if (maxplayers < 2)
			maxplayers = 2;
		break;

	case GO_GAMETYPE:
		Cvar_SetValue ("coop", coop.value ? 0 : 1);
		if (coop.value)
			startbots = 0;		// the bots play deathmatch
		break;

	case GO_TEAMPLAY:
		if (rogue)
			count = 6;
		else
			count = 2;

		Cvar_SetValue ("teamplay", teamplay.value + dir);
		if (teamplay.value > count)
			Cvar_SetValue ("teamplay", 0);
		else if (teamplay.value < 0)
			Cvar_SetValue ("teamplay", count);
		if (teamplay.value)
			startbots = 0;		// the bots play every one for themselves
		break;

	case GO_SKILL:
		Cvar_SetValue ("skill", skill.value + dir);
		if (skill.value > 3)
			Cvar_SetValue ("skill", 0);
		if (skill.value < 0)
			Cvar_SetValue ("skill", 3);
		break;

	case GO_FRAGLIMIT:
		Cvar_SetValue ("fraglimit", fraglimit.value + dir*10);
		if (fraglimit.value > 100)
			Cvar_SetValue ("fraglimit", 0);
		if (fraglimit.value < 0)
			Cvar_SetValue ("fraglimit", 100);
		break;

	case GO_TIMELIMIT:
		Cvar_SetValue ("timelimit", M_NextTimeLimit (timelimit.value, dir));
		break;

	case GO_BOTS:
		count = m_botmatchpage;		// Bot Match always has a bot
		startbots += dir;
		if (startbots > MAX_MENUBOTS)
			startbots = count;
		if (startbots < count)
			startbots = MAX_MENUBOTS;
		if (startbots)
		{	// a botmatch is a deathmatch, every one for themselves
			Cvar_SetValue ("coop", 0);
			Cvar_SetValue ("teamplay", 0);
		}
		break;

	case GO_EPISODE:
		startepisode += dir;
	//MED 01/06/97 added hipnotic count
		if (hipnotic)
			count = 6;
	//PGM 01/07/97 added rogue count
	//PGM 03/02/97 added 1 for dmatch episode
		else if (rogue)
			count = 4;
		else if (registered.value)
			count = 7;
		else
			count = 2;

		if (startepisode < 0)
			startepisode = count - 1;

		if (startepisode >= count)
			startepisode = 0;

		startlevel = 0;
		break;

	case GO_LEVEL:
		if (m_botmatchpage)
		{
			if (numbotmaps && !M_OtherGameFolder ())
			{
				rotation_t	rotation = M_Rotation ();

				if (rotation == ROTATE_MASHUP)
					break;		// every game's
				count = botmaps[botmatchmap].game;
				for (i=0 ; i<numbotmaps ; i++)
				{	// another map, or for a random one another game
					botmatchmap = M_Wrap (botmatchmap + dir, numbotmaps);
					if (rotation == ROTATE_NORMAL || (int)botmaps[botmatchmap].game != count)
						break;
				}
				Q_strcpy (botmatchmapname, botmaps[botmatchmap].name);
			}
			break;
		}
		startlevel += dir;
    //MED 01/06/97 added hipnotic episodes
		if (M_IsCTF ())
			count = CTF_LEVELS;
		else if (hipnotic)
			count = hipnoticepisodes[startepisode].levels;
	//PGM 01/06/97 added hipnotic episodes
		else if (rogue)
			count = rogueepisodes[startepisode].levels;
		else
			count = episodes[startepisode].levels;

		if (startlevel < 0)
			startlevel = count - 1;

		if (startlevel >= count)
			startlevel = 0;
		break;

	case GO_SPECTATE:
		startspectate = !startspectate;
		break;

	case GO_GAMEPLAY:
		Cvar_Set ("gameplay", (char *)Gameplay_Next (gameplay.string, dir));
		break;

	case GO_BOTGAMEPLAY:
		Cvar_Set ("sv_botgameplay", (char *)Gameplay_NextBots (sv_botgameplay.string, dir));
		break;

	case GO_ROTATION:
		Cvar_Set ("sv_maprotation", rotationnames[M_Wrap (M_Rotation () + dir, NUM_ROTATIONS)]);
		break;

	case GO_FOLDER:
		if (numgamefolders)
			gamefolder = (gamefolder + dir + numgamefolders) % numgamefolders;
		break;
	}
}

/*
================
M_GameOptions_Start

begin game: a game of players, or with bots a botmatch on the level
chosen; in another game folder, the game starts again there and comes
back here, as the levels are that game's
================
*/
static void M_GameOptions_Start (void)
{
	static char	nostart[32], format[32];	// drawn for a while, so kept
	char		*map;
	mapinfo_t	info;
	mapstatus_t	status;

	if (M_OtherGameFolder ())
	{
		Host_RestartIn (gamefolders[gamefolder], M_GameOptionsCommand ());
		return;
	}
	map = M_StartLevelName ();
	if (!map)
	{
		M_GameOptionsMessage ("", " No level in this game", " has a deathmatch start", "");
		return;
	}
	if (m_botmatchpage && M_Rotation () != ROTATE_NORMAL)
	{	// the rotation chooses the map, so none is named, only whose it is
		static char	*games[3] = {"", " \"q2:\"", " \"q3:\""};

		if (sv.active)
			Cbuf_AddText ("disconnect\n");
		Cvar_SetValue ("teamplay", 0);
		Cbuf_AddText ("listen 0\nlisten 1\n");
		Cbuf_AddText (va ("botmatch %i%s%s\n", startbots, M_Rotation () == ROTATE_RANDOM ? games[botmaps[botmatchmap].game] : "",
			startspectate ? " spectate" : ""));
		return;
	}
	status = strchr (map, ':') ? MAP_PLAYABLE : Host_InspectMap (map, &info);	// Quake II's are listed if they are
	if (status != MAP_PLAYABLE)
	{
		snprintf (nostart, sizeof(nostart), " %s", map);
		if (status == MAP_UNSUPPORTED)
			snprintf (format, sizeof(format), " is a %s", Map_FormatName (info.format));
		M_GameOptionsMessage (nostart,
			status == MAP_UNSUPPORTED ? format : status == MAP_MISSING ? " isn't in this game:" :
				status == MAP_MALFORMED ? " is damaged or cut short:" : " is in no known format:",
			status == MAP_UNSUPPORTED ? " map, not playable yet:" : " choose another level",
			status == MAP_UNSUPPORTED ? " choose another level" : "");
		return;
	}
	if (!M_IsCTF () && startbots && !Bot_MapHasDeathmatchStart (map, NULL, 0))
	{
		snprintf (nostart, sizeof(nostart), " %s has no deathmatch", map);
		M_GameOptionsMessage (nostart, " start, so the bots", " can't play it: choose", " another level");
		return;
	}

	if (sv.active)
		Cbuf_AddText ("disconnect\n");
	Cbuf_AddText ("listen 0\n");	// so host_netport will be re-examined
	if (M_IsCTF ())
	{
		Cvar_SetValue ("coop", 0);
		Cvar_SetValue ("deathmatch", 1);
		Cvar_SetValue ("teamplay", 4);
	}
	else if (startbots)
	{	// sixteen players, every one for themselves (Bot Match has
		// no rows for the game type or teams, which may be left set)
		Cvar_SetValue ("teamplay", 0);
		Cbuf_AddText ("listen 1\n");	// botmatch sets the slots after saving the previous game mode
		Cbuf_AddText (va ("botmatch %i --map %s%s\n", startbots, map, m_botmatchpage && startspectate ? " spectate" : ""));
		return;
	}
	Cbuf_AddText ( va ("maxplayers %u\n", maxplayers) );
	SCR_BeginLoadingPlaque ();
	Cbuf_AddText ( va ("map %s\n", map) );
}

void M_GameOptions_Key (int key)
{
	switch (key)
	{
	case K_ESCAPE:
		if (m_botmatchpage)
			M_Menu_MultiPlayer_f ();
		else
			M_Menu_Net_f ();
		break;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		gameoptions_cursor--;
		if (gameoptions_cursor < 0)
			gameoptions_cursor = numgameoptions-1;
		break;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		gameoptions_cursor++;
		if (gameoptions_cursor >= numgameoptions)
			gameoptions_cursor = 0;
		break;

	case K_LEFTARROW:
		if (gameoptions[gameoptions_cursor].row == GO_BEGIN || gameoptions[gameoptions_cursor].row == GO_TRAINING)
			break;
		S_LocalSound ("misc/menu3.wav");
		M_NetStart_Change (-1);
		break;

	case K_RIGHTARROW:
		if (gameoptions[gameoptions_cursor].row == GO_BEGIN || gameoptions[gameoptions_cursor].row == GO_TRAINING)
			break;
		S_LocalSound ("misc/menu3.wav");
		M_NetStart_Change (1);
		break;

	case K_ENTER:
		S_LocalSound ("misc/menu2.wav");
		if (gameoptions[gameoptions_cursor].row == GO_BEGIN)
		{
			M_GameOptions_Start ();
			return;
		}
		if (gameoptions[gameoptions_cursor].row == GO_TRAINING)
		{
			M_Menu_Training_f ();
			return;
		}
		if (gameoptions[gameoptions_cursor].row == GO_FOLDER && M_OtherGameFolder ())
		{
			Host_RestartIn (gamefolders[gamefolder], M_GameOptionsCommand ());
			return;
		}

		M_NetStart_Change (1);
		break;
	}
}

//=============================================================================
/* BOT TRAINING MENU */

/*
Bot training (bottrain), from Bot Match: bots play a level to a score,
watched, then play it again or go on to the next.  Fire changes the camera
and jump the bot watched, as F6 and F7 do.
*/

enum {TR_BEGIN, TR_BOTS, TR_SKILL, TR_FRAGS, TR_FOLDER, TR_MAP, TR_CYCLE, TR_CAMERA,
	TR_LEARNING, TR_MEMORY, TR_TRACE, TR_STOP, TR_ROWS};
static char	*traininglabels[TR_ROWS] = {"Begin training", "Bots", "Skill", "Score limit", "Game folder",
	"Starting map", "After score limit", "Camera", "Live learning", "Level memory", "Session trace", "Stop training"};
static char	*trainingskills[4] = {"Easy", "Normal", "Hard", "Nightmare"};

static int	trainingmap;
static int	trainingbots, trainingskill, training_cursor;

static int M_TrainingY (int row)
{
	return 36 + row * 11 + (row > TR_MAP ? 8 : 0);
}

static int M_Round (float f)
{
	return (int)floor (f + 0.5);
}

static int M_Bound (int lo, int x, int hi)
{
	return x < lo ? lo : x > hi ? hi : x;
}

static void M_AddBotMap (const char *name, const char *title, void *context)
{
	botmap_t	*grown;
	game_t		game;

	if (strlen (name) >= BOTMAP_NAME_SIZE)
		return;
	if (numbotmaps == maxbotmaps)
	{
		if (maxbotmaps > INT_MAX / 2)
			Sys_Error ("Too many maps for Bot Match");
		maxbotmaps = maxbotmaps ? maxbotmaps * 2 : 64;
		grown = realloc (botmaps, maxbotmaps * sizeof(*botmaps));
		if (!grown)
			Sys_Error ("Couldn't allocate the Bot Match map list");
		botmaps = grown;
	}
	Q_strcpy (botmaps[numbotmaps].name, (char *)name);
	snprintf (botmaps[numbotmaps].title, sizeof(botmaps[0].title), "%s", title);
	MapSource_Split (name, &game);
	botmaps[numbotmaps++].game = game;
	botmapsof[game]++;
}

// Prefer an expansion's own maps, or dm3 in the base game.
static int M_DefaultBotMap (void)
{
	const char	*folder = COM_GameFolder ();
	int		i, own;
	qboolean	deathmatch;

	own = -1;
	if (Q_strcasecmp ((char *)folder, GAMENAME))
		for (i=0 ; i<numbotmaps ; i++)
		{
			deathmatch = strstr (botmaps[i].name, "dm") != NULL;
			if ((own < 0 || deathmatch) && COM_GameHasMap (folder, botmaps[i].name))
			{
				if (deathmatch)
					return i;
				own = i;
			}
		}
	if (own >= 0)
		return own;
	for (i=0 ; i<numbotmaps ; i++)
		if (!strcmp (botmaps[i].name, "dm3"))
			return i;
	return 0;
}

static int M_FindBotMaps (const char *preferred)
{
	int		i;

	// Changing game folders restarts the engine with a fresh search path.
	if (!botmapsloaded)
	{
		Bot_ListMatchMaps (M_AddBotMap, NULL);
		defaultbotmap = M_DefaultBotMap ();
		botmapsloaded = true;
	}
	if (preferred && *preferred)
		for (i=0 ; i<numbotmaps ; i++)
			if (!strcmp (botmaps[i].name, preferred))
				return i;
	return defaultbotmap;
}

// Bot Match's bot training page (and menu_training)
void M_Menu_Training_f (void)
{
	key_dest = key_menu;
	m_state = m_training;
	m_entersound = true;
	trainingbots = M_Bound (2, M_Round (Cvar_VariableValue ("sv_bots")), MAX_MENUBOTS);
	trainingskill = M_Bound (0, M_Round (skill.value), 3);
	M_FindGameFolders ();
	trainingmap = M_FindBotMaps (NULL);
}

void M_Training_Draw (void)
{
	qpic_t	*p;
	char	*value;
	int		row, y, memory;

	// no plaque: the longer labels reach where it would be
	p = Draw_CachePic ("gfx/p_multi.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);

	for (row=0 ; row<TR_ROWS ; row++)
	{
		y = M_TrainingY (row);
		M_Print (144 - 8 * strlen (traininglabels[row]), y, traininglabels[row]);
		switch (row)
		{
		case TR_BOTS: value = va ("%i", trainingbots); break;
		case TR_SKILL: value = trainingskills[trainingskill]; break;
		case TR_FRAGS: value = va ("%i", M_Bound (1, M_Round (Cvar_VariableValue ("sv_trainingfrags")), 10000)); break;
		case TR_FOLDER: value = gamefolder >= 0 ? gamefolders[gamefolder] : "none found"; break;
		case TR_MAP: M_DrawBotMap (trainingmap, y); continue;
		case TR_CYCLE: value = Cvar_VariableValue ("sv_trainingcycle") ? "Cycle all maps" : "Repeat this map"; break;
		case TR_CAMERA: value = CL_CameraName ((int)Cvar_VariableValue ("cl_trainingcamera")); break;
		case TR_LEARNING: value = Cvar_VariableValue ("sv_botlearning") ? "on" : "off"; break;
		case TR_MEMORY:
			memory = M_Bound (0, M_Round (Cvar_VariableValue ("sv_botmemory")), 2);
			value = memory == 2 ? "Load and save" : memory == 1 ? "Read only" : "off";
			break;
		case TR_TRACE: value = Cvar_VariableValue ("sv_trainingtrace") ? "Automatic" : "off"; break;
		default: value = ""; break;
		}
		M_Print (160, y, va ("%.19s", value));
	}
	M_DrawCharacter (152, M_TrainingY (training_cursor), 12+((int)(realtime*4)&1));

	if (M_DrawGameOptionsMessage ())
		return;
	if (M_OtherGameFolder ())
	{
		M_PrintWhite (16, 174, va("Quake starts again in %s", gamefolders[gamefolder]));
		M_PrintWhite (16, 182, "with begin training, or Enter on it");
		return;
	}
	M_Print (24, 174, "F6: view  F7/Wheel: bot  F8: mark");
	M_Print (24, 186, "Free fly: move keys, swim up/down");
}

static void M_Training_Start (void)
{
	if (M_OtherGameFolder ())
	{
		Host_RestartIn (gamefolders[gamefolder], "menu_training");
		return;
	}
	if (!numbotmaps)
	{
		M_GameOptionsMessage ("", " No level in this game", " has a deathmatch start", "");
		return;
	}
	// as Bot Match starts its game, every one for themselves
	if (sv.active)
		Cbuf_AddText ("disconnect\n");
	Cbuf_AddText ("listen 0\n");
	Cvar_SetValue ("teamplay", 0);
	Cvar_SetValue ("skill", trainingskill);
	Cbuf_AddText ("listen 1\n");	// botmatch sets the slots after saving the previous game mode
	Cbuf_AddText (va ("bottrain %i --map %s %s\n", trainingbots, botmaps[trainingmap].name,
		Cvar_VariableValue ("sv_trainingcycle") ? "cycle" : "stay"));
	key_dest = key_game;
	m_state = m_none;
}

void M_Training_Key (int key)
{
	int		dir = 1;

	switch (key)
	{
	case K_ESCAPE:
		M_Menu_BotMatch_f ();
		if (m_botmatchpage)
			gameoptions_cursor = numgameoptions - 1;
		return;

	case K_UPARROW:
		S_LocalSound ("misc/menu1.wav");
		training_cursor = M_Wrap (training_cursor - 1, TR_ROWS);
		return;

	case K_DOWNARROW:
		S_LocalSound ("misc/menu1.wav");
		training_cursor = M_Wrap (training_cursor + 1, TR_ROWS);
		return;

	case K_ENTER:
		if (training_cursor == TR_BEGIN)
		{
			S_LocalSound ("misc/menu2.wav");
			M_Training_Start ();
			return;
		}
		if (training_cursor == TR_STOP)
		{
			Cbuf_AddText ("bottrain stop\n");
			key_dest = key_game;
			m_state = m_none;
			return;
		}
		if (training_cursor == TR_FOLDER && M_OtherGameFolder ())
		{
			S_LocalSound ("misc/menu2.wav");
			Host_RestartIn (gamefolders[gamefolder], "menu_training");
			return;
		}
		break;

	case K_LEFTARROW:
		dir = -1;
		break;

	case K_RIGHTARROW:
		break;

	default:
		return;
	}

	switch (training_cursor)
	{
	case TR_BOTS:
		trainingbots = 2 + M_Wrap (trainingbots - 2 + dir, MAX_MENUBOTS - 1);
		break;
	case TR_SKILL:
		trainingskill = M_Wrap (trainingskill + dir, 4);
		break;
	case TR_FRAGS:
		Cvar_SetValue ("sv_trainingfrags", 5 + M_Wrap (M_Round (Cvar_VariableValue ("sv_trainingfrags")) / 5 - 1 + dir, 20) * 5);
		break;
	case TR_FOLDER:
		if (numgamefolders)
			gamefolder = M_Wrap (gamefolder + dir, numgamefolders);
		break;
	case TR_MAP:
		if (!M_OtherGameFolder ())
			trainingmap = M_Wrap (trainingmap + dir, numbotmaps);
		break;
	case TR_CYCLE:
		Cvar_SetValue ("sv_trainingcycle", !Cvar_VariableValue ("sv_trainingcycle"));
		break;
	case TR_CAMERA:
		Cvar_SetValue ("cl_trainingcamera", M_Wrap (M_Round (Cvar_VariableValue ("cl_trainingcamera")) + dir, 4));
		break;
	case TR_LEARNING:
		Cvar_SetValue ("sv_botlearning", !Cvar_VariableValue ("sv_botlearning"));
		break;
	case TR_MEMORY:
		Cvar_SetValue ("sv_botmemory", M_Wrap (M_Round (Cvar_VariableValue ("sv_botmemory")) + dir, 3));
		break;
	case TR_TRACE:
		Cvar_SetValue ("sv_trainingtrace", !Cvar_VariableValue ("sv_trainingtrace"));
		break;
	default:
		return;
	}
	S_LocalSound ("misc/menu3.wav");
}

//=============================================================================
/* SEARCH MENU */

qboolean	searchComplete = false;
double		searchCompleteTime;

void M_Menu_Search_f (void)
{
	key_dest = key_menu;
	m_state = m_search;
	m_entersound = false;
	slistSilent = true;
	slistLocal = false;
	searchComplete = false;
	NET_Slist_f();

}


void M_Search_Draw (void)
{
	qpic_t	*p;
	int x;

	p = Draw_CachePic ("gfx/p_multi.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);
	x = (320/2) - ((12*8)/2) + 4;
	M_DrawTextBox (x-8, 32, 12, 1);
	M_Print (x, 40, "Searching...");

	if(slistInProgress)
	{
		NET_Poll();
		return;
	}

	if (! searchComplete)
	{
		searchComplete = true;
		searchCompleteTime = realtime;
	}

	if (hostCacheCount)
	{
		M_Menu_ServerList_f ();
		return;
	}

	M_PrintWhite ((320/2) - ((22*8)/2), 64, "No Quake servers found");
	if ((realtime - searchCompleteTime) < 3.0)
		return;

	M_Menu_LanConfig_f ();
}


void M_Search_Key (int key)
{
}

//=============================================================================
/* SLIST MENU */

int		slist_cursor;
qboolean slist_sorted;

void M_Menu_ServerList_f (void)
{
	key_dest = key_menu;
	m_state = m_slist;
	m_entersound = true;
	slist_cursor = 0;
	m_return_onerror = false;
	m_return_reason[0] = 0;
	slist_sorted = false;
}


void M_ServerList_Draw (void)
{
	int		n;
	char	string [64];
	qpic_t	*p;

	if (!slist_sorted)
	{
		if (hostCacheCount > 1)
		{
			int	i,j;
			hostcache_t temp;
			for (i = 0; i < hostCacheCount; i++)
				for (j = i+1; j < hostCacheCount; j++)
					if (strcmp(hostcache[j].name, hostcache[i].name) < 0)
					{
						Q_memcpy(&temp, &hostcache[j], sizeof(hostcache_t));
						Q_memcpy(&hostcache[j], &hostcache[i], sizeof(hostcache_t));
						Q_memcpy(&hostcache[i], &temp, sizeof(hostcache_t));
					}
		}
		slist_sorted = true;
	}

	p = Draw_CachePic ("gfx/p_multi.lmp");
	M_DrawPic ( (320-p->width)/2, 4, p);
	for (n = 0; n < hostCacheCount; n++)
	{
		if (hostcache[n].maxusers)
			sprintf(string, "%-15.15s %-15.15s %2u/%2u\n", hostcache[n].name, hostcache[n].map, hostcache[n].users, hostcache[n].maxusers);
		else
			sprintf(string, "%-15.15s %-15.15s\n", hostcache[n].name, hostcache[n].map);
		M_Print (16, 32 + 8*n, string);
	}
	M_DrawCharacter (0, 32 + slist_cursor*8, 12+((int)(realtime*4)&1));

	if (*m_return_reason)
		M_PrintWhite (16, 148, m_return_reason);
}


void M_ServerList_Key (int k)
{
	switch (k)
	{
	case K_ESCAPE:
		M_Menu_LanConfig_f ();
		break;

	case K_SPACE:
		M_Menu_Search_f ();
		break;

	case K_UPARROW:
	case K_LEFTARROW:
		S_LocalSound ("misc/menu1.wav");
		slist_cursor--;
		if (slist_cursor < 0)
			slist_cursor = hostCacheCount - 1;
		break;

	case K_DOWNARROW:
	case K_RIGHTARROW:
		S_LocalSound ("misc/menu1.wav");
		slist_cursor++;
		if (slist_cursor >= hostCacheCount)
			slist_cursor = 0;
		break;

	case K_ENTER:
		S_LocalSound ("misc/menu2.wav");
		m_return_state = m_state;
		m_return_onerror = true;
		slist_sorted = false;
		key_dest = key_game;
		m_state = m_none;
		Cbuf_AddText ( va ("connect \"%s\"\n", hostcache[slist_cursor].cname) );
		break;

	default:
		break;
	}

}

//=============================================================================
/* Menu Subsystem */


void M_Init (void)
{
	Cmd_AddCommand ("togglemenu", M_ToggleMenu_f);
	Cmd_AddCommand ("toggleenhanced", M_ToggleEnhanced_f);

#ifdef GLQUAKE
	Cmd_AddCommand ("menu_first", M_First_f);
	Cmd_AddCommand ("menu_campaign", M_Menu_Quake2_f);
#endif
	Cmd_AddCommand ("menu_main", M_Menu_Main_f);
	Cmd_AddCommand ("menu_singleplayer", M_Menu_SinglePlayer_f);
	Cmd_AddCommand ("menu_load", M_Menu_Load_f);
	Cmd_AddCommand ("menu_save", M_Menu_Save_f);
	Cmd_AddCommand ("menu_multiplayer", M_Menu_MultiPlayer_f);
	Cmd_AddCommand ("menu_newgame", M_Menu_GameOptions_f);
	Cmd_AddCommand ("menu_botmatch", M_Menu_BotMatch_f);
	Cmd_AddCommand ("menu_training", M_Menu_Training_f);
	Cmd_AddCommand ("menu_setup", M_Menu_Setup_f);
	Cmd_AddCommand ("menu_options", M_Menu_Options_f);
	Cmd_AddCommand ("menu_enhanced", M_Menu_Enhanced_f);
	Cmd_AddCommand ("menu_keys", M_Menu_Keys_f);
	Cmd_AddCommand ("menu_video", M_Menu_Video_f);
	Cmd_AddCommand ("help", M_Menu_Help_f);
	Cmd_AddCommand ("menu_quit", M_Menu_Quit_f);
}


void M_Draw (void)
{
	if (m_state == m_none || key_dest != key_menu)
		return;

	if (!m_recursiveDraw)
	{
		scr_copyeverything = 1;

		if (scr_con_current)
		{
			Draw_ConsoleBackground (vid.height);
			VID_UnlockBuffer ();
			S_ExtraUpdate ();
			VID_LockBuffer ();
		}
		else
			Draw_FadeScreen ();

		scr_fullupdate = 0;
	}
	else
	{
		m_recursiveDraw = false;
	}

	switch (m_state)
	{
	case m_none:
		break;

	case m_main:
		M_Main_Draw ();
		break;

	case m_quake2:
#ifdef GLQUAKE
		M_Quake2_Draw ();
#endif
		break;

	case m_singleplayer:
		M_SinglePlayer_Draw ();
		break;

	case m_load:
		M_Load_Draw ();
		break;

	case m_save:
		M_Save_Draw ();
		break;

	case m_multiplayer:
		M_MultiPlayer_Draw ();
		break;

	case m_setup:
		M_Setup_Draw ();
		break;

	case m_net:
		M_Net_Draw ();
		break;

	case m_options:
		M_Options_Draw ();
		break;

	case m_enhanced:
		M_Enhanced_Draw ();
		break;

	case m_controller:
		M_Controller_Draw ();
		break;

	case m_keys:
		M_Keys_Draw ();
		break;

	case m_video:
		M_Video_Draw ();
		break;

	case m_help:
		M_Help_Draw ();
		break;

	case m_quit:
		M_Quit_Draw ();
		break;

	case m_serialconfig:
		M_SerialConfig_Draw ();
		break;

	case m_modemconfig:
		M_ModemConfig_Draw ();
		break;

	case m_lanconfig:
		M_LanConfig_Draw ();
		break;

	case m_gameoptions:
		M_GameOptions_Draw ();
		break;

	case m_training:
		M_Training_Draw ();
		break;

	case m_search:
		M_Search_Draw ();
		break;

	case m_slist:
		M_ServerList_Draw ();
		break;
	}

	if (m_entersound)
	{
		S_LocalSound ("misc/menu2.wav");
		m_entersound = false;
	}

	VID_UnlockBuffer ();
	S_ExtraUpdate ();
	VID_LockBuffer ();
}


static int M_ControllerMenuKey (int key)
{
	if (M_BindingCapture ())
		return key;

	switch (key)
	{
	case K_JOY1:	return m_state == m_quit ? 'y' : K_ENTER;
	case K_JOY2:
	case K_AUX8:	return K_ESCAPE;
	case K_AUX29:	return K_UPARROW;
	case K_AUX30:	return K_RIGHTARROW;
	case K_AUX31:	return K_DOWNARROW;
	case K_AUX32:	return K_LEFTARROW;
	}
	return key;
}

void M_Keydown (int key, qboolean controller)
{
	if (controller)
		key = M_ControllerMenuKey (key);

	switch (m_state)
	{
	case m_none:
		return;

	case m_main:
		M_Main_Key (key);
		return;

	case m_quake2:
#ifdef GLQUAKE
		M_Quake2_Key (key);
#endif
		return;

	case m_singleplayer:
		M_SinglePlayer_Key (key);
		return;

	case m_load:
		M_Load_Key (key);
		return;

	case m_save:
		M_Save_Key (key);
		return;

	case m_multiplayer:
		M_MultiPlayer_Key (key);
		return;

	case m_setup:
		M_Setup_Key (key);
		return;

	case m_net:
		M_Net_Key (key);
		return;

	case m_options:
		M_Options_Key (key, controller);
		return;

	case m_enhanced:
		M_Enhanced_Key (key);
		return;

	case m_controller:
		M_Controller_Key (key);
		return;

	case m_keys:
		M_Keys_Key (key, controller);
		return;

	case m_video:
		M_Video_Key (key);
		return;

	case m_help:
		M_Help_Key (key);
		return;

	case m_quit:
		M_Quit_Key (key);
		return;

	case m_serialconfig:
		M_SerialConfig_Key (key);
		return;

	case m_modemconfig:
		M_ModemConfig_Key (key);
		return;

	case m_lanconfig:
		M_LanConfig_Key (key);
		return;

	case m_gameoptions:
		M_GameOptions_Key (key);
		return;

	case m_training:
		M_Training_Key (key);
		return;

	case m_search:
		M_Search_Key (key);
		break;

	case m_slist:
		M_ServerList_Key (key);
		return;
	}
}


void M_ConfigureNetSubsystem(void)
{
// enable/disable net systems to match desired config

	Cbuf_AddText ("stopdemo\n");
	if (SerialConfig || DirectConfig)
	{
		Cbuf_AddText ("com1 enable\n");
	}

	if (IPXConfig || TCPIPConfig)
		net_hostport = lanConfig_port;
}

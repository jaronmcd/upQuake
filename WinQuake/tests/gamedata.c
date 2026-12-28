// Reads installations for tests/gamedata.py.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../gamedata.h"

static void Print (const char *name, void *data)
{
	printf ("%s=%s\n", name, data ? (char *)data : "-");
	free (data);
}

static void Listed (const char *name, void *context)
{
	(void)context;
	printf ("listed %s\n", name);
}

int main (int argc, char **argv)
{
	int		i, length;
	char	root[GAMEDATA_PATH];

	if (argc >= 5 && !strcmp (argv[1], "files"))		// files <game> <root> <folder> <name>...
	{
		gamedata_t	*data = GameData_Mount (Game_Named (argv[2]), argv[3], strcmp (argv[4], "-") ? argv[4] : NULL);

		if (!data)
			return puts ("none"), 0;
		for (i=5 ; i<argc ; i++)
			Print (argv[i], GameData_Load (data, argv[i], &length));
		GameData_List (data, "maps/", ".bsp", Listed, NULL);
		GameData_Unmount (data);
	}
	else if (argc >= 4 && !strcmp (argv[1], "search"))	// search <game> <near>
	{
		printf ("%s\n", GameData_Search (Game_Named (argv[2]), argv[3], root, sizeof(root)) ? root : "none");
		GameData_Folders (Game_Named (argv[2]), root, Listed, NULL);
	}
	else if (argc >= 5 && !strcmp (argv[1], "maps"))	// maps <q2 root> <q3 root> <map>...: one after the other, as a game goes through them
	{
		MapSource_SetRoot (GAME_QUAKE2, argv[2]);
		MapSource_SetRoot (GAME_QUAKE3, argv[3]);
		for (i=4 ; i<argc ; i++)
		{
			const unsigned char *palette;

			Print (argv[i], MapSource_LoadMap (argv[i], &length));
			printf ("begin %d\n", MapSource_Begin (argv[i]));
			Print ("shared.txt", MapSource_Load ("shared.txt", &length));
			palette = MapSource_Palette ();
			printf ("palette %d\n", palette ? palette[767] : -1);
		}
		MapSource_End ();
		Print ("shared.txt", MapSource_Load ("shared.txt", &length));
	}
	else
		return 1;
	return 0;
}

// Works the launcher without a window, for tests/launcher.py: each word is a
// key, "drop:<folder>", "type:<text>", "click:<row>" or "shot:<bmp>".
#include <stdio.h>
#include <string.h>
#define SDL_MAIN_HANDLED
#include "../launcher.h"

int main (int argc, char **argv)
{
	static const struct { const char *name; SDL_Keycode key; } keys[] =
	{
		{"up", SDLK_UP}, {"down", SDLK_DOWN}, {"left", SDLK_LEFT}, {"right", SDLK_RIGHT}, {"enter", SDLK_RETURN},
		{"esc", SDLK_ESCAPE}, {"end", SDLK_END}, {"home", SDLK_HOME}, {"pgdn", SDLK_PAGEDOWN}, {"back", SDLK_BACKSPACE},
	};
	launchchoice_t	choice;
	launchstate_t	state = LAUNCHER_OPEN;
	SDL_Surface		*picture = SDL_CreateRGBSurface (0, LAUNCHER_WIDTH, LAUNCHER_HEIGHT, 32, 0xff0000, 0xff00, 0xff, 0);
	SDL_Event		e;
	int				i, k;

	if (argc < 3 || !picture)
		return 2;
	Launcher_Open (argv[1], argv[2], NULL);
	Launcher_Draw (picture);
	for (i=3 ; i<argc && state == LAUNCHER_OPEN ; i++)
	{
		memset (&e, 0, sizeof(e));
		if (!strncmp (argv[i], "shot:", 5))
		{
			Launcher_Draw (picture);
			SDL_SaveBMP (picture, argv[i] + 5);
			continue;
		}
		if (!strncmp (argv[i], "drop:", 5))
		{
			e.type = SDL_DROPFILE;
			e.drop.file = argv[i] + 5;
		}
		else if (!strncmp (argv[i], "type:", 5))
		{
			e.type = SDL_TEXTINPUT;
			snprintf (e.text.text, sizeof(e.text.text), "%s", argv[i] + 5);
		}
		else if (!strncmp (argv[i], "click:", 6))
		{
			e.type = SDL_MOUSEBUTTONDOWN;
			e.button.button = SDL_BUTTON_LEFT;
			e.button.y = 62 + 14 * (argv[i][6] - '0') + 5;
		}
		else
		{
			e.type = SDL_KEYDOWN;
			e.key.keysym.sym = argv[i][0];
			for (k=0 ; k<(int)(sizeof(keys) / sizeof(keys[0])) ; k++)
				if (!strcmp (argv[i], keys[k].name))
					e.key.keysym.sym = keys[k].key;
		}
		state = Launcher_Event (&e, &choice);
		Launcher_Draw (picture);
	}
	Launcher_Close ();
	SDL_FreeSurface (picture);
	if (state == LAUNCHER_START)
		printf ("start %s|%s|%s|%s\n", Game_Key (choice.game), choice.root, choice.folder, choice.map);
	else
		puts (state == LAUNCHER_QUIT ? "quit" : "open");
	return 0;
}

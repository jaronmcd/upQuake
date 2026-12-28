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
q3keys.c -- SDL's keys and buttons by Quake III's numbers

Apart from q3native.c, since keys.h has the same names for other numbers.
*/

#include <SDL.h>

#include "thirdparty/quake3/ui/keycodes.h"
#include "q3native.h"

int Q3N_Key (int scancode, int sym)
{
	// the console key is the one left of 1, whatever the layout calls it
	if (scancode == SDL_SCANCODE_GRAVE)
		return '`';
	if (sym >= SDLK_F1 && sym <= SDLK_F12)
		return K_F1 + (sym - SDLK_F1);
	switch (sym)
	{
	case SDLK_TAB:			return K_TAB;
	case SDLK_RETURN:		return K_ENTER;
	case SDLK_ESCAPE:		return K_ESCAPE;
	case SDLK_SPACE:		return K_SPACE;
	case SDLK_BACKSPACE:	return K_BACKSPACE;
	case SDLK_CAPSLOCK:		return K_CAPSLOCK;
	case SDLK_PAUSE:		return K_PAUSE;
	case SDLK_UP:			return K_UPARROW;
	case SDLK_DOWN:			return K_DOWNARROW;
	case SDLK_LEFT:			return K_LEFTARROW;
	case SDLK_RIGHT:		return K_RIGHTARROW;
	case SDLK_LALT:
	case SDLK_RALT:			return K_ALT;
	case SDLK_LCTRL:
	case SDLK_RCTRL:		return K_CTRL;
	case SDLK_LSHIFT:
	case SDLK_RSHIFT:		return K_SHIFT;
	case SDLK_LGUI:
	case SDLK_RGUI:			return K_COMMAND;
	case SDLK_INSERT:		return K_INS;
	case SDLK_DELETE:		return K_DEL;
	case SDLK_PAGEDOWN:		return K_PGDN;
	case SDLK_PAGEUP:		return K_PGUP;
	case SDLK_HOME:			return K_HOME;
	case SDLK_END:			return K_END;
	case SDLK_KP_0:			return K_KP_INS;
	case SDLK_KP_1:			return K_KP_END;
	case SDLK_KP_2:			return K_KP_DOWNARROW;
	case SDLK_KP_3:			return K_KP_PGDN;
	case SDLK_KP_4:			return K_KP_LEFTARROW;
	case SDLK_KP_5:			return K_KP_5;
	case SDLK_KP_6:			return K_KP_RIGHTARROW;
	case SDLK_KP_7:			return K_KP_HOME;
	case SDLK_KP_8:			return K_KP_UPARROW;
	case SDLK_KP_9:			return K_KP_PGUP;
	case SDLK_KP_PERIOD:	return K_KP_DEL;
	case SDLK_KP_ENTER:		return K_KP_ENTER;
	case SDLK_KP_DIVIDE:	return K_KP_SLASH;
	case SDLK_KP_MINUS:		return K_KP_MINUS;
	case SDLK_KP_PLUS:		return K_KP_PLUS;
	case SDLK_KP_MULTIPLY:	return K_KP_STAR;
	case SDLK_KP_EQUALS:	return K_KP_EQUALS;
	case SDLK_NUMLOCKCLEAR:	return K_KP_NUMLOCK;
	}
	return sym > 32 && sym < 127 ? sym : 0;
}

int Q3N_MouseButton (int button)
{
	switch (button)
	{
	case SDL_BUTTON_LEFT:	return K_MOUSE1;
	case SDL_BUTTON_RIGHT:	return K_MOUSE2;
	case SDL_BUTTON_MIDDLE:	return K_MOUSE3;
	case SDL_BUTTON_X1:		return K_MOUSE4;
	case SDL_BUTTON_X2:		return K_MOUSE5;
	}
	return 0;
}

int Q3N_Wheel (int up)
{
	return up ? K_MWHEELUP : K_MWHEELDOWN;
}

// A to K_JOY1 and on as Quake has them, but Start opens the menu and the
// d-pad moves in it; after the buttons come the triggers
int Q3N_PadButton (int button)
{
	switch (button)
	{
	case SDL_CONTROLLER_BUTTON_A:				return K_JOY1;
	case SDL_CONTROLLER_BUTTON_B:				return K_JOY2;
	case SDL_CONTROLLER_BUTTON_X:				return K_JOY3;
	case SDL_CONTROLLER_BUTTON_Y:				return K_JOY4;
	case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:	return K_JOY5;
	case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:	return K_JOY6;
	case SDL_CONTROLLER_BUTTON_BACK:			return K_JOY7;
	case SDL_CONTROLLER_BUTTON_START:			return K_ESCAPE;
	case SDL_CONTROLLER_BUTTON_LEFTSTICK:		return K_JOY9;
	case SDL_CONTROLLER_BUTTON_RIGHTSTICK:		return K_JOY10;
	case SDL_CONTROLLER_BUTTON_DPAD_UP:			return K_UPARROW;
	case SDL_CONTROLLER_BUTTON_DPAD_DOWN:		return K_DOWNARROW;
	case SDL_CONTROLLER_BUTTON_DPAD_LEFT:		return K_LEFTARROW;
	case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:		return K_RIGHTARROW;
	case SDL_CONTROLLER_BUTTON_MAX:				return K_JOY11;
	case SDL_CONTROLLER_BUTTON_MAX + 1:			return K_JOY12;
	}
	return 0;
}

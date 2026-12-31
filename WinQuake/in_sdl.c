/*
Copyright (C) 1996-1997 Id Software, Inc.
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
// in_sdl.c -- SDL2 keyboard, mouse and joystick input, shared by the
// software and OpenGL video drivers (each of which provides sdl_window)

#include <SDL.h>

#include "quakedef.h"

extern SDL_Window	*sdl_window;

cvar_t	_windowed_mouse = {"_windowed_mouse", "1", true};	// kept for configs; the mouse is always captured in play
cvar_t	m_filter = {"m_filter", "0", true};
cvar_t	freelook = {"freelook", "1", true};		// mouse look without +mlook

static qboolean	mouse_avail;
static qboolean	mouse_grabbed;
static qboolean	window_focus_known;
static qboolean	window_focused;
static qboolean	keypad5_down;
static float	mouse_x, mouse_y;
static float	old_mouse_x, old_mouse_y;

/*
=============================================================================

JOYSTICK

On a mapped SDL gamepad, the left stick moves and the right stick looks.
"joystick 0" disables the pad. "joytwinstick 0" restores the original
walk-and-turn stick, and "joyadvanced 1" selects the joyadvaxis mappings
with "joyadvancedupdate".
The six axes are as Windows reports such a pad: X and Y the left stick,
down positive; R and U the right stick's Y and X; Z the two triggers, the
left one positive.  V is unused.

Its buttons are keys to bind: the first four JOY1 to JOY4 (A, B, X, Y) and
the rest AUX by their number (AUX5 and AUX6 the shoulders, AUX7 and AUX8
back and start, AUX9 and AUX10 the sticks pressed in), the d-pad as the hat's
AUX29 to AUX32 (up, right, down, left), and the triggers, which aren't
buttons there, AUX11 and AUX12.  A pad plugged in while playing is taken
up; the first one found is used.

=============================================================================
*/

#define	JOY_ABSOLUTE_AXIS	0x00000000		// control like a joystick
#define	JOY_RELATIVE_AXIS	0x00000010		// legacy relative look/turn setting
#define	JOY_RELATIVE_RATE	180.0f			// degrees per second at full deflection
#define	JOY_MAX_AXES		6				// X, Y, Z, R, U, V
#define	JOY_AXIS_X			0
#define	JOY_AXIS_Y			1
#define	JOY_AXIS_Z			2
#define	JOY_AXIS_R			3
#define	JOY_AXIS_U			4
#define	JOY_AXIS_V			5

enum _ControlList
{
	AxisNada = 0, AxisForward, AxisLook, AxisSide, AxisTurn
};

#define	JOY_TRIGGER_DOWN	(30 * 32767 / 255)	// a trigger pressed as a button, as XInput has it
#define	JOY_START_HOLD		500			// milliseconds

cvar_t	in_joystick = {"joystick", "1", true};
cvar_t	joy_twinstick = {"joytwinstick", "1", true};
cvar_t	joy_name = {"joyname", "joystick"};
cvar_t	joy_advanced = {"joyadvanced", "0", true};
cvar_t	joy_advaxisx = {"joyadvaxisx", "0", true};
cvar_t	joy_advaxisy = {"joyadvaxisy", "0", true};
cvar_t	joy_advaxisz = {"joyadvaxisz", "0", true};
cvar_t	joy_advaxisr = {"joyadvaxisr", "0", true};
cvar_t	joy_advaxisu = {"joyadvaxisu", "0", true};
cvar_t	joy_advaxisv = {"joyadvaxisv", "0", true};
cvar_t	joy_forwardthreshold = {"joyforwardthreshold", "0.15", true};
cvar_t	joy_sidethreshold = {"joysidethreshold", "0.15", true};
cvar_t	joy_pitchthreshold = {"joypitchthreshold", "0.15", true};
cvar_t	joy_yawthreshold = {"joyyawthreshold", "0.15", true};
cvar_t	joy_forwardsensitivity = {"joyforwardsensitivity", "-1.0", true};
cvar_t	joy_sidesensitivity = {"joysidesensitivity", "-1.0", true};
cvar_t	joy_pitchsensitivity = {"joypitchsensitivity", "1.0", true};
cvar_t	joy_yawsensitivity = {"joyyawsensitivity", "-1.0", true};
cvar_t	joy_lookcurve = {"joylookcurve", "0.35", true};

static qboolean				joy_avail;			// SDL's game controllers started
static qboolean				joy_advancedinit;
static qboolean				joy_hasaxis;
static SDL_GameController	*joy_pad;
static SDL_JoystickID		joy_padid = -1;
static int					joy_axismap[JOY_MAX_AXES];
static int					joy_controlmap[JOY_MAX_AXES];
static int					joy_keydown[SDL_CONTROLLER_BUTTON_MAX + 2];	// the keys its buttons and triggers hold down
static qboolean				joy_triggerdown[2];	// threshold state, even when input is disabled
static qboolean				joy_startpending;
static Uint32				joy_starttime;

static int IN_PadButtonKey (int button)
{
	switch (button)
	{
	case SDL_CONTROLLER_BUTTON_A:				return K_JOY1;
	case SDL_CONTROLLER_BUTTON_B:				return K_JOY2;
	case SDL_CONTROLLER_BUTTON_X:				return K_JOY3;
	case SDL_CONTROLLER_BUTTON_Y:				return K_JOY4;
	case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:	return K_AUX5;
	case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER:	return K_AUX6;
	case SDL_CONTROLLER_BUTTON_BACK:			return K_AUX7;
	case SDL_CONTROLLER_BUTTON_LEFTSTICK:		return K_AUX9;
	case SDL_CONTROLLER_BUTTON_RIGHTSTICK:		return K_AUX10;
	case SDL_CONTROLLER_BUTTON_DPAD_UP:			return K_AUX29;
	case SDL_CONTROLLER_BUTTON_DPAD_RIGHT:		return K_AUX30;
	case SDL_CONTROLLER_BUTTON_DPAD_DOWN:		return K_AUX31;
	case SDL_CONTROLLER_BUTTON_DPAD_LEFT:		return K_AUX32;
	}
	return 0;
}

// a button or trigger (SDL_CONTROLLER_BUTTON_MAX and one after) changed
static void IN_PadKey (int slot, int key, qboolean down)
{
	if (!key || (joy_keydown[slot] != 0) == down
		|| (down && (!in_joystick.value || !window_focused)))
		return;
	joy_keydown[slot] = down ? key : 0;
	if (key != K_AUX30 || !keypad5_down)
		Key_ControllerEvent (key, down);
}

static void IN_PadMenuEscape (void)
{
	IN_PadKey (SDL_CONTROLLER_BUTTON_START, K_ESCAPE, true);
	IN_PadKey (SDL_CONTROLLER_BUTTON_START, K_ESCAPE, false);
}

// A held gameplay binding needs the real press and release. Back + Start
// provides Escape in that case. Instant bindings can use tap and hold.
static void IN_PadStart (qboolean down, Uint32 time)
{
	int slot = SDL_CONTROLLER_BUTTON_START;
	int back = SDL_CONTROLLER_BUTTON_BACK;
	const char *binding = keybindings[K_AUX8];

	if (down)
	{
		if (!in_joystick.value || !window_focused)
			return;
		if (key_dest == key_game && binding && binding[0] == '+')
		{
			if (joy_keydown[back])
			{
				IN_PadKey (back, K_AUX7, false);
				IN_PadMenuEscape ();
			}
			else
				IN_PadKey (slot, K_AUX8, true);
			return;
		}
		joy_startpending = true;
		joy_starttime = time;
		return;
	}
	if (joy_startpending)
	{
		joy_startpending = false;
		IN_PadKey (slot, time - joy_starttime >= JOY_START_HOLD ? K_ESCAPE : K_AUX8, true);
	}
	IN_PadKey (slot, joy_keydown[slot], false);
}

// Keypad 5 and D-pad right share a binding and hold it independently.
static void IN_Keypad5 (qboolean down)
{
	if (keypad5_down == down)
		return;
	keypad5_down = down;
	if (!joy_keydown[SDL_CONTROLLER_BUTTON_DPAD_RIGHT])
		Key_Event (K_AUX30, down);
}

static void IN_PadTrigger (int trigger, Sint16 value)
{
	qboolean down = value > JOY_TRIGGER_DOWN;

	if (joy_triggerdown[trigger] == down)
		return;
	joy_triggerdown[trigger] = down;
	IN_PadKey (SDL_CONTROLLER_BUTTON_MAX + trigger, K_AUX11 + trigger, down);
}

static void IN_PadRelease (void)
{
	int		i;

	joy_startpending = false;
	for (i=0 ; i<SDL_CONTROLLER_BUTTON_MAX + 2 ; i++)
		if (joy_keydown[i])
			IN_PadKey (i, joy_keydown[i], false);
}

// the first pad SDL can use, if none is open
static void IN_OpenPad (void)
{
	int		i;

	if (!joy_avail || joy_pad)
		return;
	for (i=0 ; i<SDL_NumJoysticks () ; i++)
	{
		if (!SDL_IsGameController (i) || !(joy_pad = SDL_GameControllerOpen (i)))
			continue;
		joy_padid = SDL_JoystickInstanceID (SDL_GameControllerGetJoystick (joy_pad));
		joy_triggerdown[0] = SDL_GameControllerGetAxis (joy_pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > JOY_TRIGGER_DOWN;
		joy_triggerdown[1] = SDL_GameControllerGetAxis (joy_pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > JOY_TRIGGER_DOWN;
		Con_Printf ("joystick detected: %s\n", SDL_GameControllerName (joy_pad) ? SDL_GameControllerName (joy_pad) : "gamepad");
		return;
	}
}

static void IN_ClosePad (void)
{
	if (!joy_pad)
		return;
	IN_PadRelease ();
	SDL_GameControllerClose (joy_pad);
	joy_pad = NULL;
	joy_padid = -1;
}

/*
===========
Joy_AdvancedUpdate_f

Each axis's control: without joyadvanced X turns and Y walks; with it, the
joyadvaxis cvars say (1 forward, 2 look, 3 side, 4 turn). For look and turn,
the legacy +16 flag uses a rate of 180 degrees per second at full deflection.
===========
*/
void Joy_AdvancedUpdate_f (void)
{
	cvar_t	*advaxis[JOY_MAX_AXES] = {&joy_advaxisx, &joy_advaxisy, &joy_advaxisz, &joy_advaxisr, &joy_advaxisu, &joy_advaxisv};
	int		i, v;

	joy_advancedinit = true;
	joy_hasaxis = false;
	for (i=0 ; i<JOY_MAX_AXES ; i++)
	{
		joy_axismap[i] = AxisNada;
		joy_controlmap[i] = JOY_ABSOLUTE_AXIS;
	}

	if (joy_advanced.value == 0.0)
	{
		// 2 axes only with joystick control
		joy_axismap[JOY_AXIS_X] = AxisTurn;
		joy_axismap[JOY_AXIS_Y] = AxisForward;
		return;
	}

	if (Q_strcmp (joy_name.string, "joystick") != 0)
		Con_Printf ("\n%s configured\n\n", joy_name.string);		// an advanced controller
	for (i=0 ; i<JOY_MAX_AXES ; i++)
	{
		v = (int)advaxis[i]->value;
		joy_axismap[i] = v & 0x0000000f;
		joy_controlmap[i] = v & JOY_RELATIVE_AXIS;
		if (i != JOY_AXIS_V && joy_axismap[i] >= AxisForward && joy_axismap[i] <= AxisTurn)
			joy_hasaxis = true;
	}
}

// an axis from -1 to 1, as Windows numbers them
static float IN_PadAxis (int axis)
{
	switch (axis)
	{
	case JOY_AXIS_X:	return SDL_GameControllerGetAxis (joy_pad, SDL_CONTROLLER_AXIS_LEFTX) / 32768.0f;
	case JOY_AXIS_Y:	return SDL_GameControllerGetAxis (joy_pad, SDL_CONTROLLER_AXIS_LEFTY) / 32768.0f;
	case JOY_AXIS_Z:	return (SDL_GameControllerGetAxis (joy_pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT)
							- SDL_GameControllerGetAxis (joy_pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) / 32768.0f;
	case JOY_AXIS_R:	return SDL_GameControllerGetAxis (joy_pad, SDL_CONTROLLER_AXIS_RIGHTY) / 32768.0f;
	case JOY_AXIS_U:	return SDL_GameControllerGetAxis (joy_pad, SDL_CONTROLLER_AXIS_RIGHTX) / 32768.0f;
	}
	return 0;
}

// Scale from the edge of the dead zone to full deflection.
static float IN_StickAxis (int axis, float threshold)
{
	float	value = IN_PadAxis (axis);
	float	magnitude = fabsf (value);

	threshold = fminf (1, fmaxf (0, threshold));
	if (magnitude <= threshold)
		return 0;
	return copysignf ((magnitude - threshold) / (1 - threshold), value);
}

static void IN_LookStick (float *yaw, float *pitch)
{
	float x = IN_PadAxis (JOY_AXIS_U);
	float y = IN_PadAxis (JOY_AXIS_R);
	float length = sqrtf (x*x + y*y);
	float strength = fminf (1, length);
	float yawzone = fminf (1, fmaxf (0, joy_yawthreshold.value));
	float pitchzone = fminf (1, fmaxf (0, joy_pitchthreshold.value));
	float curve = fminf (1, fmaxf (0, joy_lookcurve.value));
	float deadzone, scale;

	*yaw = *pitch = 0;
	if (length == 0)
		return;

	// Preserve the yaw and pitch thresholds on their axes and blend them between.
	deadzone = sqrtf (x*x*yawzone*yawzone + y*y*pitchzone*pitchzone) / length;
	if (strength <= deadzone)
		return;
	strength = (strength - deadzone) / (1 - deadzone);
	scale = strength * (1 - curve + curve * strength) / length;
	*yaw = x * scale * joy_yawsensitivity.value;
	*pitch = y * scale * joy_pitchsensitivity.value;
}

static void IN_TwinStickMove (usercmd_t *cmd, float speed, float aspeed)
{
	float yaw, pitch;

	IN_LookStick (&yaw, &pitch);
	cmd->forwardmove += IN_StickAxis (JOY_AXIS_Y, joy_forwardthreshold.value) * joy_forwardsensitivity.value * speed * cl_forwardspeed.value;
	cmd->sidemove -= IN_StickAxis (JOY_AXIS_X, joy_sidethreshold.value) * joy_sidesensitivity.value * speed * cl_sidespeed.value;
	cl.viewangles[YAW] += yaw * aspeed * cl_yawspeed.value;
	cl.viewangles[PITCH] += pitch * aspeed * cl_pitchspeed.value;
	if (pitch || !lookspring.value)
		V_StopPitchDrift ();
}

static void IN_LegacyJoyMove (usercmd_t *cmd, float speed, float aspeed)
{
	float	fAxisValue;
	int		i;

	for (i=0 ; i<JOY_MAX_AXES ; i++)
	{
		fAxisValue = IN_PadAxis (i);

		switch (joy_axismap[i])
		{
		case AxisForward:
			if ((joy_advanced.value == 0.0) && (in_mlook.state & 1))
			{
				// user wants forward control to become look control
				if (fabs(fAxisValue) > joy_pitchthreshold.value)
				{
					// if mouse invert is on, invert the joystick pitch value
					// only absolute control support here (joy_advanced is false)
					if (m_pitch.value < 0.0)
						cl.viewangles[PITCH] -= (fAxisValue * joy_pitchsensitivity.value) * aspeed * cl_pitchspeed.value;
					else
						cl.viewangles[PITCH] += (fAxisValue * joy_pitchsensitivity.value) * aspeed * cl_pitchspeed.value;
					V_StopPitchDrift ();
				}
				else if (lookspring.value == 0.0)
					V_StopPitchDrift ();		// no pitch movement: no return to centre unless asked
			}
			else
			{
				// user wants forward control to be forward control
				if (fabs(fAxisValue) > joy_forwardthreshold.value)
					cmd->forwardmove += (fAxisValue * joy_forwardsensitivity.value) * speed * cl_forwardspeed.value;
			}
			break;

		case AxisSide:
			if (fabs(fAxisValue) > joy_sidethreshold.value)
				cmd->sidemove += (fAxisValue * joy_sidesensitivity.value) * speed * cl_sidespeed.value;
			break;

		case AxisTurn:
			if ((in_strafe.state & 1) || (lookstrafe.value && IN_MouseLook ()))
			{
				// user wants turn control to become side control
				if (fabs(fAxisValue) > joy_sidethreshold.value)
					cmd->sidemove -= (fAxisValue * joy_sidesensitivity.value) * speed * cl_sidespeed.value;
			}
			else
			{
				// user wants turn control to be turn control
				if (fabs(fAxisValue) > joy_yawthreshold.value)
				{
					float rate = joy_controlmap[i] == JOY_RELATIVE_AXIS ? JOY_RELATIVE_RATE : cl_yawspeed.value;

					cl.viewangles[YAW] += fAxisValue * joy_yawsensitivity.value * aspeed * rate;
				}
			}
			break;

		case AxisLook:
			if (IN_MouseLook ())
			{
				if (fabs(fAxisValue) > joy_pitchthreshold.value)
				{
					float rate = joy_controlmap[i] == JOY_RELATIVE_AXIS ? JOY_RELATIVE_RATE : cl_pitchspeed.value;

					cl.viewangles[PITCH] += fAxisValue * joy_pitchsensitivity.value * aspeed * rate;
					V_StopPitchDrift ();
				}
				else if (lookspring.value == 0.0)
					V_StopPitchDrift ();
			}
			break;

		default:
			break;
		}
	}
}

static void IN_JoyMove (usercmd_t *cmd)
{
	float	speed, aspeed;

	if (!joy_pad || !in_joystick.value || !window_focused || key_dest != key_game)
		return;

	// Read the archived axis mappings after startup has executed the config.
	if (!joy_advancedinit)
		Joy_AdvancedUpdate_f ();
	speed = (in_speed.state & 1) ? cl_movespeedkey.value : 1;
	aspeed = speed * host_frametime;
	if (joy_advanced.value ? !joy_hasaxis : joy_twinstick.value)
		IN_TwinStickMove (cmd, speed, aspeed);
	else
		IN_LegacyJoyMove (cmd, speed, aspeed);

	// bounds check pitch
	if (cl.viewangles[PITCH] > 80.0)
		cl.viewangles[PITCH] = 80.0;
	if (cl.viewangles[PITCH] < -70.0)
		cl.viewangles[PITCH] = -70.0;
}

static int IN_TranslateKey (SDL_Keysym *keysym)
{
	SDL_Keycode	sym = keysym->sym;

	// the console key is the one left of 1, whatever the layout calls it
	if (keysym->scancode == SDL_SCANCODE_GRAVE)
		return '`';

	switch (sym)
	{
	case SDLK_TAB:			return K_TAB;
	case SDLK_RETURN:
	case SDLK_KP_ENTER:		return K_ENTER;
	case SDLK_ESCAPE:		return K_ESCAPE;
	case SDLK_SPACE:		return K_SPACE;
	case SDLK_BACKSPACE:	return K_BACKSPACE;

	case SDLK_UP:
	case SDLK_KP_8:			return K_UPARROW;
	case SDLK_DOWN:
	case SDLK_KP_2:			return K_DOWNARROW;
	case SDLK_LEFT:
	case SDLK_KP_4:			return K_LEFTARROW;
	case SDLK_RIGHT:
	case SDLK_KP_6:			return K_RIGHTARROW;

	case SDLK_LALT:
	case SDLK_RALT:			return K_ALT;
	case SDLK_LCTRL:
	case SDLK_RCTRL:		return K_CTRL;
	case SDLK_LSHIFT:
	case SDLK_RSHIFT:		return K_SHIFT;

	case SDLK_F1:			return K_F1;
	case SDLK_F2:			return K_F2;
	case SDLK_F3:			return K_F3;
	case SDLK_F4:			return K_F4;
	case SDLK_F5:			return K_F5;
	case SDLK_F6:			return K_F6;
	case SDLK_F7:			return K_F7;
	case SDLK_F8:			return K_F8;
	case SDLK_F9:			return K_F9;
	case SDLK_F10:			return K_F10;
	case SDLK_F11:			return K_F11;
	case SDLK_F12:			return K_F12;

	case SDLK_INSERT:
	case SDLK_KP_0:			return K_INS;
	case SDLK_DELETE:
	case SDLK_KP_PERIOD:	return K_DEL;
	case SDLK_PAGEDOWN:
	case SDLK_KP_3:			return K_PGDN;
	case SDLK_PAGEUP:
	case SDLK_KP_9:			return K_PGUP;
	case SDLK_HOME:
	case SDLK_KP_7:			return K_HOME;
	case SDLK_END:
	case SDLK_KP_1:			return K_END;
	case SDLK_KP_5:			return K_AUX30;
	case SDLK_PAUSE:		return K_PAUSE;

	case SDLK_KP_PLUS:		return '+';
	case SDLK_KP_MINUS:		return '-';
	case SDLK_KP_MULTIPLY:	return '*';
	case SDLK_KP_DIVIDE:	return '/';
	}

	if (sym >= 32 && sym < 127)
	{
		if (sym >= 'A' && sym <= 'Z')
			sym += 'a' - 'A';
		return sym;
	}
	return 0;
}

static int IN_TranslateMouseButton (int button)
{
	switch (button)
	{
	case SDL_BUTTON_LEFT:	return K_MOUSE1;
	case SDL_BUTTON_RIGHT:	return K_MOUSE2;
	case SDL_BUTTON_MIDDLE:	return K_MOUSE3;
	case SDL_BUTTON_X1:		return K_AUX1;
	case SDL_BUTTON_X2:		return K_AUX2;
	}
	return 0;
}

/*
================
IN_UpdateGrab

Hold the mouse while playing; let it go in menus, the console, demos,
and when the window loses focus.
================
*/
static void IN_UpdateGrab (void)
{
	qboolean	want;

	// always: configs from other engines often carry
	// _windowed_mouse 0, which would leave a windowed game without mouse look
	want = mouse_avail && window_focused
		&& key_dest == key_game && !cls.demoplayback;

	if (want == mouse_grabbed)
		return;

	SDL_SetRelativeMouseMode (want ? SDL_TRUE : SDL_FALSE);
	mouse_grabbed = want;
	mouse_x = mouse_y = 0;
}

void Sys_SendKeyEvents (void)
{
	SDL_Event	event;
	int			key;

	if (!sdl_window)
		return;
	if (!window_focus_known)
	{
		window_focused = (SDL_GetWindowFlags (sdl_window) & SDL_WINDOW_INPUT_FOCUS) != 0;
		window_focus_known = true;
	}

	while (SDL_PollEvent (&event))
	{
		switch (event.type)
		{
		case SDL_KEYDOWN:
			if (event.key.keysym.sym == SDLK_RETURN && (event.key.keysym.mod & KMOD_ALT))
			{
				if (!event.key.repeat)
					VID_ToggleFullscreen ();
				break;
			}
			// fall through
		case SDL_KEYUP:
			key = IN_TranslateKey (&event.key.keysym);
			if (key == K_AUX30)
				IN_Keypad5 (event.type == SDL_KEYDOWN);
			else if (key)
				Key_Event (key, event.type == SDL_KEYDOWN);
			break;

		case SDL_MOUSEMOTION:
			if (mouse_grabbed)
			{
				mouse_x += event.motion.xrel;
				mouse_y += event.motion.yrel;
			}
			break;

		case SDL_MOUSEBUTTONDOWN:
		case SDL_MOUSEBUTTONUP:
			key = IN_TranslateMouseButton (event.button.button);
			if (key && mouse_avail)
				Key_Event (key, event.type == SDL_MOUSEBUTTONDOWN);
			break;

		case SDL_MOUSEWHEEL:
			if (!mouse_avail || !event.wheel.y)
				break;
			key = event.wheel.y > 0 ? K_MWHEELUP : K_MWHEELDOWN;
			if (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
				key = key == K_MWHEELUP ? K_MWHEELDOWN : K_MWHEELUP;
			Key_Event (key, true);
			Key_Event (key, false);
			break;

		case SDL_CONTROLLERDEVICEADDED:
			IN_OpenPad ();
			break;

		case SDL_CONTROLLERDEVICEREMOVED:
			if (joy_pad && event.cdevice.which == joy_padid)
			{
				IN_ClosePad ();
				Con_Printf ("joystick removed\n");
				IN_OpenPad ();		// another still there
			}
			break;

		case SDL_CONTROLLERBUTTONDOWN:
		case SDL_CONTROLLERBUTTONUP:
			if (joy_pad && event.cbutton.which == joy_padid && event.cbutton.button < SDL_CONTROLLER_BUTTON_MAX)
			{
				if (event.cbutton.button == SDL_CONTROLLER_BUTTON_START)
					IN_PadStart (event.type == SDL_CONTROLLERBUTTONDOWN, event.cbutton.timestamp);
				else if (event.cbutton.button == SDL_CONTROLLER_BUTTON_BACK && event.type == SDL_CONTROLLERBUTTONDOWN
					&& key_dest == key_game && joy_keydown[SDL_CONTROLLER_BUTTON_START] == K_AUX8)
				{
					IN_PadKey (SDL_CONTROLLER_BUTTON_START, K_AUX8, false);
					IN_PadMenuEscape ();
				}
				else
					IN_PadKey (event.cbutton.button, IN_PadButtonKey (event.cbutton.button),
						event.type == SDL_CONTROLLERBUTTONDOWN);
			}
			break;

		case SDL_CONTROLLERAXISMOTION:
			if (!joy_pad || event.caxis.which != joy_padid)
				break;
			if (event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT)
				IN_PadTrigger (0, event.caxis.value);
			else if (event.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)
				IN_PadTrigger (1, event.caxis.value);
			break;

		case SDL_WINDOWEVENT:
			if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
				window_focused = true;
			else if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
			{
				window_focused = false;
				IN_PadRelease ();
				IN_Keypad5 (false);
				Key_ClearStates ();
			}
			break;

		case SDL_QUIT:
			// window closed (or SIGINT/SIGTERM): exit without the
			// "really quit?" menu that the quit command shows
			CL_Disconnect ();
			Host_ShutdownServer (false);
			Sys_Quit ();
			break;
		}
	}

	if (joy_startpending && SDL_GetTicks () - joy_starttime >= JOY_START_HOLD)
	{
		joy_startpending = false;
		IN_PadMenuEscape ();
	}
	IN_UpdateGrab ();
}

/*
===========
Force_CenterView_f

The view levelled at once, whatever the mouse is doing
===========
*/
void Force_CenterView_f (void)
{
	cl.viewangles[PITCH] = 0;
}

qboolean IN_MouseLook (void)
{
	return (in_mlook.state & 1) || freelook.value;
}

/*
===========
IN_GetClipboard

The text on the system's clipboard, cut to fit "size"; empty if none
===========
*/
void IN_GetClipboard (char *out, int size)
{
	char	*text;

	out[0] = 0;
	if (size < 1 || !SDL_HasClipboardText ())
		return;
	text = SDL_GetClipboardText ();
	if (!text)
		return;
	strncpy (out, text, size - 1);
	out[size - 1] = 0;
	SDL_free (text);
}

void IN_Init (void)
{
	Cvar_RegisterVariable (&_windowed_mouse);
	Cvar_RegisterVariable (&m_filter);
	Cvar_RegisterVariable (&freelook);
	Cmd_AddCommand ("force_centerview", Force_CenterView_f);

	mouse_avail = !COM_CheckParm ("-nomouse");
	mouse_x = mouse_y = 0;

	Cvar_RegisterVariable (&in_joystick);
	Cvar_RegisterVariable (&joy_twinstick);
	Cvar_RegisterVariable (&joy_name);
	Cvar_RegisterVariable (&joy_advanced);
	Cvar_RegisterVariable (&joy_advaxisx);
	Cvar_RegisterVariable (&joy_advaxisy);
	Cvar_RegisterVariable (&joy_advaxisz);
	Cvar_RegisterVariable (&joy_advaxisr);
	Cvar_RegisterVariable (&joy_advaxisu);
	Cvar_RegisterVariable (&joy_advaxisv);
	Cvar_RegisterVariable (&joy_forwardthreshold);
	Cvar_RegisterVariable (&joy_sidethreshold);
	Cvar_RegisterVariable (&joy_pitchthreshold);
	Cvar_RegisterVariable (&joy_yawthreshold);
	Cvar_RegisterVariable (&joy_forwardsensitivity);
	Cvar_RegisterVariable (&joy_sidesensitivity);
	Cvar_RegisterVariable (&joy_pitchsensitivity);
	Cvar_RegisterVariable (&joy_yawsensitivity);
	Cvar_RegisterVariable (&joy_lookcurve);
	Cmd_AddCommand ("joyadvancedupdate", Joy_AdvancedUpdate_f);

	// the pads already plugged in arrive as events (IN_OpenPad)
	if (!COM_CheckParm ("-nojoy"))
	{
		if (SDL_InitSubSystem (SDL_INIT_GAMECONTROLLER) == 0)
			joy_avail = true;
		else
			Con_Printf ("joystick not found -- %s\n", SDL_GetError ());
	}
}

void IN_Shutdown (void)
{
	if (mouse_grabbed)
		SDL_SetRelativeMouseMode (SDL_FALSE);
	mouse_grabbed = false;
	mouse_avail = false;

	IN_ClosePad ();
	if (joy_avail)
		SDL_QuitSubSystem (SDL_INIT_GAMECONTROLLER);
	joy_avail = false;
}

void IN_Commands (void)
{
	if (joy_pad && !in_joystick.value)
		IN_PadRelease ();
}

void IN_ClearStates (void)
{
	mouse_x = mouse_y = 0;
	old_mouse_x = old_mouse_y = 0;
}

static void IN_MouseMove (usercmd_t *cmd)
{
	qboolean	mlook;

	if (!mouse_grabbed)
	{
		mouse_x = mouse_y = 0;
		return;
	}

	if (m_filter.value)
	{
		float	mx = mouse_x, my = mouse_y;

		mouse_x = (mouse_x + old_mouse_x) * 0.5;
		mouse_y = (mouse_y + old_mouse_y) * 0.5;
		old_mouse_x = mx;
		old_mouse_y = my;
	}

	mouse_x *= sensitivity.value;
	mouse_y *= sensitivity.value;

	if (CL_FollowMouse (-m_yaw.value * mouse_x, m_pitch.value * mouse_y))
	{
		mouse_x = mouse_y = 0;
		return;
	}

	mlook = IN_MouseLook ();

	if ( (in_strafe.state & 1) || (lookstrafe.value && mlook))
		cmd->sidemove += m_side.value * mouse_x;
	else
		cl.viewangles[YAW] -= m_yaw.value * mouse_x;

	if (mlook)
		V_StopPitchDrift ();

	if (mlook && !(in_strafe.state & 1))
	{
		cl.viewangles[PITCH] += m_pitch.value * mouse_y;
		if (cl.viewangles[PITCH] > 80)
			cl.viewangles[PITCH] = 80;
		if (cl.viewangles[PITCH] < -70)
			cl.viewangles[PITCH] = -70;
	}
	else
	{
		if ((in_strafe.state & 1) && noclip_anglehack)
			cmd->upmove -= m_forward.value * mouse_y;
		else
			cmd->forwardmove -= m_forward.value * mouse_y;
	}

	mouse_x = mouse_y = 0;
}

void IN_Move (usercmd_t *cmd)
{
	IN_MouseMove (cmd);
	IN_JoyMove (cmd);
}

# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
#
# Makefile for the SDL2 port of Quake on 64-bit Linux, macOS and Windows
#
#   make              build build/glquake (OpenGL) and build/quake (software)
#   make glquake      just the OpenGL renderer
#   make quake        just the software renderer
#   make DEBUG=1      unoptimized build with full debug info
#   make check        tests that need no game data
#   make check-light  how bright Quake III's enhanced light is shown
#   make check-sound  quitting while sound plays
#   make check-threads  the collision tests under a thread sanitizer (not on Windows)
#   make clean
#
# Run with the directory that holds id1/ (any capitalization):
#   build/glquake -basedir /path/to/quake
#
# On Windows, run make in an MSYS2 UCRT64 shell with these installed:
#   pacman -S make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-SDL2
# There the programs are build/win/glquake.exe and quake.exe, with the SDL
# DLLs copied beside them; make-win.cmd runs it from any Windows prompt.

# Windows sets OS; MSYS2's shells set MSYSTEM, and can start without OS
ifeq ($(OS),Windows_NT)
WINDOWS   := 1
endif
ifdef MSYSTEM
WINDOWS   := 1
endif

ifdef WINDOWS
BUILDDIR  ?= build/win
else
BUILDDIR  ?= build
endif

SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS   := $(shell sdl2-config --libs)

ifeq ($(DEBUG),1)
OPTFLAGS  ?= -O0 -g3
else
OPTFLAGS  ?= -O2 -g
endif

# gnu99: the code predates C23, where true/false/bool are keywords.
# Quake type-puns floats and ints and relies on wrapping integer math.
CFLAGS    += -std=gnu99 $(OPTFLAGS) -fno-strict-aliasing -fwrapv \
             -Dstricmp=strcasecmp $(SDL_CFLAGS) -MMD -MP
LDLIBS    += $(SDL_LIBS) -lm

ifdef WINDOWS
CC        := gcc
EXE       := .exe
LIB       := .dll
SYS_SRCS  := sys_win64.c
GL_LIBS   := -lopengl32 -lglu32
LDLIBS    += -lws2_32
# GCC's own runtime goes into the exe, so only the SDL DLLs go beside it
LDFLAGS   += -static-libgcc -static-libstdc++
LDLIBS    += -Wl,-Bstatic,--whole-archive -lwinpthread -Wl,--no-whole-archive,-Bdynamic
# SDL's DLLs and the MSYS2 ones they load in turn: MSYS2's SDL2 is
# sdl2-compat, which runs on SDL3.dll, which needs libiconv
SDL_BINDIR := $(shell sdl2-config --prefix)/bin
SDL_DLLS  := $(wildcard $(SDL_BINDIR)/SDL2.dll $(SDL_BINDIR)/SDL3.dll)
SDL_DEPS  := $(notdir $(filter %.dll,$(shell ldd $(SDL_DLLS))))
SDL_DLLS  += $(wildcard $(addprefix $(SDL_BINDIR)/,$(SDL_DEPS)))
WIN_DLLS  := $(addprefix $(BUILDDIR)/,$(sort $(notdir $(SDL_DLLS))))
else
LIB       := .so
FPIC      := -fPIC
SYS_SRCS  := sys_linux.c
ifeq ($(shell uname -s),Darwin)
LIB       := .dylib
GL_LIBS   := -framework OpenGL
else
GL_LIBS   := -lGL -lpthread
BOT_LIBS  := -lpthread
endif
endif

# Jolt Physics (ragdolls), vendored in thirdparty/; the GL build links it
# with the C++ glue in gl_physics.cpp.  Both must see the same defines.
JOLT_DIR      := thirdparty/JoltPhysics
JOLT_CXXFLAGS := -std=c++17 -O2 -DNDEBUG -I$(JOLT_DIR) -MMD -MP
JOLT_SRCS     := $(shell find $(JOLT_DIR)/Jolt -name '*.cpp')

# The bots, in C++ over a small core library (bots/core); sv_botglue.c is
# their only window on the server.  Both renderers link them.
# CoreMinimal.h goes first in each, as a precompiled header would.
# (but not CoreWindows.cpp, which must have windows.h before it).
BOT_PCH      := -include CoreMinimal.h
BOT_CXXFLAGS := -std=gnu++23 $(OPTFLAGS) -fno-strict-aliasing -Ibots -Ibots/core -MMD -MP
BOT_SRCS     := $(wildcard bots/*.cpp bots/core/*.cpp)

# Client, server, QuakeC, networking, sound, and the SDL platform layer
COMMON_SRCS := \
	archive.c cl_demo.c cl_input.c cl_main.c cl_parse.c cl_spectate.c cl_tent.c chase.c \
	cmd.c collide.c collide_map.c collide_patch.c common.c console.c cputime.c crc.c cvar.c \
	gamedata.c gameplay.c host.c host_cmd.c keys.c launcher.c liquid.c maplight.c map_quake2.c map_quake3.c mapinspect.c menu.c mathlib.c \
	net_dgrm.c net_loop.c net_main.c net_vcr.c net_udp.c net_bsd.c \
	pr_cmds.c pr_edict.c pr_exec.c q2_art.c q2_pmove.c q3_shader.c rerelease.c \
	sbar.c skybox.c sv_main.c sv_phys.c sv_move.c sv_player.c sv_quake2.c sv_quake3.c sv_user.c sv_botglue.c sv_spectate.c arsenal.c sv_loot.c \
	view.c wad.c world.c zone.c \
	snd_dma.c snd_mem.c snd_mix.c snd_rocket.c snd_world.c \
	snd_music.c snd_vorbis.c \
	$(SYS_SRCS) in_sdl.c snd_sdl.c

# Software renderer
SW_SRCS := $(COMMON_SRCS) \
	draw.c model.c screen.c nonintel.c \
	d_edge.c d_fill.c d_init.c d_modech.c d_part.c d_polyse.c d_scan.c \
	d_sky.c d_sprite.c d_surf.c d_vars.c d_zpoint.c \
	r_aclip.c r_alias.c r_bsp.c r_light.c r_draw.c r_efrag.c r_edge.c \
	r_misc.c r_main.c r_sky.c r_sprite.c r_surf.c r_part.c r_vars.c \
	vid_sdl.c vid_sdlmode.c

# OpenGL renderer
GL_SRCS := $(COMMON_SRCS) \
	cl_q2film.c q3native.c q3keys.c cl_q2native.c cl_q2quake.c cl_q2quake3.c cl_quake2.c cl_quake3.c gl_q3model.c q2_film.c standin.c sv_q2native.c gl_draw.c gl_mesh.c gl_model.c gl_refrag.c gl_rlight.c gl_rmain.c \
	gl_rmisc.c gl_rsurf.c gl_screen.c gl_test.c gl_warp.c r_part.c gl_part.c gl_upfx.c upfx.c gl_quake3.c q3_image.c \
	gl_shader.c gl_enhance.c gl_lightgrid.c gl_ragdoll.c gl_ragreview.c gl_autorig.c gl_shadow.c gl_liquid.c gl_liquidfx.c gl_liquidsim.c gl_waterlight.c gl_waterblood.c gl_bounce.c gl_bouncemap.c gl_quake3bake.c gl_q3relight.c gl_q3water.c gl_q3bodies.c gl_marks.c gl_wounds.c gl_litter.c gl_held.c gl_teleport.c gl_portal.c gl_relief.c gl_texel.c gl_atmosphere.c gl_mist.c gl_flare.c gl_fogvol.c gl_fog.c gl_vidsdl.c vid_sdlmode.c

GL_CXX_SRCS := gl_physics.cpp

# Quake II's own game, vendored in thirdparty/: a library beside the engine,
# which loads it for that game's campaign.  q2game.c is its way in and out, and
# the only name it shows.
Q2GAME_DIR    := thirdparty/quake2/game
Q2GAME_CFLAGS := -std=gnu99 $(OPTFLAGS) -fno-strict-aliasing -fwrapv $(FPIC) -fvisibility=hidden \
                 -DC_ONLY -Dstricmp=strcasecmp -w -MMD -MP
Q2GAME_SRCS   := $(wildcard $(Q2GAME_DIR)/*.c)
Q2GAME_OBJS   := $(BUILDDIR)/q2game/q2game.o $(BUILDDIR)/q2game/q2save.o $(BUILDDIR)/q2game/q2names.o \
                 $(BUILDDIR)/q2game/q2quake.o $(BUILDDIR)/q2game/q2quake3.o \
                 $(Q2GAME_SRCS:$(Q2GAME_DIR)/%.c=$(BUILDDIR)/q2game/%.o)

# Quake III, vendored in thirdparty/: its engine is a library that glquake
# loads in place of its own (q3game.c and q3video.c are what it's given for a
# system), and its game, client game and menus are one each, loaded by that.
Q3_DIR     := thirdparty/quake3
Q3_CFLAGS  := -std=gnu99 $(OPTFLAGS) -fno-strict-aliasing -fwrapv $(FPIC) -fvisibility=hidden -DC_ONLY -DNDEBUG \
              -w -Wint-to-pointer-cast -Wpointer-to-int-cast -Wimplicit-function-declaration -Wint-conversion -MMD -MP
Q3_SHARED  := game/q_math.c game/q_shared.c
Q3_ARENA   := $(patsubst $(Q3_DIR)/%,%,$(foreach d,qcommon server client renderer botlib,$(wildcard $(Q3_DIR)/$(d)/*.c)))
Q3_QAGAME  := $(patsubst $(Q3_DIR)/%,%,$(wildcard $(Q3_DIR)/game/*.c))
Q3_CGAME   := $(patsubst $(Q3_DIR)/%,%,$(wildcard $(Q3_DIR)/cgame/*.c)) game/bg_misc.c game/bg_pmove.c game/bg_slidemove.c $(Q3_SHARED)
Q3_UI      := $(patsubst $(Q3_DIR)/%,%,$(wildcard $(Q3_DIR)/q3_ui/*.c)) game/bg_misc.c $(Q3_SHARED)
Q3_LIBS    := q3arena q3qagame q3cgame q3ui q3player
q3objs      = $(patsubst %.c,$(BUILDDIR)/$(1)/%.o,$(2))
Q3_ARENA_OBJS  := $(call q3objs,q3arena,$(Q3_ARENA) $(Q3_SHARED)) $(BUILDDIR)/q3arena/q3game.o $(BUILDDIR)/q3arena/q3video.o
Q3_QAGAME_OBJS := $(call q3objs,q3qagame,$(Q3_QAGAME))
Q3_CGAME_OBJS  := $(call q3objs,q3cgame,$(Q3_CGAME))
Q3_UI_OBJS     := $(call q3objs,q3ui,$(Q3_UI))
# id's code for how a player moves, for one in a level of any of the games: q3player.h
Q3_PLAYER_OBJS := $(call q3objs,q3player,game/bg_misc.c game/bg_pmove.c game/bg_slidemove.c $(Q3_SHARED)) $(BUILDDIR)/q3player/q3player.o
Q3_OBJS        := $(Q3_PLAYER_OBJS) $(Q3_ARENA_OBJS) $(Q3_QAGAME_OBJS) $(Q3_CGAME_OBJS) $(Q3_UI_OBJS)

# The routes bots already know, which the program reads from beside it
BRAIN := $(patsubst bots/brain/%,$(BUILDDIR)/brain/%,$(wildcard bots/brain/*.qbnm))

SW_OBJS := $(SW_SRCS:%.c=$(BUILDDIR)/sw/%.o)
GL_OBJS := $(GL_SRCS:%.c=$(BUILDDIR)/gl/%.o) $(GL_CXX_SRCS:%.cpp=$(BUILDDIR)/gl/%.o)
JOLT_OBJS := $(JOLT_SRCS:%.cpp=$(BUILDDIR)/jolt/%.o)
BOT_OBJS  := $(BOT_SRCS:%.cpp=$(BUILDDIR)/%.o)

.PHONY: all quake glquake check check-launcher check-light check-sound check-threads clean

all: glquake quake

quake: $(BUILDDIR)/quake$(EXE) $(WIN_DLLS) $(BRAIN)
glquake: $(BUILDDIR)/glquake$(EXE) $(BUILDDIR)/q2game$(LIB) $(Q3_LIBS:%=$(BUILDDIR)/%$(LIB)) $(WIN_DLLS) $(BRAIN)

$(BUILDDIR)/quake$(EXE): $(SW_OBJS) $(BOT_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $(SW_OBJS) $(BOT_OBJS) $(LDLIBS) $(BOT_LIBS)

$(BUILDDIR)/glquake$(EXE): $(GL_OBJS) $(JOLT_OBJS) $(BOT_OBJS)
	$(CXX) $(LDFLAGS) -o $@ $(GL_OBJS) $(JOLT_OBJS) $(BOT_OBJS) $(LDLIBS) $(GL_LIBS) $(BOT_LIBS)

$(BUILDDIR)/q2game$(LIB): $(Q2GAME_OBJS)
	$(CC) -shared $(filter -static-libgcc,$(LDFLAGS)) -o $@ $(Q2GAME_OBJS) -lm

$(BUILDDIR)/q2game/q2%.o: q2%.c
	@mkdir -p $(dir $@)
	$(CC) $(Q2GAME_CFLAGS) -Wall -Wno-unknown-pragmas -c -o $@ $<

$(BUILDDIR)/q2game/%.o: $(Q2GAME_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(Q2GAME_CFLAGS) -c -o $@ $<

$(BUILDDIR)/q3arena$(LIB): $(Q3_ARENA_OBJS)
	$(CC) -shared $(filter -static-libgcc,$(LDFLAGS)) -o $@ $(Q3_ARENA_OBJS) $(GL_LIBS) -lm

$(BUILDDIR)/q3qagame$(LIB): $(Q3_QAGAME_OBJS)
	$(CC) -shared $(filter -static-libgcc,$(LDFLAGS)) -o $@ $(Q3_QAGAME_OBJS) -lm

$(BUILDDIR)/q3cgame$(LIB): $(Q3_CGAME_OBJS)
	$(CC) -shared $(filter -static-libgcc,$(LDFLAGS)) -o $@ $(Q3_CGAME_OBJS) -lm

$(BUILDDIR)/q3ui$(LIB): $(Q3_UI_OBJS)
	$(CC) -shared $(filter -static-libgcc,$(LDFLAGS)) -o $@ $(Q3_UI_OBJS) -lm

$(BUILDDIR)/q3player$(LIB): $(Q3_PLAYER_OBJS)
	$(CC) -shared $(filter -static-libgcc,$(LDFLAGS)) -o $@ $(Q3_PLAYER_OBJS) -lm

$(BUILDDIR)/q3player/q3player.o: q3player.c
	@mkdir -p $(dir $@)
	$(CC) $(Q3_CFLAGS) -DQAGAME -Wall -Wno-comment -c -o $@ $<

$(BUILDDIR)/q3player/%.o: $(Q3_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(Q3_CFLAGS) -DQAGAME -c -o $@ $<

$(BUILDDIR)/q3arena/q3%.o: q3%.c
	@mkdir -p $(dir $@)
	$(CC) $(Q3_CFLAGS) -Wall -Wno-comment -c -o $@ $<

$(BUILDDIR)/q3arena/botlib/%.o: Q3_CFLAGS += -DBOTLIB
$(BUILDDIR)/q3arena/%.o: $(Q3_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(Q3_CFLAGS) -c -o $@ $<

$(BUILDDIR)/q3qagame/%.o: $(Q3_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(Q3_CFLAGS) -DQAGAME -c -o $@ $<

$(BUILDDIR)/q3cgame/%.o: $(Q3_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(Q3_CFLAGS) -DCGAME -c -o $@ $<

$(BUILDDIR)/q3ui/%.o: $(Q3_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(Q3_CFLAGS) -DUI -c -o $@ $<

$(BUILDDIR)/%.dll: $(SDL_BINDIR)/%.dll | $(BUILDDIR)/gl
	cp $< $@

$(BUILDDIR)/brain/%.qbnm: bots/brain/%.qbnm
	@mkdir -p $(dir $@)
	@cp $< $@

$(BUILDDIR)/sw/%.o: %.c | $(BUILDDIR)/sw
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILDDIR)/gl/%.o: %.c | $(BUILDDIR)/gl
	$(CC) $(CFLAGS) -DGLQUAKE -c -o $@ $<

$(BUILDDIR)/gl/%.o: %.cpp | $(BUILDDIR)/gl
	$(CXX) $(JOLT_CXXFLAGS) -g -c -o $@ $<

$(BUILDDIR)/jolt/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(JOLT_CXXFLAGS) -c -o $@ $<

$(BUILDDIR)/bots/%.o: bots/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(BOT_CXXFLAGS) $(BOT_PCH) -c -o $@ $<

$(BUILDDIR)/bots/core/CoreWindows.o: BOT_PCH :=

$(BUILDDIR)/sw $(BUILDDIR)/gl:
	mkdir -p $@

# Generated fixtures, with no game data, SDL or renderer. CI adds sanitizers
# through CHECK_FLAGS.
CHECK_FLAGS ?=
# Leaves out what a test doesn't reach, so it needn't be linked with all that
# the rest of a file uses. Apple's linker has its own name for it.
ifeq ($(shell uname -s),Darwin)
CHECK_STRIP := -Wl,-dead_strip
else
CHECK_STRIP := -ffunction-sections -fdata-sections -Wl,--gc-sections
endif
CHECK_CC = $(CC) -std=gnu99 -Wall -Wextra -Wno-missing-field-initializers -g $(CHECK_FLAGS)
PYTHON ?= python3

check: $(Q3_PLAYER_OBJS) | $(BUILDDIR)/tests
	$(CHECK_CC) -o $(BUILDDIR)/tests/mapinspect$(EXE) tests/mapinspect.c mapinspect.c
	$(BUILDDIR)/tests/mapinspect$(EXE)
	$(CHECK_CC) -o $(BUILDDIR)/tests/archive$(EXE) tests/archive.c archive.c
	$(PYTHON) tests/archive.py $(BUILDDIR)/tests/archive$(EXE)
	$(CHECK_CC) -o $(BUILDDIR)/tests/gamedata$(EXE) tests/gamedata.c gamedata.c archive.c
	$(PYTHON) tests/gamedata.py $(BUILDDIR)/tests/gamedata$(EXE)
	$(CHECK_CC) $(COLLIDE_CHECK)
	$(BUILDDIR)/tests/collide$(EXE)
	$(CHECK_CC) -o $(BUILDDIR)/tests/maplight$(EXE) tests/maplight.c maplight.c -lm
	$(BUILDDIR)/tests/maplight$(EXE)
	$(CHECK_CC) -o $(BUILDDIR)/tests/map_quake2$(EXE) tests/map_quake2.c map_quake2.c collide.c collide_map.c collide_patch.c -lm
	$(BUILDDIR)/tests/map_quake2$(EXE)
	$(CHECK_CC) -o $(BUILDDIR)/tests/map_quake3$(EXE) tests/map_quake3.c map_quake3.c maplight.c q3_shader.c collide.c collide_map.c collide_patch.c -lm
	$(BUILDDIR)/tests/map_quake3$(EXE)
	$(CHECK_CC) -o $(BUILDDIR)/tests/q2_pmove$(EXE) tests/q2_pmove.c q2_pmove.c collide.c collide_map.c collide_patch.c -lm
	$(BUILDDIR)/tests/q2_pmove$(EXE)
	$(CHECK_CC) -Wno-unused-parameter -Dstricmp=strcasecmp $(CHECK_STRIP) -o $(BUILDDIR)/tests/spectator_view$(EXE) \
		tests/spectator_view.c view.c cl_spectate.c mathlib.c -lm
	$(BUILDDIR)/tests/spectator_view$(EXE)
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) -o $(BUILDDIR)/tests/bot_combat$(EXE) \
		tests/bot_combat.cpp bots/QuakeBotArms.cpp bots/QuakeBotAim.cpp bots/QuakeBotWeapons.cpp bots/QuakeBotTactics.cpp
	$(BUILDDIR)/tests/bot_combat$(EXE)
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) $(CHECK_STRIP) \
		-o $(BUILDDIR)/tests/bot_opponent$(EXE) bots/tools/test_opponent.cpp bots/QuakeBotPickups.cpp bots/core/CorePlatform.cpp
	$(BUILDDIR)/tests/bot_opponent$(EXE)
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) $(CHECK_STRIP) \
		-o $(BUILDDIR)/tests/bot_gunnery$(EXE) tests/bot_gunnery.cpp bots/QuakeBotGunnery.cpp bots/QuakeBotEvasion.cpp bots/core/CorePlatform.cpp
	$(BUILDDIR)/tests/bot_gunnery$(EXE)
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) $(CHECK_STRIP) \
		-o $(BUILDDIR)/tests/bot_control$(EXE) tests/bot_control.cpp bots/QuakeBotPost.cpp bots/core/CorePlatform.cpp
	$(BUILDDIR)/tests/bot_control$(EXE)
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) $(CHECK_STRIP) \
		-o $(BUILDDIR)/tests/bot_pressure$(EXE) tests/bot_pressure.cpp bots/QuakeBotPressure.cpp bots/core/CorePlatform.cpp
	$(BUILDDIR)/tests/bot_pressure$(EXE)
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) $(CHECK_STRIP) \
		-o $(BUILDDIR)/tests/bot_rotation$(EXE) tests/bot_rotation.cpp bots/QuakeBotRotation.cpp bots/core/CorePlatform.cpp
	$(BUILDDIR)/tests/bot_rotation$(EXE)
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) $(CHECK_STRIP) \
		-o $(BUILDDIR)/tests/bot_brain$(EXE) tests/bot_brain.cpp bots/QuakeBotNavMemory.cpp bots/QuakeAtomicFile.cpp $(wildcard bots/core/*.cpp)
	$(BUILDDIR)/tests/bot_brain$(EXE) $(BUILDDIR)/tests/brain
	$(PYTHON) bots/tools/teach_brain.py --check
	$(CHECK_CC) -c -o $(BUILDDIR)/tests/bot_swim_q2.o q2_pmove.c
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) -o $(BUILDDIR)/tests/bot_swim$(EXE) \
		tests/bot_swim.cpp bots/QuakeCUserMove.cpp $(BUILDDIR)/tests/bot_swim_q2.o $(Q3_PLAYER_OBJS)
	$(BUILDDIR)/tests/bot_swim$(EXE)
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) -o $(BUILDDIR)/tests/bot_doublejump$(EXE) \
		tests/bot_doublejump.cpp bots/QuakeBotDoubleJump.cpp $(BUILDDIR)/tests/bot_swim_q2.o
	$(BUILDDIR)/tests/bot_doublejump$(EXE)
	$(CXX) -std=gnu++23 -Ibots -Ibots/core $(BOT_PCH) -g $(CHECK_FLAGS) -o $(BUILDDIR)/tests/bot_strafe$(EXE) \
		tests/bot_strafe.cpp $(Q3_PLAYER_OBJS)
	$(BUILDDIR)/tests/bot_strafe$(EXE)
	$(CHECK_CC) -o $(BUILDDIR)/tests/q2_art$(EXE) tests/q2_art.c q2_art.c -lm
	$(BUILDDIR)/tests/q2_art$(EXE)
	$(CHECK_CC) -o $(BUILDDIR)/tests/q2_film$(EXE) tests/q2_film.c q2_film.c
	$(BUILDDIR)/tests/q2_film$(EXE)
	$(PYTHON) tests/quake3_calls.py "$(CC)" $(BUILDDIR)/tests $(CHECK_FLAGS)

# Given Quake II and III maps' files, build/tests/collide checks those instead
COLLIDE_CHECK = -pthread -o $(BUILDDIR)/tests/collide$(EXE) tests/collide.c collide.c collide_map.c collide_patch.c -lm

check-threads: | $(BUILDDIR)/tests
	$(CHECK_CC) -O1 -fsanitize=thread $(COLLIDE_CHECK)
	$(BUILDDIR)/tests/collide$(EXE)

# The launcher too, which needs SDL but no window
check-launcher: | $(BUILDDIR)/tests
	$(CHECK_CC) $(SDL_CFLAGS) -o $(BUILDDIR)/tests/launcher$(EXE) tests/launcher.c launcher.c gamedata.c archive.c mapinspect.c $(SDL_LIBS)
	$(PYTHON) tests/launcher.py $(BUILDDIR)/tests/launcher$(EXE)

# And quitting while sound plays, which needs SDL but no speakers
check-sound: | $(BUILDDIR)/tests
	$(CHECK_CC) -Wno-unused-parameter $(SDL_CFLAGS) -o $(BUILDDIR)/tests/sound_quit$(EXE) tests/sound_quit.c $(SDL_LIBS) -lm
	$(BUILDDIR)/tests/sound_quit$(EXE)

# And how bright Quake III's enhanced light is shown, which needs SDL's headers but no window
check-light: | $(BUILDDIR)/tests
	$(CHECK_CC) -O1 -Wno-unused -Wno-unused-parameter -Dstricmp=strcasecmp -DGLQUAKE $(SDL_CFLAGS) $(CHECK_STRIP) \
		-o $(BUILDDIR)/tests/quake3_tone$(EXE) tests/quake3_tone.c map_quake3.c mathlib.c -lm
	$(BUILDDIR)/tests/quake3_tone$(EXE)

$(BUILDDIR)/tests:
	mkdir -p $@

clean:
	rm -rf $(BUILDDIR)

-include $(SW_OBJS:.o=.d) $(GL_OBJS:.o=.d) $(JOLT_OBJS:.o=.d) $(BOT_OBJS:.o=.d) $(Q2GAME_OBJS:.o=.d) $(Q3_OBJS:.o=.d)

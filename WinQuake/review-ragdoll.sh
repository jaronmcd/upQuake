#!/bin/sh
# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
#
# review-ragdoll.sh -- run the ragdoll review (cl_ragreview) in a game of its own
#
#   ./review-ragdoll.sh --menu                      pick where to start
#   ./review-ragdoll.sh                             the full cycle with the player
#   ./review-ragdoll.sh --scene surfaces --subject soldier
#   ./review-ragdoll.sh --scene gibliquids --subject ogre
#
# The options are review-ragdoll.ps1's, in this form:
#   --exe <file>  --basedir <dir>  --game <id1|rogue|hipnotic>  --menu
#   --scene <scene or group>  --hits  --start <scene>  --subject <name>
#   --map <name>  --free  --gib  --lowview  --corpse  --seconds <5-30>
#   --weapon <name>  --pain <pain1|painb|painc>  --damage <4|12|24>
#   --health <1-999>  --push <0-2>  --removeinflictor
#
# The game is build/glquake beside this script, run on the Quake data in
# --basedir (the current folder if not given).  Tab goes on to the next
# group of scenes as it runs (Shift+Tab back), so any start reaches them
# all.  Escape ends the review and the game with it.  Everything asked for is checked by the command itself,
# which says what's wrong in the console.

here=$(cd "$(dirname "$0")" && pwd)
exe="$here/build/glquake"
basedir=$(pwd)
game=
scene=
hits=
menu=
subject=player
review=

usage ()
{
	sed -n '2,19p' "$0" | sed 's/^# \{0,1\}//'
	exit 1
}

while [ $# -gt 0 ]; do
	case "$1" in
	--exe)		exe=$2; shift ;;
	--basedir)	basedir=$2; shift ;;
	--game)		game=$2; shift ;;
	--menu)		menu=1 ;;
	--scene)	scene=$2; shift ;;
	--hits)		hits=1 ;;
	--subject)	subject=$2; shift ;;
	--start)	review="$review start $2"; shift ;;
	--map)		review="$review map $2"; shift ;;
	--seconds)	review="$review seconds $2"; shift ;;
	--weapon)	review="$review weapon $2"
			[ "$2" = hammer ] && game=hipnotic	# Mjolnir is the first mission pack's
			shift ;;
	--pain)		review="$review pain $2"; shift ;;
	--damage)	review="$review damage $2"; shift ;;
	--health)	review="$review health $2"; shift ;;
	--push)		review="$review push $2"; shift ;;
	--free)		review="$review free" ;;
	--gib)		review="$review gib" ;;
	--lowview)	review="$review lowview" ;;
	--corpse)	review="$review corpse" ;;
	--removeinflictor)	review="$review removeinflictor" ;;
	-h|--help)	usage ;;
	*)		echo "review-ragdoll: what is \"$1\"?" >&2; usage ;;
	esac
	shift
done

if [ -n "$menu" ]; then
	echo 'Ragdoll review'
	echo '1. Full cycle with liquid drops'
	echo '2. Blast directions'
	echo '3. Liquid surfaces'
	echo '4. Gibbed liquid drops'
	echo '5. Live directional hit reactions'
	echo '6. Start at the airborne blast'
	echo '7. Interactive weapon range'
	while :; do
		printf 'Choose 1-7, Enter for 1, or Q to quit: '
		read -r choice || exit 0
		case "$choice" in
		''|1)	scene=all; break ;;
		2)	scene=hits; break ;;
		3)	scene=surfaces; break ;;
		4)	scene=gibliquids; break ;;
		5)	scene=reactions; break ;;
		6)	scene=all; review="$review start airblast"; break ;;
		7)	scene=range; break ;;
		q|Q)	exit 0 ;;
		esac
	done
fi
[ -z "$scene" ] && scene=${hits:+hits}
[ -z "$scene" ] && scene=all

if [ ! -x "$exe" ]; then
	echo "review-ragdoll: no game at $exe: build it with make glquake, or give --exe" >&2
	exit 1
fi

echo "Ragdoll subject: $subject"
case "$scene" in
range)	echo 'WASD flies, E rises, Q descends.  The mouse aims, the left button fires, 1-8 choose the weapon.'
	echo '[ and ] change the health by 10 and set it.  G sets the living target to 1 HP.  R or Enter resets it.  The wheel changes subject.  Escape ends it.' ;;
*)	echo 'The left button or Enter repeats.  The wheel changes subject.  P pauses or goes on.  F switches between the scene'"'"'s camera and flying.  Escape ends it.'
	case "$scene" in
	all|hits|surfaces|gibliquids|reactions)
		echo 'The right button or Space goes on to the next.  M lists the scenes, each on its key.' ;;
	esac ;;
esac
echo 'Tab goes on to the next group of scenes, Shift+Tab back: all, hits, surfaces, gibliquids, reactions (the range is only by asking for it).'

set -- -basedir "$basedir"
[ -n "$game" ] && [ "$game" != id1 ] && set -- "$@" -game "$game"
# the review's words, one argument each
# shellcheck disable=SC2086
exec "$exe" "$@" +cl_ragreview "$scene" subject "$subject" $review quit

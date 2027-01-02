#!/bin/sh
# Repeatable local armed-camera match. Use a separate profile so the test
# settings never replace normal binds, weapon choices or bot careers.
set -eu
cd "$(dirname "$0")"

steam=${STEAM_COMMON:-"$HOME/.local/share/Steam/steamapps/common"}
data=${XDG_DATA_HOME:-"$HOME/.local/share"}/upQuake
profile="$data/weapon-test"

if [ ! -x build/glquake ] || [ ! -f build/q3player.so ]; then
    echo "Build the game first with make glquake in WinQuake." >&2
    exit 1
fi
for game in "Quake" "Quake 2" "Quake 3 Arena"; do
    if [ ! -d "$steam/$game" ]; then
        echo "Missing $steam/$game. Set STEAM_COMMON to the Steam folder containing all three games." >&2
        exit 1
    fi
done

# Start with the player's sound, video and input settings on the first run.
if [ ! -e "$profile/quake/id1/config.cfg" ] && [ -f "$data/quake/id1/config.cfg" ]; then
    mkdir -p "$profile/quake/id1"
    cp "$data/quake/id1/config.cfg" "$profile/quake/id1/config.cfg"
fi

# Quake rebuilds the console commands from argv, so keep the inner quotes.
exec ./build/glquake -noudp -zone 256 -basedir "$steam/Quake" -quake2dir "$steam/Quake 2" \
    -quake3dir "$steam/Quake 3 Arena" -userdir "$profile" \
    +r_enhanced 1 +gameplay quake2 +skill 1 +teamplay 0 \
    +sv_maprotation mashup +sv_maprotationseed 7 \
    +sv_botgameplay '"quake quake2 quake3"' +sv_botprofiles 0 \
    +sv_botmemory 0 +sv_botlearning 0 +fraglimit 0 +timelimit 1 \
    +cl_weapon2 '"q1:shotgun"' +botmatch 6 q3:q3dm12 armed "$@"

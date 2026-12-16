# Copyright (C) 2026 the upQuake developers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.  It is distributed WITHOUT ANY WARRANTY; see LICENSE.
"""Read a QuakeWorld demo (.qwd): the recorder's own commands, and what the
server sent about everyone in view.

    python bots/tools/qw_demo.py <demos>/match.qwd
    python bots/tools/qw_demo.py <demos>/archive.zip

A .qwd is a stream of records, each stamped with the client's clock:
  dem_cmd   the recorder's command as sent: msec, angles, forward, side and
            up moves, buttons (attack 1, jump 2) and impulse, then the view
            angles. This is the input itself, at the client's frame rate.
  dem_read  one packet from the server, with its 8-byte netchan header.
  dem_set   the netchan's outgoing and incoming sequence numbers.

What makes these worth more than NetQuake's: every packet carries a
playerinfo for each player in the recorder's potential visibility set, and
for everyone but the recorder it includes the last command the server ran
for them (sv_ents.c, SV_WritePlayersToClient): 16-bit view angles, forward,
side and up moves and its msec. Buttons and impulses are zeroed there, but
svc_muzzleflash and the weapon sounds mark each shot. So a duel's demo holds
both players' movement input, not just the recorder's.

Field layouts are transcribed from id's QuakeWorld 2.30 client: cl_demo.c,
cl_parse.c (CL_ParseServerMessage and the parsers it calls), cl_ents.c
(CL_ParsePlayerinfo, CL_ParsePacketEntities, CL_ParseDelta,
CL_ParseProjectiles), cl_tent.c, view.c (V_ParseDamage), common.c
(MSG_ReadDeltaUsercmd) and net_chan.c (Netchan_Process). That client plays
protocols 26 to 28 with one parser, and so does this. As with quake_demo.py,
a message must be consumed to the exact byte or the demo is refused.
"""

import math
import os
import struct
import sys
import zipfile

PROTOCOLS = (24, 25, 26, 27, 28)
UPDATE_MASK = 63
MAX_CLIENTS = 32

dem_cmd, dem_read, dem_set = 0, 1, 2

PF_MSEC, PF_COMMAND = 1, 2
PF_VELOCITY1 = 4
PF_MODEL, PF_SKINNUM, PF_EFFECTS, PF_WEAPONFRAME = 32, 64, 128, 256
PF_DEAD, PF_GIB, PF_NOGRAV = 512, 1024, 2048

CM_ANGLE1, CM_ANGLE3, CM_FORWARD, CM_SIDE = 1, 2, 4, 8
CM_UP, CM_BUTTONS, CM_IMPULSE, CM_ANGLE2 = 16, 32, 64, 128

U_ORIGIN1, U_ORIGIN2, U_ORIGIN3 = 1 << 9, 1 << 10, 1 << 11
U_ANGLE2, U_FRAME, U_REMOVE, U_MOREBITS = 1 << 12, 1 << 13, 1 << 14, 1 << 15
U_ANGLE1, U_ANGLE3, U_MODEL, U_COLORMAP = 1, 2, 4, 8
U_SKIN, U_EFFECTS, U_SOLID = 16, 32, 64

SND_VOLUME, SND_ATTENUATION = 1 << 15, 1 << 14

STAT_HEALTH, STAT_WEAPON, STAT_AMMO, STAT_ARMOR = 0, 2, 3, 4
STAT_SHELLS, STAT_NAILS, STAT_ROCKETS, STAT_CELLS = 6, 7, 8, 9
STAT_ACTIVEWEAPON, STAT_ITEMS = 10, 15

BUTTON_ATTACK, BUTTON_JUMP = 1, 2


class Reader:
    __slots__ = ("d", "p")

    def __init__(self, data, p=0):
        self.d, self.p = data, p

    def left(self):
        return len(self.d) - self.p

    def byte(self):
        v = self.d[self.p]; self.p += 1; return v

    def char(self):
        v = self.d[self.p]; self.p += 1; return v - 256 if v > 127 else v

    def short(self):
        v = struct.unpack_from("<h", self.d, self.p)[0]; self.p += 2; return v

    def ushort(self):
        v = struct.unpack_from("<H", self.d, self.p)[0]; self.p += 2; return v

    def long(self):
        v = struct.unpack_from("<i", self.d, self.p)[0]; self.p += 4; return v

    def float(self):
        v = struct.unpack_from("<f", self.d, self.p)[0]; self.p += 4; return v

    def coord(self):
        return self.short() / 8.0

    def angle(self):
        return self.char() * (360.0 / 256.0)

    def angle16(self):
        return self.short() * (360.0 / 65536.0)

    def string(self):
        end = self.d.index(b"\0", self.p)
        s = self.d[self.p:end].decode("latin-1")
        self.p = end + 1
        return s


# Quake's console font below 32, as quake_demo.py has it. A byte of 128 or
# more is the same glyph in gold, which is how players wrote their names.
LOW_GLYPHS = ("\0####.####\n# >..[]0123456789.<=>")


def plain(text):
    """A Quake string as readable text."""
    out = []
    for c in text:
        code = ord(c) & 127
        out.append(LOW_GLYPHS[code] if code < 32 else chr(code))
    return "".join(out).replace("\0", "").replace("#", "")


def info_value(info, key):
    """A value from a backslash-separated userinfo or serverinfo string."""
    parts = info.split("\\")
    if parts and parts[0] == "":
        parts = parts[1:]
    for k, v in zip(parts[0::2], parts[1::2]):
        if k == key:
            return v
    return ""


class Cmd:
    """One of the recorder's commands, as the client sent it."""
    __slots__ = ("time", "msec", "angles", "forward", "side", "up", "buttons", "impulse", "view", "level")

    def __init__(self, time, msec, angles, forward, side, up, buttons, impulse, view, level):
        self.time, self.msec, self.angles, self.level = time, msec, angles, level
        self.forward, self.side, self.up = forward, side, up
        self.buttons, self.impulse, self.view = buttons, impulse, view


class PlayerState:
    """One player in one packet, as CL_ParsePlayerinfo reads it. `cmd` is the
    last command the server ran for them, (angles, forward, side, up, msec),
    or None for the recorder, whose own come from the Cmd records."""
    __slots__ = ("flags", "origin", "frame", "msec", "cmd", "velocity", "model", "skin",
                 "effects", "weaponframe")

    def __init__(self):
        self.flags, self.origin, self.frame, self.msec, self.cmd = 0, None, 0, 0, None
        self.velocity, self.model, self.skin, self.effects, self.weaponframe = None, 0, 0, 0, 0

    @property
    def dead(self):
        return bool(self.flags & PF_DEAD)


class Packet:
    """One accepted packet from the server: when it arrived, which of the
    recorder's commands it answers, and the players it described."""
    __slots__ = ("time", "sequence", "ack", "sent", "level", "players", "stats", "entities")

    def __init__(self, time, sequence, ack, sent, level):
        # `sent` is when the command this packet answers was sent: the clock
        # CL_ParsePlayerinfo times other players' states by, less their msec.
        self.time, self.sequence, self.ack, self.sent, self.level = time, sequence, ack, sent, level
        self.players = {}
        self.stats = None
        self.entities = None


class QWDemo:
    def __init__(self, keep_entities=False):
        self.protocol = 0
        self.servercount = 0
        self.gamedir = ""
        self.playernum = -1
        self.spectator = False
        self.level = ""
        self.map = ""
        self.movevars = ()
        self.models = []
        self.sounds = []
        self.serverinfo = {}
        self.userinfo = {}            # slot -> userinfo string
        self.userid = {}
        self.frags = {}
        self.stats = [0] * 32
        self.baselines = {}
        self.entity_frames = {}        # incoming sequence & 63 -> {num: state}
        self.keep_entities = keep_entities
        self.cmds = []
        self.packets = []
        self.events = []              # (time, kind, payload)
        self.intermission = False
        self.outgoing = 0
        self.incoming = 0
        self.acknowledged = 0
        self.senttime = {}            # outgoing sequence -> time
        self.time = 0.0
        self.records = {dem_cmd: 0, dem_read: 0, dem_set: 0}
        self.dropped = 0
        self.oob = 0
        self.print_buffer = {}
        self.error = ""
        self.levels_seen = 0          # serverdata messages so far: a level's index is this less one
        self.levels = []              # (map, level name, recorder slot, spectating) per serverdata

    # --- names ---------------------------------------------------------------

    def name(self, slot):
        return info_value(self.userinfo.get(slot, ""), "name")

    def is_spectator(self, slot):
        return info_value(self.userinfo.get(slot, ""), "*spectator") == "1"

    def model_name(self, index):
        return self.models[index - 1] if 0 < index <= len(self.models) else ""

    def sound_name(self, index):
        return self.sounds[index - 1] if 0 < index <= len(self.sounds) else ""

    def emit(self, kind, payload):
        self.events.append((self.time, kind, payload))

    # --- the records ---------------------------------------------------------

    def read(self, data):
        p, n = 0, len(data)
        while p + 5 <= n:
            t = struct.unpack_from("<f", data, p)[0]
            kind = data[p + 4]
            p += 5
            self.time = t
            if kind == dem_cmd:
                if p + 24 + 12 > n:
                    break
                msec = data[p]
                angles = struct.unpack_from("<3f", data, p + 4)
                forward, side, up = struct.unpack_from("<3h", data, p + 16)
                buttons, impulse = data[p + 22], data[p + 23]
                view = struct.unpack_from("<3f", data, p + 24)
                p += 36
                self.senttime[self.outgoing] = t
                self.outgoing += 1
                self.cmds.append(Cmd(t, msec, angles, forward, side, up, buttons, impulse, view, self.levels_seen - 1))
                self.records[dem_cmd] += 1
            elif kind == dem_read:
                if p + 4 > n:
                    break
                size = struct.unpack_from("<i", data, p)[0]
                p += 4
                if size < 0 or p + size > n:
                    break
                payload = data[p:p + size]
                p += size
                self.records[dem_read] += 1
                try:
                    alive = self.packet(payload)
                except (ValueError, IndexError, struct.error) as exc:
                    if not self.packets:
                        raise
                    self.error = f"packet {self.records[dem_read]}: {exc}"
                    return p - size - 9, n
                if not alive:
                    return p, n
            elif kind == dem_set:
                if p + 8 > n:
                    break
                self.outgoing, self.incoming = struct.unpack_from("<ii", data, p)
                p += 8
                self.records[dem_set] += 1
            else:
                # A damaged file: what came before is still good, so keep it
                # and say where it stopped.
                self.error = f"record kind {kind} at byte {p - 5}"
                return p - 5, n
        return p, n

    def packet(self, payload):
        if len(payload) >= 4 and payload[:4] == b"\xff\xff\xff\xff":
            # Out of band: the end of the demo is written as one (CL_Stop_f).
            self.oob += 1
            r = Reader(payload, 4)
            if r.left() and r.byte() == 2:
                return False
            return True
        if len(payload) < 8:
            return True
        sequence, ack = struct.unpack_from("<II", payload, 0)
        sequence &= 0x7FFFFFFF
        ack &= 0x7FFFFFFF
        # Netchan_Process drops a packet that's stale or a duplicate.
        if sequence <= self.incoming:
            self.dropped += 1
            return True
        self.incoming, self.acknowledged = sequence, ack
        pk = Packet(self.time, sequence, ack, self.senttime.get(ack, self.time), self.levels_seen - 1)
        self.current = pk
        alive = self.message(Reader(payload, 8))
        pk.stats = tuple(self.stats[:16])
        if pk.players or pk.entities is not None:
            self.packets.append(pk)
        return alive

    # --- the server's messages -------------------------------------------------

    def message(self, r):
        while r.left() > 0:
            cmd = r.byte()
            if cmd == 1:
                pass                                          # nop
            elif cmd == 2:
                r.string() if r.left() else None              # disconnect
                return False
            elif cmd == 3:                                    # updatestat
                i, v = r.byte(), r.byte()
                self.set_stat(i, v)
            elif cmd == 5:
                r.short()                                     # setview
            elif cmd == 6:
                self.sound(r)
            elif cmd == 8:                                    # print
                level, text = r.byte(), r.string()
                self.printed(level, text)
            elif cmd == 9:
                self.emit("stufftext", r.string())
            elif cmd == 10:                                   # setangle
                self.emit("setangle", tuple(r.angle() for _ in range(3)))
            elif cmd == 11:
                self.serverdata(r)
            elif cmd == 12:
                r.byte(); r.string()                          # lightstyle
            elif cmd == 14:                                   # updatefrags
                slot, frags = r.byte(), r.short()
                self.frags[slot] = frags
                self.emit("frags", (slot, frags))
            elif cmd == 16:
                r.short()                                     # stopsound
            elif cmd == 19:                                   # damage
                armor, blood = r.byte(), r.byte()
                point = tuple(r.coord() for _ in range(3))
                self.emit("damage", (armor, blood, point))
            elif cmd == 20:                                   # spawnstatic
                self.baseline(r)
            elif cmd == 22:                                   # spawnbaseline
                num = r.short()
                self.baselines[num] = self.baseline(r)
            elif cmd == 23:
                self.tent(r)
            elif cmd == 24:
                self.emit("pause", r.byte())
            elif cmd == 26:
                self.emit("centerprint", r.string())
            elif cmd in (27, 28, 33):
                pass                                          # killedmonster, foundsecret, sellscreen
            elif cmd == 29:                                   # spawnstaticsound
                for _ in range(3): r.coord()
                r.byte(); r.byte(); r.byte()
            elif cmd == 30:                                   # intermission
                origin = tuple(r.coord() for _ in range(3))
                angles = tuple(r.angle() for _ in range(3))
                self.intermission = True
                self.emit("intermission", (origin, angles))
            elif cmd == 31:                                   # finale
                self.intermission = True
                self.emit("finale", r.string())
            elif cmd == 32:
                r.byte()                                      # cdtrack
            elif cmd in (34, 35):
                self.emit("kick", cmd - 33)                   # smallkick, bigkick
            elif cmd == 36:
                r.byte(); r.short()                           # updateping
            elif cmd == 37:
                r.byte(); r.float()                           # updateentertime
            elif cmd == 38:                                   # updatestatlong
                i, v = r.byte(), r.long()
                self.set_stat(i, v)
            elif cmd == 39:                                   # muzzleflash
                self.emit("muzzleflash", r.short())
            elif cmd == 40:                                   # updateuserinfo
                slot, uid, info = r.byte(), r.long(), r.string()
                self.userinfo[slot] = info
                self.userid[slot] = uid
                self.emit("userinfo", (slot, info))
            elif cmd == 41:                                   # download
                size, _percent = r.short(), r.byte()
                if size > 0:
                    r.p += size
            elif cmd == 42:
                self.playerinfo(r)
            elif cmd == 43:                                   # nails
                count = r.byte()
                r.p += 6 * count
            elif cmd == 44:
                r.byte()                                      # chokecount
            elif cmd == 45:                                   # modellist
                # Before protocol 26 the list came whole, without the index
                # it starts at or the one to ask for next.
                start = r.byte() if self.protocol >= 26 else 0
                names = self.read_list(r)
                if start == 0:
                    self.models = []
                self.models.extend(names)
                if self.protocol >= 26:
                    r.byte()                                  # the next index, or 0
                if self.models and start == 0:
                    self.map = os.path.splitext(os.path.basename(self.models[0]))[0].lower()
                    if self.levels:
                        self.levels[-1][0] = self.map
            elif cmd == 46:                                   # soundlist
                start = r.byte() if self.protocol >= 26 else 0
                names = self.read_list(r)
                if start == 0:
                    self.sounds = []
                self.sounds.extend(names)
                if self.protocol >= 26:
                    r.byte()
            elif cmd == 47:
                self.packet_entities(r, False)
            elif cmd == 48:
                self.packet_entities(r, True)
            elif cmd == 49:
                self.emit("maxspeed", r.float())
            elif cmd == 50:
                r.float()                                     # entgravity
            elif cmd == 51:                                   # setinfo
                slot, key, value = r.byte(), r.string(), r.string()
                info = self.userinfo.get(slot, "")
                self.userinfo[slot] = set_info(info, key, value)
            elif cmd == 52:                                   # serverinfo
                key, value = r.string(), r.string()
                self.serverinfo[key] = value
            elif cmd == 53:
                r.byte(); r.byte()                            # updatepl
            else:
                raise ValueError(f"unknown server message {cmd} at {r.p - 1} of {len(r.d)}")
        if r.left() != 0:
            raise ValueError(f"message overran by {-r.left()} bytes")
        return True

    def read_list(self, r):
        out = []
        while True:
            s = r.string()
            if not s:
                return out
            out.append(s)

    def set_stat(self, i, v):
        if 0 <= i < 32:
            old = self.stats[i]
            self.stats[i] = v
            if old != v:
                self.emit("stat", (i, v))

    def printed(self, level, text):
        # An obituary can come in several prints; a line is whole at its newline.
        buf = self.print_buffer.get(level, "") + text
        while "\n" in buf:
            line, buf = buf.split("\n", 1)
            if line.strip():
                self.emit("print", (level, line))
        self.print_buffer[level] = buf

    def serverdata(self, r):
        protocol = r.long()
        if protocol not in PROTOCOLS:
            raise ValueError(f"protocol {protocol}, not QuakeWorld {PROTOCOLS}")
        self.protocol = protocol
        self.servercount = r.long()
        self.gamedir = r.string()
        num = r.byte()
        self.spectator = bool(num & 128)
        self.playernum = num & 127
        self.level = r.string()
        # Movement settings came with the server's data from protocol 25 on.
        self.movevars = tuple(r.float() for _ in range(10)) if protocol >= 25 else ()
        self.intermission = False
        self.baselines.clear()
        self.entity_frames.clear()
        self.levels_seen += 1
        self.levels.append(["", self.level, self.playernum, self.spectator])
        self.emit("serverdata", (protocol, self.playernum, self.spectator, self.level))

    def baseline(self, r):
        model, frame, colormap, skin = r.byte(), r.byte(), r.byte(), r.byte()
        origin, angles = [0.0] * 3, [0.0] * 3
        for i in range(3):
            origin[i] = r.coord()
            angles[i] = r.angle()
        return (model, frame, colormap, skin, 0, origin, angles)

    def sound(self, r):
        channel = r.ushort()
        if channel & SND_VOLUME: r.byte()
        if channel & SND_ATTENUATION: r.byte()
        num = r.byte()
        point = tuple(r.coord() for _ in range(3))
        ent = (channel >> 3) & 1023
        self.emit("sound", (ent, channel & 7, self.sound_name(num), point))

    def tent(self, r):
        t = r.byte()
        if t in (0, 1, 3, 4, 7, 8, 10, 11, 13):
            point = tuple(r.coord() for _ in range(3))
            if t == 3:
                self.emit("explosion", point)
            elif t == 11:
                self.emit("teleport", point)
        elif t in (5, 6, 9):                                  # a beam: entity, then two points
            ent = r.short()
            start = tuple(r.coord() for _ in range(3))
            end = tuple(r.coord() for _ in range(3))
            self.emit("beam", (ent, start, end))
        elif t in (2, 12):                                    # gunshot, blood: a count first
            count = r.byte()
            point = tuple(r.coord() for _ in range(3))
            if t == 12:
                self.emit("blood", (count, point))
        else:
            raise ValueError(f"unknown temp entity {t}")

    def delta_usercmd(self, r):
        bits = r.byte()
        a0 = r.angle16() if bits & CM_ANGLE1 else 0.0
        a1 = r.angle16() if bits & CM_ANGLE2 else 0.0
        a2 = r.angle16() if bits & CM_ANGLE3 else 0.0
        if self.protocol <= 26:
            # Moves went as a signed byte, a quarter of the value: why the
            # client still chops them to multiples of 4 (MakeChar, cl_input.c).
            fwd = r.char() * 4 if bits & CM_FORWARD else 0
            side = r.char() * 4 if bits & CM_SIDE else 0
            up = r.char() * 4 if bits & CM_UP else 0
        else:
            fwd = r.short() if bits & CM_FORWARD else 0
            side = r.short() if bits & CM_SIDE else 0
            up = r.short() if bits & CM_UP else 0
        buttons = r.byte() if bits & CM_BUTTONS else 0
        impulse = r.byte() if bits & CM_IMPULSE else 0
        msec = r.byte()
        return ((a0, a1, a2), fwd, side, up, msec, buttons, impulse)

    def playerinfo(self, r):
        num = r.byte()
        if num >= MAX_CLIENTS:
            raise ValueError(f"playerinfo for slot {num}")
        st = PlayerState()
        flags = st.flags = r.ushort()
        st.origin = (r.coord(), r.coord(), r.coord())
        st.frame = r.byte()
        if flags & PF_MSEC:
            st.msec = r.byte()
        if flags & PF_COMMAND:
            st.cmd = self.delta_usercmd(r)
        vel = [0, 0, 0]
        for i in range(3):
            if flags & (PF_VELOCITY1 << i):
                vel[i] = r.short()
        st.velocity = tuple(vel)
        st.model = r.byte() if flags & PF_MODEL else 0
        st.skin = r.byte() if flags & PF_SKINNUM else 0
        st.effects = r.byte() if flags & PF_EFFECTS else 0
        st.weaponframe = r.byte() if flags & PF_WEAPONFRAME else 0
        self.current.players[num] = st

    def delta(self, r, frm, word):
        bits = word & ~511
        if bits & U_MOREBITS:
            bits |= r.byte()
        model, frame, colormap, skin, effects, origin, angles = frm
        origin, angles = list(origin), list(angles)
        if bits & U_MODEL: model = r.byte()
        if bits & U_FRAME: frame = r.byte()
        if bits & U_COLORMAP: colormap = r.byte()
        if bits & U_SKIN: skin = r.byte()
        if bits & U_EFFECTS: effects = r.byte()
        if bits & U_ORIGIN1: origin[0] = r.coord()
        if bits & U_ANGLE1: angles[0] = r.angle()
        if bits & U_ORIGIN2: origin[1] = r.coord()
        if bits & U_ANGLE2: angles[1] = r.angle()
        if bits & U_ORIGIN3: origin[2] = r.coord()
        if bits & U_ANGLE3: angles[2] = r.angle()
        return (model, frame, colormap, skin, effects, origin, angles)

    def packet_entities(self, r, is_delta):
        # The entities are kept by number so a delta can start from them; the
        # byte layout never depends on them, so a missing old frame (a demo
        # recorded mid-game starts with deltas) only loses those entities.
        old = {}
        if is_delta:
            frm = r.byte()
            old = self.entity_frames.get(frm & UPDATE_MASK, {})
        new = {}
        old_numbers = sorted(old)
        oi = 0
        while True:
            word = r.ushort()
            if not word:
                while oi < len(old_numbers):
                    new[old_numbers[oi]] = old[old_numbers[oi]]; oi += 1
                break
            num = word & 511
            while oi < len(old_numbers) and old_numbers[oi] < num:
                new[old_numbers[oi]] = old[old_numbers[oi]]; oi += 1
            if oi < len(old_numbers) and old_numbers[oi] == num:
                base = old[num]; oi += 1
            else:
                base = self.baselines.get(num, (0, 0, 0, 0, 0, [0.0] * 3, [0.0] * 3))
            if word & U_REMOVE:
                continue                                      # the word alone (SV_EmitPacketEntities)
            new[num] = self.delta(r, base, word)
        self.entity_frames[self.incoming & UPDATE_MASK] = new
        if self.keep_entities:
            self.current.entities = new


def set_info(info, key, value):
    parts = info.split("\\")
    if parts and parts[0] == "":
        parts = parts[1:]
    pairs = dict(zip(parts[0::2], parts[1::2]))
    pairs[key] = value
    return "".join(f"\\{k}\\{v}" for k, v in pairs.items())


def read(data, keep_entities=False):
    """Read a whole demo. Returns the QWDemo, with `consumed` and `size` set."""
    d = QWDemo(keep_entities)
    consumed, size = d.read(data)
    d.consumed, d.size = consumed, size
    return d


def demos_in(paths):
    """(label, bytes) for each .qwd named, in a folder, or in a zip."""
    for path in paths:
        if os.path.isdir(path):
            for root, dirs, files in os.walk(path):
                dirs.sort()
                for name in sorted(files):
                    full = os.path.join(root, name)
                    if name.lower().endswith((".qwd", ".zip")):
                        yield from demos_in([full])
        elif path.lower().endswith(".zip"):
            try:
                with zipfile.ZipFile(path) as zf:
                    for member in zf.namelist():
                        if member.lower().endswith(".qwd"):
                            yield f"{os.path.basename(path)}|{member}", zf.read(member)
            except zipfile.BadZipFile:
                continue
        elif path.lower().endswith(".qwd"):
            with open(path, "rb") as f:
                yield os.path.basename(path), f.read()


def main():
    import argparse
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("demos", nargs="+")
    args = ap.parse_args()
    for label, data in demos_in(args.demos):
        try:
            d = read(data)
        except Exception as exc:
            print(f"{label}: unreadable: {exc}")
            continue
        players = sorted({s for pk in d.packets for s in pk.players})
        names = ", ".join(f"{s}:{plain(d.name(s))}" + ("(spec)" if d.is_spectator(s) else "") for s in players)
        span = (d.cmds[-1].time - d.cmds[0].time) if d.cmds else 0.0
        print(f"{label}: protocol {d.protocol} map {d.map} recorder {d.playernum}"
              f"{' spectating' if d.spectator else ''} {plain(d.name(d.playernum))!r}, "
              f"{len(d.cmds)} cmds over {span:.0f} s, {len(d.packets)} packets ({d.dropped} dropped), "
              f"{d.consumed} of {d.size} bytes; players {names}")
    return 0


if __name__ == "__main__":
    sys.exit(main())

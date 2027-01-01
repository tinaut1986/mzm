#!/usr/bin/env python3
"""Writes the web guide's lists of places (platform/3ds/romfs/web/places.json) and of rooms (rooms.json)
from a ROM's room data.

Only positions, room numbers and flags are written: no graphics and no text of the game.
Every ROM region must give the same list; pass them all to check it.

    gen_places.py ROM [ROM ...]
"""
import json
import os
import re
import struct
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "platform", "3ds", "romfs", "web")
AREAS = ["Brinstar", "Kraid", "Norfair", "Ridley", "Tourian", "Crateria", "Chozodia"]
REGIONS = {b"BMXP": "EU", b"BMXE": "US", b"BMXJ": "JP"}
ENTRY_SIZE = 0x3C

# The clipdata of the tanks (include/constants/clipdata.h): in the open, hidden in a block, underwater.
TANK_CLIPS = {base + kind: (kind, how) for how, base in enumerate((0x5C, 0x6C, 0x7C)) for kind in range(4)}
# sNumberOfTanksPerArea (src/data/block_data.c): energy, missile, super missile, power bomb.
TANKS_PER_AREA = [(3, 10, 1, 0), (2, 9, 0, 0), (1, 13, 2, 1), (3, 13, 3, 0), (0, 1, 0, 1), (0, 3, 1, 1), (3, 1, 8, 6)]


def read(path):
    with open(os.path.join(ROOT, path), encoding="utf-8") as f:
        return f.read()


def region_addresses(path, region):
    """The ROM addresses of one region in a generated table of the port."""
    text = read(path)
    start = text.index("case PORT_ROM_REGION_%s:" % region)
    end = text.find("case PORT_ROM_REGION_", start + 10)
    part = text[start:end if end > 0 else len(text)]
    return {m[1]: int(m[2], 16) - 0x08000000
            for m in re.finditer(r"p_(\w+) = .*Port_ResolveRomData\((0x[0-9a-f]+)u\)", part)}


def sprite_names():
    text = read("include/constants/sprite.h")
    body = text[text.index("PSPRITE_UNUSED0"):]
    names = []
    for line in body.splitlines():
        m = re.match(r"\s*(PSPRITE_\w+)", line)
        if m:
            if m[1] == "PSPRITE_COUNT":
                break
            names.append(m[1][8:])
    return names


def rle(src):
    """RoomRleDecompress (src/room.c) of a map of halfwords."""
    dst = bytearray(0x3000)
    i = 0
    for half in range(2):
        d = half
        wide = src[i] != 1
        i += 1
        top = 0x8000 if wide else 0x80
        while True:
            n = (src[i] << 8 | src[i + 1]) if wide else src[i]
            i += 2 if wide else 1
            if n == 0:
                break
            if n & top:
                n &= top - 1
                for _ in range(n):
                    dst[d] = src[i]
                    d += 2
                i += 1
            else:
                for _ in range(n):
                    dst[d] = src[i]
                    i += 1
                    d += 2
    return dst


class Rom:
    def __init__(self, path):
        with open(path, "rb") as f:
            self.data = f.read()
        self.region = REGIONS[self.data[0xAC:0xB0]]
        self.rooms = region_addresses("port/generated/rooms_data_rom.c", self.region)
        self.sets = region_addresses("port/generated/spriteset_rom.c", self.region)
        self.swaps = region_addresses("port/generated/hatch_data_rom.c", self.region)["sEventBasedConnections"]
        self.names = sprite_names()

    def u32(self, at):
        return struct.unpack_from("<I", self.data, at)[0]

    def sprites(self, at, spriteset):
        """[(name, x, y)] of a room's sprite list with one of its spritesets."""
        kinds = []
        s = self.sets.get("sSpriteset%d" % spriteset)
        while s is not None and self.data[s]:
            kinds.append(self.names[self.data[s]])
            s += 2
        found = []
        while self.data[at] != 0xFF:
            y, x, slot = self.data[at:at + 3]
            slot = (slot & 0xF) - 1
            if 0 <= slot < len(kinds):
                found.append((kinds[slot], x, y))
            at += 3
        return found

    def room(self, area, index):
        e = self.rooms["s%sRoomEntries" % AREAS[area]] + index * ENTRY_SIZE
        clip = self.u32(e + 0x14) - 0x08000000
        w, h = self.data[clip], self.data[clip + 1]
        blocks = rle(self.data[clip + 2:clip + 2 + 0x3000])
        sets = [(0, self.u32(e + 0x20), self.data[e + 0x24])]
        for event, pointer, number in ((0x25, 0x28, 0x2C), (0x2D, 0x30, 0x34)):
            if self.data[e + event]:
                sets.append((self.data[e + event], self.u32(e + pointer), self.data[e + number]))
        return {
            "w": w, "h": h, "mapX": self.data[e + 0x35], "mapY": self.data[e + 0x36],
            "clip": [blocks[i * 2] | blocks[i * 2 + 1] << 8 for i in range(w * h)],
            "sprites": [(event, s) for event, p, n in sets for s in self.sprites(p - 0x08000000, n)],
        }


def tile(room, x, y):
    """The map square of a block, as MinimapUpdateForCollectedItem and the like work it out."""
    return room["mapX"] + max(0, x - 2) // 15, room["mapY"] + max(0, y - 2) // 10


def room_counts():
    text = read("include/data/rooms_data.h")
    return [int(re.search(r"s%sRoomEntries\[(\d+)\]" % a, text)[1]) for a in AREAS]


def tanks(rom):
    found = []
    for area, count in enumerate(room_counts()):
        for index in range(count):
            r = rom.room(area, index)
            for i, c in enumerate(r["clip"]):
                if c in TANK_CLIPS:
                    kind, how = TANK_CLIPS[c]
                    x, y = i % r["w"], i // r["w"]
                    found.append([area, index, kind, x, y, *tile(r, x, y), how])
    return found


def merge(found):
    """Rooms that replace one another (before and after an event) hold the same tank: one entry, all its rooms."""
    merged = {}
    for area, room, kind, x, y, mx, my, how in found:
        merged.setdefault((area, kind, x, y, mx, my, how), []).append(room)
    return [[area, rooms, kind, x, y, mx, my, how] for (area, kind, x, y, mx, my, how), rooms in merged.items()]


# The sprite that stands for each ability. The charge beam is what Deorem leaves (BOSSES).
ABILITIES = {"CHOZO_STATUE_LONG": "long", "CHOZO_STATUE_ICE": "ice", "CHOZO_STATUE_WAVE": "wave",
             "CHOZO_STATUE_PLASMA_BEAM": "plasma", "CHOZO_STATUE_BOMB": "bombs", "CHOZO_STATUE_HIGH_JUMP": "highjump",
             "CHOZO_STATUE_SPEEDBOOSTER": "speed", "CHOZO_STATUE_SPACE_JUMP": "spacejump",
             "CHOZO_STATUE_SCREW": "screw", "CHOZO_STATUE_VARIA": "varia", "CHOZO_STATUE_GRAVITY": "gravity",
             "MORPH_BALL": "morph", "POWER_GRIP": "grip", "DEOREM_FIRST_LOCATION": "charge"}
# Sprite: name in the page's texts, event of its defeat.
BOSSES = {"DEOREM_FIRST_LOCATION": ("deorem", "CHARGE_BEAM_OBTAINED"), "ACID_WORM": ("acidworm", "ACID_WORM_KILLED"),
          "KRAID": ("kraid", "KRAID_KILLED"), "IMAGO_LARVA_RIGHT": ("larva", "CATERPILLAR_KILLED"),
          "IMAGO_COCOON": ("cocoon", "IMAGO_COCOON_KILLED"), "IMAGO": ("imago", "IMAGO_KILLED"),
          "RIDLEY": ("ridley", "RIDLEY_KILLED"), "MOTHER_BRAIN": ("motherbrain", "MOTHER_BRAIN_KILLED"),
          "RUINS_TEST": ("ruins", "FULLY_POWERED_SUIT_OBTAINED"),
          "MECHA_RIDLEY": ("mecharidley", "MECHA_RIDLEY_KILLED")}
STATIONS = {"SAVE_PLATFORM": "save", "SAVE_PLATFORM_CHOZODIA": "save", "MAP_STATION": "map", "GUNSHIP": "ship"}


def events():
    text = read("include/constants/event.h")
    return {n: i for i, n in enumerate(re.findall(r"^    EVENT_(\w+),", text[text.index("EVENT_NONE") - 4:], re.M))}


def sprite_places(rom):
    abilities, bosses, stations = {}, {}, {}
    number = events()
    for area, count in enumerate(room_counts()):
        for index in range(count):
            r = rom.room(area, index)
            for _, (name, x, y) in r["sprites"]:
                at = [area, *tile(r, x, y)]
                if name in ABILITIES:
                    abilities.setdefault(ABILITIES[name], [ABILITIES[name], *at])
                if name in BOSSES:
                    key, event = BOSSES[name]
                    bosses.setdefault(key, [key, number[event], *at])
                if name in STATIONS:
                    stations.setdefault(tuple(at), [STATIONS[name], *at, *([x, y] if name == "GUNSHIP" else [])]) # its block
    assert len(abilities) == len(ABILITIES) and len(bosses) == len(BOSSES)
    return list(abilities.values()), list(bosses.values()), list(stations.values())


LIFT_CLIPS = ({0x29, 0x2A}, {0x27, 0x28})  # CLIPDATA_ELEVATOR_UP, _DOWN; without a platform, CLIPDATA_VERTICAL_*


def lift_end(rom, area, index, y):
    """[area, x, y] of a lift's station. The table's x is not used: Crateria's to Brinstar says 14 and its room is at 9."""
    r = rom.room(area, index)
    for clips in LIFT_CLIPS:
        at = [(i % r["w"], i // r["w"]) for i, c in enumerate(r["clip"]) if c in clips]
        if at:
            x, row = tile(r, *at[len(at) // 2])
            assert clips is not LIFT_CLIPS[0] or row == y, (AREAS[area], index)
            return [area, x, y]
    raise AssertionError((AREAS[area], index))


def elevators(rom):
    """sElevatorRoomPairs: [area, x, y, area, x, y] of each lift, once; the upper end first."""
    text = read("src/data/clipdata_data.c")
    body = text[text.index("sElevatorRoomPairs["):]
    body = body[:body.index("\n};")]
    found = []
    for block in body.split("[ELEVATOR_ROUTE_")[3:]:
        v = dict(re.findall(r"\.(\w+) = (\w+)", block))
        pair = [n for end in "12" for n in
                lift_end(rom, AREAS.index(v["area" + end][5:].capitalize()), int(v["room" + end]), int(v["mapY" + end]))]
        if pair not in found:
            found.append(pair)
    return found


def places(rom):
    abilities, bosses, stations = sprite_places(rom)
    found = merge(tanks(rom))
    for area, expected in enumerate(TANKS_PER_AREA):
        counted = tuple(sum(1 for t in found if t[0] == area and t[2] == kind) for kind in range(4))
        assert counted == expected, (AREAS[area], counted, expected)
    return {"areas": AREAS, "tanks": found, "abilities": abilities, "bosses": bosses, "stations": stations,
            "lifts": elevators(rom)}


SWAP_COUNT = 41        # sEventBasedConnections
CHOZODIA = AREAS.index("Chozodia")
DOOR_LEAVES_SHIP, DOOR_ENTERS_SHIP = 5, 6     # DoorType


def doors(rom, area):
    """(type, room, room it leads to, whether events can change that) of each door."""
    count = int(re.search(r"s%sDoors\[(\d+)\]" % AREAS[area], read("include/data/rooms_data.h"))[1])
    at = rom.rooms["s%sDoors" % AREAS[area]]
    all_doors = [rom.data[at + i * 12:at + i * 12 + 12] for i in range(count)]
    return [(d[0] & 15, d[1], all_doors[d[6]][1] if d[6] < count else None, bool(d[0] & 0x20)) for d in all_doors]


def swaps(rom):
    """[area, room, event, room]: once the event has happened the doors to the first room lead to the second.
    In the order the game looks at them (ConnectionFindEventBasedDoor): the first whose event has happened wins."""
    found = []
    for i in reversed(range(SWAP_COUNT)):
        area, door, event, to = rom.data[rom.swaps + i * 4:rom.swaps + i * 4 + 4]
        all_doors = doors(rom, area)
        if not all_doors[door][3]:
            continue        # never looked at
        entry = [area, all_doors[door][2], event, all_doors[to][1]]
        if entry not in found and entry[1] != entry[3]:
            found.append(entry)
    return found


def ship_rooms(rom):
    """Chozodia's rooms with the mother ship's doors (gUseMotherShipDoors): from the doors that turn them on
    and off, through every other door."""
    ship, todo, all_doors = {}, [], doors(rom, CHOZODIA)
    for kind, room, to, _ in all_doors:
        if kind in (DOOR_LEAVES_SHIP, DOOR_ENTERS_SHIP):
            todo += [(room, kind == DOOR_LEAVES_SHIP), (to, kind == DOOR_ENTERS_SHIP)]
    links = [(room, to) for kind, room, to, _ in all_doors if kind in (2, 3, 4)]
    links += [(a, b) for area, a, _, b in swaps(rom) if area == CHOZODIA]
    while todo:
        room, inside = todo.pop()
        if room in ship:
            assert ship[room] == inside, room
            continue
        ship[room] = inside
        todo += [(to, inside) for here, to in links if here == room]
    return {room for room, inside in ship.items() if inside}


def rooms(rom):
    """Of each room: tileset, map square, size in squares, the properties of backgrounds 0, 2 and 3 (BgProperty),
    how background 3 scrolls, transparency, and whether it has the mother ship's doors."""
    ship = ship_rooms(rom)
    all_areas = []
    for area, count in enumerate(room_counts()):
        base = rom.rooms["s%sRoomEntries" % AREAS[area]]
        found = []
        for index in range(count):
            e = rom.data[base + index * ENTRY_SIZE:base + (index + 1) * ENTRY_SIZE]
            r = rom.room(area, index)
            assert (r["w"] - 4) % 15 == 0 and (r["h"] - 4) % 10 == 0
            found.append([e[0], e[0x35], e[0x36], (r["w"] - 4) // 15, (r["h"] - 4) // 10, e[1], e[3], e[4], e[0x1C], e[0x1D],
                          int(area == CHOZODIA and index in ship)])
        all_areas.append(found)
    return {"rooms": all_areas, "swaps": swaps(rom)}


def write(name, lists):
    assert all(l == lists[0] for l in lists), "the regions differ"
    path = os.path.join(OUT, name)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("{" + ",\n".join('"%s":%s' % (k, json.dumps(v, separators=(",", ":"))) for k, v in lists[0].items()) + "}\n")
    print(", ".join("%s %d" % (k, len(v)) for k, v in lists[0].items()), "->", os.path.relpath(path, ROOT))


def main():
    if not sys.argv[1:]:
        sys.exit(__doc__)
    roms = [Rom(p) for p in sys.argv[1:]]
    os.makedirs(OUT, exist_ok=True)
    write("places.json", [places(r) for r in roms])
    write("rooms.json", [rooms(r) for r in roms])


if __name__ == "__main__":
    main()

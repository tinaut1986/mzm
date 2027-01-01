# Web guide

OPTIONS -> WEB GUIDE (`web_guide=0|1` in `mzm3ds.ini`, `mzm-vita.ini` or `mzm-wiiu.ini`, off by default; 3DS, PS Vita and Wii U, not the PC builds). While it is on the button shows an
address such as `192.168.1.50:8080`; a browser on the same network that opens it sees the game in progress: the seven
areas' maps drawn with the game's own tiles, Samus on them, the tanks and abilities, bosses, stations and elevators,
the percentage and the equipment. The panel has two tabs: the places of the
area on the map, and the equipment of the whole game (what is left and what the player has, each with its area; clicking
one takes the map to it). What is taken carries a green check.
The icons are the game's own (`/icons`: pause screen, tanks and sprites, still packed); only the elevators and the bosses
without one in the game have one drawn for the page. In the real rooms Samus's ship is drawn in its place and size. The page is in the game's language (English for
the Japanese ones).

Two buttons over the map choose what is drawn: the game's own pause map, or the **real rooms** with the ROM's graphics,
from the whole area down to four times the size of the GBA's pixels. The browser remembers the choice. Only the visited
squares of a room show; with "Show what I have not found" the others show too, dimmed. Until a room has arrived, and
where there is none, the game's map shows faintly.

What the player has not found yet stays hidden until "Show what I have not found" is ticked. The first time the page
takes it from the console's own spoiler option; after that the browser remembers it. With RetroAchievements hardcore on,
the list of places is refused (403) and the page shows only what the game itself shows: visited squares and downloaded
maps.

It is read only: it answers `GET` and nothing a browser sends changes the game. There is no password, so anyone on the
same network can open it while it is on.

## Pieces

| File | What it is |
|---|---|
| `port/web/port_web_guide_server.c` | the server: one thread below the game's priority, non-blocking sockets, six connections at most, at most 4 KB per nap. Knows nothing of Metroid or of the console. |
| `port/web/port_web_guide_host.h` | what the server asks of the system: network, address, thread, clock, the page's files. |
| `platform/3ds/source/web_guide_3ds.c` | that, on the 3DS: the thread on core 1 when the app has a share of it, the page in the romfs. |
| `platform/pc/source/web_guide_pc.c` | that, on the Vita and the Wii U: an SDL thread, the page inside the program (`tools/web-guide/embed_pages.py`). |
| `port/web/port_web_guide_game.c` | the game half: writes the messages and says which pieces of memory `/map` and the rooms are. Its interface is `port_web_guide.h`. |
| `platform/3ds/romfs/web/index.html` | the page: map, panel, connection. Knows areas made of squares and things on them, not Metroid. |
| `platform/3ds/romfs/web/game.js` | what the page has to know of Zero Mission: names, texts, icons, how the map is drawn, when a thing is taken. |
| `platform/3ds/romfs/web/rooms.js` | unpacks and draws a room; no page and no canvas in it. |
| `platform/3ds/romfs/web/rooms.json` | the list of rooms, written by the same tool. |
| `platform/3ds/romfs/web/places.json` | where everything is, written by `tools/web-guide/gen_places.py`. |

Another game with the same kind of map (Super Metroid) needs its own game half, `game.js`, `places.json` and, for its real rooms, `rooms.js`
and `rooms.json` (without `Game.rooms` the page has only the map).

## Requests

| Request | Answer |
|---|---|
| `/`, `/game.js`, `/rooms.js` | the page, no outside resources |
| `/places` | `places.json` (3 KB); 403 in hardcore |
| `/map` | 27296 bytes, straight from the ROM's data: 400 tiles of 32 bytes, 5 palettes of 16 BGR555 colours, 7 maps of 32x32 u16 entries |
| `/rooms` | `rooms.json` (9 KB) |
| `/common` | tiles and palettes every room has: doors (Zebes's and the mother ship's) and tanks |
| `/tiles/N` | tileset N: graphics and background (LZ77), palettes, blocks, 16 animated tiles; 10-45 KB |
| `/room/A/R` | the backgrounds of room R of area A, packed as in the ROM; 6 KB at most |
| `/events` | server-sent events, one connection per page |
| anything else | 404; another method, 405 |

Events, each sent when it changes: `meta` (version, language, whether places are allowed, the spoiler option), `map`
(visited squares, a u32 per row as hex) and `state` (percentage, time, energy and ammo, beams, suits, downloaded maps,
events, collected items) at most once a second, `position` (area, room, square in hundredths) at most every 250 ms.
With no game in progress `state` and `position` are `{"game":0}` and the page keeps the last game it saw.

A tank counts as taken when the game's list of collected items has its room and block; an ability by the equipment; a
boss by its event. The percentage is the game's own formula.

## The real rooms

The console unpacks nothing: `/common`, `/tiles/N` and `/room/A/R` are pieces of the ROM one after the other, behind a
u32 with how many there are and a u32 with the size of each. The size of a packed piece is found by following it. The
page asks for two rooms at a time, the nearest to the middle of the view first, and the browser keeps them (the
address carries the version).

`rooms.js` does what `RoomLoadTileset`, `RoomLoadBackgrounds` and `TransparencySetRoomEffectsTransparency` do. It
differs from the game in a few things:

- background 3 scrolls slower than the room, so on a flat picture it is repeated; the sky with mountains shows once,
  at the bottom;
- no enemies, no weather or fog made of a plain tilemap (background 0 with `BG_PROP_LZ77_COMPRESSED`, 8 rooms), no
  palette animation; a tank that was taken still shows under its green check;
- a square that is only rock is left empty, because another room is often in that place.

Some rooms take the place of others once something has happened (`sEventBasedConnections`). `rooms.json` has those
changes and the page follows the game's events; the room Samus is in always shows.

## The lists of places and rooms

`tools/web-guide/gen_places.py ROM [ROM ...]` reads the rooms' data of a ROM (positions only, no game art or text) and
writes `places.json` and `rooms.json` (tileset, position, size and properties of each room). It stops if the tanks of an area are not as many as the game's own table says, or if two ROMs
differ: the European, American and Japanese ones give the same 86 tanks, 14 abilities, 10 bosses, 35 stations and 7
elevators.

## Cost

Old 3DS (2DS), debug build, 2026-12-31: Samus walking by script in Brinstar's first room, WIDE + AI, from one save
state, ~16 s a run with the frame-time recorder. "Late" is over 25 ms.

| Web guide | fps | p99 ms | late |
|---|---|---|---|
| off (three runs) | 56.99, 57.00, 56.98 | 34.9, 34.9, 35.0 | 5.0 % |
| on, no page (two runs) | 56.96, 56.99 | 35.0, 34.9 | 5.0 % |
| one page (two runs) | 56.93, 57.00 | 34.9, 34.9 | 5.1 %, 5.0 % |
| one page, and another client downloading everything without a pause (two runs) | 56.88, 56.99 | 35.1, 35.0 | 5.2 %, 5.0 % |

Rooms being loaded do cost something, while they load (each one is asked for once, then the browser keeps it). A heavier
scene, Tourian's room 5, ~13 s a run, one page open and rooms and tilesets asked for without a pause, two at a time:

| Web guide | fps | p99 ms | late |
|---|---|---|---|
| on, no page (three runs) | 52.99, 53.24, 53.85 | 35.8, 35.8, 35.6 | 12-13 %, 11 % |
| rooms loading, 54-57 KB/s (two runs) | 50.54, 50.39 | 36.6, 37.1 | 18 %, 19 % |
| the same with 25 ms naps instead of 10, 46 KB/s (one run) | 50.29 | 36.7 | 19 % |

The one late frame in twenty of the first scene is there with the guide off. `/map`, the largest answer, takes 0.4 s.
PS Vita, 2027-01-01, production build, standing in a room of Ridley: 60 fps with a page open and rooms and tilesets being
downloaded all the time (144 KB/s). The Vita's overlay holds the game, so the server is also ticked from there.

Wii U: only tried in Cemu, never on a console; its speed there says nothing. It is big-endian and the page expects the
GBA's order: the game half takes ROM data from the untouched copy and swaps the palettes and the unpacked minimaps
(`LittleEndian`, `WebGuideGame_Prepare`). The check is that all 401 answers (pages, `/map`, every tileset and every room,
EU ROM) are the same bytes as the 3DS's; the Vita's are too.

Not measured: the New 3DS, boss fights, a weak Wi-Fi signal, hours with a page open.

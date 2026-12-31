# Web guide

OPTIONS -> WEB GUIDE (`web_guide=0|1` in `mzm3ds.ini`, off by default; 3DS only). While it is on the button shows an
address such as `192.168.1.50:8080`; a browser on the same network that opens it sees the game in progress: the seven
areas' maps drawn with the game's own tiles, Samus on them, the tanks and abilities, bosses, stations and elevators,
the percentage and the equipment. What is taken carries a green check. The page is in the game's language (English for
the Japanese ones).

What the player has not found yet stays hidden until "Show what I have not found" is ticked. The first time the page
takes it from the console's own spoiler option; after that the browser remembers it. With RetroAchievements hardcore on,
the list of places is refused (403) and the page shows only what the game itself shows: visited squares and downloaded
maps.

It is read only: it answers `GET` and nothing a browser sends changes the game. There is no password, so anyone on the
same network can open it while it is on.

## Pieces

| File | What it is |
|---|---|
| `platform/3ds/source/web_guide_3ds.c` | the server: one thread below the game's priority (core 1 when the app has a share of it), non-blocking sockets, six connections at most, at most 4 KB per nap. Knows nothing of Metroid. |
| `port/web/port_web_guide_game.c` | the game half: writes the messages and says which pieces of memory `/map` is. Its interface is `port_web_guide.h`. |
| `platform/3ds/romfs/web/index.html` | the page: map, panel, connection. Knows areas made of squares and things on them, not Metroid. |
| `platform/3ds/romfs/web/game.js` | what the page has to know of Zero Mission: names, texts, icons, how the map is drawn, when a thing is taken. |
| `platform/3ds/romfs/web/places.json` | where everything is, written by `tools/web-guide/gen_places.py`. |

Another game with the same kind of map (Super Metroid) needs its own game half, `game.js` and `places.json`.

## Requests

| Request | Answer |
|---|---|
| `/`, `/game.js` | the page, no outside resources |
| `/places` | `places.json` (3 KB); 403 in hardcore |
| `/map` | 27296 bytes, straight from the ROM's data: 400 tiles of 32 bytes, 5 palettes of 16 BGR555 colours, 7 maps of 32x32 u16 entries |
| `/events` | server-sent events, one connection per page |
| anything else | 404; another method, 405 |

Events, each sent when it changes: `meta` (version, language, whether places are allowed, the spoiler option), `map`
(visited squares, a u32 per row as hex) and `state` (percentage, time, energy and ammo, beams, suits, downloaded maps,
events, collected items) at most once a second, `position` (area, room, square in hundredths) at most every 250 ms.
With no game in progress `state` and `position` are `{"game":0}` and the page keeps the last game it saw.

A tank counts as taken when the game's list of collected items has its room and block; an ability by the equipment; a
boss by its event. The percentage is the game's own formula.

## The list of places

`tools/web-guide/gen_places.py ROM [ROM ...]` reads the rooms' data of a ROM (positions only, no game art or text) and
writes `places.json`. It stops if the tanks of an area are not as many as the game's own table says, or if two ROMs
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

The one late frame in twenty of that scene is there with the guide off. `/map`, the largest answer, takes 0.4 s.
Not measured: the New 3DS, boss fights, a weak Wi-Fi signal, hours with a page open.

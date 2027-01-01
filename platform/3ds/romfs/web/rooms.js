/* Draws Metroid: Zero Mission's rooms from what the console sends of the ROM, still packed: the
 * browser does the unpacking (src/room.c is the reference). No page and no canvas here. */
"use strict";
const Rooms = (() => {
  const SQUARE_W = 240, SQUARE_H = 160;   // a map square in pixels: one screen
  const BORDER = 2;                       // blocks around every room that the camera never shows
  const RLE = 0x10, FROM_BOTTOM = 0x46, OPAQUE = 0x12; // BgProperty
  const VRAM = 0x4000, VRAM_END = 0x10000, MAIN = 0, BACK = 0x4000; // character bases of the layers, from VRAM
  /* Tilesets with the sky and its mountains behind: it shows once, at the bottom of the room. The others'
   * backgrounds are walls, which repeat. */
  const SKY = new Set([11, 36, 47, 49, 50, 67, 70, 71]);
  const ROCK = 0xff3a1000, BLACK = 0xff000000; // what fills the squares with nothing in them
  const EVB = [0, 3, 6, 9, 11, 13, 16], EVA = [7, 10, 13, 16];

  /* An answer: how many pieces, the size of each, and the pieces. */
  function pieces(buffer) {
    const view = new DataView(buffer), count = view.getUint32(0, true), list = [];
    for (let i = 0, at = 4 + count * 4; i < count; ++i) {
      const size = view.getUint32(4 + i * 4, true);
      list.push(new Uint8Array(buffer, at, size));
      at += size;
    }
    return list;
  }

  function lz77(src) {
    const size = src[1] | src[2] << 8 | src[3] << 16, out = new Uint8Array(size);
    for (let i = 4, o = 0; o < size;) {
      const flags = src[i++];
      for (let bit = 0x80; bit && o < size; bit >>= 1) {
        if (flags & bit) {
          const length = (src[i] >> 4) + 3, back = ((src[i] & 15) << 8 | src[i + 1]) + 1;
          i += 2;
          for (let k = 0; k < length && o < size; ++k, ++o) out[o] = out[o - back];
        } else {
          out[o++] = src[i++];
        }
      }
    }
    return out;
  }

  /* RoomRleDecompress: the low bytes of every block, then the high ones. */
  function blocks(src) {
    const out = new Uint16Array(src[0] * src[1]);
    let i = 2;
    for (let shift = 0; shift < 16; shift += 8) {
      const wide = src[i++] !== 1, repeat = wide ? 0x8000 : 0x80;
      for (let o = 0;;) {
        let n = wide ? src[i] << 8 | src[i + 1] : src[i];
        i += wide ? 2 : 1;
        if (!n) break;
        const same = n & repeat;
        for (n &= repeat - 1; n; --n) out[o++] |= src[same ? i : i++] << shift;
        if (same) ++i;
      }
    }
    return { width: src[0], height: src[1], at: out };
  }

  const halfwords = bytes => Uint16Array.from({ length: bytes.length >> 1 }, (_, i) => bytes[i * 2] | bytes[i * 2 + 1] << 8);
  const colour = c => (0xff000000 | Math.round((c >> 10 & 31) * 255 / 31) << 16 | Math.round((c >> 5 & 31) * 255 / 31) << 8 | Math.round((c & 31) * 255 / 31)) >>> 0;

  /* Video memory and palettes as RoomLoadTileset leaves them. `common`: tiles and palettes of the
   * normal doors, the same of the mother ship's, and the tanks. */
  function tileset(answer, common, ship) {
    const [graphics, background, palette, tilemap, ...animated] = answer;
    const vram = new Uint8Array(VRAM_END - VRAM), put = (bytes, at) => vram.set(bytes.subarray(0, VRAM_END - at), at - VRAM);
    put(lz77(graphics), 0x5800);
    put(common[ship ? 2 : 0], 0x4800);
    const back = lz77(background);
    put(back, 0xfde0 - back.length);
    vram.fill(0, 0xffe0 - VRAM);
    animated.forEach((bytes, i) => { if (bytes.length) put(bytes, 0x4000 + i * 0x80); });
    for (let i = 0; i < 4; ++i) if (animated[12 + i]?.length) put(animated[12 + i], 0xff60 - 0x180 + i * 0x80);
    for (let kind = 0; kind < 4; ++kind) put(common[4].subarray(kind * 0x200, kind * 0x200 + 0x80), 0x4820 + kind * 0x80);
    const colours = new Uint32Array(256);
    halfwords(common[ship ? 3 : 1]).forEach((c, i) => { if (i && i < 48) colours[i] = colour(c); });
    halfwords(palette).forEach((c, i) => { if (i >= 16 && i + 32 < 256) colours[i + 32] = colour(c); });
    return { vram, colours, blocks: halfwords(tilemap) };
  }

  /* One 8x8 tile on the room's picture; `eva` mixes it with what is behind (sixteenths). */
  function tile(out, width, height, x, y, entry, base, set, eva, evb) {
    const at = base + (entry & 0x3ff) * 32, bank = entry >> 12 << 4;
    if (at + 32 > set.vram.length) return;
    for (let i = 0; i < 64; ++i) {
      const px = x + (i & 7), py = y + (i >> 3);
      if (px < 0 || py < 0 || px >= width || py >= height) continue;
      const tx = entry & 0x400 ? 7 - (i & 7) : i & 7, ty = entry & 0x800 ? 7 - (i >> 3) : i >> 3;
      const pair = set.vram[at + ty * 4 + (tx >> 1)], index = tx & 1 ? pair >> 4 : pair & 15;
      if (!index) continue;
      const front = set.colours[bank + index], o = py * width + px;
      if (eva === 16 && !evb) { out[o] = front; continue; }
      const behind = out[o];
      let mixed = 0xff000000;
      for (let s = 0; s < 24; s += 8) mixed |= Math.min(255, (front >> s & 255) * eva + (behind >> s & 255) * evb >> 4) << s;
      out[o] = mixed >>> 0;
    }
  }

  /* Which layer is in front: [0, 1, 2] from the front to the back (TransparencySetRoomEffectsTransparency). */
  function order(transparency) {
    if (transparency <= 4 || transparency > 0x33 || transparency % 4 === 0) return [0, 1, 2];
    return transparency % 4 === 3 ? [1, 2, 0] : [1, 0, 2];
  }

  /* A room's picture: { width, height, pixels, empty }, without its border. */
  function picture(room, answer, set) {
    const width = room.w * SQUARE_W, height = room.h * SQUARE_H, pixels = new Uint32Array(width * height).fill(0xff000000);
    const back = answer[3];
    if (back.length) {
      const map = halfwords(lz77(back.subarray(4))), wide = back[0] & 1 ? 64 : 32, tall = back[0] & 2 ? 64 : 32;
      const sky = SKY.has(room.tileset), low = tall * 8 - SQUARE_H; // the lowest the screen goes on it
      let from = 0;                       // the background's line at the top of the room
      if (room.back === FROM_BOTTOM) from = low - (height - SQUARE_H);
      else if (sky && room.scroll) from = Math.min(low, height - SQUARE_H >> 1) - (height - SQUARE_H);
      for (let y = -(from & 7); y < height; y += 8) for (let x = 0; x < width; x += 8) {
        const column = (x >> 3) % wide, line = y + from >> 3;
        const row = sky ? Math.max(0, line) % tall : (line % tall + tall) % tall;
        const screen = (column >> 5) + (row >> 5) * (wide >> 5);
        tile(pixels, width, height, x, y, map[screen * 1024 + (row & 31) * 32 + (column & 31)], BACK, set, 16, 0);
      }
    }
    const t = room.transparency, mixes = t >= 8 && t <= 0x33 && room.front !== OPAQUE;
    for (const layer of order(t).reverse()) {
      if (!answer[layer].length) continue;
      let eva = 16, evb = 0;
      if (layer === 0 && mixes) {
        if (t < 0x18) { eva = EVA[t - 8 >> 2]; evb = 16; }
        else { evb = EVB[t - 0x18 >> 2]; eva = 16 - evb; }
      }
      const map = blocks(answer[layer]);
      for (let by = BORDER; by < map.height - BORDER; ++by) for (let bx = BORDER; bx < map.width - BORDER; ++bx) {
        const block = map.at[by * map.width + bx] * 4;
        for (let k = 0; k < 4; ++k)
          tile(pixels, width, height, (bx - BORDER) * 16 + (k & 1) * 8, (by - BORDER) * 16 + (k >> 1) * 8, set.blocks[block + k], MAIN, set, eva, evb);
      }
    }
    return { width, height, pixels, empty: clearFilled(room, width, pixels) };
  }

  /* A map square that is only the inside of the rock, often where another room is, is left empty.
   * Returns those squares, counted by rows. */
  function clearFilled(room, width, pixels) {
    const empty = new Set();
    for (let sy = 0; sy < room.h; ++sy) for (let sx = 0; sx < room.w; ++sx) {
      const start = sy * SQUARE_H * width + sx * SQUARE_W, first = pixels[start];
      let same = first === ROCK || first === BLACK;
      for (let y = 0; same && y < SQUARE_H; ++y) for (let x = 0; x < SQUARE_W; ++x)
        if (pixels[start + y * width + x] !== first) { same = false; break; }
      if (!same) continue;
      empty.add(sy * room.w + sx);
      for (let y = 0; y < SQUARE_H; ++y) pixels.fill(0, start + y * width, start + y * width + SQUARE_W);
    }
    return empty;
  }

  /* The list of rooms (rooms.json, written by tools/web-guide/gen_places.py). */
  function list(json) {
    const areas = json.rooms.map(rooms => rooms.map(([tileset, x, y, w, h, front, middle, back, scroll, transparency, ship], room) =>
      ({ room, tileset, x, y, w, h, front, middle, back, scroll, transparency, ship: ship === 1 })));
    return { areas, swaps: json.swaps };
  }

  /* The rooms of an area as the game's events have left them: some take the place of others. */
  function present(all, area, happened) {
    const gone = new Set(), instead = new Set(), looked = new Set();
    for (const [at, room, event, other] of all.swaps) {
      if (at !== area) continue;
      if (!instead.has(other)) gone.add(other);
      if (looked.has(room) || !happened(event)) continue;
      looked.add(room);                   // the first whose event has happened wins
      gone.add(room);
      gone.delete(other);
      instead.add(other);
    }
    return all.areas[area].filter(r => !gone.has(r.room));
  }

  return { SQUARE_W, SQUARE_H, lz77, halfwords, colour, pieces, tileset, picture, list, present };
})();

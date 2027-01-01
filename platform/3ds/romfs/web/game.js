/* What the web guide's page (index.html) has to know of Metroid: Zero Mission. The page itself only
 * knows areas made of squares, things on them and what the game says of each, so another game with
 * the same kind of map needs another file like this one and nothing else. */
"use strict";
const Game = (() => {
  const SIZE = 32;                 // squares on each side of an area's map
  const TILES = 400 * 32, PALETTE = 160, EMPTY = 0x140;
  const KIND_BY_TYPE = { 1: "missile", 2: "energy", 3: "super", 4: "power" }; // ItemType
  const TANKS = ["energy", "missile", "super", "power"];                       // the list of places' order
  const BEAMS = { long: 1, ice: 2, wave: 4, plasma: 8, charge: 16, bombs: 128 };
  const SUITS = { highjump: 1, speed: 2, spacejump: 4, screw: 8, varia: 16, gravity: 32, morph: 64, grip: 128 };
  const DIFFICULTY = ["easy", "normal", "hard"];

  /* 9x9 pictures, a letter for each colour: only of what the game has no icon for. The rest are its own (loadPictures). */
  const ICONS = {
    boss: [".wwwwwww.", "wrrrrrrrw", "wrkkrkkrw", "wrkkrkkrw", "wrrrkrrrw", ".wrrrrrw.", ".wrkrkrw.", ".wrkrkrw.", ".wwwwwww."],
    lift: ["....w....", "...wcw...", "..wcccw..", ".wwwcwww.", "...wcw...", ".wwwcwww.", "..wcccw..", "...wcw...", "....w...."],
  };
  const COLOURS = { w: "#f4f6ff", r: "#f0405c", c: "#1c7cf0", k: "#1a0a10" };

  /* English, Spanish, German, French, Italian, Portuguese; the game's language numbers below. */
  const LANGS = ["en", "es", "de", "fr", "it", "pt"];
  const LANG_OF_GAME = [0, 0, 0, 2, 3, 4, 1, 5];
  const TEXT = {
    energy: ["Energy Tank", "Tanque de energía", "Energietank", "Réservoir d'énergie", "Serbatoio d'energia", "Tanque de energia"],
    missile: ["Missile Tank", "Tanque de misiles", "Raketentank", "Réservoir de missiles", "Serbatoio di missili", "Tanque de mísseis"],
    super: ["Super Missile Tank", "Tanque de supermisiles", "Super-Raketentank", "Réservoir de super missiles", "Serbatoio di super missili", "Tanque de supermísseis"],
    power: ["Power Bomb Tank", "Tanque de bombas de energía", "Superbombentank", "Réservoir de super bombes", "Serbatoio di superbombe", "Tanque de superbombas"],
    energyMany: ["Energy", "Energía", "Energie", "Énergie", "Energia", "Energia"],
    missileMany: ["Missiles", "Misiles", "Raketen", "Missiles", "Missili", "Mísseis"],
    superMany: ["Super Missiles", "Supermisiles", "Super-Raketen", "Super missiles", "Super missili", "Supermísseis"],
    powerMany: ["Power Bombs", "Bombas de energía", "Superbomben", "Super bombes", "Superbombe", "Superbombas"],
    abilityMany: ["Abilities", "Mejoras", "Fähigkeiten", "Améliorations", "Potenziamenti", "Melhorias"],
    bossMany: ["Bosses", "Jefes", "Bosse", "Boss", "Boss", "Chefes"],
    stationMany: ["Stations", "Estaciones", "Stationen", "Stations", "Stazioni", "Estações"],
    liftMany: ["Elevators", "Ascensores", "Aufzüge", "Ascenseurs", "Ascensori", "Elevadores"],
    open: ["In plain sight", "A la vista", "Offen sichtbar", "Visible", "In vista", "À vista"],
    hidden: ["Hidden in a block", "Escondido en un bloque", "In einem Block versteckt", "Caché dans un bloc", "Nascosto in un blocco", "Escondido num bloco"],
    water: ["Underwater", "Bajo el agua", "Unter Wasser", "Sous l'eau", "Sott'acqua", "Debaixo d'água"],
    save: ["Save station", "Estación de guardado", "Speicherstation", "Station de sauvegarde", "Stazione di salvataggio", "Estação de salvamento"],
    map: ["Map station", "Estación de mapa", "Kartenstation", "Station de carte", "Stazione mappa", "Estação de mapa"],
    ship: ["Samus's ship", "Nave de Samus", "Samus' Raumschiff", "Vaisseau de Samus", "Astronave di Samus", "Nave da Samus"],
    lift: ["Elevator to", "Ascensor a", "Aufzug nach", "Ascenseur vers", "Ascensore per", "Elevador para"],
    long: ["Long Beam", "Rayo largo", "Long Beam", "Rayon long", "Raggio lungo", "Raio Longo"],
    charge: ["Charge Beam", "Rayo recarga", "Charge Beam", "Rayon de charge", "Raggio cumulativo", "Raio de Carga"],
    ice: ["Ice Beam", "Rayo hielo", "Ice Beam", "Rayon de glace", "Raggio gelo", "Raio de Gelo"],
    wave: ["Wave Beam", "Rayo onda", "Wave Beam", "Rayon à ondes", "Raggio a onde", "Raio de Onda"],
    plasma: ["Plasma Beam", "Rayo de plasma", "Plasma Beam", "Rayon plasma", "Raggio al plasma", "Raio de Plasma"],
    bombs: ["Bombs", "Bombas", "Bomben", "Bombes", "Bombe", "Bombas"],
    highjump: ["Hi-Jump", "Supersalto", "Hi-Jump", "Super saut", "Supersalto", "Supersalto"],
    speed: ["Speed Booster", "Acelerador", "Speed Booster", "Accélérateur", "Acceleratore", "Acelerador"],
    spacejump: ["Space Jump", "Salto espacial", "Space Jump", "Saut spatial", "Salto spaziale", "Salto Espacial"],
    screw: ["Screw Attack", "Ataque barrena", "Screw Attack", "Attaque en vrille", "Attacco a vite", "Ataque Giratório"],
    varia: ["Varia Suit", "Traje climático", "Varia Suit", "Costume Varia", "Tuta Varia", "Traje Varia"],
    gravity: ["Gravity Suit", "Traje gravitatorio", "Gravity Suit", "Costume de gravité", "Tuta gravitazionale", "Traje Gravitacional"],
    morph: ["Morph Ball", "Morfosfera", "Morph Ball", "Boule morphing", "Morfosfera", "Morfosfera"],
    grip: ["Power Grip", "Superagarre", "Power Grip", "Poigne de force", "Presa salda", "Super Agarre"],
    deorem: ["Deorem", "Deorem", "Deorem", "Deorem", "Deorem", "Deorem"],
    acidworm: ["Acid Worm", "Gusano ácido", "Säurewurm", "Ver acide", "Verme acido", "Verme ácido"],
    kraid: ["Kraid", "Kraid", "Kraid", "Kraid", "Kraid", "Kraid"],
    larva: ["Imago larva", "Larva de Imago", "Imago-Larve", "Larve d'Imago", "Larva di Imago", "Larva de Imago"],
    cocoon: ["Imago cocoon", "Capullo de Imago", "Imago-Kokon", "Cocon d'Imago", "Bozzolo di Imago", "Casulo de Imago"],
    ridley: ["Ridley", "Ridley", "Ridley", "Ridley", "Ridley", "Ridley"],
    imago: ["Imago", "Imago", "Imago", "Imago", "Imago", "Imago"],
    motherbrain: ["Mother Brain", "Cerebro Madre", "Mother Brain", "Mother Brain", "Mother Brain", "Mother Brain"],
    ruins: ["Chozo ruins test", "Prueba de las ruinas Chozo", "Prüfung der Chozo-Ruinen", "Épreuve des ruines Chozo", "Prova delle rovine Chozo", "Teste das ruínas Chozo"],
    mecharidley: ["Mecha Ridley", "Mecha Ridley", "Mecha Ridley", "Mecha Ridley", "Mecha Ridley", "Mecha Ridley"],
    easy: ["Easy", "Fácil", "Leicht", "Facile", "Facile", "Fácil"],
    normal: ["Normal", "Normal", "Normal", "Normal", "Normale", "Normal"],
    hard: ["Hard", "Difícil", "Schwer", "Difficile", "Difficile", "Difícil"],
  };

  let graphics = null;             // { tiles, palettes, maps }
  let visited = null, collected = null;

  async function loadMap(url) {
    const answer = await fetch(url);
    if (!answer.ok) throw new Error("map " + answer.status);
    const data = new DataView(await answer.arrayBuffer());
    const colour = c => 0xff000000 | (c >> 10 & 31) * 255 / 31 << 16 | (c >> 5 & 31) * 255 / 31 << 8 | (c & 31) * 255 / 31;
    graphics = {
      data,
      palettes: Array.from({ length: PALETTE / 2 }, (_, i) => colour(data.getUint16(TILES + i * 2, true)) >>> 0),
      map: (area, square) => data.getUint16(TILES + PALETTE + (area * SIZE * SIZE + square) * 2, true),
    };
  }

  /* Sprites are made of parts, as the console draws them: [x, y, width, height, first tile, palette, mirrored],
   * in tiles of a sheet 32 wide, the front ones first. */
  const SHIP = { x: -128, y: -56, width: 256, height: 64 };  // around its position, which is where it stands
  const SHIP_HALF = [[-24, -48, 32, 16, 0x10, 0], [-30, -49, 16, 16, 0x06, 0],
    [-115, -8, 8, 16, 0x100, 1], [-107, -12, 8, 8, 0x101, 1], [-99, -17, 32, 8, 0x102, 1], [-67, -17, 8, 8, 0x106, 1],
    [-54, -21, 16, 16, 0x40, 1], [-40, -37, 32, 16, 0x00, 1], [-8, -37, 16, 16, 0x04, 1],
    [-128, -24, 64, 32, 0x80, 0], [-64, -53, 64, 64, 0x08, 0]];
  const STATUES = ["long", "ice", "wave", "bombs", "speed", "highjump", "screw", "varia"]; // the order of /icons
  const UNKNOWN = ["plasma", "spacejump", "gravity"];        // taller, and grey until Samus can use them

  function sprite(tiles, palettes, width, height, parts, wide = 32) {
    const pixels = new Uint32Array(width * height);
    for (const [x, y, w, h, first, palette, mirrored] of [...parts].reverse())
      for (let py = 0; py < h; ++py) for (let px = 0; px < w; ++px) {
        const at = (first + (py >> 3) * wide + (px >> 3)) * 32 + (py & 7) * 4 + ((px & 7) >> 1);
        const index = px & 1 ? tiles[at] >> 4 : tiles[at] & 15, ox = x + (mirrored ? w - 1 - px : px), oy = y + py;
        if (index && ox >= 0 && oy >= 0 && ox < width && oy < height) pixels[oy * width + ox] = palettes[(palette ?? 0) * 16 + index];
      }
    return { width, height, pixels };
  }

  /* The game's own pictures, { name: { width, height, pixels } }, from what /icons sends. After loadMap. */
  async function loadPictures(version) {
    const answer = await fetch("icons?v=" + encodeURIComponent(version));
    if (!answer.ok) throw new Error("icons " + answer.status);
    const list = Rooms.pieces(await answer.arrayBuffer()), out = {};
    const colours = bytes => Array.from(Rooms.halfwords(bytes), Rooms.colour);
    const next = () => [Rooms.lz77(list.shift()), colours(list.shift())];
    const [pause, pauseColours] = next();
    out.kraid = sprite(pause, pauseColours, 16, 16, [[0, 0, 16, 16, 0x89, 3]]);
    out.ridley = sprite(pause, pauseColours, 16, 16, [[0, 0, 16, 16, 0x8b, 3]]);
    out.ship = sprite(pause, pauseColours, 16, 8, [[0, 0, 16, 8, 0x87, 6]]);
    out.samus = sprite(pause, pauseColours, 16, 8, [[0, 0, 16, 8, 0x17c, 6]]);
    const tanks = list.shift(), tankColours = colours(list.shift());
    ["missile", "energy", "power", "super"].forEach((name, i) => { out[name] = sprite(tanks, tankColours, 16, 16, [[0, 0, 16, 16, i * 16]], 2); });
    const [ship, shipColours] = next(), around = ([x, y, ...rest], mirrored) => [x - SHIP.x, y - SHIP.y, ...rest, mirrored];
    out.gunship = sprite(ship, shipColours, SHIP.width, SHIP.height,
      SHIP_HALF.flatMap(part => [around(part), around([-part[0] - part[2], ...part.slice(1)], true)]));
    for (const [name, first] of [["morph", 0], ["grip", 0], ["charge", 0x12]])
      out[name] = sprite(...next(), 16, 16, name === "morph" ? [[0, 0, 16, 16, 0], [0, 0, 16, 16, 6]] : [[0, 0, 16, 16, first]]);
    for (const name of STATUES) out[name] = sprite(...next(), 16, 24, [[0, 0, 16, 16, 0x84], [0, 16, 8, 8, 0x0a]]);
    for (const name of UNKNOWN) out[name] = sprite(...next(), 16, 24, [[0, 0, 16, 16, 0x84], [0, 16, 16, 8, 0x86]]);
    /* The stations', from the map itself. */
    const tiles = new Uint8Array(graphics.data.buffer, 0, TILES);
    for (const [name, tile] of [["save", 185], ["map", 198]]) out[name] = sprite(tiles, graphics.palettes.slice(16), 8, 8, [[0, 0, 8, 8, tile]]);
    return out;
  }

  /* The things to find and the places to go, from the list of places. */
  function entries(places) {
    const all = [];
    const add = e => all.push(Object.assign({ id: all.length }, e));
    for (const [area, rooms, kind, bx, by, x, y, how] of places.tanks)
      add({ group: TANKS[kind], icon: TANKS[kind], name: TANKS[kind], note: ["open", "hidden", "water"][how], area, x, y, rooms, bx, by, find: true });
    for (const [name, area, x, y] of places.abilities) add({ group: "ability", icon: name, name, area, x, y, find: true });
    for (const [name, event, area, x, y] of places.bosses) add({ group: "boss", icon: name === "kraid" || name === "ridley" ? name : "boss", name, area, x, y, event, find: true });
    for (const [name, area, x, y, bx, by] of places.stations)
      add({ group: "station", icon: name, name, area, x, y, ...(name === "ship" && { bx, by, sprite: "gunship" }) });
    /* In the real rooms, in the shaft: below the upper end, above the lower one. */
    for (const [a, ax, ay, b, bx, by] of places.lifts) {
      add({ group: "lift", icon: "lift", name: "lift", area: a, x: ax, y: ay, rowInRooms: ay + 1, to: { area: b, x: bx, y: by } });
      add({ group: "lift", icon: "lift", name: "lift", area: b, x: bx, y: by, rowInRooms: by - 1, to: { area: a, x: ax, y: ay } });
    }
    return all;
  }

  const hexBytes = text => text.match(/../g)?.map(h => parseInt(h, 16)) ?? [];

  function onMap(message) {
    const rows = message.visited.match(/.{8}/g).map(h => parseInt(h, 16));
    visited = (area, x, y) => (rows[area * SIZE + y] >>> x & 1) === 1;
  }

  function onState(state) {
    const events = state.events.match(/.{8}/g).map(h => parseInt(h, 16));
    state.event = n => (events[n >> 5] >>> (n & 31) & 1) === 1;
    collected = state.items.map(hexBytes).map(b => {
      const list = [];
      for (let i = 0; i + 3 < b.length; i += 4) list.push({ room: b[i], type: b[i + 1], x: b[i + 2], y: b[i + 3] });
      return list;
    });
  }

  function taken(e, state) {
    if (!state) return false;
    if (e.rooms) return collected[e.area].some(c => KIND_BY_TYPE[c.type] === e.group && c.x === e.bx && c.y === e.by && e.rooms.includes(c.room));
    if (e.group === "ability") return e.name in BEAMS ? (state.beams[0] & BEAMS[e.name]) !== 0 : (state.suits[0] & SUITS[e.name]) !== 0;
    if (e.group === "boss") return state.event(e.event);
    return false;
  }

  const seen = (area, x, y) => visited !== null && visited(area, x, y);

  /* The squares an area's map covers: [x0, y0, x1, y1], or null before the graphics are here. */
  function extent(area) {
    if (!graphics) return null;
    let box = null;
    for (let square = 0; square < SIZE * SIZE; ++square) {
      if ((graphics.map(area, square) & 0x3ff) === EMPTY) continue;
      const x = square % SIZE, y = square >> 5;
      box = box ? [Math.min(box[0], x), Math.min(box[1], y), Math.max(box[2], x + 1), Math.max(box[3], y + 1)] : [x, y, x + 1, y + 1];
    }
    return box;
  }

  /* An area's map as the game's pause screen draws it: 256x256 pixels. `all` also shows, dimmed, the
   * squares never visited. */
  function paint(context, area, state, all) {
    const image = context.createImageData(SIZE * 8, SIZE * 8);
    const out = new Uint32Array(image.data.buffer);
    const downloaded = state && (state.maps >> area & 1) === 1;
    for (let square = 0; square < SIZE * SIZE; ++square) {
      const x = square % SIZE, y = square >> 5;
      const entry = graphics.map(area, square);
      let palette = entry >> 12;
      const tile = entry & 0x3ff;
      if (tile === EMPTY) continue;
      const been = seen(area, x, y);
      let alpha = 255;
      if (been) {
        palette = palette || 1;
      } else if (!all) {
        if (palette > 0 && !(downloaded && palette < 3)) continue; // the game leaves these empty
        palette = 0;
      } else if (palette) {
        alpha = 95;
      }
      for (let i = 0; i < 64; ++i) {
        const px = entry & 0x400 ? 7 - (i & 7) : i & 7, py = entry & 0x800 ? 7 - (i >> 3) : i >> 3;
        const pair = graphics.data.getUint8(tile * 32 + py * 4 + (px >> 1));
        const index = px & 1 ? pair >> 4 : pair & 15;
        if (index === 4 || index === 5) continue; // the background's grid
        out[(y * 8 + (i >> 3)) * SIZE * 8 + x * 8 + (i & 7)] = (graphics.palettes[palette * 16 + index] & 0xffffff | alpha << 24) >>> 0;
      }
    }
    context.putImageData(image, 0, 0);
  }

  /* ---- the real rooms (rooms.js draws them) ---- */
  let all = null, common = null, query = "";
  const sets = new Map();                 // the last tilesets used, each a promise

  async function pieces(path) {
    const answer = await fetch(path + query);
    if (!answer.ok) throw new Error(path + " " + answer.status);
    return Rooms.pieces(await answer.arrayBuffer());
  }
  async function loadRooms(version) {
    query = "?v=" + encodeURIComponent(version);
    const answer = await fetch("rooms" + query);
    if (!answer.ok) throw new Error("rooms " + answer.status);
    const json = await answer.json();
    common = await pieces("common");
    all = Rooms.list(json);
  }
  function tileset(room) {
    const key = room.tileset * 2 + room.ship;
    let set = sets.get(key);
    sets.delete(key);
    if (!set) {
      set = pieces("tiles/" + room.tileset).then(answer => Rooms.tileset(answer, common, room.ship));
      set.catch(() => sets.delete(key));
    }
    sets.set(key, set);                   // the newest at the end
    if (sets.size > 24) sets.delete(sets.keys().next().value);
    return set;
  }
  const rooms = {
    width: Rooms.SQUARE_W, height: Rooms.SQUARE_H,
    load: loadRooms,
    /* The rooms of an area, the one Samus is in last (on top of any other in its place). */
    list(area, state, current) {
      if (!all) return [];
      const list = Rooms.present(all, area, n => state !== null && state.event(n)).filter(r => r.room !== current);
      if (current !== null) list.push(all.areas[area][current]);
      return list;
    },
    async picture(area, room) {
      const [set, answer] = await Promise.all([tileset(room), pieces("room/" + area + "/" + room.room)]);
      return Rooms.picture(room, answer, set);
    },
    /* Where a thing is, in squares: a tank, at its own block. */
    spot(e) {
      const room = all && e.rooms && all.areas[e.area][e.rooms[0]];
      return room ? [room.x + (e.bx - 1.5) / 15, room.y + (e.by - 1.5) / 10] : null;
    },
    /* Where a thing with a sprite is, in squares: [left, top, width, height]. */
    frame(e) {
      const room = all && all.areas[e.area].find(r => e.x >= r.x && e.x < r.x + r.w && e.y >= r.y && e.y < r.y + r.h);
      return room ? [room.x + (e.bx * 16 - 24 + SHIP.x) / Rooms.SQUARE_W, room.y + (e.by * 16 - 16 + SHIP.y) / Rooms.SQUARE_H,
                     SHIP.width / Rooms.SQUARE_W, SHIP.height / Rooms.SQUARE_H] : null;
    },
    block: 1 / 15,
  };

  return {
    rooms,
    title: "Metroid: Zero Mission", size: SIZE, storage: "mzm-guide", icons: ICONS, colours: COLOURS, langs: LANGS, text: TEXT,
    groups: ["energy", "missile", "super", "power", "ability", "boss", "station", "lift"],
    langOf: n => LANG_OF_GAME[n] ?? 0,
    loadMap, loadPictures, entries, onMap, onState, taken, seen, paint, extent,
    percent: state => state.percent,
    difficulty: state => DIFFICULTY[state.difficulty],
    counters: state => [["energy", state.energy], ["missile", state.missiles], ["super", state.supers], ["power", state.powerBombs]].filter(c => c[1][1] > 0),
    /* [name, owned, in use] of every ability. */
    equipment: state => [...Object.entries(BEAMS).map(([n, bit]) => [n, (state.beams[0] & bit) !== 0, (state.beams[1] & bit) !== 0]),
                         ...Object.entries(SUITS).map(([n, bit]) => [n, (state.suits[0] & bit) !== 0, (state.suits[1] & bit) !== 0])],
  };
})();

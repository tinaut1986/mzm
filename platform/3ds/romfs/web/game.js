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

  /* 9x9 pictures, a letter for each colour. */
  const ICONS = {
    energy: ["..wwwww..", ".wpppppw.", "wpppppppw", "wpwwwwwpw", "wpwpppppw", "wpwwwwppw", "wpwwwwwpw", ".wpppppw.", "..wwwww.."],
    missile: ["....w....", "...wrw...", "..wrrrw..", "..wrrrw..", "..wsssw..", "..wsssw..", "..wsssw..", ".wrsssrw.", ".wwwwwww."],
    super: ["....w....", "...wgw...", "..wgggw..", "..wgggw..", "..wsssw..", "..wgggw..", "..wsssw..", ".wgsssgw.", ".wwwwwww."],
    power: ["..wwwww..", ".wyyyyyw.", "wyyoooyyw", "wyoowooyw", "wyowwwoyw", "wyoowooyw", "wyyoooyyw", ".wyyyyyw.", "..wwwww.."],
    ability: ["..wwwww..", ".wcccccw.", "wccwwcccw", "wcwwccccw", "wcwcccbcw", "wccccbbcw", "wcccbbccw", ".wcccccw.", "..wwwww.."],
    boss: [".wwwwwww.", "wrrrrrrrw", "wrkkrkkrw", "wrkkrkkrw", "wrrrkrrrw", ".wrrrrrw.", ".wrkrkrw.", ".wrkrkrw.", ".wwwwwww."],
    save: ["wwwwwwwww", "wnnyyyynw", "wnyynnnnw", "wnyynnnnw", "wnnyyynnw", "wnnnnyynw", "wnnnnyynw", "wnyyyynnw", "wwwwwwwww"],
    map: ["wwwwwwwww", "wynnnnnyw", "wyynnnyyw", "wyyynyyyw", "wynyyynyw", "wynnynnyw", "wynnnnnyw", "wynnnnnyw", "wwwwwwwww"],
    ship: [".........", "...www...", "..wgggw..", ".wwgggww.", "wooooooow", "wooyyyoow", "wwooooow.", ".wwwwwww.", "..w...w.."],
    lift: ["....w....", "...wcw...", "..wcccw..", ".wwwcwww.", "...wcw...", ".wwwcwww.", "..wcccw..", "...wcw...", "....w...."],
  };
  const COLOURS = { w: "#f4f6ff", p: "#8a5cf0", r: "#f0405c", g: "#22c37a", y: "#ffd83d", o: "#f07a1c", s: "#aab4cc", c: "#1c7cf0",
                    b: "#0c3f96", k: "#1a0a10", n: "#1420a8" };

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

  /* The things to find and the places to go, from the list of places. */
  function entries(places) {
    const all = [];
    const add = e => all.push(Object.assign({ id: all.length }, e));
    for (const [area, rooms, kind, bx, by, x, y, how] of places.tanks)
      add({ group: TANKS[kind], icon: TANKS[kind], name: TANKS[kind], note: ["open", "hidden", "water"][how], area, x, y, rooms, bx, by, find: true });
    for (const [name, area, x, y] of places.abilities) add({ group: "ability", icon: "ability", name, area, x, y, find: true });
    for (const [name, event, area, x, y] of places.bosses) add({ group: "boss", icon: "boss", name, area, x, y, event, find: true });
    for (const [name, area, x, y] of places.stations) add({ group: "station", icon: name, name, area, x, y });
    for (const [a, ax, ay, b, bx, by] of places.lifts) {
      add({ group: "lift", icon: "lift", name: "lift", area: a, x: ax, y: ay, to: { area: b, x: bx, y: by } });
      add({ group: "lift", icon: "lift", name: "lift", area: b, x: bx, y: by, to: { area: a, x: ax, y: ay } });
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
    block: 1 / 15,
  };

  return {
    rooms,
    title: "Metroid: Zero Mission", size: SIZE, storage: "mzm-guide", icons: ICONS, colours: COLOURS, langs: LANGS, text: TEXT,
    groups: ["energy", "missile", "super", "power", "ability", "boss", "station", "lift"],
    langOf: n => LANG_OF_GAME[n] ?? 0,
    loadMap, entries, onMap, onState, taken, seen, paint, extent,
    percent: state => state.percent,
    difficulty: state => DIFFICULTY[state.difficulty],
    counters: state => [["energy", state.energy], ["missile", state.missiles], ["super", state.supers], ["power", state.powerBombs]].filter(c => c[1][1] > 0),
    /* [name, owned, in use] of every ability. */
    equipment: state => [...Object.entries(BEAMS).map(([n, bit]) => [n, (state.beams[0] & bit) !== 0, (state.beams[1] & bit) !== 0]),
                         ...Object.entries(SUITS).map(([n, bit]) => [n, (state.suits[0] & bit) !== 0, (state.suits[1] & bit) !== 0])],
  };
})();

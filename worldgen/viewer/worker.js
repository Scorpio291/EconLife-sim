// Runs the generator off the page's own thread. One worker makes a planet and hands it
// over as files; the others open those files and draw tiles of it.
importScripts('generator.js');
const ready = createGenerator();
const folder = '/planet';
let g, canvas, pen;

// Numbers are counts and addresses; above 2 GB an address would come back negative.
const run = (name, types = [], values = [], result = 'number') => {
  const r = g.ccall(name, result, types, values);
  return result === 'number' ? r >>> 0 : r;
};
const text = () => run('wg_text', [], [], 'string');
const must = ok => { if (!ok) throw new Error(text()); return ok };

function summary() {
  const planet = JSON.parse(text());
  const from = run('wg_deposits') / 4;
  return {
    summary: planet,
    deposits: new Float32Array(g.HEAPU8.buffer).slice(from, from + planet.deposits * 6),
    types: run('wg_deposit_types', [], [], 'string')
  };
}

// The planet's files, taken out of the module's memory.
function take(at = folder, out = {}) {
  for (const name of g.FS.readdir(at)) {
    if (name === '.' || name === '..') continue;
    const path = at + '/' + name;
    if (g.FS.isDir(g.FS.stat(path).mode)) { take(path, out); continue }
    out[path] = new Blob([g.FS.readFile(path)]);
    g.FS.unlink(path);
  }
  return out;
}
async function put(files) {
  for (const [path, blob] of Object.entries(files)) {
    g.FS.mkdirTree(path.slice(0, path.lastIndexOf('/')));
    g.FS.writeFile(path, new Uint8Array(await blob.arrayBuffer()), {canOwn: true});
  }
}

// People and magic: from stored bytes, or worked out here if there are none.
function inhabit({period, magic, bytes}) {
  const zones = JSON.parse(run('wg_enchant', ['number'], [magic ? 1 : 0], 'string'));
  if (bytes && period) {
    const to = run('wg_people_bytes', ['number'], [bytes.length]); // may move HEAPU8
    g.HEAPU8.set(bytes, to);
    must(run('wg_open_people', ['string'], [period]));
  } else must(run('wg_settle', ['string'], [period]));
  const people = JSON.parse(text()) || {cities: []};
  if (!bytes) {
    const size = run('wg_save_people'), from = run('wg_people_bytes', ['number'], [0]);
    bytes = g.HEAPU8.slice(from, from + size);
  }
  return {zones, people, bytes};
}

async function tile({layer, face, level, x, y, width, land}) {
  if (land && !run('wg_land', ['number', 'number', 'number'], [land.lat, land.lon, level])) return {skip: true};
  const from = must(run('wg_tile', ['string', 'number', 'number', 'number', 'number', 'number'], [layer, face, level, x, y, width]));
  const pixels = new ImageData(new Uint8ClampedArray(g.HEAPU8.slice(from, from + width * width * 4).buffer), width);
  if (typeof OffscreenCanvas === 'undefined') return {pixels};
  canvas ??= new OffscreenCanvas(width, width);
  pen ??= canvas.getContext('2d');
  if (!pen) return {pixels};
  pen.putImageData(pixels, 0, 0);
  return {blob: await canvas.convertToBlob({type: 'image/webp', quality: .92})};
}

const jobs = {
  // What follows from a planet's causes, without making it.
  follow({spec}) {
    must(run('wg_follow', ['string'], [spec]));
    return JSON.parse(text());
  },
  // A quick look at the planet on a coarse grid, before the real one is done.
  sketch({spec, layer, width}) {
    must(run('wg_generate', ['string'], [spec]));
    const from = must(run('wg_map', ['string', 'number'], [layer, width]));
    return {width, rgb: g.HEAPU8.slice(from, from + width * width / 2 * 3)};
  },
  make({spec}) {
    must(run('wg_generate', ['string'], [spec]));
    const about = summary();
    must(run('wg_save'));
    return {...about, files: take()};
  },
  async open({files}) {
    await put(files);
    try { must(run('wg_open')); return summary() } finally { take() }
  },
  inhabit,
  tile,
  // Sides of hexagons around a place, those of the largest first. Needs no planet. Ends are
  // given from the middle, as the card's numbers are too coarse for metres on a planet.
  hexagons({lat, lon, reach, size, finer}) {
    const count = run('wg_hexagon_lines', ['number', 'number', 'number', 'number', 'number'], [lat, lon, reach, size, finer]), from = run('wg_hexagons') / 8;
    const all = new Float64Array(g.HEAPU8.buffer).subarray(from, from + 7 * count), a = lat * Math.PI / 180, b = lon * Math.PI / 180;
    const middle = [Math.cos(a) * Math.cos(b), Math.cos(a) * Math.sin(b), Math.sin(a)], lines = new Float32Array(7 * count);
    const many = new Uint32Array(17); // pieces of every size, and then where each size starts
    for (let i = 6; i < all.length; i += 7) many[all[i] + 1]++;
    for (let n = 1; n < 17; n++) many[n] += many[n - 1];
    for (let i = 0; i < all.length; i += 7) {
      const to = 7 * many[all[i + 6]]++;
      for (let k = 0; k < 6; k++) lines[to + k] = all[i + k] - middle[k % 3];
      lines[to + 6] = all[i + 6];
    }
    return {middle, lines};
  },
  // What is in the one that holds a place.
  hexagon({lat, lon, size}) {
    must(run('wg_hexagon', ['number', 'number', 'number'], [lat, lon, size]));
    return {found: JSON.parse(text())};
  },
  places({lat, lon, half}) {
    return {list: JSON.parse(run('wg_places', ['number', 'number', 'number'], [lat, lon, half], 'string'))};
  }
};

// One job after the other, in the order they came.
let last = Promise.resolve();
onmessage = ({data}) => {
  last = last.then(async () => {
    try {
      g ??= await ready;
      postMessage({id: data.id, ...await jobs[data.job](data)});
    } catch (e) {
      postMessage({id: data.id, error: String(e && e.message || e)});
    }
  });
};

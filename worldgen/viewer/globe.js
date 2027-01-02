// Draws the planet from square tiles, and sees to it that they are there: first those in
// view, then those around it and one zoom step in and out, then the whole planet. Tiles
// are as in map_image.h. What is made is kept in the store.
const TILE = 256;       // pixels
const DEEPEST = 16;     // level; about 0.6 m a pixel on Earth
const WHOLE = 4;        // the whole planet is made down to this level,
const WHOLE_LAND = 6;   // and its land down to this one
const KEPT = 300;       // tiles on the graphics card, or more on a large screen

// Directions at a place: up, east and north. x points to 0 N 0 E, z to the north pole.
const frame = (la, lo) => { const c = Math.cos(la), s = Math.sin(la), C = Math.cos(lo), S = Math.sin(lo); return [[c * C, c * S, s], [-S, C, 0], [-s * C, -s * S, c]] };
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const SIDES = [
  [[1, 0, 0], [0, 1, 0], [0, 0, 1]], [[0, 1, 0], [-1, 0, 0], [0, 0, 1]],
  [[-1, 0, 0], [0, -1, 0], [0, 0, 1]], [[0, -1, 0], [1, 0, 0], [0, 0, 1]],
  [[0, 0, 1], [0, 1, 0], [-1, 0, 0]], [[0, 0, -1], [0, 1, 0], [1, 0, 0]]];
// The direction to a point of a side; s and t run from 0 to 1, rightwards and down.
const slant = s => Math.tan((s - .5) * Math.PI / 2);
function direction(face, s, t) {
  const [o, r, u] = SIDES[face], a = slant(s), b = -slant(t), k = 1 / Math.hypot(1, a, b);
  return [(o[0] + a * r[0] + b * u[0]) * k, (o[1] + a * r[1] + b * u[1]) * k, (o[2] + a * r[2] + b * u[2]) * k];
}

// `tell` receives what happens: frame(), busy(tiles missing), stored(share, the level that is
// done), found(), planet(about), people(people, zones), fail(text).
function globe(canvas, store, tell) {
  const gl = canvas.getContext('webgl2', {antialias: true, stencil: true, alpha: true, premultipliedAlpha: true});
  if (!gl) return null;

  const program = (vertex, fragment) => {
    const p = gl.createProgram();
    for (const [type, source] of [[gl.VERTEX_SHADER, vertex], [gl.FRAGMENT_SHADER, fragment]]) {
      const s = gl.createShader(type);
      gl.shaderSource(s, '#version 300 es\nprecision highp float;\n' + source);
      gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) console.error(gl.getShaderInfoLog(s));
      gl.attachShader(p, s);
    }
    gl.linkProgram(p);
    const at = {};
    for (let i = gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS); i--;) { const n = gl.getActiveUniform(p, i).name; at[n] = gl.getUniformLocation(p, n) }
    return {p, at};
  };
  // Light from the upper left, and air that shows towards the edge.
  const light = `uniform vec2 size;uniform float radius,flatLight;out vec4 color;
  vec3 lit(vec3 c,vec2 q,float r){float z=sqrt(max(0.,1.-r*r)),d=max(0.,dot(vec3(q,z),normalize(vec3(-.45,.45,.85))));
   c*=mix(.22+.95*d,.8+.2*z,flatLight);c+=vec3(.25,.5,.75)*pow(1.-z,3.)*.45;
   return mix(c,vec3(.4,.65,.85),smoothstep(1.-1.5/radius,1.,r)*.5);}`;
  const ball = program('in vec2 p;void main(){gl_Position=vec4(p,0.,1.);}', light + `
  uniform float texels,sketched;uniform vec3 up,east,north;uniform sampler2D map;
  void main(){vec2 q=(gl_FragCoord.xy-.5*size)/radius;float r=length(q);
   if(r>1.){float g=exp(-(r-1.)*16.)*.55;color=vec4(vec3(.56,.83,1.)*g,g);return;}
   float z=sqrt(1.-r*r);vec3 w=up*z+east*q.x+north*q.y,c=vec3(.06,.16,.3);
   if(sketched>0.)c=textureLod(map,vec2(fract(atan(w.y,w.x)/6.2831853+.5),.5-asin(clamp(w.z,-1.,1.))/3.1415927),max(0.,log2(texels/6.2831853/radius/max(z,.2)))).rgb;
   color=vec4(lit(c,q,r),1.);}`);
  const sheet = program('in vec2 p;in vec2 t;out vec2 at;void main(){at=t;gl_Position=vec4(p,0.,1.);}', light + `
  in vec2 at;uniform vec3 part;uniform float shown;uniform sampler2D map;
  void main(){vec2 q=(gl_FragCoord.xy-.5*size)/radius;
   color=vec4(lit(texture(map,part.xy+at*part.z).rgb,q,min(1.,length(q))),1.)*shown;}`);
  // Lines of hexagons: a bar for each piece, `wide` pixels across and rounded off by half of
  // that, in the ink of the largest size that it parts.
  const line = program(`in vec2 q;in vec3 a;in vec3 b;in float s;out vec4 inked;
  uniform vec3 up,east,north,middle;uniform vec2 size;uniform float radius,wide[16];uniform vec4 ink[16];
  vec3 seen(vec3 v){return middle+vec3(radius*dot(v,east),radius*dot(v,north),dot(v,up));}
  void main(){int n=int(s);vec3 from=seen(a),to=seen(b);vec2 way=to.xy-from.xy;float far=length(way);
   way=far>0.?way/far:vec2(1.,0.);vec2 at=mix(from.xy,to.xy,q.x)+.5*wide[n]*(way*(2.*q.x-1.)+vec2(-way.y,way.x)*q.y);
   inked=ink[n];gl_Position=min(from.z,to.z)<0.||inked.a<=0.?vec4(2.,2.,2.,1.):vec4(2.*at/size,0.,1.);}`, `in vec4 inked;out vec4 color;void main(){color=vec4(inked.rgb*inked.a,inked.a);}`);
  const lineShape = gl.createVertexArray(), pieces = gl.createBuffer();
  const ballShape = gl.createVertexArray(), sheetShape = gl.createVertexArray(), corners = gl.createBuffer(), order = gl.createBuffer();
  const attribute = (p, name, stride, offset) => { const a = gl.getAttribLocation(p, name); gl.enableVertexAttribArray(a); gl.vertexAttribPointer(a, 2, gl.FLOAT, false, stride, offset) };
  gl.bindVertexArray(ballShape);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 3, -1, -1, 3]), gl.STATIC_DRAW);
  attribute(ball.p, 'p', 0, 0);
  gl.bindVertexArray(lineShape);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, -1, 1, -1, 0, 1, 1, 1]), gl.STATIC_DRAW);
  attribute(line.p, 'q', 0, 0);
  gl.bindBuffer(gl.ARRAY_BUFFER, pieces);
  for (const [name, many, offset] of [['a', 3, 0], ['b', 3, 12], ['s', 1, 24]]) { const a = gl.getAttribLocation(line.p, name); gl.enableVertexAttribArray(a); gl.vertexAttribPointer(a, many, gl.FLOAT, false, 28, offset); gl.vertexAttribDivisor(a, 1) }
  gl.bindVertexArray(sheetShape);
  gl.bindBuffer(gl.ARRAY_BUFFER, corners);
  attribute(sheet.p, 'p', 16, 0);
  attribute(sheet.p, 't', 16, 8);
  gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, order);
  // Triangles for grids of 4, 8, 16 and 32 squares a side, one after the other.
  const grids = {}, list = [];
  for (const n of [4, 8, 16, 32]) {
    grids[n] = {from: list.length * 2, count: n * n * 6};
    for (let j = 0; j < n; j++) for (let i = 0; i < n; i++) { const a = j * (n + 1) + i, b = a + n + 1; list.push(a, b, a + 1, a + 1, b, b + 1) }
  }
  gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, new Uint16Array(list), gl.STATIC_DRAW);
  gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);

  // The radius is in CSS pixels; `goal` is a view like this one that it is moving to.
  let where = {lat: 0, lon: 0, radius: 300, goal: null}, flat = false;
  let planet = null, looks = null, look = '', shown = '', sketch = null, turn = 0;
  let drawers = [], maker = null, makerStop = null, job = 0, answers = new Map();
  let stored = new Set(), absent = new Set(), under = new Set(), whole = [], wholeAt = 0, wholeSize = 0;
  let missing = 0, visible = 0, pending = false, placing = null, now = 0;
  const tiles = new Map(); // key: {texture, born, used}
  const nameOf = (l, f, n, x, y) => l + '|' + n + '|' + f + '|' + x + '|' + y;

  // ---- Drawing ----

  // Lines never move: a size of hexagons only fades in as it comes to fit the view, and its
  // lines grow wider and yellow as the next one does.
  let net = null;
  const shade = new Float32Array(16); // of every size, 0 to 1
  function drawLines(radius, d, f, w, h, ms) {
    const wide = [new Float32Array(16), new Float32Array(16)], ink = [new Float32Array(64), new Float32Array(64)];
    let more = false;
    for (let n = 0; n < 16; n++) {
      const {shown, large} = net.look(n), want = n <= net.size ? shown : 0, left = want - shade[n], most = net.calm ? 1 : ms / 200;
      if (Math.abs(left) > most) { shade[n] += Math.sign(left) * most; more = true } else shade[n] = want;
      const mix = (a, b) => a + (b - a) * large;
      wide[0][n] = mix(2.6, 4.6) * d; wide[1][n] = mix(1.1, 2.4) * d;
      ink[0].set([.04, .145, .25, mix(.33, .53) * shade[n]], 4 * n);
      ink[1].set([1, mix(1, .84), mix(1, .353), mix(.72, 1) * shade[n]], 4 * n);
    }
    gl.useProgram(line.p); gl.bindVertexArray(lineShape);
    gl.disable(gl.CULL_FACE); gl.enable(gl.BLEND); gl.enable(gl.STENCIL_TEST);
    gl.uniform2f(line.at.size, w, h); gl.uniform1f(line.at.radius, radius);
    ['up', 'east', 'north'].forEach((n, i) => gl.uniform3fv(line.at[n], f[i]));
    gl.uniform3f(line.at.middle, radius * dot(net.middle, f[1]), radius * dot(net.middle, f[2]), dot(net.middle, f[0]));
    gl.stencilOp(gl.KEEP, gl.KEEP, gl.REPLACE);
    // First the dark edges and then the lines, each pixel once, so that joints don't show.
    for (const k of [0, 1]) {
      gl.stencilFunc(gl.NOTEQUAL, k + 1, 255);
      gl.uniform1fv(line.at['wide[0]'], wide[k]); gl.uniform4fv(line.at['ink[0]'], ink[k]);
      gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, net.count);
    }
    gl.disable(gl.STENCIL_TEST);
    return more;
  }

  const ratio = () => Math.min(devicePixelRatio || 1, 2);
  function texture(source, width, height, format) {
    const t = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, t);
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    if (format) gl.texImage2D(gl.TEXTURE_2D, 0, format, width, height, 0, format, gl.UNSIGNED_BYTE, source);
    else gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, source);
    gl.generateMipmap(gl.TEXTURE_2D);
    for (const [k, v] of [['WRAP_S', 'CLAMP_TO_EDGE'], ['WRAP_T', 'CLAMP_TO_EDGE'], ['MIN_FILTER', 'LINEAR_MIPMAP_LINEAR'], ['MAG_FILTER', 'LINEAR']]) gl.texParameteri(gl.TEXTURE_2D, gl['TEXTURE_' + k], gl[v]);
    return t;
  }
  // The level whose pixels are about as large as those on the screen.
  const level = (radius = where.radius) => Math.max(0, Math.min(DEEPEST, Math.ceil(Math.log2(radius * ratio() * Math.PI / 2 / TILE) - .35)));
  // Tiles of a level inside a window around the middle, `wide` times the size of the picture.
  function inView(n, wide = 1, v = where) {
    const f = frame(v.lat, v.lon), out = [], W = canvas.clientWidth / 2 * wide / v.radius, H = canvas.clientHeight / 2 * wide / v.radius;
    const visit = (face, l, x, y) => {
      const k = 2 ** l, d = direction(face, (x + .5) / k, (y + .5) / k), reach = 1.15 / k; // half the diagonal, in radii
      const east = dot(d, f[1]), north = dot(d, f[2]);
      if (dot(d, f[0]) < -Math.sin(Math.min(1.5, reach)) || Math.abs(east) > W + reach || Math.abs(north) > H + reach) return;
      if (l === n) { out.push({face, level: n, x, y, off: Math.hypot(east, north)}); return }
      for (let i = 0; i < 4; i++) visit(face, l + 1, 2 * x + (i & 1), 2 * y + (i >> 1));
    };
    for (let face = 0; face < 6; face++) visit(face, 0, 0, 0);
    return out.sort((a, b) => a.off - b.off);
  }
  const find = (t, l = shown) => tiles.get(nameOf(l, t.face, t.level, t.x, t.y));
  // The nearest larger tile that is here, and which part of it.
  function above(t) {
    for (let n = t.level - 1, k = 2; n >= 0; n--, k *= 2) {
      const a = tiles.get(nameOf(shown, t.face, n, Math.floor(t.x / k), Math.floor(t.y / k)));
      if (a) return {tile: a, part: [t.x % k / k, t.y % k / k, 1 / k], steps: t.level - n};
    }
  }
  const below = t => [0, 1, 2, 3].map(i => ({face: t.face, level: t.level + 1, x: 2 * t.x + (i & 1), y: 2 * t.y + (i >> 1)}));

  let room = new Float32Array(0);
  function draw(time) {
    const ms = Math.min(50, time - now); pending = false; now = time; turn++;
    const d = ratio(), w = Math.round(canvas.clientWidth * d), h = Math.round(canvas.clientHeight * d);
    if (!w || !h) return;
    if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h }
    const radius = where.radius * d, f = frame(where.lat, where.lon);
    gl.viewport(0, 0, w, h);
    gl.disable(gl.CULL_FACE); gl.disable(gl.BLEND);
    if (net) gl.clear(gl.STENCIL_BUFFER_BIT);
    for (const p of [sheet, ball]) { gl.useProgram(p.p); gl.uniform2f(p.at.size, w, h); gl.uniform1f(p.at.radius, radius); gl.uniform1f(p.at.flatLight, flat ? 1 : 0) }
    gl.uniform1f(ball.at.sketched, sketch ? 1 : 0);
    if (sketch) { gl.uniform1f(ball.at.texels, sketch.width); gl.bindTexture(gl.TEXTURE_2D, sketch.texture) }
    ['up', 'east', 'north'].forEach((n, i) => gl.uniform3fv(ball.at[n], f[i]));
    gl.bindVertexArray(ballShape);
    gl.drawArrays(gl.TRIANGLES, 0, 3);

    let again = false;
    if (planet) {
      // The old look stays until the whole planet can be shown in the new one.
      if (look !== shown && inView(0).every(t => find(t, look))) { shown = look; flat = looks.flat }
      const n = level(), sheets = [];
      const add = t => {
        const own = find(t);
        const fresh = own ? Math.min(1, (time - (own.born ||= time)) / 180) : 0;
        if (own && fresh >= 1) { sheets.push({t, tile: own, part: [0, 0, 1], shown: 1}); return }
        if (own) again = true; // it fades in over the next frames
        const small = !own && below(t).map(t => find(t));
        if (small && small.every(Boolean)) { below(t).forEach((t, i) => sheets.push({t, tile: small[i], part: [0, 0, 1], shown: 1})); return }
        const over = above(t);
        if (over) sheets.push({t, tile: over.tile, part: over.part, shown: 1});
        if (own) sheets.push({t, tile: own, part: [0, 0, 1], shown: over || sketch ? fresh : 1});
      };
      inView(n).forEach(add);
      if (sheets.length) {
        gl.enable(gl.BLEND); gl.enable(gl.CULL_FACE); // the far side of the planet turns away
        gl.useProgram(sheet.p);
        gl.bindVertexArray(sheetShape);
        gl.bindBuffer(gl.ARRAY_BUFFER, corners);
        // Worked out here, because the card's numbers are too coarse for metres on a planet.
        let size = 0;
        for (const s of sheets) { s.n = Math.max(4, 32 >> s.t.level); s.from = size; size += (s.n + 1) ** 2 * 4 }
        if (room.length < size) room = new Float32Array(size * 2);
        const sx = 2 * radius / w, sy = 2 * radius / h;
        for (const {t, n, from} of sheets) {
          const [o, r, u] = SIDES[t.face], k = 2 ** t.level, along = [], down = [];
          for (let i = 0; i <= n; i++) { along.push(slant((t.x + i / n) / k)); down.push(-slant((t.y + i / n) / k)) }
          const oe = dot(o, f[1]), re = dot(r, f[1]), ue = dot(u, f[1]), on = dot(o, f[2]), rn = dot(r, f[2]), un = dot(u, f[2]);
          let at = from;
          for (let j = 0; j <= n; j++) for (let i = 0; i <= n; i++) {
            const a = along[i], b = down[j], k = 1 / Math.sqrt(1 + a * a + b * b);
            room[at++] = (oe + a * re + b * ue) * k * sx; room[at++] = (on + a * rn + b * un) * k * sy;
            room[at++] = i / n; room[at++] = j / n;
          }
        }
        gl.bufferData(gl.ARRAY_BUFFER, room.subarray(0, size), gl.DYNAMIC_DRAW);
        for (const s of sheets) {
          s.tile.used = turn;
          gl.bindTexture(gl.TEXTURE_2D, s.tile.texture);
          gl.uniform3fv(sheet.at.part, s.part);
          gl.uniform1f(sheet.at.shown, s.shown);
          const offset = s.from * 4, g = grids[s.n];
          for (const [name, more] of [['p', 0], ['t', 8]]) gl.vertexAttribPointer(places[name], 2, gl.FLOAT, false, 16, offset + more);
          gl.drawElements(gl.TRIANGLES, g.count, gl.UNSIGNED_SHORT, g.from);
        }
      }
    }
    if (net && drawLines(radius, d, f, w, h, ms)) again = true;
    tell.frame();
    if (again) touch();
    plan();
  }
  const places = {p: gl.getAttribLocation(sheet.p, 'p'), t: gl.getAttribLocation(sheet.p, 't')};
  function touch() { if (!pending) { pending = true; requestAnimationFrame(draw) } }

  function keep(key, source, pixels) {
    const t = pixels ? texture(new Uint8Array(source.data.buffer), TILE, TILE, gl.RGBA) : texture(source);
    tiles.set(key, {texture: t, born: 0, used: turn});
    const most = Math.max(KEPT, 5 * visible);
    if (tiles.size > most) {
      // Whole sides stay, so there is always something to show.
      const old = [...tiles].filter(([k, t]) => t.used < turn - 1 && k.split('|')[1] !== '0').sort((a, b) => a[1].used - b[1].used).slice(0, tiles.size - most + 40);
      for (const [k, t] of old) { gl.deleteTexture(t.texture); tiles.delete(k) }
    }
    touch();
  }
  function forget() { for (const t of tiles.values()) gl.deleteTexture(t.texture); tiles.clear() }

  // ---- Workers ----

  function hire() {
    const worker = new Worker('worker.js'), w = {worker, free: true, people: null};
    worker.onmessage = ({data}) => { const a = answers.get(data.id); answers.delete(data.id); w.free = true; if (a) data.error ? a.no(new Error(data.error)) : a.yes(data); plan() };
    worker.onerror = () => { w.broken = true; for (const [id, a] of answers) if (a.w === w) { answers.delete(id); a.no(new Error('it stopped')) } };
    w.ask = (name, what = {}, move = []) => new Promise((yes, no) => { w.free = false; const id = ++job; answers.set(id, {yes, no, w}); worker.postMessage({...what, id, job: name}, move) });
    w.stop = () => { worker.terminate(); for (const [id, a] of answers) if (a.w === w) answers.delete(id) };
    return w;
  }
  const inhabitants = l => l.period || l.magic ? l.period + '|' + (l.magic ? 1 : 0) : '|0';

  // Gives every drawer the people of the present look. The first one works them out if
  // they are not in the store.
  async function settle() {
    const mine = planet, want = inhabitants(looks), key = mine.short + '|' + want;
    let bytes = (await store.people(key))?.bytes;
    const same = () => planet === mine && inhabitants(looks) === want;
    if (!same()) return;
    const send = async w => { w.people = null; const r = await w.ask('inhabit', {period: looks.period, magic: looks.magic, bytes}); w.people = want; return r };
    const first = await send(drawers[0]);
    if (!same()) return;
    tell.people(first.people, first.zones);
    if (!bytes) { bytes = first.bytes; store.addPeople(key, {bytes}) }
    for (const w of drawers.slice(1)) send(w).then(() => plan(), e => console.error(e));
    plan();
  }

  // ---- What to make next ----

  function plan() {
    if (!planet) return;
    const n = level(), view = inView(n), have = (t, l = look) => tiles.has(nameOf(l, t.face, t.level, t.x, t.y));
    const up = (t, k) => ({face: t.face, level: t.level - k, x: t.x >> k, y: t.y >> k, off: t.off});
    const gaps = view.filter(t => !have(t)); visible = view.length;
    if (gaps.length !== missing) tell.busy(missing = gaps.length);
    const wanted = [], seen = new Set(), want = t => { const key = nameOf(look, t.face, t.level, t.x, t.y); if (!seen.has(key)) { seen.add(key); if (!tiles.has(key) && !under.has(key)) wanted.push({...t, key}) } };
    inView(0).forEach(want);
    // On the way somewhere, the place it ends at comes first, and coarse before fine.
    if (where.goal) { const g = level(where.goal.radius); for (const k of [4, 2, 0]) if (g >= k) inView(g - k, 1, where.goal).forEach(want) }
    // Where only something very coarse is here, one in between comes first.
    for (const t of gaps) { let k = 1; while (k <= t.level && !have(up(t, k))) k++; if (k > 2 && t.level > 2) want(up(t, 2)) }
    gaps.forEach(want);
    const ahead = wanted.length;
    if (!gaps.length) {
      inView(n, 1.5).forEach(want);
      if (n < DEEPEST) inView(n + 1, .6).forEach(want);
      if (n > 0) inView(n - 1, 2).forEach(want);
    }
    wanted.forEach((t, i) => { t.urgent = i < ahead });
    for (const t of wanted) if (stored.has(t.key) && under.size < 24) fetchTile(t);
    const free = drawers.filter(w => w.open && w.free && !w.broken && (!looks.lived || w.people === inhabitants(looks)));
    for (const t of wanted) { if (!free.length) break; if (!stored.has(t.key) && !under.has(t.key)) make(free.pop(), t) }
    if (placing && free.length) { const p = placing; placing = null; free.pop().ask('places', p.place).then(r => p.then(r.list), () => {}) }
    // The rest of the planet, as long as one drawer stays ready for the next move.
    if (store.full || document.hidden || maker) return;
    while (free.length > (drawers.length > 1 ? 1 : 0) && wholeAt < whole.length) {
      const t = whole[wholeAt++];
      if (stored.has(t.key) || under.has(t.key)) continue;
      make(free.pop(), t, true);
    }
    if (wholeSize) {
      let next = wholeAt;
      while (whole[next]?.all) next++;
      tell.stored(wholeAt / wholeSize, (whole[next]?.level ?? WHOLE_LAND + 1) - 1);
    }
  }
  async function fetchTile(t) {
    const mine = planet; under.add(t.key);
    let picture;
    try { const blob = await store.tile(mine.short + '|' + t.key); if (blob) picture = await createImageBitmap(blob) } catch { /* made anew below */ }
    under.delete(t.key);
    if (planet !== mine) return;
    if (picture) { keep(t.key, picture); picture.close() } else { stored.delete(t.key); touch() }
  }
  async function make(w, t, behind = false) {
    const mine = planet; under.add(t.key);
    try {
      let land;
      if (behind && t.level > WHOLE) { const k = 2 ** t.level, d = direction(t.face, (t.x + .5) / k, (t.y + .5) / k); if (!t.all) land = {lat: Math.asin(d[2]) * 180 / Math.PI, lon: Math.atan2(d[1], d[0]) * 180 / Math.PI} }
      const r = await w.ask('tile', {layer: looks.layer, face: t.face, level: t.level, x: t.x, y: t.y, width: TILE, land});
      if (planet !== mine || r.skip) return;
      if (r.blob) { store.addTile(mine.short + '|' + t.key, r.blob); stored.add(t.key) }
      if (!behind) { if (r.pixels) keep(t.key, r.pixels, true); else { const b = await createImageBitmap(r.blob); if (planet === mine) { keep(t.key, b); b.close() } } }
    } catch (e) { if (planet === mine && !behind) console.error(e) } finally { if (planet === mine) { under.delete(t.key); plan() } }
  }
  async function begin() {
    const mine = planet, l = look;
    const keys = await store.tileKeys(mine.short + '|' + l + '|');
    if (planet !== mine || look !== l) return;
    for (const k of keys) stored.add(k.slice(mine.short.length + 1));
    whole = []; wholeAt = 0;
    for (let n = 0; n <= WHOLE_LAND; n++) {
      const k = 2 ** n, now = [];
      for (let face = 0; face < 6; face++) for (let y = 0; y < k; y++) for (let x = 0; x < k; x++) now.push({face, level: n, x, y, key: nameOf(l, face, n, x, y)});
      whole.push(...now);
    }
    wholeSize = whole.length;
    touch();
  }

  // ---- For the page ----

  function dismiss() {
    for (const w of [...drawers, ...(maker ? [maker] : [])]) w.stop();
    drawers = []; maker = null; planet = null; missing = 0; under = new Set(); stored = new Set(); whole = []; wholeSize = 0; placing = null;
  }
  // Maps that people or magic change are kept apart for each period.
  const lookOf = l => l.layer + '/' + (l.lived ? l.period + '/' + (l.magic ? 1 : 0) : '');
  async function open(p, l, many, fresh) {
    for (const w of drawers) w.stop();
    forget(); under = new Set(); stored = new Set(); placing = null;
    planet = p; looks = l; look = shown = lookOf(l); flat = l.flat;
    drawers = Array.from({length: many}, hire);
    const mine = p;
    const about = drawers.map(w => w.ask('open', {files: p.files}).then(r => { w.open = true; return r }));
    about.slice(1).forEach(a => a.catch(() => {}));
    const first = await about[0];
    if (planet !== mine) return;
    tell.planet(first);
    await begin();
    if (planet === mine) await settle();
  }
  document.addEventListener('visibilitychange', () => plan());
  return {
    touch,
    // {lat, lon} in radians, radius of the planet in CSS pixels
    set view(v) { where = v; touch() },
    get opened() { return Boolean(planet) },
    get busy() { return missing },
    // Shows a planet: from the store, or made anew. `quick` is the same on a coarser grid.
    async show({key, spec, quick}, l, many) {
      dismiss(); forget(); looks = l; if (sketch) { gl.deleteTexture(sketch.texture); sketch = null } touch();
      const mine = maker = hire();
      try {
        const p = await store.planet(key);
        if (maker !== mine) return;
        if (p) {
          mine.stop(); maker = null; tell.found();
          const now = job;
          try { return await open(p, looks, many) } catch (e) { console.error(e); if (maker || job < now) return; await store.drop(key); return this.show({key, spec, quick}, looks, many) }
        }
        const s = await mine.ask('sketch', {spec: quick, layer: l.layer === 'people' || l.layer === 'roads' || l.layer === 'magic' ? 'natural' : l.layer, width: 1024});
        if (maker !== mine) return;
        flat = false; sketch = {width: 1024, texture: texture(s.rgb, 1024, 512, gl.RGB)};
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
        touch();
        const made = await mine.ask('make', {spec});
        if (maker !== mine) return;
        const kept = await store.addPlanet(key, {files: made.files});
        if (maker !== mine) return;
        mine.stop(); maker = null;
        await open(kept, looks, many); // as it was last asked for
      } catch (e) { console.error(e); if (maker === mine || !maker) tell.fail(e.message) }
    },
    // Makes another planet out of sight and shows it when it is done.
    async replace({key, spec}, many) {
      const mine = maker = hire();
      const stop = () => { mine.stop(); if (maker === mine) maker = null };
      try {
        let p = await store.planet(key);
        if (!p) { const made = await mine.ask('make', {spec}); if (maker !== mine) return false; p = await store.addPlanet(key, {files: made.files}) }
        if (maker !== mine) return false;
        stop(); await open(p, looks, many);
        return true;
      } catch (e) { stop(); throw e }
    },
    cancel() { if (planet && maker) { maker.stop(); maker = null } },
    // Another map of the same planet, or other people on it.
    async look(l) {
      if (!planet) { looks = l; return }
      const before = inhabitants(looks);
      looks = l; look = lookOf(l); missing = -1;
      const people = before !== inhabitants(l) ? settle() : null;
      await begin();
      await people;
    },
    // Views that are likely to be visited, made ahead of most of the planet.
    expect(views) {
      if (!planet) return;
      const more = [], seen = new Set();
      for (let back = 3; back >= 0; back--) for (const v of views) {
        const n = level(v.radius) - back;
        if (n > 2) for (const t of inView(n, 1, v)) { const key = nameOf(look, t.face, n, t.x, t.y); if (!seen.has(key)) { seen.add(key); more.push({...t, key, all: true}) } }
      }
      const coarse = whole.findIndex(t => t.level > 2);
      whole.splice(Math.max(wholeAt, coarse), 0, ...more); wholeSize += more.length;
      plan();
    },
    // Lines of hexagons to draw, {middle, lines, size: the smallest in them, look(size): how they
    // show, calm: at once}, or none.
    lines(l) {
      net = l && {...l, count: l.lines.length / 7};
      if (l) { gl.bindBuffer(gl.ARRAY_BUFFER, pieces); gl.bufferData(gl.ARRAY_BUFFER, l.lines, gl.STATIC_DRAW) } else shade.fill(0);
      touch();
    },
    // What is in a hexagon of the planet.
    hexagon(place, then) {
      const mine = planet, w = drawers.find(w => w.open && w.free && !w.broken) || drawers.find(w => w.open && !w.broken);
      w?.ask('hexagon', place).then(r => { if (planet === mine) then(r.found) }, e => console.error(e));
    },
    // Villages, mines and towns around a place.
    nearby(place, then) { placing = {place, then}; plan() },
    resume: plan
  };
}

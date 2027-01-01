// Keeps finished planets and their tiles in this browser (IndexedDB), so that nothing has
// to be made twice. Everything still works where the browser refuses to store, only slower
// on the next visit.
//
//   planets  key: what the planet was made from        {short, used, files, summary, ...}
//   people   key: short|period|magic                   {bytes}
//   tiles    key: short|look|level|face|x|y            Blob
function planetStore(build, most) {
  const done = request => new Promise((yes, no) => {
    request.onsuccess = () => yes(request.result);
    request.onerror = () => no(request.error);
  });
  const under = short => IDBKeyRange.bound(short + '|', short + '|\uffff');
  let full = false, waiting = new Map(), writing = null, db;
  try {
    const request = indexedDB.open('generated-planets', 1);
    request.onupgradeneeded = () => { for (const name of ['planets', 'people', 'tiles']) request.result.createObjectStore(name) };
    db = done(request).then(d => { d.onversionchange = () => d.close(); return d }).catch(() => null);
  } catch { db = Promise.resolve(null) }

  const from = async (name, ask, mode = 'readonly') => {
    try { const d = await db; return d ? await ask(d.transaction(name, mode).objectStore(name)) : undefined } catch { return undefined }
  };
  // Resolves to false where the store is full or refused.
  const write = async (names, change) => {
    try {
      const d = await db; if (!d) return false;
      const t = d.transaction(names, 'readwrite');
      const end = new Promise((yes, no) => { t.oncomplete = yes; t.onabort = t.onerror = () => no(t.error) });
      change(t);
      await end;
      return true;
    } catch { return false }
  };

  const remove = (key, short) => write(['planets', 'people', 'tiles'], t => {
    t.objectStore('planets').delete(key);
    for (const n of ['people', 'tiles']) t.objectStore(n).delete(under(short));
  });
  // Drops planets made by another version of the generator, and the least recently used.
  async function tidy(keep, room = most) {
    const all = await from('planets', async s => {
      const [keys, values] = await Promise.all([done(s.getAllKeys()), done(s.getAll())]);
      return keys.map((key, i) => ({key, short: values[i].short, used: values[i].used, build: values[i].build}));
    }) || [];
    const old = all.filter(p => p.build !== build);
    const ours = all.filter(p => p.build === build && p.short !== keep).sort((a, b) => b.used - a.used);
    for (const p of [...old, ...ours.slice(Math.max(0, room - 1))])
      await remove(p.key, p.short);
  }

  async function flush() {
    writing = null;
    const batch = [...waiting]; waiting = new Map();
    const put = () => write(['tiles'], t => { for (const [key, blob] of batch) t.objectStore('tiles').put(blob, key) });
    if (!batch.length || await put()) return;
    await tidy(batch[0][0].split('|')[0], 1); // room is worth more than older planets
    if (!await put()) full = true;
  }

  return {
    get full() { return full },
    available: () => db.then(Boolean),
    async planet(key) {
      const p = await from('planets', s => done(s.get(build + key)));
      if (p) write(['planets'], t => t.objectStore('planets').put({...p, used: Date.now()}, build + key));
      return p;
    },
    // Returns the planet as it is kept, which is the first one if two pages made it at once.
    async addPlanet(key, planet) {
      const kept = await from('planets', s => done(s.get(build + key)));
      if (kept) return kept;
      const p = {...planet, build, used: Date.now(), short: Date.now().toString(36) + Math.random().toString(36).slice(2, 6)};
      await tidy(p.short);
      const put = () => write(['planets'], t => t.objectStore('planets').put(p, build + key));
      if (!await put()) { await tidy(p.short, 1); full = !await put() }
      return p;
    },
    async drop(key) {
      const p = await from('planets', s => done(s.get(build + key)));
      if (p) await remove(build + key, p.short);
    },
    people: key => from('people', s => done(s.get(key))),
    addPeople: (key, value) => write(['people'], t => t.objectStore('people').put(value, key)),
    tile: key => waiting.get(key) || from('tiles', s => done(s.get(key))),
    addTile(key, blob) {
      if (full) return;
      waiting.set(key, blob);
      writing ??= setTimeout(flush, 800);
    },
    tileKeys: async prefix => await from('tiles', s => done(s.getAllKeys(IDBKeyRange.bound(prefix, prefix + '\uffff')))) || [],
    async clear() {
      waiting = new Map(); full = false;
      await write(['planets', 'people', 'tiles'], t => { for (const n of ['planets', 'people', 'tiles']) t.objectStore(n).clear() });
    },
    // Bytes this page uses, as far as the browser tells.
    async size() { try { return (await navigator.storage.estimate()).usage || 0 } catch { return 0 } }
  };
}

// Runs the generator off the page's own thread. The page stops this worker and
// starts another when a new planet is asked for before the last one is done.
importScripts('generator.js');
const ready = createGenerator();
onmessage = async ({data}) => {
  let g;
  try {
    g = await ready;
    if (data.spec) {
      if (!g.ccall('wg_generate', 'number', ['string'], [data.spec]))
        throw new Error(g.ccall('wg_text', 'string'));
      if (!data.helper) {
        const summary = JSON.parse(g.ccall('wg_text', 'string'));
        const from = g.ccall('wg_deposits', 'number') / 4;
        const deposits = new Float32Array(g.HEAPU8.buffer).slice(from, from + summary.deposits * 6);
        const types = g.ccall('wg_deposit_types', 'string');
        postMessage({id: data.id, final: data.final, summary, deposits, types}, [deposits.buffer]);
      }
    }
    if (data.period !== undefined) {
      const zones = JSON.parse(g.ccall('wg_enchant', 'string', ['number'], [data.magic ? 1 : 0]));
      if (!g.ccall('wg_settle', 'number', ['string'], [data.period])) throw new Error(g.ccall('wg_text', 'string'));
      if (!data.helper && !data.quiet) postMessage({id: data.id, final: data.final, zones, people: JSON.parse(g.ccall('wg_text', 'string')) || {cities: []}});
      if (!data.layer && !data.helper) return;
    }
    if (data.helper) return postMessage({id: data.id, helper: true});
    if (data.view) {
      const v = data.view;
      const from = g.ccall('wg_view', 'number', ['string', 'number', 'number', 'number', 'number', 'number', 'number', 'number'],
        [data.layer, v.lat, v.lon, v.half, v.w, v.h, v.top, v.rows]);
      if (!from) throw new Error(g.ccall('wg_text', 'string'));
      const rgb = g.HEAPU8.slice(from, from + v.w * v.rows * 3);
      // Villages are looked up only when the view is small enough to show them.
      const places = v.coarse && v.villages && JSON.parse(g.ccall('wg_places', 'string', ['number', 'number', 'number'], [v.lat, v.lon, v.half]));
      return postMessage({id: data.id, layer: data.layer, view: v, shot: data.shot, rgb, places}, [rgb.buffer]);
    }
    const at = g.ccall('wg_map', 'number', ['string', 'number'], [data.layer, data.width]);
    if (!at) throw new Error(g.ccall('wg_text', 'string'));
    const rgb = g.HEAPU8.slice(at, at + data.width * data.width / 2 * 3);
    postMessage({id: data.id, final: data.final, layer: data.layer, width: data.width, rgb}, [rgb.buffer]);
  } catch (e) {
    postMessage({id: data.id, error: String(e && e.message || e)});
  }
};

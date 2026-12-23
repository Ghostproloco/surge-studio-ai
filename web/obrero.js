// Un trabajador con su propia copia del estudio, sin pantalla: hace un calculo largo (crear una instrumental, un master), lo devuelve y la
// pagina lo despide. Con el se va toda la memoria que ha gastado. Lo que hace esta en services/jobs/remote_work.
'use strict';
let encargo = null, trozos = [], arrancado = false;

self.onmessage = (e) => {
  const d = e.data;
  if (d.modulo) { encargo = d; enciende(d); }
  if (d.trozo) trozos.push(d.trozo);          // audio que va llegando: [canal, canal...]
  if (d.ya) { encargo.ya = true; empieza(); }
};
const falla = (x) => {
  const t = (x && x.message) || String(x);
  self.postMessage({ fallo: /memor|alloc|OOM|out of bounds/i.test(t) ? 'No hay memoria suficiente.' : t, arrancado });
};

function enciende(d) {
  self.Module = {
    noInitialRun: true,
    getPreloadedPackage: () => new ArrayBuffer(0),   // ni letras ni dibujos: aqui no se ve nada
    locateFile: (p) => p + '?v=' + d.v,
    instantiateWasm: (piezas, listo) => { WebAssembly.instantiate(d.modulo, piezas).then((copia) => listo(copia, d.modulo), falla); return {}; },
    onRuntimeInitialized: () => { arrancado = true; empieza(); },
    onAbort: falla,
    print: () => {},
    printErr: (t) => console.warn(t)
  };
  try { importScripts(d.programa); } catch (x) { falla(x); }   // el mismo que lleva la pagina, aunque ya se haya publicado otro
}

function empieza() {
  if (!arrancado || !encargo || !encargo.ya) return;
  try {
    const M = self.Module, canales = trozos.length ? trozos[0].length : 0, total = trozos.reduce((n, t) => n + t[0].length, 0);
    const audio = canales ? M._surge_work_room(canales, total) : 0;   // sitio seguido para cada canal
    if (audio) {
      let en = 0;
      for (const t of trozos) { t.forEach((x, c) => HEAPF32.set(x, (audio >> 2) + c * total + en)); en += t[0].length; }
    }
    trozos = [];
    const clase = M.stringToNewUTF8(encargo.clase), texto = M.stringToNewUTF8(encargo.texto);
    if (!M._surge_work(clase, texto, encargo.frecuencia || 48000)) return falla(new Error(M.UTF8ToString(M._surge_work_text())));
    const n = M._surge_work_frames(), sale = [];
    for (let c = 0; c < M._surge_work_channels(); c++) { const p = M._surge_work_audio(c) >> 2; sale.push(HEAPF32.slice(p, p + n)); }
    self.postMessage({ hecho: true, texto: M.UTF8ToString(M._surge_work_text()), audio: sale, frecuencia: M._surge_work_rate() }, sale.map((x) => x.buffer));
  } catch (x) { falla(x); }
}
// Lo llama el programa mientras trabaja.
self.surgeProgress = (f) => self.postMessage({ va: f });

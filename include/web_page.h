#pragma once

// Single-page web interface. Self-contained (no CDN), charts drawn on <canvas>.
// Polls /data every 100 ms; the poll doubles as heartbeat for browser control.
static const char WEB_PAGE[] = R"HTML(<!DOCTYPE html>
<html lang="de">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Schubprüfstand</title>
<style>
  :root { --bg:#f4f5f7; --card:#fff; --ink:#1d2330; --muted:#6b7280; --line:#e3e6ea;
          --amp:#2563eb; --thr:#d97706; --stop:#dc2626; }
  * { box-sizing:border-box; }
  body { margin:0; font-family:system-ui,-apple-system,"Segoe UI",sans-serif; background:var(--bg); color:var(--ink); }
  header { display:flex; align-items:center; gap:16px; padding:12px 20px; background:var(--card); border-bottom:1px solid var(--line); }
  header h1 { font-size:18px; margin:0; flex:1; }
  #conn { font-size:13px; color:var(--muted); }
  #conn.bad { color:var(--stop); font-weight:600; }
  main { max-width:1100px; margin:0 auto; padding:16px; display:grid; gap:16px; }
  .tiles { display:grid; grid-template-columns:repeat(auto-fit,minmax(150px,1fr)); gap:12px; }
  .tile { background:var(--card); border:1px solid var(--line); border-radius:10px; padding:12px 14px; }
  .tile .lbl { font-size:12px; color:var(--muted); text-transform:uppercase; letter-spacing:.04em; }
  .tile .val { font-size:30px; font-weight:650; font-variant-numeric:tabular-nums; margin-top:4px; }
  .tile .sub { font-size:12px; color:var(--muted); margin-top:2px; font-variant-numeric:tabular-nums; }
  .panel { background:var(--card); border:1px solid var(--line); border-radius:10px; padding:14px; }
  .panel h2 { font-size:14px; margin:0 0 10px; }
  .ctrl { display:grid; grid-template-columns:1fr auto; gap:16px; align-items:center; }
  .slider { display:flex; align-items:center; gap:10px; flex-wrap:wrap; }
  input[type=range] { flex:1; min-width:200px; accent-color:var(--thr); height:28px; }
  button { font:inherit; border:1px solid var(--line); background:#fff; border-radius:8px; padding:8px 12px; cursor:pointer; }
  button:hover { background:#f0f2f5; }
  button:disabled { opacity:.45; cursor:default; }
  input[type=number], select { font:inherit; border:1px solid var(--line); border-radius:8px; padding:7px 8px; background:#fff; }
  input[type=number] { width:90px; }
  .tile.warn { border-color:var(--stop); background:#fef2f2; }
  #stop { background:var(--stop); color:#fff; border:none; font-size:26px; font-weight:800; padding:18px 40px; border-radius:12px; }
  #stop:hover { filter:brightness(1.1); }
  #status { font-size:14px; margin-top:8px; min-height:20px; }
  #status.stop { color:var(--stop); font-weight:650; }
  .hint { font-size:12px; color:var(--muted); }
  canvas { width:100%; height:260px; display:block; }
  .charts { display:grid; grid-template-columns:repeat(auto-fit,minmax(420px,1fr)); gap:16px; }
  .legend { font-size:12px; color:var(--muted); display:flex; gap:14px; margin-bottom:6px; }
  .sw { display:inline-block; width:10px; height:10px; border-radius:2px; margin-right:5px; vertical-align:-1px; }
  .row { display:flex; gap:8px; flex-wrap:wrap; }
</style>
</head>
<body>
<header>
  <h1>Schubprüfstand</h1>
  <span id="conn">verbinde …</span>
</header>
<main>
  <div class="tiles">
    <div class="tile"><div class="lbl">Gas</div><div class="val" id="vOut">–</div><div class="sub" id="vTarget">Soll –</div></div>
    <div class="tile" id="tileG"><div class="lbl">Schub</div><div class="val" id="vG">–</div><div class="sub" id="vEff">Effizienz –</div></div>
    <div class="tile"><div class="lbl">Strom</div><div class="val" id="vA">–</div><div class="sub" id="vPeak">Spitze –</div></div>
    <div class="tile"><div class="lbl">Spannung</div><div class="val" id="vV">–</div><div class="sub" id="vCell">pro Zelle –</div></div>
    <div class="tile"><div class="lbl">Leistung</div><div class="val" id="vW">–</div><div class="sub" id="vSrc">Steuerung –</div></div>
  </div>

  <div class="panel">
    <h2>Steuerung</h2>
    <div class="ctrl">
      <div>
        <div class="slider">
          <button data-step="-5">−5</button><button data-step="-1">−1</button>
          <input type="range" id="thr" min="0" max="100" step="1" value="0">
          <button data-step="1">+1</button><button data-step="5">+5</button>
          <strong id="thrVal" style="min-width:48px;text-align:right">0 %</strong>
        </div>
        <div id="status"></div>
        <div class="hint">Gas steigt höchstens __RAMP__ %/s. Über __OC__ A stoppt der Motor automatisch.
          Bricht die Verbindung bei Browser-Steuerung ab, stoppt er nach __TO__ s. Leertaste oder Esc = STOP.
          Nach dem Not-Aus am Taster lässt sich der Motor nur am Drehgeber wieder starten.</div>
      </div>
      <button id="stop">STOP</button>
    </div>
  </div>

  <div class="panel">
    <h2>Wägezelle</h2>
    <div class="row" style="align-items:center">
      <button id="tare">Tara (auf 0 setzen)</button>
      <input type="number" id="calG" min="50" max="__CAP__" step="1" value="500"> g
      <button id="cal">Mit diesem Gewicht kalibrieren</button>
      <span id="lcInfo"></span>
    </div>
    <div class="hint" style="margin-top:8px">Kalibrieren: 1. ohne Last „Tara“ drücken. 2. Ein bekanntes Gewicht so anhängen oder auflegen,
      dass es in Schubrichtung zieht. 3. Gewicht in Gramm eintragen und „kalibrieren“ drücken.
      Der Faktor bleibt nach einem Neustart gespeichert, die Tara macht der ESP bei jedem Start selbst. Beides geht nur bei stehendem Motor.
      Messbereich __CAP__ g, darüber stoppt der Motor.</div>
  </div>

  <div class="charts">
    <div class="panel">
      <h2>Verlauf (letzte 60 s)</h2>
      <div class="legend"><select id="selTime">
          <option value="g">Schub (g)</option><option value="a">Strom (A)</option><option value="w">Leistung (W)</option>
        </select>
        <span><i class="sw" id="swTime"></i>links</span>
        <span><i class="sw" style="background:var(--thr)"></i>Gas (%, rechts)</span></div>
      <canvas id="cTime"></canvas>
    </div>
    <div class="panel">
      <h2>Kennlinie</h2>
      <div class="legend"><select id="selXY">
          <option value="out,g">Schub über Gas</option>
          <option value="w,g">Schub über Leistung</option>
          <option value="g,eff">Effizienz (g/W) über Schub</option>
          <option value="out,a">Strom über Gas</option>
        </select>
        <span>Messpunkte dieser Sitzung bzw. Aufzeichnung</span></div>
      <canvas id="cScatter"></canvas>
    </div>
  </div>

  <div class="panel">
    <h2>Aufzeichnung</h2>
    <div class="row" style="align-items:center">
      <button id="rec">● Aufzeichnung starten</button>
      <button id="csv" disabled>CSV herunterladen</button>
      <span id="recInfo">Keine Aufzeichnung</span>
    </div>
    <div class="hint" style="margin-top:8px">Start leert die Diagramme und setzt die Stromspitze zurück, sodass beide nur die Aufzeichnung zeigen.
      10 Messpunkte pro Sekunde. Die CSV ist für Excel aufbereitet (Semikolon, Dezimalkomma).
      Die Aufzeichnung liegt im Browser: Tab offen lassen, bis sie heruntergeladen ist.</div>
    <div class="row" style="margin-top:12px; align-items:center">
      <button id="clear">Diagramme leeren</button>
      <button id="peak">Stromspitze zurücksetzen</button>
      <span class="hint">Die Stromspitze ist der höchste Strom seit dem Start bzw. Zurücksetzen (Anzeige unter „Strom“).</span>
    </div>
  </div>
</main>

<script>
const $ = id => document.getElementById(id);
const CELLS = 4, MAX_POINTS = 30000, WINDOW_MS = 60000, CAP_G = __CAP__;
const MIN_W_FOR_EFF = 5; // below this power g/W is meaningless
let hist = [];          // {t, out, target, v, a, w, g, eff}; g/eff null without load cell
// Chart quantities: label, colour, decimals for the axis
const SER = {
  out: { label:'Gas (%)', col:'#d97706', fix:100 },
  g:   { label:'Schub (g)', col:'#059669' },
  a:   { label:'Strom (A)', col:'#2563eb' },
  w:   { label:'Leistung (W)', col:'#7c3aed' },
  eff: { label:'Effizienz (g/W)', col:'#0891b2' },
};
let lastUserMs = 0, dragging = false, sendTimer = null, failCount = 0;
let lastT = null, bootNote = '';

// ---------- Controls ----------
const thr = $('thr');
function showThr(v) { $('thrVal').textContent = v + ' %'; }
function sendThrottle(v) {
  lastUserMs = Date.now();
  clearTimeout(sendTimer);
  sendTimer = setTimeout(() => {
    fetch('/throttle', { method:'POST', body:new URLSearchParams({ pct:v }) }).catch(() => {});
  }, 80);
}
thr.addEventListener('input', () => { showThr(thr.value); sendThrottle(thr.value); });
thr.addEventListener('pointerdown', () => dragging = true);
window.addEventListener('pointerup', () => dragging = false);
document.querySelectorAll('[data-step]').forEach(b => b.addEventListener('click', () => {
  const v = Math.max(0, Math.min(100, +thr.value + +b.dataset.step));
  thr.value = v; showThr(v); sendThrottle(v);
}));
function stop() {
  clearTimeout(sendTimer);
  thr.value = 0; showThr(0); lastUserMs = Date.now();
  fetch('/stop', { method:'POST' }).catch(() => {});
}
$('stop').addEventListener('click', stop);
document.addEventListener('keydown', e => {
  if (e.code === 'Space' || e.code === 'Escape') { e.preventDefault(); stop(); }
});
// ---------- Load cell ----------
let lcMsg = '', lcMsgUntil = 0;
async function lcPost(path, body) {
  try {
    const r = await fetch(path, { method:'POST', body });
    lcMsg = await r.text();
  } catch (e) { lcMsg = 'keine Verbindung'; }
  lcMsgUntil = Date.now() + 4000;
}
$('tare').addEventListener('click', () => lcPost('/tare'));
$('cal').addEventListener('click', () => {
  const g = +$('calG').value;
  if (!(g >= 50 && g <= CAP_G)) { lcMsg = 'Gewicht zwischen 50 und ' + CAP_G + ' g eingeben'; lcMsgUntil = Date.now() + 4000; return; }
  lcPost('/calibrate', new URLSearchParams({ g }));
});
for (const id of ['selTime', 'selXY']) {
  const s = $(id), saved = localStorage.getItem(id);
  if (saved && [...s.options].some(o => o.value === saved)) s.value = saved;
  s.addEventListener('change', () => { localStorage.setItem(id, s.value); draw(); });
}

const resetPeak = () => fetch('/resetpeak', { method:'POST' }).catch(() => {});
$('peak').addEventListener('click', resetPeak);
$('clear').addEventListener('click', () => { hist = []; draw(); });

// ---------- Recording (kept in the browser) ----------
let rec = [], recording = false, recStart = 0, recEnd = 0, recSaved = true, recLastT = null;
const fmtDur = ms => { const s = Math.round(ms / 1000); return Math.floor(s / 60) + ':' + String(s % 60).padStart(2, '0') + ' min'; };
function recUi() {
  const b = $('rec');
  b.textContent = recording ? '■ Aufzeichnung beenden' : '● Aufzeichnung starten';
  b.style.background = recording ? 'var(--stop)' : ''; b.style.color = recording ? '#fff' : '';
  $('csv').disabled = recording || !rec.length;
  $('recInfo').textContent = recording
    ? 'Aufzeichnung läuft: ' + fmtDur(Date.now() - recStart) + ' · ' + rec.length + ' Messpunkte'
    : rec.length ? 'Letzte Aufzeichnung: ' + fmtDur(recEnd - recStart) + ' · ' + rec.length + ' Messpunkte' + (recSaved ? ' · heruntergeladen' : ' · noch nicht heruntergeladen')
    : 'Keine Aufzeichnung';
}
$('rec').addEventListener('click', () => {
  if (recording) { recording = false; recEnd = Date.now(); recUi(); return; }
  if (!recSaved && !confirm('Die letzte Aufzeichnung wurde noch nicht heruntergeladen. Verwerfen?')) return;
  rec = []; recLastT = null; recording = true; recSaved = false; recStart = Date.now();
  hist = []; resetPeak(); draw(); recUi();
});
function recAdd(d) {
  if (!recording) return;
  const event = recLastT !== null && d.t < recLastT ? 'ESP-Neustart ' + d.boot : '';
  recLastT = d.t;
  rec.push({ s:(Date.now() - recStart) / 1000, out:d.out, target:d.target, v:d.v, a:d.a, w:d.w,
             g:d.g, eff:effOf(d.g, d.w), src:d.src === 'web' ? 'Browser' : 'Drehgeber', stop:d.stop, event });
}
const effOf = (g, w) => (g !== null && w >= MIN_W_FOR_EFF) ? g / w : null;
$('csv').addEventListener('click', () => {
  const n = (x, k) => x === null ? '' : x.toFixed(k).replace('.', ',');
  const rows = ['Zeit_s;Gas_Ist_%;Gas_Soll_%;Spannung_V;Strom_A;Leistung_W;Schub_g;Effizienz_g_W;Steuerung;Stopp;Ereignis'];
  rec.forEach(p => rows.push([n(p.s, 2), n(p.out, 1), p.target, n(p.v, 3), n(p.a, 2), n(p.w, 1), n(p.g, 0), n(p.eff, 2),
                              p.src, p.stop, p.event].join(';')));
  const a = document.createElement('a');
  const d = new Date(recStart), z = x => String(x).padStart(2, '0');
  a.href = URL.createObjectURL(new Blob([String.fromCharCode(0xFEFF) + rows.join('\r\n')], { type:'text/csv;charset=utf-8' }));
  a.download = 'schub_' + d.getFullYear() + '-' + z(d.getMonth() + 1) + '-' + z(d.getDate()) + '_' + z(d.getHours()) + '-' + z(d.getMinutes()) + '.csv';
  a.click();
  recSaved = true; recUi();
});
window.addEventListener('beforeunload', e => { if (recording || (rec.length && !recSaved)) { e.preventDefault(); e.returnValue = ''; } });

// ---------- Polling ----------
const STOP_TEXT = { Button:'STOP (Taster)', Web:'STOP (Browser)', Overcurrent:'STOP: Überstrom!', WebLost:'STOP: Browser-Verbindung verloren',
                    Overload:'STOP: Wägezelle überlastet!' };
const LC_TEXT = { missing:'HX711 nicht gefunden – Verdrahtung prüfen', tare:'Tara läuft …', cal:'Kalibriere …' };
async function poll() {
  const t0 = Date.now();
  const ctl = new AbortController();
  const to = setTimeout(() => ctl.abort(), 1000);
  try {
    const d = await (await fetch('/data', { signal:ctl.signal, cache:'no-store' })).json();
    failCount = 0;
    $('conn').textContent = 'verbunden'; $('conn').className = '';
    $('vOut').textContent = d.out.toFixed(0) + ' %';
    $('vTarget').textContent = 'Soll ' + d.target + ' %';
    if (d.ina) {
      $('vA').textContent = d.a.toFixed(2) + ' A';
      $('vV').textContent = d.v.toFixed(2) + ' V';
      $('vW').textContent = d.w.toFixed(0) + ' W';
      $('vPeak').textContent = 'Spitze ' + d.peak.toFixed(1) + ' A';
      $('vCell').textContent = 'pro Zelle ' + (d.v / CELLS).toFixed(2) + ' V';
    } else {
      $('vA').textContent = $('vV').textContent = $('vW').textContent = 'INA?';
    }
    $('vSrc').textContent = 'Steuerung ' + (d.src === 'web' ? 'Browser' : 'Drehgeber');
    const eff = effOf(d.g, d.w);
    $('vG').textContent = d.g !== null ? d.g.toFixed(0) + ' g' : '–';
    $('vEff').textContent = 'Effizienz ' + (eff !== null ? eff.toFixed(2) + ' g/W' : '–');
    $('tileG').className = 'tile' + (d.g !== null && Math.abs(d.g) > 0.9 * CAP_G ? ' warn' : '');
    $('lcInfo').textContent = Date.now() < lcMsgUntil ? lcMsg
      : LC_TEXT[d.lc] || (d.lcCal ? 'bereit' : 'nicht kalibriert (Rohwert ' + d.lcRaw + ')');
    const idle = d.out === 0 && d.target === 0;
    $('tare').disabled = $('cal').disabled = !idle || d.lc !== 'ok';
    const st = $('status');
    st.textContent = !d.stop ? '' : (STOP_TEXT[d.stop] || 'STOP') +
      (d.stop === 'Button' ? ' – Freigabe nur am Drehgeber vor Ort' : ' – zum Weiterfahren Gas erhöhen');
    if (lastT !== null && d.t < lastT) bootNote = 'ESP neu gestartet (' + d.boot + ') um ' + new Date().toLocaleTimeString();
    lastT = d.t;
    $('conn').textContent = bootNote ? 'verbunden · ' + bootNote : 'verbunden';
    $('conn').className = bootNote ? 'bad' : '';
    st.className = d.stop ? 'stop' : '';
    if (!dragging && Date.now() - lastUserMs > 1000) { thr.value = d.target; showThr(d.target); }
    if (d.ina) {
      // One entry per ESP measurement (mt), polls in between repeat the same values.
      if (hist.length && d.mt < hist[hist.length - 1].t) hist = []; // ESP rebooted
      if (!hist.length || d.mt !== hist[hist.length - 1].t) {
        hist.push({ t:d.mt, out:d.out, target:d.target, v:d.v, a:d.a, w:d.w, g:d.g, eff:effOf(d.g, d.w) });
        if (hist.length > MAX_POINTS) hist.shift();
        recAdd(d);
      }
    }
    recUi();
    draw();
  } catch (e) {
    if (++failCount >= 3) { $('conn').textContent = 'keine Verbindung!'; $('conn').className = 'bad'; }
  } finally {
    clearTimeout(to);
    setTimeout(poll, Math.max(10, 100 - (Date.now() - t0)));
  }
}

// ---------- Charts ----------
function setup(c) {
  const r = window.devicePixelRatio || 1, w = c.clientWidth, h = c.clientHeight;
  if (c.width !== w * r || c.height !== h * r) { c.width = w * r; c.height = h * r; }
  const g = c.getContext('2d'); g.setTransform(r, 0, 0, r, 0, 0); g.clearRect(0, 0, w, h);
  g.font = '11px system-ui,sans-serif';
  return { g, w, h };
}
function niceMax(v) { if (v <= 1) return 1; const p = Math.pow(10, Math.floor(Math.log10(v))); for (const m of [1,2,5,10]) if (v <= m * p) return m * p; return 10 * p; }
function grid(g, x0, y0, x1, y1, yMax, ySteps, fmt, side) {
  g.strokeStyle = '#e3e6ea'; g.fillStyle = '#6b7280'; g.lineWidth = 1;
  g.textAlign = side === 'r' ? 'left' : 'right'; g.textBaseline = 'middle';
  for (let i = 0; i <= ySteps; i++) {
    const y = y1 - (y1 - y0) * i / ySteps;
    if (side !== 'r') { g.beginPath(); g.moveTo(x0, y); g.lineTo(x1, y); g.stroke(); }
    g.fillText(fmt(yMax * i / ySteps), side === 'r' ? x1 + 6 : x0 - 6, y);
  }
}
const axisMax = (pts, key) => SER[key].fix || niceMax(pts.reduce((m, p) => p[key] === null ? m : Math.max(m, p[key]), 1));
const axisFmt = max => v => v.toFixed(max < 5 ? 1 : 0);
function draw() {
  // Time series: selected quantity (left axis) and throttle (right axis)
  { const { g, w, h } = setup($('cTime'));
    const key = $('selTime').value;
    $('swTime').style.background = SER[key].col;
    const x0 = 44, x1 = w - 40, y0 = 8, y1 = h - 22;
    const tEnd = hist.length ? hist[hist.length - 1].t : 0, tStart = tEnd - WINDOW_MS;
    const pts = hist.filter(p => p.t >= tStart);
    const kMax = axisMax(pts, key);
    grid(g, x0, y0, x1, y1, kMax, 5, axisFmt(kMax), 'l');
    grid(g, x0, y0, x1, y1, 100, 5, v => v.toFixed(0), 'r');
    g.textAlign = 'center'; g.textBaseline = 'top';
    for (let s = 0; s <= 60; s += 10) g.fillText('-' + (60 - s) + ' s', x0 + (x1 - x0) * s / 60, y1 + 6);
    const X = t => x0 + (x1 - x0) * (t - tStart) / WINDOW_MS;
    const line = (k, max) => {
      g.strokeStyle = SER[k].col; g.lineWidth = 2; g.beginPath();
      let pen = false;
      pts.forEach(p => {
        if (p[k] === null) { pen = false; return; }
        const x = X(p.t), y = y1 - (y1 - y0) * Math.max(0, p[k]) / max;
        pen ? g.lineTo(x, y) : g.moveTo(x, y); pen = true;
      });
      g.stroke();
    };
    line('out', 100); line(key, kMax);
  }
  // Scatter: selected characteristic (x,y)
  { const { g, w, h } = setup($('cScatter'));
    const [xk, yk] = $('selXY').value.split(',');
    const pts = hist.filter(p => p[xk] !== null && p[yk] !== null);
    const x0 = 44, x1 = w - 12, y0 = 8, y1 = h - 34;
    const xMax = axisMax(pts, xk), yMax = axisMax(pts, yk);
    grid(g, x0, y0, x1, y1, yMax, 5, axisFmt(yMax), 'l');
    g.textAlign = 'center'; g.textBaseline = 'top'; g.fillStyle = '#6b7280';
    for (let i = 0; i <= 5; i++) g.fillText(axisFmt(xMax)(xMax * i / 5), x0 + (x1 - x0) * i / 5, y1 + 6);
    g.fillText(SER[xk].label + '  →', (x0 + x1) / 2, y1 + 19);
    g.save(); g.translate(10, (y0 + y1) / 2); g.rotate(-Math.PI / 2); g.fillText(SER[yk].label, 0, -6); g.restore();
    g.fillStyle = SER[yk].col + '59';
    pts.forEach(p => {
      g.beginPath();
      g.arc(x0 + (x1 - x0) * Math.max(0, p[xk]) / xMax, y1 - (y1 - y0) * Math.max(0, p[yk]) / yMax, 2.5, 0, 7);
      g.fill();
    });
    if (!pts.length) { g.textAlign = 'center'; g.textBaseline = 'middle'; g.fillStyle = '#6b7280';
      g.fillText(yk === 'g' || xk === 'g' ? 'Noch keine Schubwerte (Wägezelle angeschlossen und kalibriert?)' : 'Noch keine Messpunkte', (x0 + x1) / 2, (y0 + y1) / 2); }
  }
}
window.addEventListener('resize', draw);
poll();
</script>
</body>
</html>
)HTML";

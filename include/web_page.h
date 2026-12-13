#pragma once

// Single-page web interface. Self-contained (no CDN), charts drawn on <canvas>.
// Polls /data every 100 ms; the poll doubles as heartbeat for browser control.
// Placeholders __RAMP__, __OC__, __TO__, __CAP__ are replaced by the firmware.
static const char WEB_PAGE[] = R"HTML(<!DOCTYPE html>
<html lang="de">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Schubprüfstand</title>
<style>
  :root { --bg:#f4f5f7; --card:#fff; --ink:#1d2330; --muted:#6b7280; --line:#e3e6ea;
          --amp:#2563eb; --thr:#d97706; --stop:#dc2626; --ok:#059669; }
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
  .tile.warn { border-color:var(--stop); background:#fef2f2; }
  .panel { background:var(--card); border:1px solid var(--line); border-radius:10px; padding:14px; }
  .panel h2 { font-size:14px; margin:0 0 10px; }
  .ctrl { display:grid; grid-template-columns:1fr auto; gap:16px; align-items:center; }
  .slider { display:flex; align-items:center; gap:10px; flex-wrap:wrap; }
  input[type=range] { flex:1; min-width:200px; accent-color:var(--thr); height:28px; }
  button { font:inherit; border:1px solid var(--line); background:#fff; border-radius:8px; padding:8px 12px; cursor:pointer; }
  button:hover { background:#f0f2f5; }
  button:disabled { opacity:.45; cursor:default; }
  button.primary { background:var(--ok); color:#fff; border:none; font-weight:650; }
  button.primary:hover { filter:brightness(1.08); }
  input[type=number], input[type=text], select { font:inherit; border:1px solid var(--line); border-radius:8px; padding:7px 8px; background:#fff; }
  input[type=number] { width:90px; }
  #stop { background:var(--stop); color:#fff; border:none; font-size:26px; font-weight:800; padding:18px 40px; border-radius:12px; }
  #stop:hover { filter:brightness(1.1); }
  #status { font-size:14px; margin-top:8px; min-height:20px; }
  #status.stop { color:var(--stop); font-weight:650; }
  .hint { font-size:12px; color:var(--muted); }
  canvas { width:100%; height:260px; display:block; }
  .charts { display:grid; grid-template-columns:repeat(auto-fit,minmax(420px,1fr)); gap:16px; }
  .legend { font-size:12px; color:var(--muted); display:flex; gap:14px; margin-bottom:6px; align-items:center; flex-wrap:wrap; }
  .sw { display:inline-block; width:10px; height:10px; border-radius:2px; margin-right:5px; vertical-align:-1px; }
  .row { display:flex; gap:8px; flex-wrap:wrap; align-items:center; }
  .bar { height:8px; background:var(--line); border-radius:4px; overflow:hidden; margin-top:8px; }
  .bar > div { height:100%; width:0; background:var(--ok); transition:width .2s; }
  table { border-collapse:collapse; font-size:13px; font-variant-numeric:tabular-nums; width:100%; }
  th, td { padding:5px 8px; border-bottom:1px solid var(--line); text-align:right; }
  th:first-child, td:first-child { text-align:left; }
  th { color:var(--muted); font-weight:600; }
  .summary { display:grid; grid-template-columns:repeat(auto-fit,minmax(140px,1fr)); gap:8px; margin:10px 0; }
  .summary div { background:var(--bg); border-radius:8px; padding:8px 10px; font-size:12px; color:var(--muted); }
  .summary b { display:block; font-size:18px; color:var(--ink); font-variant-numeric:tabular-nums; }
  #cmpList { list-style:none; padding:0; margin:8px 0 0; font-size:13px; }
  #cmpList li { display:flex; align-items:center; gap:8px; padding:3px 0; }
  #cmpList button { padding:2px 8px; font-size:12px; }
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
        <div class="hint">Gas steigt höchstens __RAMP__ %/s. Über __OC__ A oder 2 s lang unter __UV__ V stoppt der Motor automatisch.
          Bricht die Verbindung bei Browser-Steuerung ab, stoppt er nach __TO__ s. Leertaste oder Esc = STOP.
          Nach dem Not-Aus am Taster lässt sich der Motor nur am Drehgeber wieder starten.</div>
      </div>
      <button id="stop">STOP</button>
    </div>
  </div>

  <div class="panel">
    <h2>Automatischer Test</h2>
    <div class="row">
      <select id="prof"></select>
      <label>Max. Gas <input type="number" id="maxPct" min="10" max="100" step="5" value="60"> %</label>
      <input type="text" id="label" placeholder="Propeller, z. B. 9x4,5" style="width:170px">
      <button class="primary" id="testBtn">▶ Test starten</button>
    </div>
    <div class="hint" id="profDesc" style="margin-top:8px"></div>
    <div id="testInfo" style="margin-top:8px; font-size:14px"></div>
    <div class="bar"><div id="testBar"></div></div>
    <div class="hint" style="margin-top:8px">Vor dem Start: Prüfstand fest, Propeller frei, niemand in der Propellerebene.
      Abbrechen jederzeit mit STOP, Leertaste, dem Taster oder durch Drehen am Drehgeber. Die Aufzeichnung startet und endet
      automatisch, die CSV wird am Ende heruntergeladen. Der Ablauf läuft auf dem ESP, die Seite muss aber offen bleiben.</div>
    <div id="results" hidden>
      <h2 style="margin-top:16px" id="resTitle">Ergebnis</h2>
      <div class="summary" id="resSummary"></div>
      <table id="resTable"></table>
      <canvas id="cTest" style="height:420px; margin-top:12px"></canvas>
      <div class="row" style="margin-top:8px">
        <button id="resCsv">Messdaten (CSV) erneut herunterladen</button>
        <button id="resStepsCsv">Ergebnistabelle als CSV</button>
      </div>
    </div>
  </div>

  <div class="panel">
    <h2>Propellervergleich (Stufentests)</h2>
    <div class="legend"><select id="cmpMode">
        <option value="w,g">Schub über Leistung</option>
        <option value="g,eff">Effizienz (g/W) über Schub</option>
        <option value="pct,g">Schub über Gas</option>
        <option value="pct,a">Strom über Gas</option>
      </select><span>Jeder abgeschlossene Stufentest wird hier im Browser gespeichert.</span></div>
    <canvas id="cCmp"></canvas>
    <ul id="cmpList"></ul>
  </div>

  <div class="panel">
    <h2>Wägezelle</h2>
    <div class="row">
      <button id="tare">Tara (auf 0 setzen)</button>
      <input type="number" id="calG" min="50" max="__CAP__" step="1" value="500"> g
      <button id="cal">Mit diesem Gewicht kalibrieren</button>
      <span id="lcInfo"></span>
    </div>
    <div class="hint" style="margin-top:8px">Kalibrieren: 1. ohne Last „Tara“ drücken. 2. Ein bekanntes Gewicht so anhängen oder auflegen,
      dass es in Schubrichtung zieht. 3. Gewicht in Gramm eintragen und „kalibrieren“ drücken.
      Der Faktor bleibt nach einem Neustart gespeichert. Die Tara macht der ESP bei jedem Start, vor jedem automatischen Test
      und beim Start einer Aufzeichnung selbst. Beides geht nur bei stehendem Motor. Messbereich __CAP__ g, darüber stoppt der Motor.</div>
  </div>

  <div class="charts">
    <div class="panel">
      <h2>Verlauf (letzte 60 s)</h2>
      <canvas id="cTime" style="height:420px"></canvas>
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
      <canvas id="cScatter" style="height:380px"></canvas>
    </div>
  </div>

  <div class="panel">
    <h2>Aufzeichnung</h2>
    <div class="row">
      <button id="rec">● Aufzeichnung starten</button>
      <button id="csv" disabled>CSV herunterladen</button>
      <span id="recInfo">Keine Aufzeichnung</span>
    </div>
    <div class="hint" style="margin-top:8px">Start leert die Diagramme, setzt die Stromspitze zurück und macht bei stehendem Motor eine Tara.
      10 Messpunkte pro Sekunde. Die CSV ist für Excel aufbereitet (Semikolon, Dezimalkomma).
      Die Aufzeichnung liegt im Browser: Tab offen lassen, bis sie heruntergeladen ist.</div>
    <div class="row" style="margin-top:12px">
      <button id="clear">Diagramme leeren</button>
      <button id="peak">Stromspitze zurücksetzen</button>
      <span class="hint">Die Stromspitze ist der höchste Strom seit dem Start bzw. Zurücksetzen (Anzeige unter „Strom“).</span>
    </div>
  </div>
</main>

<script>
const $ = id => document.getElementById(id);
const CELLS = 4, MAX_POINTS = 30000, WINDOW_MS = 60000, CAP_G = __CAP__;
const BUILD = '__BUILD__'; // firmware build this page came with
const BATT_MAH = 2200, BATT_USABLE = 0.8; // 4S 2200 mAh, use at most 80 % for flight time estimates
const MIN_W_FOR_EFF = 5;                   // below this power g/W is meaningless
let hist = [];  // live samples {t (ms), out, target, v, a, w, g, eff}; g/eff null without load cell
let lastUserMs = 0, dragging = false, sendTimer = null, failCount = 0;
let lastT = null, bootNote = '';
const effOf = (g, w) => (g !== null && w >= MIN_W_FOR_EFF) ? g / w : null;
const fmt = (x, k) => x === null || x === undefined || isNaN(x) ? '–' : x.toFixed(k);
const csvNum = (x, k) => x === null || x === undefined || isNaN(x) ? '' : x.toFixed(k).replace('.', ',');
const z2 = x => String(x).padStart(2, '0');
const stamp = d => d.getFullYear() + '-' + z2(d.getMonth() + 1) + '-' + z2(d.getDate()) + '_' + z2(d.getHours()) + '-' + z2(d.getMinutes());
const safeName = s => s.trim().replace(/[^A-Za-z0-9äöüÄÖÜß.,+-]+/g, '-').replace(/^-+|-+$/g, '');
function download(name, rows) {
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([String.fromCharCode(0xFEFF) + rows.join('\r\n')], { type:'text/csv;charset=utf-8' }));
  a.download = name; a.click();
}

// Chart quantities
const SER = {
  out: { label:'Gas (%)', col:'#d97706', fix:100 },
  pct: { label:'Gas (%)', col:'#d97706', fix:100 },
  g:   { label:'Schub (g)', col:'#059669' },
  a:   { label:'Strom (A)', col:'#2563eb' },
  w:   { label:'Leistung (W)', col:'#7c3aed' },
  v:   { label:'Spannung (V)', col:'#475569', free:true },
  eff: { label:'Effizienz (g/W)', col:'#0891b2' },
};
const STRIPS = ['out', 'g', 'a', 'w', 'v'];

// ---------- Manual control ----------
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
  const typing = /^(INPUT|SELECT|TEXTAREA)$/.test(e.target.tagName) && e.target.type !== 'range';
  if (e.code === 'Escape' || (e.code === 'Space' && !typing)) { e.preventDefault(); stop(); }
});
const resetPeak = () => fetch('/resetpeak', { method:'POST' }).catch(() => {});
const tareQuiet = () => fetch('/tare', { method:'POST' }).catch(() => {});
$('peak').addEventListener('click', resetPeak);
$('clear').addEventListener('click', () => { hist = []; draw(); });

// ---------- Load cell ----------
let lcMsg = '', lcMsgUntil = 0;
async function lcPost(path, body) {
  try { const r = await fetch(path, { method:'POST', body }); lcMsg = await r.text(); }
  catch (e) { lcMsg = 'keine Verbindung'; }
  lcMsgUntil = Date.now() + 4000;
}
$('tare').addEventListener('click', () => lcPost('/tare'));
$('cal').addEventListener('click', () => {
  const g = +$('calG').value;
  if (!(g >= 50 && g <= CAP_G)) { lcMsg = 'Gewicht zwischen 50 und ' + CAP_G + ' g eingeben'; lcMsgUntil = Date.now() + 4000; return; }
  lcPost('/calibrate', new URLSearchParams({ g }));
});
for (const id of ['selXY', 'cmpMode', 'prof', 'maxPct', 'label']) {
  const el = $(id);
  el.addEventListener('change', () => { localStorage.setItem(id, el.value); profUi(); draw(); });
}

// ---------- Recording (kept in the browser) ----------
let rec = [], recording = false, recStart = 0, recEnd = 0, recSaved = true, recLastT = null, recName = '';
let recT0 = null, recOffset = 0; // ESP time of the first sample; shift after an ESP restart
const fmtDur = ms => { const s = Math.round(ms / 1000); return Math.floor(s / 60) + ':' + z2(s % 60) + ' min'; };
function recUi() {
  const b = $('rec');
  b.textContent = recording ? '■ Aufzeichnung beenden' : '● Aufzeichnung starten';
  b.style.background = recording ? 'var(--stop)' : ''; b.style.color = recording ? '#fff' : '';
  b.disabled = !!test;
  $('csv').disabled = recording || !rec.length;
  $('recInfo').textContent = recording
    ? 'Aufzeichnung läuft: ' + fmtDur(Date.now() - recStart) + ' · ' + rec.length + ' Messpunkte'
    : rec.length ? 'Letzte Aufzeichnung: ' + fmtDur(recEnd - recStart) + ' · ' + rec.length + ' Messpunkte' + (recSaved ? ' · heruntergeladen' : ' · noch nicht heruntergeladen')
    : 'Keine Aufzeichnung';
}
function recBegin(name) {
  rec = []; recLastT = null; recT0 = null; recOffset = 0; recording = true; recSaved = false; recStart = Date.now(); recName = name;
  hist = []; resetPeak(); draw(); recUi();
}
$('rec').addEventListener('click', () => {
  if (recording) { recording = false; recEnd = Date.now(); recUi(); return; }
  if (!recSaved && !confirm('Die letzte Aufzeichnung wurde noch nicht heruntergeladen. Verwerfen?')) return;
  if (lastData && lastData.out === 0 && lastData.target === 0) tareQuiet();
  recBegin('schub_' + stamp(new Date()));
});
// p: one ESP measurement (time p.t in ms since ESP start), d: the poll it came with (control state)
function recAdd(p, d, note) {
  if (!recording) return;
  let event = note || '';
  if (recT0 === null) recT0 = p.t;
  if (recLastT !== null && p.t < recLastT) {
    event = 'ESP-Neustart ' + d.boot;
    recOffset = (rec.length ? rec[rec.length - 1].s * 1000 + 100 : 0) + recT0 - p.t;
  }
  recLastT = p.t;
  rec.push({ s:(p.t + recOffset - recT0) / 1000, tt:p.tt, out:p.out, target:p.target, v:p.v, a:p.a, w:p.w,
             g:p.g, eff:p.eff, src:d.test ? 'Automatik' : d.src === 'web' ? 'Browser' : 'Drehgeber', stop:d.stop, event });
}
function recCsv() {
  const rows = ['Zeit_s;Testzeit_s;Gas_Ist_%;Gas_Soll_%;Spannung_V;Strom_A;Leistung_W;Schub_g;Effizienz_g_W;Steuerung;Stopp;Ereignis'];
  rec.forEach(p => rows.push([csvNum(p.s, 2), csvNum(p.tt, 2), csvNum(p.out, 1), p.target, csvNum(p.v, 3), csvNum(p.a, 2),
                              csvNum(p.w, 1), csvNum(p.g, 0), csvNum(p.eff, 2), p.src, p.stop, p.event].join(';')));
  download(recName + '.csv', rows);
  recSaved = true; recUi();
}
$('csv').addEventListener('click', recCsv);
window.addEventListener('beforeunload', e => { if (test || recording || (rec.length && !recSaved)) { e.preventDefault(); e.returnValue = ''; } });

// ---------- Automatic test profiles ----------
// build(M) returns { pts: [[t s, throttle %], ...], phases: [{ name, pct, from, to }] }.
// Throttle values are fractions of the chosen maximum M. phases are the windows averaged in the results.
const PROFILES = {
  steps: {
    name:'Stufentest (Kennlinie)',
    desc:'10 Stufen von 10 bis 100 % des Höchstgases, je 1 s Rampe und 4 s halten, ausgewertet werden die letzten 2 s jeder Stufe. ' +
         'Ergibt Schub, Strom und Effizienz pro Stufe, ideal zum Vergleichen von Propellern. Dauer etwa 1 min.',
    compare:true,
    build(M) {
      const pts = [[0, 0], [3, 0]], phases = []; let t = 3;
      for (let k = 1; k <= 10; k++) {
        const p = M * k / 10; t += 1; pts.push([t, p]); t += 4; pts.push([t, p]);
        phases.push({ name:'Stufe ' + k, pct:p, from:t - 2, to:t });
      }
      pts.push([t + 2, 0], [t + 4, 0]);
      return { pts, phases };
    },
  },
  flight: {
    name:'Flugprofil (Start bis Landung)',
    desc:'Rollen, Start mit Höchstgas, Steigflug, Reiseflug, Manöver, zweiter Reiseflug, Sinkflug und Landeanflug, etwa 2 min. ' +
         'Zeigt Verbrauch in mAh und Wh und schätzt daraus die Flugzeit mit dem 2200-mAh-Akku.',
    build(M) {
      const k = [[0, 0], [3, 0], [5, .2], [10, .2], [13, 1], [20, 1], [21, .8], [35, .8], [37, .55], [60, .55],
                 [62, .85], [67, .85], [69, .55], [85, .55], [88, .25], [98, .25], [100, .35], [104, .35], [106, .12], [108, 0], [110, 0]];
      const ph = [['Rollen', .2, 6, 10], ['Start', 1, 14, 20], ['Steigflug', .8, 22, 35], ['Reiseflug', .55, 38, 60],
                  ['Manöver', .85, 63, 67], ['Reiseflug 2', .55, 70, 85], ['Sinkflug', .25, 89, 98], ['Landeanflug', .35, 101, 104]];
      return { pts:k.map(([t, f]) => [t, f * M]), phases:ph.map(([name, f, from, to]) => ({ name, pct:f * M, from, to })) };
    },
  },
  endurance: {
    name:'Dauerlauf (90 s)',
    desc:'90 s bei 75 % des Höchstgases. Vergleicht Anfang, Mitte und Ende: Wie stark sinken Schub und Spannung, wenn Akku, ' +
         'Motor und ESC warm werden? Danach Motor und ESC mit abgestecktem Akku von Hand auf Temperatur prüfen.',
    build(M) {
      const p = .75 * M;
      return { pts:[[0, 0], [3, 0], [8, p], [98, p], [100, 0], [102, 0]],
               phases:[{ name:'Anfang', pct:p, from:9, to:19 }, { name:'Mitte', pct:p, from:48, to:58 }, { name:'Ende', pct:p, from:88, to:98 }] };
    },
  },
};
for (const [key, p] of Object.entries(PROFILES)) $('prof').add(new Option(p.name, key));
for (const id of ['selXY', 'cmpMode', 'prof', 'maxPct', 'label']) {
  const v = localStorage.getItem(id);
  if (v !== null && (!$(id).options || [...$(id).options].some(o => o.value === v))) $(id).value = v;
}
const maxPct = () => Math.max(10, Math.min(100, Math.round(+$('maxPct').value || 60)));
function profUi() {
  const p = PROFILES[$('prof').value], b = p.build(maxPct());
  $('profDesc').textContent = p.desc + ' Höchstgas ' + maxPct() + ' %, Gesamtdauer ' + b.pts[b.pts.length - 1][0] + ' s.';
}

// ---------- Automatic test run ----------
let test = null;      // running test: { key, prof, max, label, pts, phases, startWall, seenRun }
let lastResult = null;
async function startTest() {
  if (test) return;
  const key = $('prof').value, prof = PROFILES[key], max = maxPct(), b = prof.build(max);
  const dur = b.pts[b.pts.length - 1][0];
  if (!confirm(prof.name + ' starten?\n\nDer Motor läuft 3 s nach dem Start automatisch an, etwa ' + dur + ' s lang, bis ' + max + ' % Gas.\n\n' +
               '• Prüfstand fest montiert?\n• Propeller frei, niemand in der Propellerebene?\n• Hände weg vom Prüfstand?\n\n' +
               'Abbrechen jederzeit mit STOP, Leertaste, Taster oder Drehgeber.')) return;
  if (!recSaved && rec.length && !confirm('Die letzte Aufzeichnung wurde noch nicht heruntergeladen. Verwerfen?')) return;
  const body = new URLSearchParams({ p:b.pts.map(([t, p]) => t.toFixed(1) + ':' + p.toFixed(1)).join(',') });
  let r;
  try { r = await fetch('/test/start', { method:'POST', body }); }
  catch (e) { $('testInfo').textContent = 'Keine Verbindung zum ESP'; return; }
  if (!r.ok) { $('testInfo').textContent = 'Nicht gestartet: ' + await r.text(); return; }
  const label = $('label').value.trim();
  test = { key, prof, max, label, pts:b.pts, phases:b.phases, dur, startWall:Date.now(), seenRun:false };
  recBegin('schub_' + (label ? safeName(label) + '_' : '') + key + '_' + stamp(new Date()));
  $('results').hidden = true;
  testUi(null);
}
$('testBtn').addEventListener('click', startTest);

function testUi(d) {
  $('testBtn').disabled = !!test;
  if (!test) return;
  const t = d && d.test ? d.testT : 0;
  const phase = test.phases.find(p => t >= p.from - 1.2 && t <= p.to);
  $('testInfo').textContent = test.prof.name + ' läuft: ' + t.toFixed(0) + ' / ' + test.dur + ' s' +
    (t < 3 ? ' · Countdown, Tara …' : '') + (phase ? ' · ' + phase.name : '') + (d ? ' · Soll ' + d.target + ' %' : '');
  $('testBar').style.width = Math.min(100, 100 * t / test.dur) + '%';
}

function finishTest(endState) {
  const done = endState === 'done';
  recording = false; recEnd = Date.now();
  const t = test; test = null;
  if (!done) recName += '_abgebrochen';
  $('testBar').style.width = done ? '100%' : $('testBar').style.width;
  $('testInfo').textContent = done ? t.prof.name + ' abgeschlossen.' : t.prof.name + ' abgebrochen' + (!lastData ? '' : lastData.stop ? ' (' + (STOP_TEXT[lastData.stop] || lastData.stop) + ')'
    : lastData.v < 9 ? ' (kein Akku angesteckt)' : '') + '.';
  lastResult = evaluate(t, done);
  showResult(lastResult);
  if (rec.length) recCsv();
  if (done && t.prof.compare && lastResult.phases.every(p => p.n > 0)) saveCompare(lastResult);
  testUi(null); recUi();
}

// Averages of each phase window plus energy totals over the whole test.
function evaluate(t, done) {
  const pts = rec.filter(p => p.tt !== null);
  const avg = (arr, k) => { const v = arr.map(p => p[k]).filter(x => x !== null); return v.length ? v.reduce((s, x) => s + x, 0) / v.length : null; };
  const phases = t.phases.map(ph => {
    const sel = pts.filter(p => p.tt >= ph.from && p.tt <= ph.to);
    const g = avg(sel, 'g'), w = avg(sel, 'w');
    return { name:ph.name, pct:ph.pct, n:sel.length, g, a:avg(sel, 'a'), v:avg(sel, 'v'), w, eff:effOf(g, w) };
  });
  let mAh = 0, Wh = 0;
  for (let i = 1; i < pts.length; i++) {
    const dt = Math.min(0.5, pts[i].tt - pts[i - 1].tt);
    if (dt > 0) { mAh += pts[i].a * dt / 3.6; Wh += pts[i].w * dt / 3600; }
  }
  const max = k => pts.reduce((m, p) => p[k] !== null && p[k] > m ? p[k] : m, -Infinity);
  const min = k => pts.reduce((m, p) => p[k] !== null && p[k] < m ? p[k] : m, Infinity);
  const dur = pts.length ? pts[pts.length - 1].tt : 0;
  return { key:t.key, name:t.prof.name, label:t.label, max:t.max, done, date:new Date().toISOString(), dur, phases, pts,
           mAh, Wh, gMax:max('g'), aMax:max('a'), wMax:max('w'), vMin:min('v'), file:recName };
}

function showResult(r) {
  $('results').hidden = false;
  $('resTitle').textContent = 'Ergebnis: ' + r.name + (r.label ? ' · ' + r.label : '') + (r.done ? '' : ' (abgebrochen)');
  const fin = x => isFinite(x) ? x : null;
  const items = [['Dauer', fmt(r.dur, 0) + ' s'], ['Max. Schub', fmt(fin(r.gMax), 0) + ' g'], ['Max. Strom', fmt(fin(r.aMax), 1) + ' A'],
                 ['Max. Leistung', fmt(fin(r.wMax), 0) + ' W'], ['Min. Spannung', fmt(fin(r.vMin), 2) + ' V'],
                 ['Verbrauch', fmt(r.mAh, 0) + ' mAh / ' + fmt(r.Wh, 2) + ' Wh']];
  if (r.key === 'flight' && r.done && r.mAh > 0) {
    const repeats = BATT_MAH * BATT_USABLE / r.mAh;
    items.push(['Flugzeit-Schätzung', fmt(repeats * r.dur / 60, 1) + ' min'],
               ['', 'bei ' + BATT_MAH + ' mAh, ' + Math.round(BATT_USABLE * 100) + ' % genutzt, Profil wiederholt']);
  }
  $('resSummary').innerHTML = items.map(([k, v]) => '<div>' + k + '<b>' + v + '</b></div>').join('');
  $('resTable').innerHTML = '<tr><th>Abschnitt</th><th>Gas %</th><th>Schub g</th><th>Strom A</th><th>Spannung V</th><th>Leistung W</th><th>g/W</th></tr>' +
    r.phases.map(p => '<tr><td>' + p.name + '</td><td>' + fmt(p.pct, 0) + '</td><td>' + fmt(p.g, 0) + '</td><td>' + fmt(p.a, 2) +
      '</td><td>' + fmt(p.v, 2) + '</td><td>' + fmt(p.w, 0) + '</td><td>' + fmt(p.eff, 2) + '</td></tr>').join('');
  draw();
}
$('resCsv').addEventListener('click', () => { if (rec.length) recCsv(); });
$('resStepsCsv').addEventListener('click', () => {
  if (!lastResult) return;
  const rows = ['Abschnitt;Gas_%;Schub_g;Strom_A;Spannung_V;Leistung_W;Effizienz_g_W'];
  lastResult.phases.forEach(p => rows.push([p.name, csvNum(p.pct, 0), csvNum(p.g, 0), csvNum(p.a, 2), csvNum(p.v, 2), csvNum(p.w, 1), csvNum(p.eff, 2)].join(';')));
  download(lastResult.file + '_ergebnis.csv', rows);
});

// ---------- Propeller comparison (stored in the browser) ----------
const CMP_KEY = 'schubVergleich', CMP_COLS = ['#2563eb', '#dc2626', '#059669', '#d97706', '#7c3aed', '#0891b2', '#db2777', '#4b5563'];
const loadCmp = () => { try { return JSON.parse(localStorage.getItem(CMP_KEY)) || []; } catch (e) { return []; } };
function saveCompare(r) {
  const list = loadCmp();
  list.push({ id:Date.now(), label:r.label || 'ohne Namen', date:r.date, max:r.max,
              steps:r.phases.map(p => ({ pct:p.pct, g:p.g, a:p.a, v:p.v, w:p.w, eff:p.eff })) });
  localStorage.setItem(CMP_KEY, JSON.stringify(list));
  cmpUi();
}
function cmpUi() {
  const list = loadCmp();
  $('cmpList').innerHTML = list.length ? list.map((c, i) =>
    '<li><i class="sw" style="background:' + CMP_COLS[i % CMP_COLS.length] + '"></i>' + c.label + ' · ' +
    new Date(c.date).toLocaleString() + ' · max. ' + c.max + ' %<button data-del="' + c.id + '">löschen</button></li>').join('')
    : '<li class="hint">Noch keine Stufentests gespeichert.</li>';
  $('cmpList').querySelectorAll('[data-del]').forEach(b => b.addEventListener('click', () => {
    if (!confirm('Diesen Test aus dem Vergleich löschen?')) return;
    localStorage.setItem(CMP_KEY, JSON.stringify(loadCmp().filter(c => c.id !== +b.dataset.del))); cmpUi();
  }));
  draw();
}

// ---------- Polling ----------
const STOP_TEXT = { Button:'STOP (Taster)', Web:'STOP (Browser)', Overcurrent:'STOP: Überstrom!', WebLost:'STOP: Browser-Verbindung verloren',
                    Overload:'STOP: Wägezelle überlastet!', Undervoltage:'STOP: Akku leer!' };
const LC_TEXT = { missing:'HX711 nicht gefunden – Verdrahtung prüfen', tare:'Tara läuft …', cal:'Kalibriere …' };
let lastData = null, lastSeq = 0; // lastSeq: newest ESP sample received
async function poll() {
  const t0 = Date.now();
  const ctl = new AbortController();
  const to = setTimeout(() => ctl.abort(), 1000);
  try {
    const d = await (await fetch('/data?since=' + lastSeq, { signal:ctl.signal, cache:'no-store' })).json();
    lastData = d; failCount = 0;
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
    $('vSrc').textContent = 'Steuerung ' + (d.test ? 'Automatik' : d.src === 'web' ? 'Browser' : 'Drehgeber');
    const eff = effOf(d.g, d.w);
    $('vG').textContent = d.g !== null ? d.g.toFixed(0) + ' g' : '–';
    $('vEff').textContent = 'Effizienz ' + (eff !== null ? eff.toFixed(2) + ' g/W' : '–');
    $('tileG').className = 'tile' + (d.g !== null && Math.abs(d.g) > 0.9 * CAP_G ? ' warn' : '');
    $('lcInfo').textContent = Date.now() < lcMsgUntil ? lcMsg
      : LC_TEXT[d.lc] || ((d.lcCal ? 'bereit' : 'nicht kalibriert (Rohwert ' + d.lcRaw + ')') + (d.lcNote ? ' · ' + d.lcNote : ''));
    const idle = d.out === 0 && d.target === 0;
    $('tare').disabled = $('cal').disabled = !idle || d.lc !== 'ok';
    const st = $('status');
    st.textContent = !d.stop ? '' : (STOP_TEXT[d.stop] || 'STOP') +
      (d.stop === 'Button' ? ' – Freigabe vor Ort: Drehregler drücken' : d.stop === 'Undervoltage' ? ' – Akku laden' : ' – zum Weiterfahren Gas erhöhen');
    st.className = d.stop ? 'stop' : '';
    if (lastT !== null && d.t < lastT) bootNote = 'ESP neu gestartet (' + d.boot + ') um ' + new Date().toLocaleTimeString();
    lastT = d.t;
    const stale = d.build && d.build !== BUILD;
    $('conn').textContent = stale ? 'Neue Firmware auf dem ESP: bitte Seite neu laden (F5)'
      : bootNote ? 'verbunden · ' + bootNote : 'verbunden';
    $('conn').className = stale || bootNote ? 'bad' : '';
    if (!dragging && Date.now() - lastUserMs > 1000) { thr.value = d.target; showThr(d.target); }
    // Every ESP measurement since the last poll, oldest first (the ESP buffers the last 6 s).
    if (d.seq < lastSeq) lastSeq = 0; // ESP rebooted, its counter starts again
    let note = d.lost ? 'Lücke: ' + d.lost + ' Messpunkte fehlen' : '';
    for (const [seq, ms, out, target, v, a, g, tt] of d.s) {
      if (seq <= lastSeq) continue;
      lastSeq = seq;
      if (hist.length && ms < hist[hist.length - 1].t) hist = []; // ESP rebooted
      const p = { t:ms, out, target, v, a, w:v * a, g, eff:effOf(g, v * a), tt };
      hist.push(p);
      if (hist.length > MAX_POINTS) hist.shift();
      recAdd(p, d, note); note = '';
    }
    if (test) {
      if (d.test) test.seenRun = true;
      if ((test.seenRun && !d.test) || (!test.seenRun && Date.now() - test.startWall > 3000)) finishTest(test.seenRun ? d.testEnd : 'aborted');
      else testUi(d);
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
const valid = x => x !== null && x !== undefined && isFinite(x);
// Axis range of a quantity: fixed, 0..nice maximum, or (voltage) around the data.
function range(pts, key) {
  const s = SER[key];
  if (s.fix) return [0, s.fix];
  const vals = pts.map(p => p[key]).filter(valid);
  if (s.free) {
    if (!vals.length) return [0, 1];
    const lo = Math.min(...vals), hi = Math.max(...vals), pad = Math.max(0.05, (hi - lo) * 0.1);
    return [Math.floor((lo - pad) * 10) / 10, Math.ceil((hi + pad) * 10) / 10];
  }
  return [0, niceMax(vals.reduce((m, x) => Math.max(m, x), 1))];
}
const tick = (x, span) => x.toFixed(span < 5 ? 1 : 0);

// Stacked strips sharing one time axis: one strip per quantity.
function drawStrips(canvas, pts, tKey, t0, t1, keys, xLabel) {
  const { g, w, h } = setup(canvas);
  const x0 = 50, x1 = w - 10, top = 4, bottom = h - 20, gap = 8;
  const sh = (bottom - top - gap * (keys.length - 1)) / keys.length;
  const X = t => x0 + (x1 - x0) * (t - t0) / Math.max(1e-9, t1 - t0);
  keys.forEach((k, i) => {
    const ya = top + i * (sh + gap), yb = ya + sh, [lo, hi] = range(pts, k), Y = v => yb - (yb - ya) * (v - lo) / (hi - lo);
    g.strokeStyle = '#e3e6ea'; g.lineWidth = 1;
    g.strokeRect(x0, ya, x1 - x0, sh);
    g.beginPath(); g.moveTo(x0, (ya + yb) / 2); g.lineTo(x1, (ya + yb) / 2); g.stroke();
    g.fillStyle = '#6b7280'; g.textAlign = 'right'; g.textBaseline = 'top'; g.fillText(tick(hi, hi - lo), x0 - 4, ya);
    g.textBaseline = 'bottom'; g.fillText(tick(lo, hi - lo), x0 - 4, yb);
    g.textAlign = 'left'; g.textBaseline = 'top'; g.fillStyle = SER[k].col; g.font = '600 11px system-ui,sans-serif';
    g.fillText(SER[k].label, x0 + 6, ya + 3); g.font = '11px system-ui,sans-serif';
    g.strokeStyle = SER[k].col; g.lineWidth = 1.6; g.beginPath();
    let pen = false;
    pts.forEach(p => {
      if (!valid(p[k]) || p[tKey] < t0) { pen = false; return; }
      const x = X(p[tKey]), y = Math.max(ya, Math.min(yb, Y(p[k])));
      pen ? g.lineTo(x, y) : g.moveTo(x, y); pen = true;
    });
    g.stroke();
  });
  g.fillStyle = '#6b7280'; g.textAlign = 'center'; g.textBaseline = 'top';
  for (let i = 0; i <= 6; i++) g.fillText(xLabel(t0 + (t1 - t0) * i / 6), x0 + (x1 - x0) * i / 6, bottom + 5);
}

function drawScatter(canvas, series, xk, yk, emptyText) {
  const { g, w, h } = setup(canvas);
  const all = series.flatMap(s => s.pts).filter(p => valid(p[xk]) && valid(p[yk]));
  const x0 = 50, x1 = w - 12, y0 = 8, y1 = h - 34;
  const [xl, xh] = range(all, xk), [yl, yh] = range(all, yk);
  const X = v => x0 + (x1 - x0) * (v - xl) / (xh - xl), Y = v => y1 - (y1 - y0) * (v - yl) / (yh - yl);
  g.strokeStyle = '#e3e6ea'; g.fillStyle = '#6b7280'; g.lineWidth = 1;
  for (let i = 0; i <= 5; i++) {
    const vy = yl + (yh - yl) * i / 5, vx = xl + (xh - xl) * i / 5;
    g.beginPath(); g.moveTo(x0, Y(vy)); g.lineTo(x1, Y(vy)); g.stroke();
    g.textAlign = 'right'; g.textBaseline = 'middle'; g.fillText(tick(vy, yh - yl), x0 - 6, Y(vy));
    g.textAlign = 'center'; g.textBaseline = 'top'; g.fillText(tick(vx, xh - xl), X(vx), y1 + 6);
  }
  g.fillText(SER[xk].label + '  →', (x0 + x1) / 2, y1 + 19);
  g.save(); g.translate(12, (y0 + y1) / 2); g.rotate(-Math.PI / 2); g.fillText(SER[yk].label, 0, -6); g.restore();
  series.forEach(s => {
    const pts = s.pts.filter(p => valid(p[xk]) && valid(p[yk]));
    if (s.line) {
      g.strokeStyle = s.col; g.lineWidth = 2; g.beginPath();
      pts.forEach((p, i) => i ? g.lineTo(X(p[xk]), Y(p[yk])) : g.moveTo(X(p[xk]), Y(p[yk]))); g.stroke();
    }
    g.fillStyle = s.line ? s.col : s.col + '59';
    pts.forEach(p => { g.beginPath(); g.arc(X(Math.max(xl, p[xk])), Y(Math.max(yl, p[yk])), s.line ? 3.5 : 2.5, 0, 7); g.fill(); });
  });
  if (!all.length) { g.textAlign = 'center'; g.textBaseline = 'middle'; g.fillText(emptyText, (x0 + x1) / 2, (y0 + y1) / 2); }
}

function draw() {
  const tEnd = hist.length ? hist[hist.length - 1].t : WINDOW_MS;
  drawStrips($('cTime'), hist, 't', tEnd - WINDOW_MS, tEnd, STRIPS, t => '-' + Math.round((tEnd - t) / 1000) + ' s');
  const [xk, yk] = $('selXY').value.split(',');
  drawScatter($('cScatter'), [{ pts:hist, col:SER[yk].col }], xk, yk,
              xk === 'g' || yk === 'g' ? 'Noch keine Schubwerte (Wägezelle angeschlossen und kalibriert?)' : 'Noch keine Messpunkte');
  if (lastResult && !$('results').hidden)
    drawStrips($('cTest'), lastResult.pts, 'tt', 0, Math.max(1, lastResult.dur), STRIPS, t => Math.round(t) + ' s');
  const [cx, cy] = $('cmpMode').value.split(',');
  drawScatter($('cCmp'), loadCmp().map((c, i) => ({ pts:c.steps, col:CMP_COLS[i % CMP_COLS.length], line:true })), cx, cy,
              'Noch keine Stufentests gespeichert');
}
window.addEventListener('resize', draw);
profUi(); cmpUi(); recUi(); testUi(null);
poll();
</script>
</body>
</html>
)HTML";

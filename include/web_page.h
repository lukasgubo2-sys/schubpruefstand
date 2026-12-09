#pragma once

// Single-page web interface. Self-contained (no CDN), charts drawn on <canvas>.
// Polls /data every 200 ms; the poll doubles as heartbeat for browser control.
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

  <div class="charts">
    <div class="panel">
      <h2>Verlauf (letzte 60 s)</h2>
      <div class="legend"><span><i class="sw" style="background:var(--amp)"></i>Strom (A, links)</span>
        <span><i class="sw" style="background:var(--thr)"></i>Gas (%, rechts)</span></div>
      <canvas id="cTime"></canvas>
    </div>
    <div class="panel">
      <h2>Strom über Gas</h2>
      <div class="legend"><span><i class="sw" style="background:var(--amp)"></i>Messpunkte dieser Sitzung</span></div>
      <canvas id="cScatter"></canvas>
    </div>
  </div>

  <div class="panel row">
    <button id="csv">CSV herunterladen</button>
    <button id="clear">Diagramme leeren</button>
    <button id="peak">Spitze zurücksetzen</button>
    <span class="hint" id="count" style="align-self:center"></span>
  </div>
</main>

<script>
const $ = id => document.getElementById(id);
const CELLS = 4, MAX_POINTS = 30000, WINDOW_MS = 60000;
let hist = [];          // {t, out, target, v, a, w}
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
$('peak').addEventListener('click', () => fetch('/resetpeak', { method:'POST' }).catch(() => {}));
$('clear').addEventListener('click', () => { hist = []; draw(); });
$('csv').addEventListener('click', () => {
  const rows = ['time_ms,throttle_pct,target_pct,voltage_V,current_A,power_W'];
  hist.forEach(p => rows.push([p.t, p.out.toFixed(1), p.target, p.v.toFixed(3), p.a.toFixed(2), p.w.toFixed(1)].join(',')));
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([rows.join('\n')], { type:'text/csv' }));
  a.download = 'schub_' + new Date().toISOString().slice(0,19).replace(/[:T]/g,'-') + '.csv';
  a.click();
});

// ---------- Polling ----------
const STOP_TEXT = { Button:'STOP (Taster)', Web:'STOP (Browser)', Overcurrent:'STOP: Überstrom!', WebLost:'STOP: Browser-Verbindung verloren' };
async function poll() {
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
      if (hist.length && d.t < hist[hist.length - 1].t) hist = []; // ESP rebooted
      if (!hist.length || d.t !== hist[hist.length - 1].t) {
        hist.push({ t:d.t, out:d.out, target:d.target, v:d.v, a:d.a, w:d.w });
        if (hist.length > MAX_POINTS) hist.shift();
      }
    }
    $('count').textContent = hist.length + ' Messpunkte';
    draw();
  } catch (e) {
    if (++failCount >= 3) { $('conn').textContent = 'keine Verbindung!'; $('conn').className = 'bad'; }
  } finally {
    clearTimeout(to);
    setTimeout(poll, 200);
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
function draw() {
  // Time series: current (left axis) and throttle (right axis)
  { const { g, w, h } = setup($('cTime'));
    const x0 = 44, x1 = w - 40, y0 = 8, y1 = h - 22;
    const tEnd = hist.length ? hist[hist.length - 1].t : 0, tStart = tEnd - WINDOW_MS;
    const pts = hist.filter(p => p.t >= tStart);
    const aMax = niceMax(pts.reduce((m, p) => Math.max(m, p.a), 1));
    grid(g, x0, y0, x1, y1, aMax, 5, v => v.toFixed(aMax < 5 ? 1 : 0), 'l');
    grid(g, x0, y0, x1, y1, 100, 5, v => v.toFixed(0), 'r');
    g.textAlign = 'center'; g.textBaseline = 'top';
    for (let s = 0; s <= 60; s += 10) g.fillText('-' + (60 - s) + ' s', x0 + (x1 - x0) * s / 60, y1 + 6);
    const X = t => x0 + (x1 - x0) * (t - tStart) / WINDOW_MS;
    const line = (key, max, col) => {
      g.strokeStyle = col; g.lineWidth = 2; g.beginPath();
      pts.forEach((p, i) => { const x = X(p.t), y = y1 - (y1 - y0) * Math.max(0, p[key]) / max; i ? g.lineTo(x, y) : g.moveTo(x, y); });
      g.stroke();
    };
    line('out', 100, '#d97706'); line('a', aMax, '#2563eb');
  }
  // Scatter: current over throttle
  { const { g, w, h } = setup($('cScatter'));
    const x0 = 44, x1 = w - 12, y0 = 8, y1 = h - 22;
    const aMax = niceMax(hist.reduce((m, p) => Math.max(m, p.a), 1));
    grid(g, x0, y0, x1, y1, aMax, 5, v => v.toFixed(aMax < 5 ? 1 : 0), 'l');
    g.textAlign = 'center'; g.textBaseline = 'top'; g.fillStyle = '#6b7280';
    for (let s = 0; s <= 100; s += 20) g.fillText(s + ' %', x0 + (x1 - x0) * s / 100, y1 + 6);
    g.fillStyle = 'rgba(37,99,235,0.35)';
    hist.forEach(p => {
      g.beginPath();
      g.arc(x0 + (x1 - x0) * p.out / 100, y1 - (y1 - y0) * Math.max(0, p.a) / aMax, 2.5, 0, 7);
      g.fill();
    });
  }
}
window.addEventListener('resize', draw);
poll();
</script>
</body>
</html>
)HTML";

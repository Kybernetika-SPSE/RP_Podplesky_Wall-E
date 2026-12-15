#pragma once

namespace walle_web {

inline constexpr const char* kDashboardHtml = R"HTML(<!DOCTYPE html>
<html lang="cs">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, maximum-scale=1, user-scalable=no">
<title>WALL-E Mission Control · PCB v2.0</title>
<style>
  :root {
    --bg: #0b0f14; --card: #131a24; --card2: #0e141c; --border: #233042;
    --text: #ecf2f8; --muted: #889bb4;
    --green: #22c55e; --red: #ef4444; --amber: #f59e0b;
    --purple: #a78bfa; --blue: #38bdf8; --cyan: #06b6d4;
  }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body {
    font-family: system-ui, -apple-system, 'Segoe UI', Roboto, sans-serif;
    background: var(--bg); color: var(--text);
    padding: 10px 12px 24px; max-width: 1380px; margin: 0 auto;
    -webkit-user-select: none; user-select: none;
  }
  .hdr {
    display: flex; flex-wrap: wrap; justify-content: space-between; align-items: center;
    gap: 8px; margin-bottom: 10px; padding-bottom: 8px; border-bottom: 1px solid var(--border);
  }
  .title-wrap { display: flex; align-items: baseline; gap: 10px; flex-wrap: wrap; }
  h1 { font-size: 1.15rem; color: var(--amber); letter-spacing: 0.6px; }
  .sub { font-family: monospace; font-size: 0.78rem; color: var(--muted); }
  .badges { display: flex; gap: 6px; flex-wrap: wrap; }
  .badge {
    padding: 4px 9px; border-radius: 6px; font-weight: 700; font-size: 0.76rem;
    font-family: monospace; background: #1e2838; color: var(--muted); border: 1px solid #2b394e;
  }
  .b-ok { background: #123c24; color: var(--green); border-color: #1e6b3f; }
  .b-warn { background: #4a2a07; color: var(--amber); border-color: #854d0e; }
  .b-err { background: #470e0e; color: var(--red); border-color: #991b1b; }
  .b-cruise { background: #2b125c; color: var(--purple); border-color: #5b21b6; }
  .b-blue { background: #0b3954; color: var(--blue); border-color: #0369a1; }

  .toolbar { display: grid; grid-template-columns: 2fr 1fr 1fr; gap: 8px; margin-bottom: 10px; }
  @media (max-width: 680px) { .toolbar { grid-template-columns: 1fr 1fr; } .btn-estop { grid-column: 1 / -1; } }
  button {
    padding: 10px 12px; border: 1px solid transparent; border-radius: 8px;
    font-weight: 700; font-size: 0.86rem; cursor: pointer; touch-action: manipulation;
    transition: transform 60ms ease, filter 80ms ease;
  }
  button:active { transform: scale(0.98); filter: brightness(1.15); }
  .btn-estop { background: #991b1b; color: #fff; border-color: #dc2626; font-size: 0.95rem; letter-spacing: 0.4px; }
  .btn-estop.locked { background: #14532d; border-color: #22c55e; }
  .btn-sec { background: #1d2838; color: var(--text); border-color: var(--border); }
  .btn-sec:hover { background: #263449; }

  .grid { display: grid; grid-template-columns: repeat(12, 1fr); gap: 10px; }
  .card {
    background: var(--card); border: 1px solid var(--border); border-radius: 10px; padding: 11px 12px;
    display: flex; flex-direction: column; gap: 8px;
  }
  .c-6 { grid-column: span 6; }
  .c-4 { grid-column: span 4; }
  .c-8 { grid-column: span 8; }
  .c-12 { grid-column: span 12; }
  @media (max-width: 1024px) { .c-4, .c-6, .c-8 { grid-column: span 12; } }

  .card-hdr { display: flex; justify-content: space-between; align-items: center; gap: 6px; }
  .card h2 { font-size: 0.8rem; color: var(--blue); text-transform: uppercase; letter-spacing: 0.6px; }
  .hint { font-size: 0.72rem; color: var(--muted); font-family: monospace; }

  .kv {
    display: flex; justify-content: space-between; align-items: center; gap: 8px;
    font-family: monospace; font-size: 0.84rem; padding: 3px 0; border-bottom: 1px solid #1b2432;
  }
  .kv:last-child { border-bottom: none; }
  .k { color: var(--muted); }
  .v { font-weight: 700; text-align: right; }

  .bar-wrap { position: relative; height: 22px; background: #090d13; border: 1px solid var(--border); border-radius: 5px; overflow: hidden; }
  .bar-mid { position: absolute; left: 50%; top: 0; bottom: 0; width: 1px; background: #4a5d75; }
  .bar-fill { position: absolute; top: 2px; bottom: 2px; transition: width 40ms linear, left 40ms linear; }
  .bar-lbl { position: absolute; inset: 0; display: flex; align-items: center; justify-content: center; font-family: monospace; font-size: 0.78rem; font-weight: 700; text-shadow: 0 1px 2px #000; }

  .drive-layout { display: grid; grid-template-columns: 1fr 145px; gap: 10px; align-items: center; }
  @media (max-width: 520px) { .drive-layout { grid-template-columns: 1fr; } }
  .canvas-box {
    background: var(--card2); border: 1px solid var(--border); border-radius: 8px;
    width: 100%; display: block;
  }
  canvas.robot-cv { width: 145px; height: 155px; margin: 0 auto; }
  canvas.chart-cv { width: 100%; height: 150px; }
  canvas.stick-cv { width: 112px; height: 112px; }
  canvas.joy-cv { width: 168px; height: 168px; touch-action: none; cursor: crosshair; }

  .health-grid { display: grid; grid-template-columns: repeat(3, 1fr); gap: 6px; }
  @media (max-width: 500px) { .health-grid { grid-template-columns: repeat(2, 1fr); } }
  .pill {
    display: flex; align-items: center; gap: 6px; padding: 5px 8px; border-radius: 6px;
    background: var(--card2); border: 1px solid var(--border); font-family: monospace; font-size: 0.76rem;
  }
  .dot { width: 8px; height: 8px; border-radius: 50%; background: #475569; flex-shrink: 0; }
  .dot.ok { background: var(--green); box-shadow: 0 0 6px var(--green); }
  .dot.err { background: var(--red); box-shadow: 0 0 6px var(--red); }
  .dot.warn { background: var(--amber); box-shadow: 0 0 6px var(--amber); }

  .sticks-row { display: flex; justify-content: space-around; align-items: center; gap: 8px; flex-wrap: wrap; }
  .stick-col { display: flex; flex-direction: column; align-items: center; gap: 4px; font-family: monospace; font-size: 0.75rem; color: var(--muted); }
  .trig-row { display: grid; grid-template-columns: 1fr 1fr; gap: 8px; }
  .u-bar { position: relative; height: 16px; background: #090d13; border: 1px solid var(--border); border-radius: 4px; overflow: hidden; }
  .u-fill { position: absolute; left: 0; top: 0; bottom: 0; background: var(--blue); transition: width 40ms linear; }
  .u-lbl { position: absolute; inset: 0; display: flex; align-items: center; justify-content: center; font-family: monospace; font-size: 0.72rem; font-weight: 700; }

  .ctrl-split { display: grid; grid-template-columns: 1fr 176px; gap: 12px; align-items: center; }
  @media (max-width: 560px) { .ctrl-split { grid-template-columns: 1fr; justify-items: center; } }
  .jog-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 6px; width: 100%; }
  .btn-jog {
    background: #1b283a; color: var(--text); border: 1px solid #324661;
    padding: 10px 6px; font-family: monospace; font-size: 0.8rem; touch-action: none;
  }
  .btn-jog.active { background: #1d4ed8; border-color: #60a5fa; color: #fff; }
  .web-toggle {
    display: flex; align-items: center; justify-content: space-between; gap: 8px;
    background: var(--card2); border: 1px solid var(--border); border-radius: 8px; padding: 8px 10px;
  }
  .btn-web { padding: 6px 12px; font-size: 0.78rem; background: #1e293b; color: var(--muted); border-color: var(--border); }
  .btn-web.on { background: #0369a1; color: #fff; border-color: #38bdf8; }

  .slider-row { display: flex; flex-direction: column; gap: 3px; }
  .slider-top { display: flex; justify-content: space-between; font-family: monospace; font-size: 0.8rem; }
  input[type=range] { width: 100%; accent-color: var(--amber); cursor: pointer; }

  .log-box {
    background: #080b10; border: 1px solid var(--border); border-radius: 8px;
    height: 155px; overflow-y: auto; padding: 7px 9px;
    font-family: ui-monospace, 'Cascadia Mono', monospace; font-size: 0.77rem; line-height: 1.45;
    -webkit-user-select: text; user-select: text;
  }
  .log-line { white-space: pre-wrap; word-break: break-word; }
  .lvl-INFO { color: #cbd5e1; }
  .lvl-WARN { color: var(--amber); }
  .lvl-ERR { color: var(--red); font-weight: 700; }
  .legend { display: flex; gap: 10px; flex-wrap: wrap; font-family: monospace; font-size: 0.72rem; color: var(--muted); }
  .leg-i { display: flex; align-items: center; gap: 4px; }
  .leg-sw { width: 10px; height: 3px; display: inline-block; }
</style>
</head>
<body>
  <div class="hdr">
    <div class="title-wrap">
      <h1>WALL-E MISSION CONTROL</h1>
      <span class="sub" id="v-meta">PCB v2.0 · PCA9685 + INA219</span>
    </div>
    <div class="badges">
      <span id="b-conn" class="badge">PŘIPOJUJI...</span>
      <span id="b-mode" class="badge">NONE</span>
      <span id="b-estop" class="badge b-ok">AKTIVNÍ</span>
      <span id="b-cruise" class="badge">TEMPOMAT OFF</span>
      <span id="b-batt" class="badge">BAT —</span>
      <span id="b-loop" class="badge">0 Hz</span>
      <span id="b-up" class="badge">00:00</span>
    </div>
  </div>

  <div class="toolbar">
    <button id="btn-estop" class="btn-estop" onclick="post('/api/estop')">E-STOP (MEZERNÍK)</button>
    <button class="btn-sec" onclick="post('/api/enc_reset')">VYNULOVAT ENKODÉRY</button>
    <button class="btn-sec" onclick="exportCsv()">EXPORT CSV (<span id="csv-cnt">0</span>)</button>
  </div>

  <div class="grid">
    <!-- 1. Pohon + Enkodery + 2D WALL-E -->
    <div class="card c-6">
      <div class="card-hdr">
        <h2>Pohon &amp; Odometrie (PCA9685 1 kHz)</h2>
        <span class="hint" id="v-dry">—</span>
      </div>
      <div class="drive-layout">
        <div>
          <div class="kv"><span class="k">Levý pás (CH0 / CH1)</span><span class="v" id="v-lpwm">0 PWM</span></div>
          <div class="bar-wrap"><div class="bar-mid"></div><div id="bar-l" class="bar-fill"></div><div id="lbl-l" class="bar-lbl">0 %</div></div>
          <div class="kv" style="margin-top:6px"><span class="k">Pravý pás (CH2 / CH3)</span><span class="v" id="v-rpwm">0 PWM</span></div>
          <div class="bar-wrap"><div class="bar-mid"></div><div id="bar-r" class="bar-fill"></div><div id="lbl-r" class="bar-lbl">0 %</div></div>
          <div style="margin-top:8px">
            <div class="kv"><span class="k">Otáčky L / R (ΔRPM)</span><span class="v" id="v-rpm">0.0 / 0.0 (0.0)</span></div>
            <div class="kv"><span class="k">Rychlost L / R</span><span class="v" id="v-cms">0.0 / 0.0 cm/s</span></div>
            <div class="kv"><span class="k">Ujetá dráha L / R</span><span class="v" id="v-dist">0.00 / 0.00 m</span></div>
            <div class="kv"><span class="k">Surové tiky L / R</span><span class="v" id="v-enc">0 / 0</span></div>
            <div class="kv"><span class="k">Tempomat cíl</span><span class="v" id="v-cruise">OFF</span></div>
          </div>
        </div>
        <canvas id="cv-robot" class="canvas-box robot-cv"></canvas>
      </div>
    </div>

    <!-- 2. HW Diagnostika & Jetson Orin Nano -->
    <div class="card c-6">
      <div class="card-hdr">
        <h2>HW Diagnostika &amp; Jetson Orin Nano</h2>
        <span class="hint" id="v-wdg-reason">Watchdog OK</span>
      </div>
      <div class="health-grid">
        <div class="pill"><span id="d-pca" class="dot"></span>PCA9685 0x40</div>
        <div class="pill"><span id="d-oe" class="dot"></span>OE PAC.06</div>
        <div class="pill"><span id="d-ina" class="dot"></span>INA219 0x41</div>
        <div class="pill"><span id="d-encl" class="dot"></span>ENK L (23/29)</div>
        <div class="pill"><span id="d-encr" class="dot"></span>ENK R (13/15)</div>
        <div class="pill"><span id="d-wdg" class="dot"></span>WATCHDOG</div>
      </div>
      <div>
        <div class="kv"><span class="k">3S LiPo baterie (INA219)</span><span class="v" id="v-batt">—</span></div>
        <div class="kv"><span class="k">Teplota CPU / GPU</span><span class="v" id="v-temps">— / —</span></div>
        <div class="kv"><span class="k">Vytížení CPU</span><span class="v" id="v-cpu">0.0 %</span></div>
        <div class="kv"><span class="k">Operační paměť RAM</span><span class="v" id="v-ram">0 / 0 MB (0 %)</span></div>
        <div class="kv"><span class="k">Wi-Fi signál</span><span class="v" id="v-wifi">—</span></div>
      </div>
    </div>

    <!-- 3. Živé grafy (PWM/RPM + Baterie) -->
    <div class="card c-8">
      <div class="card-hdr">
        <h2>Živý graf: PWM &amp; RPM (30 s)</h2>
        <div class="legend">
          <span class="leg-i"><span class="leg-sw" style="background:#22c55e"></span>PWM L</span>
          <span class="leg-i"><span class="leg-sw" style="background:#38bdf8"></span>PWM R</span>
          <span class="leg-i"><span class="leg-sw" style="background:#f59e0b"></span>RPM L</span>
          <span class="leg-i"><span class="leg-sw" style="background:#a78bfa"></span>RPM R</span>
        </div>
      </div>
      <canvas id="cv-chart-drive" class="canvas-box chart-cv"></canvas>
    </div>

    <div class="card c-4">
      <div class="card-hdr">
        <h2>Napětí 3S LiPo (30 s)</h2>
        <span class="hint">WARN 10.5V · CRIT 9.9V</span>
      </div>
      <canvas id="cv-chart-batt" class="canvas-box chart-cv"></canvas>
    </div>

    <!-- 4. Test motorů (Jog) & Záložní Web Ovládání -->
    <div class="card c-6">
      <div class="card-hdr">
        <h2>Test motorů (Jog) &amp; Web Ovládání</h2>
        <span class="hint">Dead-man 250 ms</span>
      </div>
      <div class="web-toggle">
        <div>
          <div style="font-size:0.84rem;font-weight:700">Záložní Web Ovládání (WASD / Joystick)</div>
          <div class="hint">Drž WASD nebo táhni joystick · Mezerník = E-STOP</div>
        </div>
        <button id="btn-web-mode" class="btn-web" onclick="toggleWebMode()">VYPNUTO</button>
      </div>
      <div class="ctrl-split">
        <div style="width:100%;display:flex;flex-direction:column;gap:8px">
          <div class="hint">Drž pro test na stole (max 25 % výkonu):</div>
          <div class="jog-grid">
            <button class="btn-jog" data-l="0.25" data-r="0">▲ LEVÝ +25%</button>
            <button class="btn-jog" data-l="0" data-r="0.25">▲ PRAVÝ +25%</button>
            <button class="btn-jog" data-l="-0.25" data-r="0">▼ LEVÝ -25%</button>
            <button class="btn-jog" data-l="0" data-r="-0.25">▼ PRAVÝ -25%</button>
          </div>
          <div class="kv"><span class="k">Aktivní web povel</span><span class="v" id="v-webcmd">STOP</span></div>
        </div>
        <canvas id="cv-joy" class="canvas-box joy-cv"></canvas>
      </div>
    </div>

    <!-- 5. 2D Vstupy ovladačů (DualSense + Superstrike) -->
    <div class="card c-6">
      <div class="card-hdr">
        <h2>Vstupy: DualSense &amp; Superstrike</h2>
        <span class="hint" id="v-btns">D-Pad / R1: —</span>
      </div>
      <div class="sticks-row">
        <div class="stick-col">
          <canvas id="cv-ls" class="canvas-box stick-cv"></canvas>
          <span id="v-ls">L: 0.00, 0.00</span>
        </div>
        <div class="stick-col">
          <canvas id="cv-rs" class="canvas-box stick-cv"></canvas>
          <span id="v-rs">R: 0.00, 0.00</span>
        </div>
        <div style="flex:1;min-width:155px;display:flex;flex-direction:column;gap:6px">
          <div class="trig-row">
            <div>
              <div class="hint" style="margin-bottom:2px">L2 (vzad)</div>
              <div class="u-bar"><div id="u-l2" class="u-fill" style="background:#ef4444"></div><div id="l-l2" class="u-lbl">0%</div></div>
            </div>
            <div>
              <div class="hint" style="margin-bottom:2px">R2 (vpřed)</div>
              <div class="u-bar"><div id="u-r2" class="u-fill" style="background:#22c55e"></div><div id="l-r2" class="u-lbl">0%</div></div>
            </div>
          </div>
          <div class="kv"><span class="k">Superstrike L raw</span><span class="v" id="v-ssl">0</span></div>
          <div class="kv"><span class="k">Superstrike R raw</span><span class="v" id="v-ssr">0</span></div>
          <div class="kv"><span class="k">Superstrike směr</span><span class="v" id="v-ssdir">VPŘED (+1)</span></div>
        </div>
      </div>
    </div>

    <!-- 6. Live Tuning -->
    <div class="card c-4">
      <div class="card-hdr">
        <h2>Live Tuning</h2>
        <span class="hint">Bez rekompilace</span>
      </div>
      <div class="slider-row">
        <div class="slider-top"><span class="k">Omezovač výkonu (Speed Limit)</span><span class="v" id="lbl-lim">100 %</span></div>
        <input id="sl-lim" type="range" min="20" max="100" step="5" value="100">
      </div>
      <div class="slider-row">
        <div class="slider-top"><span class="k">Akcelerační rampa (PWM/s)</span><span class="v" id="lbl-acc">510</span></div>
        <input id="sl-acc" type="range" min="100" max="1200" step="10" value="510">
      </div>
      <div class="slider-row">
        <div class="slider-top"><span class="k">Deadband motorů (PWM)</span><span class="v" id="lbl-db">15</span></div>
        <input id="sl-db" type="range" min="0" max="35" step="1" value="15">
      </div>
    </div>

    <!-- 7. Živý Event Log -->
    <div class="card c-8">
      <div class="card-hdr">
        <h2>Živý Event Log</h2>
        <span class="hint" id="v-log-cnt">0 událostí</span>
      </div>
      <div id="log-box" class="log-box"></div>
    </div>
  </div>

<script>
const HISTORY_MAX = 600;   // 30 s @ 20 Hz pro grafy
const CSV_MAX = 1200;      // 60 s @ 20 Hz pro CSV export
const hist = [];
const csvRows = [];
let lastState = null;
let lastLogSeq = 0;
let webModeEnabled = false;
let activeJog = null;      // {l, r}
let joyActive = false;
let joyVec = {x: 0, y: 0}; // x: -1..+1 (doprava +), y: -1..+1 (nahoru +)
const keysDown = new Set();
let trackAnimL = 0, trackAnimR = 0;

function fitCanvas(cv) {
  const dpr = Math.min(window.devicePixelRatio || 1, 2);
  const w = Math.max(1, Math.round(cv.clientWidth * dpr));
  const h = Math.max(1, Math.round(cv.clientHeight * dpr));
  if (cv.width !== w || cv.height !== h) { cv.width = w; cv.height = h; }
  const ctx = cv.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  return { ctx, w: cv.clientWidth, h: cv.clientHeight };
}

function setBar(barId, lblId, pwm) {
  const pct = (pwm / 255) * 100;
  const el = document.getElementById(barId);
  const w = Math.min(50, Math.abs(pct) / 2);
  if (pwm >= 0) {
    el.style.left = '50%'; el.style.width = w + '%'; el.style.background = '#22c55e';
  } else {
    el.style.left = (50 - w) + '%'; el.style.width = w + '%'; el.style.background = '#ef4444';
  }
  document.getElementById(lblId).textContent = (pct >= 0 ? '+' : '') + pct.toFixed(1) + ' % (' + pwm + ')';
}

function setDot(id, cls) { document.getElementById(id).className = 'dot ' + cls; }

function fmtUptime(sec) {
  const s = Math.max(0, Math.floor(sec));
  const h = Math.floor(s / 3600);
  const m = Math.floor((s % 3600) / 60);
  const r = s % 60;
  const pad = n => String(n).padStart(2, '0');
  return h > 0 ? (h + ':' + pad(m) + ':' + pad(r)) : (pad(m) + ':' + pad(r));
}

async function post(url) {
  try { await fetch(url, { method: 'POST', cache: 'no-store' }); } catch (e) {}
}

function toggleWebMode() {
  const next = webModeEnabled ? 0 : 1;
  post('/api/web_mode?enabled=' + next);
}

// --- Live Tuning sliders ---
const slLim = document.getElementById('sl-lim');
const slAcc = document.getElementById('sl-acc');
const slDb  = document.getElementById('sl-db');
let tuningTimer = null;
function sendTuning() {
  document.getElementById('lbl-lim').textContent = slLim.value + ' %';
  document.getElementById('lbl-acc').textContent = slAcc.value;
  document.getElementById('lbl-db').textContent  = slDb.value;
  clearTimeout(tuningTimer);
  tuningTimer = setTimeout(() => {
    post('/api/tuning?speed_limit=' + slLim.value + '&accel=' + slAcc.value + '&deadband=' + slDb.value);
  }, 60);
}
[slLim, slAcc, slDb].forEach(el => {
  el.addEventListener('input', sendTuning);
  el.addEventListener('change', sendTuning);
});

// --- Jog buttons (Dead-Man) ---
document.querySelectorAll('.btn-jog').forEach(btn => {
  const startJog = (e) => {
    e.preventDefault();
    btn.classList.add('active');
    if (btn.setPointerCapture && e.pointerId !== undefined) {
      try { btn.setPointerCapture(e.pointerId); } catch (_) {}
    }
    activeJog = { l: parseFloat(btn.dataset.l), r: parseFloat(btn.dataset.r) };
    sendDriveNow();
  };
  const stopJog = () => {
    btn.classList.remove('active');
    if (activeJog) {
      activeJog = null;
      post('/api/web_drive?l=0&r=0&mode=jog');
    }
  };
  btn.addEventListener('pointerdown', startJog);
  btn.addEventListener('pointerup', stopJog);
  btn.addEventListener('pointercancel', stopJog);
  btn.addEventListener('lostpointercapture', stopJog);
});

// --- Virtual Touch / Mouse Joystick ---
const joyCv = document.getElementById('cv-joy');
function updateJoyFromEvent(e) {
  const rect = joyCv.getBoundingClientRect();
  const cx = rect.left + rect.width / 2;
  const cy = rect.top + rect.height / 2;
  const maxR = Math.min(rect.width, rect.height) * 0.38;
  let dx = (e.clientX - cx) / maxR;
  let dy = -(e.clientY - cy) / maxR;
  const len = Math.hypot(dx, dy);
  if (len > 1) { dx /= len; dy /= len; }
  joyVec = { x: Math.abs(dx) < 0.08 ? 0 : dx, y: Math.abs(dy) < 0.08 ? 0 : dy };
}
joyCv.addEventListener('pointerdown', (e) => {
  if (!webModeEnabled) return;
  e.preventDefault();
  joyActive = true;
  try { joyCv.setPointerCapture(e.pointerId); } catch (_) {}
  updateJoyFromEvent(e);
  sendDriveNow();
});
joyCv.addEventListener('pointermove', (e) => {
  if (!joyActive) return;
  e.preventDefault();
  updateJoyFromEvent(e);
});
function stopJoy() {
  if (!joyActive) return;
  joyActive = false;
  joyVec = { x: 0, y: 0 };
  post('/api/web_drive?l=0&r=0&mode=drive');
}
joyCv.addEventListener('pointerup', stopJoy);
joyCv.addEventListener('pointercancel', stopJoy);
joyCv.addEventListener('lostpointercapture', stopJoy);

// --- WASD + Mezernik E-STOP ---
window.addEventListener('keydown', (e) => {
  if (e.target && (e.target.tagName === 'INPUT' || e.target.tagName === 'TEXTAREA')) return;
  if (e.code === 'Space') {
    e.preventDefault();
    post('/api/estop');
    return;
  }
  const k = e.key.toLowerCase();
  if (['w', 'a', 's', 'd'].includes(k)) {
    keysDown.add(k);
    if (webModeEnabled) { e.preventDefault(); sendDriveNow(); }
  }
});
window.addEventListener('keyup', (e) => {
  const k = e.key.toLowerCase();
  if (keysDown.delete(k) && webModeEnabled) sendDriveNow();
});
window.addEventListener('blur', () => {
  keysDown.clear();
  activeJog = null;
  joyActive = false;
  joyVec = { x: 0, y: 0 };
  document.querySelectorAll('.btn-jog.active').forEach(b => b.classList.remove('active'));
  post('/api/web_drive?l=0&r=0&mode=drive');
});

function computeWebDrive() {
  if (activeJog) return { l: activeJog.l, r: activeJog.r, mode: 'jog' };
  if (!webModeEnabled) return null;
  let thr = 0, turn = 0;
  if (joyActive) {
    thr = joyVec.y;
    turn = joyVec.x;
  } else {
    if (keysDown.has('w')) thr += 1;
    if (keysDown.has('s')) thr -= 1;
    if (keysDown.has('d')) turn += 0.85;
    if (keysDown.has('a')) turn -= 0.85;
  }
  const l = Math.max(-1, Math.min(1, thr + turn));
  const r = Math.max(-1, Math.min(1, thr - turn));
  return { l, r, mode: 'drive' };
}

function sendDriveNow() {
  const cmd = computeWebDrive();
  const lbl = document.getElementById('v-webcmd');
  if (!cmd || (Math.abs(cmd.l) < 0.01 && Math.abs(cmd.r) < 0.01)) {
    lbl.textContent = webModeEnabled ? 'WEB READY (0 / 0)' : 'STOP';
    if (webModeEnabled) post('/api/web_drive?l=0&r=0&mode=drive');
    return;
  }
  lbl.textContent = (cmd.mode === 'jog' ? 'JOG ' : 'WEB ') +
    'L:' + (cmd.l * 100).toFixed(0) + '% R:' + (cmd.r * 100).toFixed(0) + '%';
  post('/api/web_drive?l=' + cmd.l.toFixed(3) + '&r=' + cmd.r.toFixed(3) + '&mode=' + cmd.mode);
}
setInterval(() => {
  const cmd = computeWebDrive();
  if (cmd && (Math.abs(cmd.l) >= 0.01 || Math.abs(cmd.r) >= 0.01 || webModeEnabled)) {
    sendDriveNow();
  }
}, 80);

// --- Canvas Renderers ---
function drawRobot(pwmL, pwmR) {
  const { ctx, w, h } = fitCanvas(document.getElementById('cv-robot'));
  ctx.clearRect(0, 0, w, h);
  trackAnimL = (trackAnimL + pwmL * 0.015) % 12;
  trackAnimR = (trackAnimR + pwmR * 0.015) % 12;

  const cx = w / 2, cy = h / 2 + 4;
  // Telo WALL-E (shora)
  ctx.fillStyle = '#d97706';
  ctx.strokeStyle = '#fbbf24';
  ctx.lineWidth = 1.5;
  ctx.beginPath();
  ctx.roundRect(cx - 26, cy - 30, 52, 60, 6);
  ctx.fill(); ctx.stroke();

  // Oci / predni smer (nahore)
  ctx.fillStyle = '#38bdf8';
  ctx.fillRect(cx - 17, cy - 36, 13, 8);
  ctx.fillRect(cx + 4, cy - 36, 13, 8);
  ctx.fillStyle = '#94a3b8';
  ctx.font = 'bold 9px monospace';
  ctx.textAlign = 'center';
  ctx.fillText('VPŘED ▲', cx, 13);

  // Pasy
  const drawTrack = (x, pwm, anim) => {
    ctx.fillStyle = '#1e293b';
    ctx.strokeStyle = '#64748b';
    ctx.lineWidth = 1.2;
    ctx.fillRect(x, cy - 38, 18, 76);
    ctx.strokeRect(x, cy - 38, 18, 76);
    ctx.strokeStyle = '#94a3b8';
    for (let y = -36; y < 38; y += 12) {
      let yy = cy + y - anim;
      if (yy < cy - 36) yy += 72;
      if (yy > cy + 36) yy -= 72;
      ctx.beginPath(); ctx.moveTo(x + 2, yy); ctx.lineTo(x + 16, yy); ctx.stroke();
    }
    // Sipka tahu
    if (Math.abs(pwm) > 5) {
      const len = (pwm / 255) * 44;
      const col = pwm > 0 ? '#22c55e' : '#ef4444';
      const ax = x + 9;
      ctx.strokeStyle = col; ctx.fillStyle = col; ctx.lineWidth = 3;
      ctx.beginPath(); ctx.moveTo(ax, cy); ctx.lineTo(ax, cy - len); ctx.stroke();
      const dir = pwm > 0 ? -1 : 1;
      const tip = cy - len;
      ctx.beginPath();
      ctx.moveTo(ax, tip + dir * 6);
      ctx.lineTo(ax - 5, tip - dir * 2);
      ctx.lineTo(ax + 5, tip - dir * 2);
      ctx.closePath(); ctx.fill();
    }
  };
  drawTrack(cx - 50, pwmL, trackAnimL);
  drawTrack(cx + 32, pwmR, trackAnimR);
}

function drawStick(cvId, x, y, label) {
  const { ctx, w, h } = fitCanvas(document.getElementById(cvId));
  ctx.clearRect(0, 0, w, h);
  const cx = w / 2, cy = h / 2, r = Math.min(w, h) * 0.42;
  ctx.strokeStyle = '#2a394f'; ctx.lineWidth = 1.5;
  ctx.beginPath(); ctx.arc(cx, cy, r, 0, Math.PI * 2); ctx.stroke();
  // Deadzone kruh (0.08)
  ctx.strokeStyle = '#334155'; ctx.setLineDash([3, 3]);
  ctx.beginPath(); ctx.arc(cx, cy, r * 0.16, 0, Math.PI * 2); ctx.stroke();
  ctx.setLineDash([]);
  // Osy
  ctx.strokeStyle = '#1e293b'; ctx.lineWidth = 1;
  ctx.beginPath(); ctx.moveTo(cx - r, cy); ctx.lineTo(cx + r, cy); ctx.moveTo(cx, cy - r); ctx.lineTo(cx, cy + r); ctx.stroke();
  // V kodu DualSense: x > 0 = DOLEVA, y > 0 = NAHORU -> na canvasu doleva = -x
  const px = cx - x * r;
  const py = cy - y * r;
  ctx.strokeStyle = '#38bdf8'; ctx.lineWidth = 2;
  ctx.beginPath(); ctx.moveTo(cx, cy); ctx.lineTo(px, py); ctx.stroke();
  ctx.fillStyle = (Math.abs(x) > 0 || Math.abs(y) > 0) ? '#38bdf8' : '#64748b';
  ctx.beginPath(); ctx.arc(px, py, 6, 0, Math.PI * 2); ctx.fill();
  ctx.fillStyle = '#64748b'; ctx.font = 'bold 10px monospace'; ctx.textAlign = 'left';
  ctx.fillText(label, 6, 13);
}

function drawJoystick() {
  const { ctx, w, h } = fitCanvas(joyCv);
  ctx.clearRect(0, 0, w, h);
  const cx = w / 2, cy = h / 2, r = Math.min(w, h) * 0.39;
  ctx.strokeStyle = webModeEnabled ? '#38bdf8' : '#2a394f';
  ctx.lineWidth = webModeEnabled ? 2 : 1.5;
  ctx.beginPath(); ctx.arc(cx, cy, r, 0, Math.PI * 2); ctx.stroke();
  ctx.strokeStyle = '#1e293b'; ctx.lineWidth = 1;
  ctx.beginPath(); ctx.moveTo(cx - r, cy); ctx.lineTo(cx + r, cy); ctx.moveTo(cx, cy - r); ctx.lineTo(cx, cy + r); ctx.stroke();

  const kx = cx + joyVec.x * r;
  const ky = cy - joyVec.y * r;
  ctx.fillStyle = webModeEnabled ? (joyActive ? '#38bdf8' : '#0284c7') : '#334155';
  ctx.beginPath(); ctx.arc(kx, ky, 18, 0, Math.PI * 2); ctx.fill();
  ctx.strokeStyle = '#e2e8f0'; ctx.lineWidth = 1.5; ctx.stroke();

  ctx.fillStyle = webModeEnabled ? '#94a3b8' : '#475569';
  ctx.font = 'bold 10px monospace'; ctx.textAlign = 'center';
  ctx.fillText(webModeEnabled ? 'TÁHNI / WASD' : 'ZAPNI WEB MÓD', cx, h - 6);
}

function drawDriveChart() {
  const { ctx, w, h } = fitCanvas(document.getElementById('cv-chart-drive'));
  ctx.clearRect(0, 0, w, h);
  const padL = 34, padR = 8, padT = 8, padB = 16;
  const pw = w - padL - padR, ph = h - padT - padB;
  const midY = padT + ph / 2;

  // Mrizka (-100, 0, +100)
  ctx.strokeStyle = '#1d2736'; ctx.lineWidth = 1;
  [0, 0.25, 0.5, 0.75, 1].forEach(f => {
    const y = padT + ph * f;
    ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(padL + pw, y); ctx.stroke();
  });
  ctx.strokeStyle = '#334155';
  ctx.beginPath(); ctx.moveTo(padL, midY); ctx.lineTo(padL + pw, midY); ctx.stroke();

  ctx.fillStyle = '#64748b'; ctx.font = '10px monospace'; ctx.textAlign = 'right';
  ctx.fillText('+100', padL - 4, padT + 8);
  ctx.fillText('0', padL - 4, midY + 3);
  ctx.fillText('-100', padL - 4, padT + ph);

  if (hist.length < 2) return;
  const maxRpm = Math.max(100, ...hist.map(p => Math.max(Math.abs(p.rl), Math.abs(p.rr))));
  const plot = (getter, scale, color) => {
    ctx.strokeStyle = color; ctx.lineWidth = 1.6;
    ctx.beginPath();
    for (let i = 0; i < hist.length; i++) {
      const x = padL + (i / (HISTORY_MAX - 1)) * pw;
      const val = Math.max(-1, Math.min(1, getter(hist[i]) / scale));
      const y = midY - val * (ph / 2);
      if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    }
    ctx.stroke();
  };
  plot(p => p.pl, 255, '#22c55e');
  plot(p => p.pr, 255, '#38bdf8');
  plot(p => p.rl, maxRpm, '#f59e0b');
  plot(p => p.rr, maxRpm, '#a78bfa');
}

function drawBattChart() {
  const { ctx, w, h } = fitCanvas(document.getElementById('cv-chart-batt'));
  ctx.clearRect(0, 0, w, h);
  const padL = 36, padR = 8, padT = 8, padB = 16;
  const pw = w - padL - padR, ph = h - padT - padB;
  const vMin = 9.5, vMax = 13.0;
  const yOf = v => padT + ph * (1 - (Math.max(vMin, Math.min(vMax, v)) - vMin) / (vMax - vMin));

  ctx.strokeStyle = '#1d2736'; ctx.lineWidth = 1;
  [10, 11, 12, 13].forEach(v => {
    const y = yOf(v);
    ctx.beginPath(); ctx.moveTo(padL, y); ctx.lineTo(padL + pw, y); ctx.stroke();
    ctx.fillStyle = '#64748b'; ctx.font = '10px monospace'; ctx.textAlign = 'right';
    ctx.fillText(v + 'V', padL - 4, y + 3);
  });

  // Prahy 10.5V a 9.9V
  ctx.setLineDash([4, 3]);
  ctx.strokeStyle = '#f59e0b'; ctx.beginPath(); ctx.moveTo(padL, yOf(10.5)); ctx.lineTo(padL + pw, yOf(10.5)); ctx.stroke();
  ctx.strokeStyle = '#ef4444'; ctx.beginPath(); ctx.moveTo(padL, yOf(9.9)); ctx.lineTo(padL + pw, yOf(9.9)); ctx.stroke();
  ctx.setLineDash([]);

  const valid = hist.filter(p => p.bok);
  if (valid.length < 2) return;
  ctx.strokeStyle = '#22c55e'; ctx.lineWidth = 2;
  ctx.beginPath();
  let started = false;
  for (let i = 0; i < hist.length; i++) {
    if (!hist[i].bok) { started = false; continue; }
    const x = padL + (i / (HISTORY_MAX - 1)) * pw;
    const y = yOf(hist[i].bv);
    if (!started) { ctx.moveTo(x, y); started = true; } else ctx.lineTo(x, y);
  }
  ctx.stroke();
}

function exportCsv() {
  if (!csvRows.length) return;
  const header = 'timestamp_s,mode,estop,left_pwm,right_pwm,enc_left,enc_right,left_rpm,right_rpm,dist_left_m,dist_right_m,battery_v,cpu_temp_c,gpu_temp_c\n';
  const body = csvRows.map(r => r.join(',')).join('\n') + '\n';
  const blob = new Blob([header + body], { type: 'text/csv;charset=utf-8' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  const d = new Date();
  const stamp = d.toISOString().replace(/[-:T]/g, '').slice(0, 15);
  a.href = url; a.download = 'walle_telemetry_' + stamp + '.csv';
  document.body.appendChild(a); a.click(); a.remove();
  URL.revokeObjectURL(url);
}

async function poll() {
  try {
    const r = await fetch('/api/state', { cache: 'no-store' });
    const s = await r.json();
    lastState = s;

    const bc = document.getElementById('b-conn');
    bc.textContent = 'ONLINE'; bc.className = 'badge b-ok';

    const bm = document.getElementById('b-mode');
    bm.textContent = s.mode;
    bm.className = 'badge ' + (s.mode === 'NONE' ? '' : (s.mode === 'WEB' ? 'b-warn' : 'b-blue'));

    const be = document.getElementById('b-estop');
    const btnE = document.getElementById('btn-estop');
    if (!s.controls_enabled) {
      be.textContent = 'E-STOP'; be.className = 'badge b-err';
      btnE.textContent = 'ODEMKNOUT E-STOP (MEZERNÍK)'; btnE.className = 'btn-estop locked';
    } else if (s.watchdog_tripped) {
      be.textContent = 'WATCHDOG STOP'; be.className = 'badge b-warn';
      btnE.textContent = 'E-STOP (MEZERNÍK)'; btnE.className = 'btn-estop';
    } else {
      be.textContent = 'AKTIVNÍ'; be.className = 'badge b-ok';
      btnE.textContent = 'E-STOP (MEZERNÍK)'; btnE.className = 'btn-estop';
    }

    const bcr = document.getElementById('b-cruise');
    bcr.textContent = s.cruise_active ? ('TEMPOMAT ' + s.cruise_speed.toFixed(0)) : 'TEMPOMAT OFF';
    bcr.className = 'badge ' + (s.cruise_active ? 'b-cruise' : '');

    document.getElementById('b-loop').textContent = s.loop_hz.toFixed(0) + ' Hz';
    document.getElementById('b-up').textContent = fmtUptime(s.uptime_s);

    // Baterie
    const bb = document.getElementById('b-batt');
    if (s.battery_ok) {
      document.getElementById('v-batt').textContent = s.battery_voltage.toFixed(2) + ' V (' + s.battery_percent + ' %)';
      bb.textContent = 'BAT ' + s.battery_voltage.toFixed(2) + ' V';
      bb.className = 'badge ' + (s.battery_voltage <= 9.90 ? 'b-err' : (s.battery_voltage <= 10.50 ? 'b-warn' : 'b-ok'));
    } else {
      document.getElementById('v-batt').textContent = 'NEPŘIPOJENO';
      bb.textContent = 'BAT N/A'; bb.className = 'badge';
    }

    // Motory & enkodery
    document.getElementById('v-lpwm').textContent = s.left_pwm + ' PWM';
    document.getElementById('v-rpwm').textContent = s.right_pwm + ' PWM';
    setBar('bar-l', 'lbl-l', s.left_pwm);
    setBar('bar-r', 'lbl-r', s.right_pwm);
    const drpm = s.left_rpm - s.right_rpm;
    document.getElementById('v-rpm').textContent = s.left_rpm.toFixed(1) + ' / ' + s.right_rpm.toFixed(1) + ' (' + (drpm >= 0 ? '+' : '') + drpm.toFixed(1) + ')';
    document.getElementById('v-cms').textContent = s.left_speed_cms.toFixed(1) + ' / ' + s.right_speed_cms.toFixed(1) + ' cm/s';
    document.getElementById('v-dist').textContent = s.dist_left_m.toFixed(2) + ' / ' + s.dist_right_m.toFixed(2) + ' m';
    document.getElementById('v-enc').textContent = s.enc_left + ' / ' + s.enc_right;
    document.getElementById('v-cruise').textContent = s.cruise_active ? (s.cruise_speed.toFixed(0) + ' PWM (' + (s.cruise_speed / 2.55).toFixed(0) + '%)') : 'OFF';
    document.getElementById('v-dry').textContent = s.dry_run ? 'DRY-RUN SIMULACE' : 'LIVE PCA9685 + GPIO';

    // Health check & Jetson
    setDot('d-pca', s.hw_pca_ok ? 'ok' : 'err');
    setDot('d-oe', s.hw_oe_ok ? 'ok' : 'warn');
    setDot('d-ina', s.hw_ina_ok ? 'ok' : 'warn');
    setDot('d-encl', s.hw_enc_l_ok ? 'ok' : 'err');
    setDot('d-encr', s.hw_enc_r_ok ? 'ok' : 'err');
    setDot('d-wdg', s.watchdog_tripped ? 'warn' : 'ok');
    document.getElementById('v-wdg-reason').textContent = s.watchdog_tripped ? ('ZÁSAH: ' + (s.watchdog_reason || 'TIMEOUT')) : 'Watchdog OK';

    const ct = s.cpu_temp_ok ? (s.cpu_temp_c.toFixed(1) + ' °C') : '—';
    const gt = s.gpu_temp_ok ? (s.gpu_temp_c.toFixed(1) + ' °C') : '—';
    document.getElementById('v-temps').textContent = ct + ' / ' + gt;
    document.getElementById('v-cpu').textContent = s.cpu_load_pct.toFixed(1) + ' %';
    document.getElementById('v-ram').textContent = s.ram_used_mb + ' / ' + s.ram_total_mb + ' MB (' + s.ram_pct.toFixed(0) + ' %)';
    document.getElementById('v-wifi').textContent = s.wifi_ok ? (s.wifi_dbm + ' dBm') : 'N/A (Ethernet / bez Wi-Fi)';

    // Web mode button
    webModeEnabled = !!s.web_control_enabled;
    const bw = document.getElementById('btn-web-mode');
    bw.textContent = webModeEnabled ? 'ZAPNUTO' : 'VYPNUTO';
    bw.className = 'btn-web' + (webModeEnabled ? ' on' : '');

    // Live tuning sync (jen kdyz uzivatel prave netaha slider)
    if (document.activeElement !== slLim) { slLim.value = s.speed_limit_pct; document.getElementById('lbl-lim').textContent = s.speed_limit_pct + ' %'; }
    if (document.activeElement !== slAcc) { slAcc.value = Math.round(s.motor_accel); document.getElementById('lbl-acc').textContent = Math.round(s.motor_accel); }
    if (document.activeElement !== slDb)  { slDb.value = s.motor_deadband; document.getElementById('lbl-db').textContent = s.motor_deadband; }

    // Vstupy DualSense / Superstrike
    document.getElementById('v-ls').textContent = 'L: ' + s.lx.toFixed(2) + ', ' + s.ly.toFixed(2);
    document.getElementById('v-rs').textContent = 'R: ' + s.rx.toFixed(2) + ', ' + s.ry.toFixed(2);
    document.getElementById('u-l2').style.width = (s.l2 * 100).toFixed(0) + '%';
    document.getElementById('l-l2').textContent = (s.l2 * 100).toFixed(0) + '%';
    document.getElementById('u-r2').style.width = (s.r2 * 100).toFixed(0) + '%';
    document.getElementById('l-r2').textContent = (s.r2 * 100).toFixed(0) + '%';
    let btns = [];
    if (s.dpad_up) btns.push('▲'); if (s.dpad_down) btns.push('▼');
    if (s.dpad_left) btns.push('◀'); if (s.dpad_right) btns.push('▶');
    if (s.r1) btns.push('R1');
    document.getElementById('v-btns').textContent = 'D-Pad / R1: ' + (btns.length ? btns.join(' ') : '—');
    document.getElementById('v-ssl').textContent = s.ss_left_raw;
    document.getElementById('v-ssr').textContent = s.ss_right_raw;
    document.getElementById('v-ssdir').textContent = s.ss_dir >= 0 ? 'VPŘED (+1)' : 'VZAD (-1)';

    // Historie & CSV
    hist.push({ pl: s.left_pwm, pr: s.right_pwm, rl: s.left_rpm, rr: s.right_rpm, bok: s.battery_ok, bv: s.battery_voltage });
    if (hist.length > HISTORY_MAX) hist.shift();
    csvRows.push([
      s.uptime_s.toFixed(2), s.mode, s.controls_enabled ? 0 : 1,
      s.left_pwm, s.right_pwm, s.enc_left, s.enc_right,
      s.left_rpm.toFixed(2), s.right_rpm.toFixed(2),
      s.dist_left_m.toFixed(3), s.dist_right_m.toFixed(3),
      s.battery_ok ? s.battery_voltage.toFixed(2) : '',
      s.cpu_temp_ok ? s.cpu_temp_c.toFixed(1) : '',
      s.gpu_temp_ok ? s.gpu_temp_c.toFixed(1) : ''
    ]);
    if (csvRows.length > CSV_MAX) csvRows.shift();
    document.getElementById('csv-cnt').textContent = csvRows.length;

    // Event log
    if (Array.isArray(s.logs) && s.logs.length) {
      const maxSeq = s.logs[s.logs.length - 1].seq;
      if (maxSeq !== lastLogSeq) {
        lastLogSeq = maxSeq;
        const box = document.getElementById('log-box');
        const atBottom = (box.scrollHeight - box.scrollTop - box.clientHeight) < 28;
        box.innerHTML = '';
        s.logs.forEach(item => {
          const div = document.createElement('div');
          div.className = 'log-line lvl-' + item.lvl;
          div.textContent = '[' + fmtUptime(item.t) + '] [' + item.lvl + '] ' + item.msg;
          box.appendChild(div);
        });
        if (atBottom) box.scrollTop = box.scrollHeight;
        document.getElementById('v-log-cnt').textContent = s.logs.length + ' událostí';
      }
    }

    // Vykresleni canvasu
    drawRobot(s.left_pwm, s.right_pwm);
    drawStick('cv-ls', s.lx, s.ly, 'LS');
    drawStick('cv-rs', s.rx, s.ry, 'RS');
    drawJoystick();
    drawDriveChart();
    drawBattChart();
  } catch (e) {
    const bc = document.getElementById('b-conn');
    bc.textContent = 'OFFLINE'; bc.className = 'badge b-err';
  }
}

setInterval(poll, 50);
poll();
</script>
</body>
</html>
)HTML";

}  // namespace walle_web

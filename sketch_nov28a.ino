/* 
   NodeMCU_PZEM_V3_FullEmbedded_WithThemesAndCharts.ino
   Embedded dashboard with:
    - Theme selector (light/dark)
    - Multi-parameter live charts (six separate charts)
    - WebSocket readings + history
    - Relay control (single interactive button)
    - Automatic buzzer (3s) when voltage/current exceed limits
    - LittleFS CSV logging
    - I2C LCD display (replaced OLED)
    - total kWh (from PZEM) shown on dashboard
   NodeMCU_PZEM_V3_FullEmbedded_WithThemesAndCharts_fixed.ino
   Fixed: correct I2C pins, LCD init, remove SCL=D7 mistake, avoid pin conflicts.
   NOTE: Paste your embedded HTML into the INDEX_HTML placeholder below (see marker).
*/

#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <WebSocketsServer.h>
#include <SoftwareSerial.h>
#include <PZEM004Tv30.h>
#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <time.h>

// ======== CONFIG ========
const char* WIFI_SSID = "don";        // change to your STA SSID
const char* WIFI_PASS = "12345678";   // change to your STA password

// AP credentials (change if you want)
const char* AP_SSID = "ESP_PZEM_AP";
const char* AP_PASS = "12345678";

// ---------- PIN CONFIG ----------
/*
 Note: NodeMCU hardware I2C pins are normally:
   SDA -> D2 (GPIO4)
   SCL -> D1 (GPIO5)

 Avoid putting the relay on D1 if you use hardware I2C on D1.
 I moved RELAY_PIN to D0 to avoid conflict. If you must use D1 for relay,
 change I2C pins accordingly (and be aware of pin limitations).
*/
#define RELAY_PIN D0       // moved to D0 to avoid conflict with I2C SCL (D1)
#define BUZZER_PIN D3

#define PZEM_RX_PIN D6
#define PZEM_TX_PIN D5

#define I2C_SDA_PIN D2
#define I2C_SCL_PIN D1
#define LCD_ADDR 0x27       // confirmed by you earlier

const unsigned long BROADCAST_INTERVAL_MS = 1000;
const int HISTORY_SIZE = 50;
const char *CSV_PATH = "/history_full.csv";

// thresholds for automatic buzzer
float VOLT_LIMIT = 250.0;    // volts
float CURR_LIMIT = 10.0;     // amps
const unsigned long BUZZER_DURATION_MS = 3000;

// ===== objects =====
ESP8266WebServer server(80);
WebSocketsServer webSocket(81);
SoftwareSerial pzemSerial(PZEM_RX_PIN, PZEM_TX_PIN);
PZEM004Tv30 pzem(pzemSerial);

// ---------- LCD declaration ----------
LiquidCrystal_I2C lcd(LCD_ADDR, 16, 2); // address 0x27

// ---------- history ----------
struct Reading {
  unsigned long ts_millis;
  time_t epoch;
  float voltage;
  float current;
  float power;
  float frequency;
  float energy; // stored as Wh in your code
  float pf;
};
Reading hist[HISTORY_SIZE];
int histIndex = 0;
int histCount = 0;

// energy integration (kept for history CSV as before)
float energy_Wh = 0.0;
unsigned long lastEnergyMillis = 0;

// buzzer state
bool buzzerActive = false;
unsigned long buzzerEnd = 0;

// timing
unsigned long lastBroadcast = 0;
unsigned long lastDisplayUpdate = 0;
const unsigned long DISPLAY_INTERVAL_MS = 5000;

// ---------- helpers ----------
void pushHistory(const Reading &r) {
  hist[histIndex] = r;
  histIndex = (histIndex + 1) % HISTORY_SIZE;
  if (histCount < HISTORY_SIZE) histCount++;
}

void ensureCsvHeader() {
  if (!LittleFS.exists(CSV_PATH)) {
    File f = LittleFS.open(CSV_PATH, "w");
    if (f) {
      f.println("iso_timestamp,epoch_seconds,ms_since_boot,voltage,current,power,frequency,energy_Wh,power_factor");
      f.close();
    }
  }
}

String isoTimestamp(const Reading &r) {
  if (r.epoch != 0) {
    char buf[32];
    time_t t = r.epoch;
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return String(buf);
  } else {
    unsigned long ms = r.ts_millis;
    unsigned long s = ms / 1000;
    unsigned long m = s / 60;
    unsigned long h = m / 60;
    char buf[32];
    snprintf(buf, sizeof(buf), "uptime-%02lu:%02lu:%02lu", h, m % 60, s % 60);
    return String(buf);
  }
}

void appendReadingToCsv(const Reading &r) {
  File f = LittleFS.open(CSV_PATH, "a");
  if (!f) return;
  String line = "";
  line += isoTimestamp(r); line += ",";
  line += String((long)r.epoch); line += ",";
  line += String(r.ts_millis); line += ",";
  line += String(r.voltage, 3); line += ",";
  line += String(r.current, 6); line += ",";
  line += String(r.power, 3); line += ",";
  line += String(r.frequency, 3); line += ",";
  if (isnan(r.energy)) line += "NaN,"; else line += String(r.energy, 6) + ",";
  if (isnan(r.pf)) line += "NaN"; else line += String(r.pf, 6);
  f.println(line);
  f.close();
}

String historyJsonWrapper() {
  size_t cap = 1024 + HISTORY_SIZE * 120;
  DynamicJsonDocument doc(cap);
  JsonArray arr = doc.createNestedArray("history");
  for (int i = 0; i < histCount; ++i) {
    int idx = (histIndex - histCount + i + HISTORY_SIZE) % HISTORY_SIZE;
    JsonObject it = arr.createNestedObject();
    it["ts_millis"] = hist[idx].ts_millis;
    it["epoch"] = (long)hist[idx].epoch;
    it["voltage"] = hist[idx].voltage;
    it["current"] = hist[idx].current;
    it["power"] = hist[idx].power;
    it["frequency"] = hist[idx].frequency;
    it["energy"] = hist[idx].energy;
    it["pf"] = hist[idx].pf;
  }
  String out; serializeJson(doc, out);
  String res = "{\"type\":\"history\"," + out.substring(1);
  return res;
}

// ---------- EMBEDDED HTML PLACEHOLDER ----------
// Paste your full embedded HTML here (entire content between R"rawliteral( and )rawliteral"; )
// I left this blank intentionally so you can paste your original HTML without modification.

// ---------- Embedded HTML (with theme selector + six separate charts) ----------
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!doctype html>
<html>
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>ESP Power Monitor — Interactive</title>
<style>
  :root{--bg:#f3f4f6;--card:#ffffff;--muted:#6b7280;--accent:#4f46e5}
  .dark { --bg:#0f172a; --card:#071021; --muted:#9ca3af; --accent:#7c3aed; color: #e6eef8; }
  html,body{height:100%;margin:0;font-family:system-ui,Segoe UI,Roboto,Arial}
  body{background:var(--bg);color:inherit;padding:12px}
  .container{max-width:1200px;margin:0 auto}
  .header{display:flex;justify-content:space-between;align-items:center;margin-bottom:16px}
  .title{font-size:20px;font-weight:700}
  .muted{color:var(--muted);font-size:13px}
  .controls{display:flex;gap:8px;align-items:center}
  .card{background:var(--card);border-radius:10px;padding:12px;box-shadow:0 6px 18px rgba(2,6,23,0.06)}
  .grid{display:grid;gap:12px}
  .grid.cols-3{grid-template-columns:repeat(3,1fr)}
  .grid.cols-2{grid-template-columns:repeat(2,1fr)}
  .bigval{font-size:28px;font-weight:700}
  button{border:0;padding:8px 12px;border-radius:8px;cursor:pointer}
  .btn-primary{background:var(--accent);color:white}
  .btn-ghost{background:#94a3b8;color:white}
  table{width:100%;border-collapse:collapse;font-size:13px}
  th,td{padding:6px 8px;border-bottom:1px solid rgba(0,0,0,0.06)}
  .footer{margin-top:12px;color:var(--muted);font-size:12px}
  .spark{width:100%;height:60px;background:transparent;border-radius:6px}
  .controls select{padding:6px;border-radius:6px}
  /* layouts for the 6 full charts in 2 columns x 3 rows */
  .charts-grid { display:grid; grid-template-columns: 1fr 1fr; gap:12px; margin-top:12px; }
  .chart-card { height:220px; display:flex; flex-direction:column; }
  .chart-card canvas { flex:1; width:100%; height:100%; border-radius:8px; background:transparent; }
</style>
</head>
<body>
  <div class="container">
    <div class="header">
      <div>
        <div class="title">ESP AC-Power Monitor </div>
        <div class="muted">Live readings • persistent CSV • last %HISTORY_SIZE% in table</div>
      </div>
      <div class="controls">
        <label class="muted">Theme</label>
        <select id="themeSel">
          <option value="auto">Auto</option>
          <option value="light">Light</option>
          <option value="dark">Dark</option>
        </select>
        <div id="connStatus" class="muted">Connecting...</div>
      </div>
    </div>

    <div style="display:flex;gap:12px;align-items:flex-start;margin-bottom:12px">
      <!-- Left: Relay control -->
      <div class="card" style="min-width:160px;">
        <div class="muted">Relay</div>
        <button id="relayBtn" class="btn-primary" style="width:100%;margin-top:8px">Toggle Relay</button>
      </div>

      <!-- Top cards -->
      <div class="grid cols-3" id="topCards" style="flex:1">
        <div class="card">
          <div class="muted">Voltage (V)</div>
          <div id="vol" class="bigval">--</div>
          <canvas id="sparkVol" class="spark"></canvas>
        </div>
        <div class="card">
          <div class="muted">Current (A)</div>
          <div id="cur" class="bigval">--</div>
          <canvas id="sparkCur" class="spark"></canvas>
        </div>
        <div class="card">
          <div class="muted">Power (W)</div>
          <div id="pow" class="bigval">--</div>
          <canvas id="sparkPow" class="spark"></canvas>
        </div>

        <div class="card">
          <div class="muted">Frequency (Hz)</div>
          <div id="freq" class="bigval">--</div>
          <canvas id="sparkFreq" class="spark"></canvas>
        </div>
        <div class="card">
          <div class="muted">Energy (Wh)</div>
          <div id="energy" class="bigval">--</div>
          <canvas id="sparkEnergy" class="spark"></canvas>
        </div>
        <div class="card">
          <div class="muted">Power Factor</div>
          <div id="pf" class="bigval">--</div>
          <canvas id="sparkPf" class="spark"></canvas>
        </div>
      </div>
    </div>

    <!-- SIX SEPARATE FULL CHARTS arranged as 2 columns x 3 rows -->
    <div class="charts-grid">
      <div class="card chart-card">
        <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:8px">
          <div class="muted">Voltage (full)</div>
        </div>
        <canvas id="chartVoltageFull"></canvas>
      </div>

      <div class="card chart-card">
        <div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:8px">
          <div class="muted">Current (full)</div>
        </div>
        <canvas id="chartCurrentFull"></canvas>
      </div>

      <div class="card chart-card">
        <div class="muted">Power (full)</div>
        <canvas id="chartPowerFull"></canvas>
      </div>

      <div class="card chart-card">
        <div class="muted">Frequency (full)</div>
        <canvas id="chartFreqFull"></canvas>
      </div>

      <div class="card chart-card">
        <div class="muted">Energy (full)</div>
        <canvas id="chartEnergyFull"></canvas>
      </div>

      <div class="card chart-card">
        <div class="muted">Power Factor (full)</div>
        <canvas id="chartPfFull"></canvas>
      </div>
    </div>

    <div style="height:12px"></div>

    <div class="card" style="margin-top:12px">
      <div style="display:flex;align-items:center;gap:8px;margin-bottom:8px">
        <div class="muted">History (last <span id="histCount">0</span>)</div>
        <div style="margin-left:auto">
          <button id="downloadCsv" class="btn-ghost">Download Recent CSV</button>
          <a id="downloadFullLink" href="/download_full_csv"><button class="btn-ghost">Download Full CSV</button></a>
        </div>
      </div>
      <div style="max-height:260px;overflow:auto">
        <table><thead><tr><th>Time</th><th>V</th><th>I</th><th>P</th><th>Hz</th><th>Energy</th><th>PF</th></tr></thead>
        <tbody id="historyBody"></tbody></table>
      </div>
    </div>

    <!-- TOTAL kWh (PZEM reading) -->
    <div class="card" style="margin-top:12px">
      <div class="muted">Total Energy (kWh, from PZEM)</div>
      <div id="totalKwh" class="bigval">--</div>
    </div>

    <div class="footer">Note: device writes a persistent CSV to flash at each update. Frequent writes may shorten flash lifetime.</div>
  </div>

<script>
/* Client code: six separate full charts + sparklines + theme selector */
const HISTORY_SIZE = %HISTORY_SIZE%;
let ws;
let history = [];

const connStatus = document.getElementById('connStatus');
const volEl = document.getElementById('vol');
const curEl = document.getElementById('cur');
const powEl = document.getElementById('pow');
const freqEl = document.getElementById('freq');
const energyEl = document.getElementById('energy');
const pfEl = document.getElementById('pf');
const histCountEl = document.getElementById('histCount');
const historyBody = document.getElementById('historyBody');
const totalKwhEl = document.getElementById('totalKwh');

// theme selector
const themeSel = document.getElementById('themeSel');
function applyTheme(t) {
  if (t === 'auto') {
    const dark = window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches;
    document.documentElement.classList.toggle('dark', dark);
  } else document.documentElement.classList.toggle('dark', t === 'dark');
  localStorage.setItem('esp.theme', t);
}
themeSel.addEventListener('change', e => applyTheme(e.target.value));
const savedTheme = localStorage.getItem('esp.theme') || 'auto';
themeSel.value = savedTheme;
applyTheme(savedTheme);

// sparkline drawing helper
function drawSpark(canvasId, values, color) {
  const c = document.getElementById(canvasId);
  if (!c) return;
  const ctx = c.getContext('2d');
  const cssW = c.clientWidth, cssH = c.clientHeight;
  c.width = cssW * devicePixelRatio; c.height = cssH * devicePixelRatio;
  ctx.setTransform(devicePixelRatio,0,0,devicePixelRatio,0,0);
  ctx.clearRect(0,0,cssW,cssH);
  if (!values || values.length === 0) return;
  let min = Infinity, max = -Infinity;
  for (const v of values) { if (!isFinite(v)) continue; min = Math.min(min, v); max = Math.max(max, v); }
  if (min === Infinity || max === -Infinity) return;
  if (Math.abs(max-min) < 1e-6) { min -= 1; max += 1; }
  ctx.beginPath();
  ctx.lineWidth = 2;
  ctx.strokeStyle = color || '#2563eb';
  for (let i=0;i<values.length;i++){
    const val = values[i];
    const x = (i/(HISTORY_SIZE-1))*cssW;
    const y = cssH - ((val - min)/(max-min))*cssH;
    if (i===0) ctx.moveTo(x,y); else ctx.lineTo(x,y);
  }
  ctx.stroke();
}

// full chart drawing helper (single-series)
function drawFullChart(canvasId, values, color) {
  const c = document.getElementById(canvasId);
  if (!c) return;
  const ctx = c.getContext('2d');
  const cssW = c.clientWidth, cssH = c.clientHeight;
  c.width = cssW * devicePixelRatio; c.height = cssH * devicePixelRatio;
  ctx.setTransform(devicePixelRatio,0,0,devicePixelRatio,0,0);
  ctx.clearRect(0,0,cssW,cssH);
  // grid
  ctx.fillStyle = 'transparent';
  ctx.fillRect(0,0,cssW,cssH);
  ctx.strokeStyle = 'rgba(0,0,0,0.06)';
  ctx.lineWidth = 1;
  for (let i=0;i<4;i++){ ctx.beginPath(); ctx.moveTo(0, i*(cssH/4)); ctx.lineTo(cssW, i*(cssH/4)); ctx.stroke(); }
  if (!values || values.length === 0) return;
  let min = Infinity, max = -Infinity;
  for (const v of values) { if (!isFinite(v)) continue; min = Math.min(min, v); max = Math.max(max, v); }
  if (min === Infinity || max === -Infinity) return;
  if (Math.abs(max-min) < 1e-6) { min -= 1; max += 1; }
  ctx.beginPath();
  ctx.lineWidth = 2.0;
  ctx.strokeStyle = color || '#2563eb';
  for (let i=0;i<values.length;i++){
    const v = values[i];
    const x = (i/(HISTORY_SIZE-1))*cssW;
    const y = cssH - ((v - min)/(max-min))*cssH;
    if (i===0) ctx.moveTo(x,y); else ctx.lineTo(x,y);
  }
  ctx.stroke();
}

// update all charts from history
function updateCharts() {
  const volts = history.map(h => h.voltage || 0);
  const cur = history.map(h => h.current || 0);
  const pow = history.map(h => h.power || 0);
  const freq = history.map(h => h.frequency || 0);
  const e = history.map(h => h.energy || 0);
  const pf = history.map(h => h.pf || 0);

  // sparklines
  drawSpark('sparkVol', volts, '#2563eb');
  drawSpark('sparkCur', cur, '#16a34a');
  drawSpark('sparkPow', pow, '#fb923c');
  drawSpark('sparkFreq', freq, '#94a3b8');
  drawSpark('sparkEnergy', e, '#7c3aed');
  drawSpark('sparkPf', pf, '#f97316');

  // full charts (one per parameter)
  drawFullChart('chartVoltageFull', volts, '#2563eb');
  drawFullChart('chartCurrentFull', cur, '#16a34a');
  drawFullChart('chartPowerFull', pow, '#fb923c');
  drawFullChart('chartFreqFull', freq, '#94a3b8');
  drawFullChart('chartEnergyFull', e, '#7c3aed');
  drawFullChart('chartPfFull', pf, '#f97316');
}

// render table
function renderTable() {
  historyBody.innerHTML = '';
  for (let i = history.length-1; i>=0; --i) {
    const r = history[i];
    const tr = document.createElement('tr');
    const timeStr = r.epoch ? new Date(r.epoch*1000).toLocaleString() : ('uptime ' + Math.floor(r.ts_millis/1000) + 's');
    tr.innerHTML = `<td>${timeStr}</td><td>${r.voltage.toFixed(2)}</td><td>${r.current.toFixed(3)}</td><td>${r.power.toFixed(2)}</td><td>${r.frequency.toFixed(2)}</td><td>${isFinite(r.energy)?r.energy.toFixed(3):'--'}</td><td>${isFinite(r.pf)?r.pf.toFixed(3):'--'}</td>`;
    historyBody.appendChild(tr);
  }
  document.getElementById('histCount').innerText = history.length;
}

// websocket
function connectWS() {
  ws = new WebSocket('ws://' + location.hostname + ':81/');
  ws.onopen = () => { connStatus.textContent = 'Connected'; connStatus.style.color = '#10b981'; requestHistory(); };
  ws.onmessage = evt => {
    try {
      const msg = JSON.parse(evt.data);
      if (msg.type === 'reading') {
        const r = msg;
        const item = {
          ts_millis: r.ts_millis || r.ts || 0,
          epoch: r.epoch || 0,
          voltage: r.voltage || 0,
          current: r.current || 0,
          power: r.power || 0,
          frequency: r.frequency || 0,
          energy: r.energy || 0,
          pf: r.pf || 0
        };
        history.push(item);
        if (history.length > HISTORY_SIZE) history.shift();
        // update top values
        volEl.innerText = item.voltage.toFixed(2);
        curEl.innerText = item.current.toFixed(3);
        powEl.innerText = item.power.toFixed(2);
        freqEl.innerText = item.frequency.toFixed(2);
        energyEl.innerText = isFinite(item.energy) ? item.energy.toFixed(3) : '--';
        pfEl.innerText = isFinite(item.pf) ? item.pf.toFixed(3) : '--';
        // update total kWh if present
        if (typeof r.kwh !== 'undefined') {
          totalKwhEl.innerText = isFinite(r.kwh) ? r.kwh.toFixed(3) : '--';
        }
        updateCharts();
        renderTable();
      } else if (msg.type === 'history') {
        history = msg.history.slice(-HISTORY_SIZE);
        if (history.length) {
          const last = history[history.length-1];
          volEl.innerText = last.voltage.toFixed(2);
          curEl.innerText = last.current.toFixed(3);
          powEl.innerText = last.power.toFixed(2);
          freqEl.innerText = last.frequency.toFixed(2);
          energyEl.innerText = isFinite(last.energy) ? last.energy.toFixed(3) : '--';
          pfEl.innerText = isFinite(last.pf) ? last.pf.toFixed(3) : '--';
        }
        updateCharts();
        renderTable();
      }
    } catch(e){ console.error('ws parse', e); }
  };
  ws.onclose = () => { connStatus.textContent = 'Disconnected — reconnecting...'; connStatus.style.color = '#ef4444'; setTimeout(connectWS, 1500); };
}
function requestHistory(){ if (ws && ws.readyState === 1) ws.send(JSON.stringify({cmd:'get_history'})); }

connectWS();

// controls
document.getElementById('relayBtn').addEventListener('click', ()=> { if(ws && ws.readyState===1) ws.send(JSON.stringify({cmd:'relay_toggle'})); });
// removed manual buzzer buttons

// download recent CSV
document.getElementById('downloadCsv').addEventListener('click', ()=> {
  if (history.length === 0) return alert('No data');
  const header = ['timestamp','epoch_seconds','ms_since_boot','voltage','current','power','frequency','energy','pf'];
  const rows = history.map(r => [ r.epoch ? new Date(r.epoch*1000).toISOString() : '', r.epoch || '', r.ts_millis, r.voltage, r.current, r.power, r.frequency, r.energy, r.pf ]);
  const csv = header.join(',') + '\n' + rows.map(r => r.join(',')).join('\n');
  const blob = new Blob([csv], {type:'text/csv'}); const url = URL.createObjectURL(blob);
  const a = document.createElement('a'); a.href = url; a.download = 'esp_recent_'+history.length+'.csv'; document.body.appendChild(a); a.click(); a.remove(); URL.revokeObjectURL(url);
});

</script>
</body>
</html>
)rawliteral";

// helper to return page with placeholder replaced
String indexHtml() {
  String page = FPSTR(INDEX_HTML);
  page.replace("%HISTORY_SIZE%", String(HISTORY_SIZE));
  return page;
}

// ---------- WebSocket server event ----------
void webSocketEvent(uint8_t num, WStype_t type, uint8_t * payload, size_t length) {
  if (type == WStype_CONNECTED) {
    Serial.printf("[WS] Client %u connected\n", num);
    // send history
    String s = historyJsonWrapper();
    webSocket.sendTXT(num, s);
    return;
  }
  if (type == WStype_TEXT) {
    String s = String((char*)payload);
    Serial.println("[WS RX] " + s);
    // accept plain or JSON commands
    if (s == "history" || s == "\"history\"") {
      String hs = historyJsonWrapper();
      webSocket.sendTXT(num, hs);
      return;
    }
    DynamicJsonDocument doc(512);
    DeserializationError err = deserializeJson(doc, s);
    if (err) {
      Serial.println("[WS] JSON parse error");
      return;
    }
    const char* cmd = doc["cmd"];
    if (!cmd) return;
    if (strcmp(cmd, "relay_toggle") == 0) {
      digitalWrite(RELAY_PIN, !digitalRead(RELAY_PIN));
      webSocket.broadcastTXT("{\"type\":\"ack\",\"msg\":\"relay_toggled\"}");
    } else if (strcmp(cmd, "get_history") == 0) {
      String hs = historyJsonWrapper();
      webSocket.sendTXT(num, hs);
    }
  }
}

// HTTP handlers
void handleRoot() {
  String page = indexHtml();
  server.send(200, "text/html", page);
}
void handleDownloadCsv() {
  if (!LittleFS.exists(CSV_PATH)) {
    server.send(404, "text/plain", "CSV not found");
    return;
  }
  File f = LittleFS.open(CSV_PATH, "r");
  if (!f) { server.send(500, "text/plain", "Failed to open CSV"); return; }
  server.streamFile(f, "text/csv");
  f.close();
}

// LCD update
void updateDisplayLCD(const Reading &r) {
  // ensure we don't write long strings that overflow; pad with spaces to clear previous text
  char buf[32];
  lcd.setCursor(0, 0);
  snprintf(buf, sizeof(buf), "V:%.1f I:%.2f   ", r.voltage, r.current);
  lcd.print(buf);

  lcd.setCursor(0, 1);
  snprintf(buf, sizeof(buf), "P:%.1f F:%.1f   ", r.power, r.frequency);
  lcd.print(buf);
}

// ===== setup & loop =====
void setup() {
  Serial.begin(115200);
  delay(10);

  pinMode(RELAY_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(RELAY_PIN, HIGH); // default off if module is active low - adjust as you need
  digitalWrite(BUZZER_PIN, LOW);

  if (!LittleFS.begin()) Serial.println("LittleFS mount failed");
  ensureCsvHeader();

  // Start I2C on correct pins for NodeMCU
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);

  // initialize the LCD
  lcd.init();
  lcd.backlight();
  lcd.clear();
  lcd.setCursor(0,0);
  lcd.print("Power Monitor");
  lcd.setCursor(0,1);
  lcd.print("Booting...");
  delay(600);

  // NTP
  configTime(0,0,"pool.ntp.org","time.google.com");
  Serial.println("Getting NTP (3s)...");
  unsigned long tstart = millis();
  while (millis() - tstart < 3000) delay(200);
  time_t now = time(nullptr);
  if (now > 1600000000) Serial.println("Got NTP time");
  else Serial.println("NTP not available");

  pzemSerial.begin(9600);
  pzem.setAddress(0x01);

  // --- AP + STA MODE ---
  WiFi.mode(WIFI_AP_STA);

  // Start SoftAP immediately so phone can connect even if STA fails
  Serial.printf("Starting SoftAP %s\n", AP_SSID);
  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.printf("AP IP: %s\n", WiFi.softAPIP().toString().c_str());

  // Start STA connection in parallel
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.printf("Connecting to WiFi STA %s\n", WIFI_SSID);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) {
    delay(500); Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("STA IP: %s\n", WiFi.localIP().toString().c_str());
  } else {
    Serial.println("STA not connected (you can use the device AP).");
  }

  // HTTP + WS
  server.on("/", handleRoot);
  server.on("/download_full_csv", HTTP_GET, handleDownloadCsv);
  server.begin();

  webSocket.begin();
  webSocket.onEvent(webSocketEvent);

  Serial.println("HTTP + WS started");
  lastEnergyMillis = millis();
}

void loop() {
  server.handleClient();
  webSocket.loop();

  unsigned long nowMs = millis();
  if (nowMs - lastBroadcast >= BROADCAST_INTERVAL_MS) {
    lastBroadcast = nowMs;

    float V = pzem.voltage();
    float I = pzem.current();
    float P = pzem.power();
    float F = pzem.frequency();

    unsigned long tms = nowMs;
    float dt_h = (tms - lastEnergyMillis) / 3600000.0;
    if (dt_h < 0) dt_h = 0;
    if (!isnan(P)) energy_Wh += P * dt_h; // keep for CSV/history as Wh
    lastEnergyMillis = tms;

    // Automatic buzzer: trigger when over limit
    if (!buzzerActive && ( (!isnan(V) && V > VOLT_LIMIT) || (!isnan(I) && I > CURR_LIMIT) ) ) {
      buzzerActive = true;
      buzzerEnd = millis() + BUZZER_DURATION_MS;
      digitalWrite(BUZZER_PIN, HIGH);
    }
    if (buzzerActive && millis() >= buzzerEnd) {
      buzzerActive = false;
      digitalWrite(BUZZER_PIN, LOW);
    }

    float pf = NAN;
    if (!isnan(V) && !isnan(I) && fabs(V * I) > 1e-6) pf = P / (V * I);

    static float lastV=0, lastI=0, lastP=0, lastF=0, lastE=0, lastPf=0;
    if (isnan(V)) V = lastV; else lastV = V;
    if (isnan(I)) I = lastI; else lastI = I;
    if (isnan(P)) P = lastP; else lastP = P;
    if (isnan(F)) F = lastF; else lastF = F;
    if (isnan(energy_Wh)) energy_Wh = lastE; else lastE = energy_Wh;
    if (isnan(pf)) pf = lastPf; else lastPf = pf;

    // Get total kWh from PZEM (preferred)
    float total_kwh = NAN;
    total_kwh = pzem.energy();

    Reading r;
    r.ts_millis = nowMs;
    time_t tnow = time(nullptr);
    r.epoch = (tnow > 1600000000) ? tnow : 0;
    r.voltage = V; r.current = I; r.power = P; r.frequency = F; r.energy = energy_Wh; r.pf = pf;

    pushHistory(r);
    appendReadingToCsv(r);

    // send reading message with type
    DynamicJsonDocument doc(512);
    doc["type"] = "reading";
    doc["ts_millis"] = r.ts_millis;
    doc["epoch"] = (long)r.epoch;
    doc["voltage"] = r.voltage;
    doc["current"] = r.current;
    doc["power"] = r.power;
    doc["frequency"] = r.frequency;
    doc["energy"] = r.energy;
    doc["pf"] = r.pf;
    if (!isnan(total_kwh)) doc["kwh"] = total_kwh;
    String out; serializeJson(doc, out);
    webSocket.broadcastTXT(out);
  }

  // LCD update (previously OLED update block)
  if (nowMs - lastDisplayUpdate >= DISPLAY_INTERVAL_MS) {
    lastDisplayUpdate = nowMs;
    if (histCount > 0) {
      int idx = (histIndex - 1 + HISTORY_SIZE) % HISTORY_SIZE;
      updateDisplayLCD(hist[idx]);
    }
  }
} // <-- loop() closed

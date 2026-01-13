#include <TFT_eSPI.h>
#include <sys/time.h>
#include <WiFi.h>

#include <FS.h>
using fs::FS;

#include <WebServer.h>

#include <SPI.h>
#include <SD.h>

#include <ArduinoOTA.h>
#include <time.h>
#include <JPEGDecoder.h>

// ---------------- Pins ----------------
#define CONFIG_BTN 0

#define SD_CS   5
#define SD_MOSI 23
#define SD_CLK  18
#define SD_MISO 19

// ---------------- Display ----------------
static const int SCREEN_W = 320;
static const int SCREEN_H = 240;

static const int TIME_W = 140;
static const int IMG_X  = TIME_W;
static const int IMG_W  = SCREEN_W - TIME_W;
static const int IMG_H  = SCREEN_H;

// --- slideshow ---
static bool slideshowEnabled = false;
static uint32_t slideshowIntervalMs = 10 * 1000; // 10s default
static uint32_t lastSlideMs = 0;

// ---------------- Limits (discard too big) ----------------
// Reject uploads larger than this (bytes).
// Tune based on your patience and SD speed.
static const uint32_t MAX_UPLOAD_BYTES = 900 * 1024;   // 900 KB

// Reject images larger than these dimensions (pixels).
static const uint16_t MAX_JPEG_W = 1024;
static const uint16_t MAX_JPEG_H = 1024;

// ---------------- Time (DST-safe) ----------------
// CHANGE THIS to your location if needed.
// Australia/Sydney: "AEST-10AEDT,M10.1.0/2,M4.1.0/3"
// New Zealand:      "NZST-12NZDT,M9.5.0/2,M4.1.0/3"
// UK:              "GMT0BST,M3.5.0/1,M10.5.0/2"
// US Eastern:       "EST5EDT,M3.2.0/2,M11.1.0/2"
static String tzString = "AEST-10AEDT,M10.1.0/2,M4.1.0/3";

static const char* NTP1 = "pool.ntp.org";
static const char* NTP2 = "time.nist.gov";

// ---------------- Globals ----------------
TFT_eSPI tft;
WebServer server(80);

static String ssid = "";
static String password = "";

static unsigned long lastTimeMs = 0;

static String imageFiles[100];
static int imageCount = 0;
static int currentImageIndex = 0;

// async render request (never render in HTTP handler)
static volatile int pendingImageIndex = -1;
static bool isRendering = false;

// time caching
static String lastTimeStr = "";
static String lastAMPM = "";
static int lastSec = -1;

// upload state
static File uploadOut;
static bool uploadReject = false;
static uint32_t uploadBytes = 0;
static String uploadPath = "";
static String uploadStatus = "OK";

// ---------------- Small helpers ----------------
static inline uint16_t panelBg() { return tft.color565(15, 15, 25); }

bool isSafeFilename(const String& f) {
  if (f.length() == 0) return false;
  if (f.indexOf("..") >= 0) return false;
  if (f.indexOf('/') >= 0) return false;
  if (f.indexOf('\\') >= 0) return false;
  // Optional: reject weird control chars
  for (size_t i = 0; i < f.length(); i++) {
    char c = f[i];
    if ((unsigned char)c < 32) return false;
  }
  return true;
}

static void safeYield() { delay(0); }

// ---------------- PROGMEM Web UI ----------------
static const char INDEX_HTML[] PROGMEM = R"HTML(
<!doctype html>
<html>
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Photo Clock</title>
  <style>
    :root { color-scheme: dark; }
    body{
      margin:0; padding:18px;
      font-family: system-ui, -apple-system, Segoe UI, Roboto, Arial, sans-serif;
      background: radial-gradient(1200px 800px at 30% -10%, #0b2a33 0%, #0b0b0b 45%, #070707 100%);
      color:#fff;
    }
    .wrap{ max-width: 820px; margin: 0 auto; }
    .top{
      display:flex; gap:12px; align-items:center; justify-content:space-between;
      margin-bottom: 14px;
    }
    h1{
      margin:0;
      font-size: 20px;
      letter-spacing: .3px;
      color:#7be9ff;
      text-shadow: 0 0 18px rgba(0,217,255,.15);
    }
    .card{
      background: rgba(20,20,20,.75);
      border: 1px solid rgba(255,255,255,.08);
      border-radius: 14px;
      padding: 14px;
      box-shadow: 0 12px 32px rgba(0,0,0,.35);
    }
    .row{ display:flex; gap:12px; flex-wrap:wrap; align-items:center; }
    .btn{
      border:0;
      background: #00d9ff;
      color:#001018;
      padding: 10px 12px;
      border-radius: 10px;
      font-weight: 700;
      cursor:pointer;
      transition: transform .08s ease, opacity .15s ease;
    }
    .btn:active{ transform: scale(.98); }
    .btn.secondary{
      background: rgba(255,255,255,.08);
      color:#fff;
      border: 1px solid rgba(255,255,255,.12);
      font-weight: 600;
    }
    input[type=file]{
      display:block;
      width: 100%;
      padding: 10px;
      border-radius: 12px;
      border: 1px dashed rgba(255,255,255,.18);
      background: rgba(0,0,0,.25);
      color:#ddd;
    }
    #status{
      margin-top: 10px;
      min-height: 18px;
      font-size: 14px;
      color:#b9f4ff;
    }
    .gallery{
      margin-top: 14px;
      display:grid;
      grid-template-columns: repeat(auto-fill, minmax(120px, 1fr));
      gap: 10px;
    }
    .thumb{
      position: relative;
      border-radius: 12px;
      overflow:hidden;
      background: rgba(0,0,0,.35);
      border: 1px solid rgba(255,255,255,.10);
      cursor:pointer;
      aspect-ratio: 1 / 1;
    }
    .thumb img{
      width:100%; height:100%;
      object-fit: cover;
      display:block;
      transform: scale(1.02);
      transition: opacity .15s ease;
    }
    .thumb:hover img{ opacity:.86; }
    .cap{
      position:absolute; left:0; right:0; bottom:0;
      padding: 6px 8px;
      font-size: 12px;
      background: linear-gradient(to top, rgba(0,0,0,.75), rgba(0,0,0,0));
      color: rgba(255,255,255,.9);
      white-space: nowrap;
      overflow: hidden;
      text-overflow: ellipsis;
    }
    .del{
    position:absolute;
    top:8px; right:8px;
    border: 1px solid rgba(255,120,140,.35);
    background: rgba(0,0,0,.55);
    color:#ffd0d8;
    padding: 6px 8px;
    border-radius: 10px;
    font-weight: 800;
    font-size: 12px;
    cursor:pointer;
    backdrop-filter: blur(6px);
  }
  .del:hover{ background: rgba(255,80,110,.18); }
  .muted{ color: rgba(255,255,255,.55); font-size: 12px; }
  </style>
</head>
<body>
<div class="wrap">
  <div class="top">
    <h1>Photo Clock Manager</h1>
    <div class="row">
      <button class="btn secondary" onclick="cmd('/prev')">Prev</button>
      <button class="btn secondary" onclick="cmd('/next')">Next</button>
      <button class="btn" onclick="refresh()">Refresh</button>
      <button class="btn" id="ssBtn" onclick="toggleSlideshow()">SLIDESHOW: OFF</button>
    </div>
  </div>

  <div class="card">
    <div class="row" style="justify-content:space-between;">
      <div class="muted">Upload JPG/JPEG. Large images get rejected automatically.</div>
      <div id="meta" class="muted"></div>
    </div>
    <div style="height:10px"></div>
    <input id="file" type="file" accept="image/jpeg,image/jpg">
    <div id="status"></div>
    <div class="gallery" id="gallery"></div>
  </div>
</div>

<script>
const elFile = document.getElementById('file');
const elStatus = document.getElementById('status');
const elGallery = document.getElementById('gallery');
const elMeta = document.getElementById('meta');

function setStatus(msg, ok=true){
  elStatus.style.color = ok ? '#b9f4ff' : '#ff9aa6';
  elStatus.textContent = msg;
}

async function cmd(path){
  try{ await fetch(path); }catch(e){}
}

async function refresh(){
  setStatus('Loading...');
  await loadGallery();
}

let slideshow = false;
let slideMs = 10000;

async function toggleSlideshow(){
  const path = slideshow ? '/slideshow/off' : '/slideshow/on';
  await fetch(path);
  await pollInfo();
}

async function setIntervalMs(ms){
  await fetch('/slideshow/interval?ms=' + ms);
  await pollInfo();
}

async function pollInfo(){
  try{
    const r = await fetch('/info');
    const j = await r.json();

    slideshow = !!j.slideshow;
    slideMs = j.slideMs || 10000;

    const b = document.getElementById('ssBtn');
    if (b) b.textContent = `SLIDESHOW: ${slideshow ? 'ON' : 'OFF'}`;

    // (optional) update your HUD text too if you have one
  }catch(e){}
}

setInterval(pollInfo, 1500);
pollInfo();

elFile.addEventListener('change', async ()=>{
  const file = elFile.files[0];
  if(!file) return;

  setStatus(`Uploading: ${file.name} (${Math.round(file.size/1024)} KB)`);

  const form = new FormData();
  form.append('file', file);

  try{
    const r = await fetch('/upload', { method:'POST', body: form });
    const t = await r.text();
    if(!r.ok) setStatus(t || 'Upload failed', false);
    else setStatus(t || 'Upload OK', true);
    elFile.value = '';
    await loadGallery();
  }catch(e){
    setStatus('Upload failed', false);
  }
});

async function loadGallery(){
  try{
    const r = await fetch('/list');
    const files = await r.json();

    elMeta.textContent = `${files.length} file(s)`;

    elGallery.innerHTML = '';
    files.forEach(f=>{
  const enc = encodeURIComponent(f);

  const d = document.createElement('div');
  d.className = 'thumb';
  d.onclick = () => fetch('/show/' + enc);

  const img = document.createElement('img');
  img.src = '/thumb/' + enc;

  const cap = document.createElement('div');
  cap.className = 'cap';
  cap.textContent = f;

  const del = document.createElement('button');
  del.className = 'del';
  del.textContent = 'DEL';
  del.onclick = async (e) => {
    e.stopPropagation(); // don't trigger show()
    if(!confirm(`Delete "${f}"?`)) return;
    const r = await fetch('/delete/' + enc);
    const t = await r.text();
    setStatus(t, r.ok);
    await loadGallery();
  };

  d.appendChild(img);
  d.appendChild(cap);
  d.appendChild(del);
  elGallery.appendChild(d);
});


    setStatus('Ready.');
  }catch(e){
    setStatus('Failed to load list.', false);
  }
}

loadGallery();
</script>
</body>
</html>
)HTML";

// ---------------- Function declarations ----------------
void drawLayout();
void displayTime();
void requestShowImage(int idx);

bool initSD();
void scanImages();
void loadConfigFromSD();
void saveWiFiToSD();

void connectWiFi();
void setupTime();
void setupWebServer();

void renderImageNow(int idx);
bool validateJpegDimensions(const String& path, uint16_t& w, uint16_t& h);

void drawJpeg(const char* filename, int x, int y);
void jpegRender(int x, int y);

bool handleDynamicRoutes();
void handleFileUpload();
void handleSerialCommands();

void showError(const String& title, const String& msg);
void showNoWiFiScreen();
void serialConfig();

// =========================================================
void setup() {
  Serial.begin(115200);
  delay(200);

  Serial.println();
  Serial.print("Reset reason: ");
  Serial.println(esp_reset_reason());
  Serial.print("Free heap: ");
  Serial.println(ESP.getFreeHeap());

  pinMode(21, OUTPUT);
  digitalWrite(21, HIGH);

  pinMode(CONFIG_BTN, INPUT_PULLUP);

  tft.init();
  tft.setRotation(1);
  tft.setSwapBytes(true); // fixes JPEG colors/gradients
  tft.fillScreen(TFT_BLACK);

  // SD
  if (!initSD()) {
    showError("SD CARD ERROR", "Insert formatted card");
    delay(3000);
  } else {
    loadConfigFromSD();
    scanImages();
  }

  // long-hold config
  if (digitalRead(CONFIG_BTN) == LOW) {
    delay(1200);
    if (digitalRead(CONFIG_BTN) == LOW) {
      serialConfig();
      return;
    }
  }

  if (ssid.length() == 0) {
    showNoWiFiScreen();
    while (true) {
      handleSerialCommands();
      delay(50);
    }
  }

  connectWiFi();
  setupTime();
  setupWebServer();

  drawLayout();

  // show first image asynchronously so server can start responding immediately
  if (imageCount > 0) requestShowImage(0);
}

void loop() {
  ArduinoOTA.handle();
  server.handleClient();

  // render pending image if you have that system
  if (pendingImageIndex >= 0 && !isRendering) {
    int idx = pendingImageIndex;
    pendingImageIndex = -1;
    renderImageNow(idx);
  }

  // --- slideshow advance ---
  if (slideshowEnabled && imageCount > 0 && !isRendering) {
    uint32_t now = millis();
    if (now - lastSlideMs >= slideshowIntervalMs) {
      lastSlideMs = now;
      requestShowImage((currentImageIndex + 1) % imageCount);
    }
  }


  // --- smooth seconds bar (30 fps) ---
  static uint32_t lastBarMs = 0;
  if (millis() - lastBarMs >= 33) {      // 33ms ≈ 30 FPS
    drawSecondsBarSmooth();
    lastBarMs = millis();
  }

  // --- time text update (4x per second is fine) ---
  static uint32_t lastTimeMs = 0;
  if (millis() - lastTimeMs >= 250) {
    displayTime();                       // this should only redraw when minute changes
    lastTimeMs = millis();
  }

  handleSerialCommands();
  delay(1);
}


// =========================================================
// SD / Config
bool initSD() {
  SPI.begin(SD_CLK, SD_MISO, SD_MOSI, SD_CS);
  if (!SD.begin(SD_CS)) {
    Serial.println("SD.begin failed");
    return false;
  }
  Serial.println("SD OK");
  return true;
}

void loadConfigFromSD() {
  File f = SD.open("/wifi.txt", FILE_READ);
  if (!f) {
    Serial.println("No /wifi.txt found");
    return;
  }
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.startsWith("SSID=")) ssid = line.substring(5);
    else if (line.startsWith("PASS=")) password = line.substring(5);
    else if (line.startsWith("TZ=")) tzString = line.substring(3);
  }
  f.close();

  if (ssid.length()) Serial.println("SSID loaded: " + ssid);
  if (password.length()) Serial.println("PASS loaded");
  if (tzString.length()) Serial.println("TZ loaded: " + tzString);
}

void saveWiFiToSD() {
  SD.remove("/wifi.txt");
  File f = SD.open("/wifi.txt", FILE_WRITE);
  if (!f) return;
  f.println("SSID=" + ssid);
  f.println("PASS=" + password);
  f.println("TZ=" + tzString);
  f.close();
  Serial.println("Saved /wifi.txt");
}

void scanImages() {
  imageCount = 0;
  File root = SD.open("/");
  if (!root) return;

  File file = root.openNextFile();
  while (file && imageCount < 100) {
    if (!file.isDirectory()) {
      String name = String(file.name());
      String low = name; low.toLowerCase();
      if (low.endsWith(".jpg") || low.endsWith(".jpeg")) {
        if (name.startsWith("/")) name = name.substring(1);
        imageFiles[imageCount++] = name;
      }
    }
    file.close();
    file = root.openNextFile();
  }
  root.close();

  Serial.printf("Images: %d\n", imageCount);
}

// =========================================================
// WiFi / OTA / Time
void connectWiFi() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_CYAN, TFT_BLACK);
  tft.setTextFont(2);
  tft.drawString("Connecting WiFi...", 30, 110);

  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid.c_str(), password.c_str());

  int tries = 0;
  while (WiFi.status() != WL_CONNECTED && tries < 60) {
    delay(250);
    tries++;
  }

  if (WiFi.status() != WL_CONNECTED) {
    showError("WiFi Failed", "Check SSID/PASS");
    delay(2500);
    ESP.restart();
  }

  Serial.println("WiFi OK: " + WiFi.localIP().toString());

  ArduinoOTA.setHostname("ESP32-PhotoClock");
  ArduinoOTA.begin();
}

void setupTime() {
  setenv("TZ", tzString.c_str(), 1);
  tzset();
  configTzTime(tzString.c_str(), NTP1, NTP2);

  // let it sync (non-fatal if it takes longer)
  struct tm tm;
  for (int i = 0; i < 25; i++) {
    if (getLocalTime(&tm, 200)) {
      Serial.println("Time synced");
      return;
    }
    delay(120);
  }
  Serial.println("Time sync pending...");
}

// =========================================================
// UI
void drawSecondsBarSmooth() {
  const int barX = 10;
  const int barY = 214;
  const int barW = TIME_W - 20;
  const int barH = 10;

  const uint16_t bg = tft.color565(8, 10, 14);
  const uint16_t fg = TFT_CYAN;

  static int lastFill = -1;
  static int lastSec  = -1;

  timeval tv;
  gettimeofday(&tv, nullptr);

  int sec = (int)(tv.tv_sec % 60);
  float frac = (float)tv.tv_usec / 1000000.0f;     // 0..1
  float p = (sec + frac) / 60.0f;                  // 0..1
  int fill = (int)(p * barW);

  // minute rollover -> clear once
  if (sec == 0 && lastSec == 59) {
    tft.fillRect(barX, barY, barW, barH, bg);
    lastFill = 0;
  }

  // first time init
  if (lastFill < 0) {
    tft.fillRect(barX, barY, barW, barH, bg);
    tft.fillRect(barX, barY, fill, barH, fg);
    lastFill = fill;
    lastSec = sec;
    return;
  }

  // only draw delta (no full redraw = no flashing)
  if (fill > lastFill) {
    tft.fillRect(barX + lastFill, barY, fill - lastFill, barH, fg);
    lastFill = fill;
  } else if (fill < lastFill) {
    // should only happen on rollover; safety:
    tft.fillRect(barX, barY, barW, barH, bg);
    tft.fillRect(barX, barY, fill, barH, fg);
    lastFill = fill;
  }

  lastSec = sec;
}

void drawLayout() {
  // time side gradient
  for (int x = 0; x < TIME_W; x++) {
    uint16_t c = tft.color565(10 + x / 10, 10 + x / 10, 20 + x / 8);
    tft.drawFastVLine(x, 0, SCREEN_H, c);
  }
  tft.drawFastVLine(TIME_W, 0, SCREEN_H, TFT_DARKGREY);

  // blocks
  tft.fillRect(0, 0, TIME_W, 60, panelBg());
  tft.fillRect(0, 60, TIME_W, 140, panelBg());
  tft.fillRect(0, 200, TIME_W, 40, panelBg());

  // image area
  tft.fillRect(IMG_X, 0, IMG_W, IMG_H, TFT_BLACK);
}

void displayTime() {
  struct tm ti;
  if (!getLocalTime(&ti, 20)) {
    static bool shown = false;
    if (!shown) {
      tft.fillRect(0, 70, TIME_W, 70, panelBg());
      tft.setTextColor(TFT_WHITE, panelBg());
      tft.setTextFont(2);
      tft.setTextDatum(MC_DATUM);
      tft.drawString("Syncing...", TIME_W / 2, 105);
      tft.setTextDatum(TL_DATUM);
      shown = true;
    }
    return;
  }

  int hour12 = ti.tm_hour % 12;
  if (hour12 == 0) hour12 = 12;
  bool isPM = ti.tm_hour >= 12;

  bool colonOn = (ti.tm_sec % 2) == 0;
  char tb[8];
  snprintf(tb, sizeof(tb), "%d:%02d", hour12, ti.tm_min);
  String timeStr(tb);
  String ampmStr = isPM ? "PM" : "AM";

  // dot
  uint16_t dot = (WiFi.status() == WL_CONNECTED) ? TFT_GREEN : TFT_RED;
  tft.fillCircle(TIME_W / 2, 25, 4, dot);

  // time
  if (timeStr != lastTimeStr) {
    tft.fillRect(0, 70, TIME_W, 70, panelBg());

    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, panelBg());
    tft.setTextFont(4);                 // <- not 7-seg
    tft.drawString(timeStr, TIME_W/2, 105);

    lastTimeStr = timeStr;
  }

  // am/pm
  if (ampmStr != lastAMPM) {
    tft.fillRect(0, 140, TIME_W, 30, panelBg());
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_CYAN, panelBg());
    tft.setTextFont(2);
    tft.drawString(ampmStr, TIME_W / 2, 155);
    lastAMPM = ampmStr;
  }

  tft.setTextDatum(TL_DATUM);
}

// =========================================================
// Image async request + render
void requestShowImage(int idx) {
  if (idx < 0 || idx >= imageCount) return;
  currentImageIndex = idx;
  pendingImageIndex = idx;
}

void renderImageNow(int idx) {
  if (idx < 0 || idx >= imageCount) return;

  isRendering = true;

  tft.fillRect(IMG_X, 0, IMG_W, IMG_H, TFT_BLACK);

  String path = "/" + imageFiles[idx];

  Serial.printf("Render: %s  heap=%u\n", path.c_str(), ESP.getFreeHeap());

  drawJpeg(path.c_str(), IMG_X, 0);

  Serial.printf("Done render heap=%u\n", ESP.getFreeHeap());

  isRendering = false;
}

void drawJpeg(const char* filename, int x, int y) {
  File jf = SD.open(filename, FILE_READ);
  if (!jf) return;

  if (!JpegDec.decodeSdFile(jf)) { jf.close(); return; }

  jpegRenderSquish(x, y, IMG_W, IMG_H);

  jf.close();
}


void jpegRenderSquish(int dstX, int dstY, int dstW, int dstH) {
  const uint16_t mcu_w = JpegDec.MCUWidth;
  const uint16_t mcu_h = JpegDec.MCUHeight;

  const int srcW = (int)JpegDec.width;
  const int srcH = (int)JpegDec.height;

  // clamp to screen
  if (dstW > (tft.width()  - dstX)) dstW = tft.width()  - dstX;
  if (dstH > (tft.height() - dstY)) dstH = tft.height() - dstY;
  if (dstW < 1 || dstH < 1) return;

  // ILI9341 max line width in landscape
  if (dstW > 320) dstW = 320;

  static uint16_t line[320];

  auto clearLine = [&](uint16_t fill) {
    for (int i = 0; i < dstW; i++) line[i] = fill;
  };

  int lastMCUy = -1;

  // Active destination rows for current MCUy band
  // MCU height is usually 8 or 16, but y-scaling can map one src row to multiple dest rows.
  const int MAX_ACTIVE = 32;
  int activeY[MAX_ACTIVE];
  int activeCount = 0;

  auto findOrAddY = [&](int yd) -> int {
    for (int i = 0; i < activeCount; i++) if (activeY[i] == yd) return i;
    if (activeCount >= MAX_ACTIVE) return -1;
    activeY[activeCount] = yd;
    activeCount++;
    return activeCount - 1;
  };

  // buffers for active rows (small set only)
  static uint16_t buf[MAX_ACTIVE][320];

  auto clearActive = [&]() {
    activeCount = 0;
  };

  // at end of each MCUy band (when MCUx hits last), push all active rows
  auto flushActive = [&]() {
    // simple sort so we draw in order
    for (int i = 0; i < activeCount; i++) {
      for (int j = i + 1; j < activeCount; j++) {
        if (activeY[j] < activeY[i]) {
          int tmp = activeY[i]; activeY[i] = activeY[j]; activeY[j] = tmp;
          // swap buffers too
          for (int k = 0; k < dstW; k++) {
            uint16_t t = buf[i][k];
            buf[i][k] = buf[j][k];
            buf[j][k] = t;
          }
        }
      }
    }

    for (int i = 0; i < activeCount; i++) {
      int yd = activeY[i];
      if (yd >= 0 && yd < dstH) {
        tft.pushImage(dstX, dstY + yd, dstW, 1, buf[i]);
      }
    }
  };

  while (JpegDec.read()) {
    uint16_t* block = JpegDec.pImage;

    const int MCUx = (int)JpegDec.MCUx;
    const int MCUy = (int)JpegDec.MCUy;

    // New MCUy band: reset active buffers
    if (MCUy != lastMCUy) {
      lastMCUy = MCUy;
      clearActive();
    }

    const int bx = MCUx * (int)mcu_w;
    const int by = MCUy * (int)mcu_h;

    // For each source row inside this MCU tile
    for (int row = 0; row < (int)mcu_h; row++) {
      int sy = by + row;
      if (sy >= srcH) break;

      // Map this src row to a DEST y range [y0, y1)
      int y0 = (int)((uint32_t)sy       * (uint32_t)dstH / (uint32_t)srcH);
      int y1 = (int)((uint32_t)(sy + 1) * (uint32_t)dstH / (uint32_t)srcH);
      if (y1 <= y0) y1 = y0 + 1;
      if (y0 >= dstH) continue;
      if (y1 > dstH) y1 = dstH;

      // For each dest row this source row covers, update that row buffer
      for (int yd = y0; yd < y1; yd++) {
        int idx = findOrAddY(yd);
        if (idx < 0) continue;

        // Initialize buffer the first time we touch it (cheap check: if MCUx==0, we can clear)
        // But MCUx can be >0 when first touched due to mapping, so just fill once per add:
        // We'll detect "newly added" by MCUx==0 OR by checking if MCUx==0 and it's early.
        // Easiest: if MCUx==0, clear whole row buffer.
        if (MCUx == 0) {
          for (int k = 0; k < dstW; k++) buf[idx][k] = TFT_BLACK;
        }

        // Fill x segments contributed by this MCU tile
        for (int col = 0; col < (int)mcu_w; col++) {
          int sx = bx + col;
          if (sx >= srcW) break;

          uint16_t c = block[row * mcu_w + col];

          int x0 = (int)((uint32_t)sx       * (uint32_t)dstW / (uint32_t)srcW);
          int x1 = (int)((uint32_t)(sx + 1) * (uint32_t)dstW / (uint32_t)srcW);
          if (x1 <= x0) x1 = x0 + 1;
          if (x0 < 0) x0 = 0;
          if (x1 > dstW) x1 = dstW;

          for (int xd = x0; xd < x1; xd++) buf[idx][xd] = c;
        }
      }
    }

    // If this is the last MCU tile in the row, flush the active dest rows
    if ((int)JpegDec.MCUx == (int)JpegDec.MCUSPerRow - 1) {
      flushActive();
      clearActive();
    }

    delay(0);
  }
}


// =========================================================
// Upload validation
bool validateJpegDimensions(const String& path, uint16_t& w, uint16_t& h) {
  w = h = 0;

  File jf = SD.open(path, FILE_READ);
  if (!jf) return false;

  bool ok = JpegDec.decodeSdFile(jf);
  jf.close();
  if (!ok) return false;

  w = (uint16_t)JpegDec.width;
  h = (uint16_t)JpegDec.height;
  return true;
}

// =========================================================
// Web server
void setupWebServer() {
  server.on("/", HTTP_GET, []() {
    server.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
  });

  server.on("/slideshow/on", HTTP_GET, []() {
  slideshowEnabled = true;
  lastSlideMs = millis();
  server.send(200, "text/plain", "OK");
});

server.on("/slideshow/off", HTTP_GET, []() {
  slideshowEnabled = false;
  server.send(200, "text/plain", "OK");
});

// optional: set interval: /slideshow/interval?ms=5000
server.on("/slideshow/interval", HTTP_GET, []() {
  if (server.hasArg("ms")) {
    uint32_t ms = (uint32_t)server.arg("ms").toInt();
    // clamp to sane range
    if (ms < 1000) ms = 1000;
    if (ms > 600000) ms = 600000; // 10 min
    slideshowIntervalMs = ms;
    lastSlideMs = millis();
    server.send(200, "text/plain", "OK");
    return;
  }
  server.send(400, "text/plain", "Missing ms");
});

  server.on("/info", HTTP_GET, []() {
    String json = "{";
    json += "\"ip\":\"" + WiFi.localIP().toString() + "\",";
    json += "\"heap\":" + String(ESP.getFreeHeap()) + ",";
    json += "\"images\":" + String(imageCount) + ",";
    json += "\"current\":\"" + String(imageCount ? imageFiles[currentImageIndex] : "") + "\"";
    json += ",\"slideshow\":" + String(slideshowEnabled ? "true" : "false");
    json += ",\"slideMs\":" + String(slideshowIntervalMs);
    json += "}";
    server.send(200, "application/json", json);
  });

  server.on("/rescan", HTTP_GET, []() {
    scanImages();
    server.send(200, "text/plain", "OK");
  });


  server.on("/list", HTTP_GET, []() {
    // small JSON, safe
    String json = "[";
    for (int i = 0; i < imageCount; i++) {
      if (i) json += ",";
      json += "\"" + imageFiles[i] + "\"";
    }
    json += "]";
    server.send(200, "application/json", json);
  });

  server.on("/next", HTTP_GET, []() {
    if (imageCount > 0) requestShowImage((currentImageIndex + 1) % imageCount);
    server.send(200, "text/plain", "OK");
  });

  server.on("/prev", HTTP_GET, []() {
    if (imageCount > 0) requestShowImage((currentImageIndex - 1 + imageCount) % imageCount);
    server.send(200, "text/plain", "OK");
  });

  server.on("/upload", HTTP_POST,
    []() {
      // send status set by upload handler
      int code = (uploadStatus.startsWith("OK")) ? 200 : 400;
      server.send(code, "text/plain", uploadStatus);
    },
    handleFileUpload
  );

  server.onNotFound([]() {
    if (handleDynamicRoutes()) return;
    server.send(404, "text/plain", "Not found");
  });

  server.begin();
  Serial.println("Web server started");
}

bool handleDynamicRoutes() {
  const String uri = server.uri();

  // /show/<filename> : async request
  if (uri.startsWith("/show/")) {
    String f = uri.substring(strlen("/show/"));
    f = WebServer::urlDecode(f);

    for (int i = 0; i < imageCount; i++) {
      if (imageFiles[i] == f) {
        requestShowImage(i);
        server.send(200, "text/plain", "OK");
        return true;
      }
    }
    server.send(404, "text/plain", "Not found");
    return true;
  }

  // /thumb/<filename> : serve jpeg
  if (uri.startsWith("/thumb/")) {
    String f = uri.substring(strlen("/thumb/"));
    f = WebServer::urlDecode(f);

    String path = f;
    if (!path.startsWith("/")) path = "/" + path;

    File img = SD.open(path, FILE_READ);
    if (!img) {
      server.send(404, "text/plain", "Not found");
      return true;
    }
    server.streamFile(img, "image/jpeg");
    img.close();
    return true;
  }

  if (uri.startsWith("/delete/")) {
    String f = uri.substring(strlen("/delete/"));
    f = WebServer::urlDecode(f);

    if (!isSafeFilename(f)) {
      server.send(400, "text/plain", "Bad filename");
      return true;
    }

    String path = "/" + f;
    if (!SD.exists(path)) {
      server.send(404, "text/plain", "Not found");
      return true;
    }

    // If we're deleting the currently shown image, clear it first (optional)
    if (imageCount > 0 && currentImageIndex >= 0 && currentImageIndex < imageCount) {
      if (imageFiles[currentImageIndex] == f) {
        tft.fillRect(IMG_X, 0, IMG_W, IMG_H, TFT_BLACK);
        pendingImageIndex = -1;
      }
    }

    bool ok = SD.remove(path);
    scanImages();

    // keep currentImageIndex in range
    if (imageCount == 0) {
      currentImageIndex = 0;
      pendingImageIndex = -1;
    } else {
      if (currentImageIndex >= imageCount) currentImageIndex = imageCount - 1;
      // if we deleted what was showing, show something else
      requestShowImage(currentImageIndex);
    }

    server.send(ok ? 200 : 500, "text/plain", ok ? "Deleted" : "Delete failed");
    return true;
  }


  return false;
}

void handleFileUpload() {
  HTTPUpload& up = server.upload();

  if (up.status == UPLOAD_FILE_START) {
    uploadReject = false;
    uploadBytes = 0;
    uploadStatus = "OK";

    String name = up.filename;
    String low = name; low.toLowerCase();

    if (!(low.endsWith(".jpg") || low.endsWith(".jpeg"))) {
      uploadReject = true;
      uploadStatus = "Rejected: only JPG/JPEG allowed";
      return;
    }

    if (!name.startsWith("/")) name = "/" + name;
    uploadPath = name;

    // overwrite existing file
    if (SD.exists(uploadPath)) SD.remove(uploadPath);

    uploadOut = SD.open(uploadPath, FILE_WRITE);
    if (!uploadOut) {
      uploadReject = true;
      uploadStatus = "Rejected: SD open failed";
      return;
    }
  }

  else if (up.status == UPLOAD_FILE_WRITE) {
    if (uploadReject) return;
    uploadBytes += up.currentSize;

    if (uploadBytes > MAX_UPLOAD_BYTES) {
      uploadReject = true;
      uploadStatus = "Rejected: file too large";
      if (uploadOut) uploadOut.close();
      SD.remove(uploadPath);
      return;
    }

    if (uploadOut) uploadOut.write(up.buf, up.currentSize);
  }

  else if (up.status == UPLOAD_FILE_END) {
    if (uploadOut) uploadOut.close();

    if (uploadReject) {
      // already removed file
      return;
    }

    // extra validation: dimensions
    uint16_t w, h;
    if (!validateJpegDimensions(uploadPath, w, h)) {
      SD.remove(uploadPath);
      uploadStatus = "Rejected: invalid JPEG";
      return;
    }

    if (w > MAX_JPEG_W || h > MAX_JPEG_H) {
      SD.remove(uploadPath);
      uploadStatus = "Rejected: dimensions too large";
      return;
    }

    // success
    scanImages();
    uploadStatus = "OK: uploaded";
  }
}

// =========================================================
// Serial commands
void handleSerialCommands() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();

  if (cmd.startsWith("setssid ")) {
    ssid = cmd.substring(8); ssid.trim();
    Serial.println("SSID set");
  } else if (cmd.startsWith("setpass ")) {
    password = cmd.substring(8); password.trim();
    Serial.println("PASS set");
  } else if (cmd.startsWith("settz ")) {
    tzString = cmd.substring(6); tzString.trim();
    Serial.println("TZ set: " + tzString);
  } else if (cmd == "save") {
    saveWiFiToSD();
  } else if (cmd == "connect") {
    saveWiFiToSD();
    ESP.restart();
  } else if (cmd == "next") {
    if (imageCount > 0) requestShowImage((currentImageIndex + 1) % imageCount);
  } else if (cmd == "prev") {
    if (imageCount > 0) requestShowImage((currentImageIndex - 1 + imageCount) % imageCount);
  } else if (cmd == "rescan") {
    scanImages();
  } else if (cmd == "heap") {
    Serial.println(ESP.getFreeHeap());
  }
}

// =========================================================
// Screens
void showError(const String& title, const String& msg) {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_RED, TFT_BLACK);
  tft.setTextFont(2);
  tft.drawString(title, 20, 90);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString(msg, 20, 120);
}

void showNoWiFiScreen() {
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_YELLOW, TFT_BLACK);
  tft.setTextFont(2);
  tft.drawString("No WiFi Config", 20, 70);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("Serial:", 20, 105);
  tft.drawString("setssid <...>", 20, 125);
  tft.drawString("setpass <...>", 20, 145);
  tft.drawString("settz <TZ>", 20, 165);
  tft.drawString("save", 20, 185);
  tft.drawString("connect", 20, 205);

  Serial.println("No WiFi config. Use:");
  Serial.println("  setssid <...>");
  Serial.println("  setpass <...>");
  Serial.println("  settz  <...>");
  Serial.println("  save");
  Serial.println("  connect");
}

void serialConfig() {
  tft.fillScreen(TFT_PURPLE);
  tft.setTextColor(TFT_WHITE, TFT_PURPLE);
  tft.setTextFont(2);
  tft.drawString("SERIAL CONFIG", 20, 110);

  Serial.println("=== CONFIG MODE ===");
  Serial.println("setssid <...>");
  Serial.println("setpass <...>");
  Serial.println("settz  <...>");
  Serial.println("save");
  Serial.println("connect");

  while (true) {
    handleSerialCommands();
    delay(20);
  }
}

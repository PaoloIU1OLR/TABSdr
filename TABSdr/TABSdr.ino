// =============================================================================
//  TABSdr - ricevitore HF via internet per M5Stack Tab5
//  Si collega ai ricevitori web pubblici compatibili con il protocollo KiwiSDR.
//  Progetto indipendente, non affiliato ne' approvato dai produttori di KiwiSDR.
//  IU1OLR - uso radioamatoriale: bande HF, SSB/CW, decoder CW integrato.
//
//  Basato su ADV SDR (Cardputer ADV) per il protocollo dei ricevitori web e su
//  OLR Suite Tab5 (WiFi dalla stessa SD, decoder CW di CW Assist).
//
//  Scheda: M5Stack Tab5 (core m5stack:esp32 3.3.x), PSRAM abilitata,
//  Flash 16M, partizione di default - stesse impostazioni della OLR Suite Tab5.
//  Librerie: M5Unified, M5GFX (gia' installate).
//
//  Schermate:
//   1) Avvio: immagine + collegamento WiFi (reti lette da /suite_config.txt)
//   2) Ricevitori: Ultimo usato, Preferiti, elenchi per zona, inserimento manuale
//   3) Ricezione: frequenza grande (trascina per sintonizzare, tocca per
//      digitarla), bande HF, modo/filtri, volume, S-meter, decoder CW
// =============================================================================

#include <M5Unified.h>
#include <WiFi.h>
#include <SD.h>
#include <utility>
#include "app_config.h"
#include "settings.h"
#include "sdr_client.h"
#include "rx_list.h"
#include "splash_image.h"
#include "freertos/queue.h"

// ----------------------------------------------------------------------------
//  Stato interfaccia
// ----------------------------------------------------------------------------
enum Screen : uint8_t { SCR_SPLASH, SCR_LIST, SCR_RX, SCR_KEYPAD, SCR_WIFI };
static Screen screen = SCR_SPLASH;
static Screen keypadReturn = SCR_LIST;

static int SW = 1280, SH = 720;

// stato ricezione (copia "di interfaccia", poi passata al task con kiwiSetTuning)
static float freqKhz = 7100.0f;
static uint8_t mode = M_LSB;
static int curBand = 3;
static char rxName[64] = "";

static bool specForce = false;   // ridisegno dello spettro richiesto (cambio frequenza/modo)
static bool settingsDirty = false;
static uint32_t settingsDirtyAt = 0;

// scheda dell'elenco ricevitori (vedi TAB_* piu' sotto)
static int listTab = 0;

// ----------------------------------------------------------------------------
//  Bottoni
// ----------------------------------------------------------------------------
struct Btn { int16_t x, y, w, h; int16_t id; };
#define MAX_BTNS 48
static Btn btns[MAX_BTNS];
static int nBtns = 0;

static inline void btnReset() { nBtns = 0; }
static inline void btnAdd(int x, int y, int w, int h, int id) {
  if (nBtns < MAX_BTNS) btns[nBtns++] = { (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, (int16_t)id };
}
static int btnHit(int x, int y) {
  for (int i = 0; i < nBtns; i++)
    if (x >= btns[i].x && x < btns[i].x + btns[i].w && y >= btns[i].y && y < btns[i].y + btns[i].h) return btns[i].id;
  return -1;
}

// ID bottoni schermata ricezione
enum {
  B_BACK = 1, B_ROT, B_DOWN_BIG, B_DOWN, B_UP, B_UP_BIG, B_STEP, B_AUTO, B_FILTER,
  B_VOL_DN, B_VOL_UP, B_CWDEC, B_CWCLR, B_FREQ, B_LANG,
  B_BAND0 = 100,           // 100..109
  B_MODE0 = 200,           // 200..203
  B_LIST_TAB0 = 300,       // 300.. tab elenco
  B_LIST_ROW0 = 400,       // 400.. righe elenco
  B_LIST_LAST = 500, B_LIST_MANUAL, B_LIST_DEL0 = 600,
  B_WIFI = 650, B_WIFI_SCAN, B_WIFI_BACK, B_WIFI_UP, B_WIFI_DN,
  B_WIFI_NET0 = 660,       // 660..669 reti trovate
  B_WIFI_FORGET0 = 680,    // 680..683 reti salvate da togliere
  B_OUT = 688, B_PITCH = 689, B_ZOOM_IN = 690, B_ZOOM_OUT, B_SPEC, B_LIST_UP, B_LIST_DN, B_LIST_REFRESH, B_LOCATOR,
  B_KEY0 = 700,            // tastiera
};

// ----------------------------------------------------------------------------
//  Disegno di base
// ----------------------------------------------------------------------------
static auto &D = M5.Display;

static void drawButton(int x, int y, int w, int h, const char *label, bool active,
                       const lgfx::IFont *font = &fonts::FreeSansBold12pt7b, uint32_t fg = Col::TEXT) {
  D.fillRoundRect(x, y, w, h, 12, active ? Col::ACCENT_D : Col::PANEL2);
  D.drawRoundRect(x, y, w, h, 12, active ? Col::ACCENT : Col::BORDER);
  if (active) D.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 11, Col::ACCENT);
  D.setFont(font);
  D.setTextSize(1);
  D.setTextDatum(textdatum_t::middle_center);
  D.setTextColor(fg, active ? Col::ACCENT_D : Col::PANEL2);
  D.drawString(label, x + w / 2, y + h / 2);
}

static void button(int id, int x, int y, int w, int h, const char *label, bool active = false,
                   const lgfx::IFont *font = &fonts::FreeSansBold12pt7b, uint32_t fg = Col::TEXT) {
  drawButton(x, y, w, h, label, active, font, fg);
  btnAdd(x, y, w, h, id);
}

static void textAt(const char *s, int x, int y, const lgfx::IFont *f, uint32_t fg, uint32_t bg,
                   textdatum_t datum = textdatum_t::top_left) {
  D.setFont(f); D.setTextSize(1); D.setTextDatum(datum); D.setTextColor(fg, bg);
  D.drawString(s, x, y);
}

// --- rotazione dello schermo (v0.5) ---
// Valori di M5.Display.setRotation() sul Tab5, presi dalla OLR Suite Tab5
// (verificati lì): 1 = orizzontale dritto, 3 = orizzontale capovolto,
// 0 / 2 = verticale. In automatico si legge il giroscopio/accelerometro
// (BMI270) con la stessa regola della Suite.
static uint8_t curRot = 1;

static uint8_t fixedRot(uint8_t m) { return m == 2 ? 3 : (m == 3 ? 0 : 1); }

static uint8_t imuRot(uint8_t current) {
  if (!M5.Imu.isEnabled()) return current;
  M5.Imu.update();
  auto d = M5.Imu.getImuData();
  float ax = d.accel.x, ay = d.accel.y;
  if (fabsf(ax) < 0.5f && fabsf(ay) < 0.5f) return current;   // quasi in piano: resta com'e'
  if (fabsf(ax) > fabsf(ay)) return (ax > 0) ? 3 : 1;          // orizzontale (capovolto / dritto)
  return (ay > 0) ? 0 : 2;                                      // verticale
}

static uint8_t wantedRot() { return S.rotMode == 0 ? imuRot(curRot) : fixedRot(S.rotMode); }

static void layoutRx();
static void applyRotation() {
  D.setRotation(curRot);
  SW = D.width(); SH = D.height();
  layoutRx();
}

static const char *rotLabel() {
  switch (S.rotMode) {
    case 1: return T("Orizz.", "Landsc.");
    case 2: return T("Orizz. 180", "Landsc. 180");
    case 3: return T("Vert.", "Portrait");
    default: return T("Auto", "Auto");
  }
}

// --- uscita audio: altoparlante / cuffie (v0.7) ---
// Il codec del Tab5 manda l'audio sia al jack cuffie sia all'amplificatore
// dell'altoparlante (NS4150B), che M5Unified tiene sempre acceso: con le
// cuffie inserite si sentiva da tutte e due. Sul Tab5 l'amplificatore si
// comanda dall'espansore I/O PI4IOE5V6408 a 0x43, uscita P1 (SPK_EN, stesso
// bit usato da M5Unified), e l'inserimento delle cuffie si legge sullo
// stesso espansore, ingresso P7 (HP_DET, documentazione M5Stack Tab5).
// In automatico: cuffie inserite -> altoparlante spento.
static const uint8_t IOX1_ADDR = 0x43, IOX_REG_OUT = 0x05, IOX_REG_IN = 0x0F;
static bool hpIn = false;          // cuffie inserite (ultima lettura)
static int8_t spkOnState = -1;     // stato attuale dell'amplificatore (-1 = sconosciuto)

static bool readHeadphones() {
  uint8_t v = M5.In_I2C.readRegister8(IOX1_ADDR, IOX_REG_IN, 400000);
  bool hp = (v & 0x80) != 0;
  return S.hpInvert ? !hp : hp;
}

static void setSpeakerAmp(bool on) {
  if (spkOnState == (int8_t)on) return;
  if (on) M5.In_I2C.bitOn(IOX1_ADDR, IOX_REG_OUT, 0b00000010, 400000);
  else M5.In_I2C.bitOff(IOX1_ADDR, IOX_REG_OUT, 0b00000010, 400000);
  spkOnState = on;
  Serial.printf("[audio] altoparlante %s (cuffie %s)\n", on ? "acceso" : "spento", hpIn ? "inserite" : "non inserite");
}

static void applyAudioOut() {
  bool spk = (S.audioOut == 1) || (S.audioOut == 0 && !hpIn);
  setSpeakerAmp(spk);
}

static const char *outLabel() {
  if (S.audioOut == 1) return T("Altoparl.", "Speaker");
  if (S.audioOut == 2) return T("Cuffie", "Phones");
  return hpIn ? T("Auto: cuffie", "Auto: phones") : T("Auto: altop.", "Auto: spkr");
}

// --- stato WiFi in cache (v0.6) ---
// Sul Tab5 il WiFi e' su un chip separato (ESP32-C6): ogni WiFi.SSID() /
// WiFi.RSSI() e' una richiesta a quel chip e, mentre e' in corso una
// ricerca reti, puo' restare in attesa a lungo. Ridisegnare l'elenco o la
// pagina WiFi ne faceva parecchie: da qui la lentezza nell'uscire dalla
// pagina WiFi. Ora si leggono al massimo ogni 3 s, e mai durante la ricerca.
static String wifiSsidC;
static int wifiRssiC = 0;
static bool wifiOkC = false;
static uint32_t wifiInfoAt = 0;
static bool scanning = false;
static void wifiInfoRefresh(bool force = false) {
  if (scanning) return;
  if (!force && wifiInfoAt && millis() - wifiInfoAt < 3000) return;
  wifiInfoAt = millis();
  wifiOkC = WiFi.status() == WL_CONNECTED;
  if (wifiOkC) { wifiSsidC = WiFi.SSID(); wifiRssiC = WiFi.RSSI(); } else { wifiSsidC = ""; wifiRssiC = 0; }
}

// ----------------------------------------------------------------------------
//  Avvio: splash + WiFi
// ----------------------------------------------------------------------------
static void splashStatus(const char *msg, uint32_t col = Col::TEXT) {
  const uint32_t bg = Col::BG;   // stesso colore di fondo dell'immagine
  if (SW > SH) {
    D.fillRect(560, 90, SW - 580, 50, bg);
    textAt(msg, 566, 115, &fonts::FreeSans12pt7b, col, bg, textdatum_t::middle_left);
  } else {   // verticale: l'immagine e' ridotta in alto, il messaggio sotto
    D.fillRect(0, 560, SW, 60, bg);
    textAt(msg, SW / 2, 590, &fonts::FreeSans12pt7b, col, bg, textdatum_t::middle_center);
  }
}

static void drawSplash() {
  D.fillScreen(Col::BG);
  if (SW > SH) D.drawJpg(kSplashJpg, kSplashJpgLen, 0, 0);
  else D.drawJpg(kSplashJpg, kSplashJpgLen, 0, 120, SW, 405, 0, 0, (float)SW / 1280.0f, 0.0f);
  // versione e data/ora di compilazione (si aggiornano da sole a ogni build)
  char ver[64]; snprintf(ver, sizeof(ver), "v%s  -  build %s %.5s", APP_VERSION, BUILD_DATE, BUILD_TIME);
  if (SW > SH) textAt(ver, SW - 20, SH - 14, &fonts::FreeSansBold12pt7b, Col::FREQ, Col::BG, textdatum_t::bottom_right);
  else textAt(ver, SW / 2, 650, &fonts::FreeSansBold12pt7b, Col::FREQ, Col::BG, textdatum_t::middle_center);
}

// Prova le reti note e visibili, dalla piu' forte. Note = quelle salvate da
// KiwiSdr (pagina WiFi) + quelle della OLR Suite, senza doppioni.
static bool wifiConnectBest() {
  if (!wifiHasAny()) return false;
  WiFi.mode(WIFI_STA);
  int n = WiFi.scanNetworks();
  String ss[2 * MAX_WIFI], pw[2 * MAX_WIFI]; int32_t rs[2 * MAX_WIFI]; int cc = 0;
  for (int src = 0; src < 2; src++) for (int s2 = 0; s2 < MAX_WIFI; s2++) {
    const WifiCred &w = src == 0 ? S.own[s2] : S.wifi[s2];
    if (!w.ssid.length()) continue;
    bool dup = false;
    for (int k = 0; k < cc; k++) if (ss[k] == w.ssid) dup = true;
    if (dup) continue;
    int32_t best = -999; bool seen = false;
    for (int i = 0; i < n; i++) if (WiFi.SSID(i) == w.ssid && WiFi.RSSI(i) > best) { best = WiFi.RSSI(i); seen = true; }
    if (seen) { ss[cc] = w.ssid; pw[cc] = w.pass; rs[cc] = best; cc++; }
  }
  WiFi.scanDelete();
  for (int i = 0; i < cc - 1; i++) for (int j = 0; j < cc - 1 - i; j++)
    if (rs[j] < rs[j + 1]) { std::swap(rs[j], rs[j + 1]); std::swap(ss[j], ss[j + 1]); std::swap(pw[j], pw[j + 1]); }
  for (int k = 0; k < cc; k++) {
    char m[80]; snprintf(m, sizeof(m), "WiFi: %s ...", ss[k].c_str());
    splashStatus(m);
    WiFi.begin(ss[k].c_str(), pw[k].c_str());
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 8000) delay(100);
    if (WiFi.status() == WL_CONNECTED) return true;
  }
  return false;
}

// ----------------------------------------------------------------------------
//  Tastiera a schermo (indirizzo ricevitore / frequenza)
// ----------------------------------------------------------------------------
static bool kpNumeric = false;
static char kpBuf[64] = "";
static char kpTitle[64] = "";
static void (*kpDone)(const char *) = nullptr;

static const char *KP_ROWS_FULL[] = { "1234567890", "qwertyuiop", "asdfghjkl.", "zxcvbnm:-_" };
static const char *KP_ROWS_SHIFT[] = { "1234567890", "QWERTYUIOP", "ASDFGHJKL.", "ZXCVBNM:-_" };
static const char *KP_ROWS_SYM[]  = { "!@#$%^&*()", "-_=+[]{};:", "'\"\\|,.<>/?", "~`" };
static uint8_t kpLayer = 0;   // 0 minuscole, 1 maiuscole, 2 simboli
static const char *KP_ROWS_NUM[]  = { "789", "456", "123", ".0" };

static void drawKeypadText() {
  D.fillRect(40, 110, SW - 80, 70, Col::PANEL);
  D.drawRect(40, 110, SW - 80, 70, Col::BORDER);
  char t[72]; snprintf(t, sizeof(t), "%s_", kpBuf);
  textAt(t, 60, 145, &fonts::FreeMonoBold18pt7b, Col::FREQ, Col::PANEL, textdatum_t::middle_left);
}

static void drawKeypad() {
  applyRotation();
  D.fillScreen(Col::BG);
  btnReset();
  textAt(kpTitle, 40, 40, &fonts::FreeSansBold18pt7b, Col::ACCENT2, Col::BG, textdatum_t::middle_left);
  drawKeypadText();
  int top = 200;
  if (kpNumeric) {
    int kw = 150, kh = 100, gap = 12, x0 = (SW - (3 * kw + 2 * gap)) / 2 - 150;
    if (SH > SW) x0 = 20;   // verticale: tasti a sinistra, comandi a destra
    for (int r = 0; r < 4; r++) {
      const char *row = KP_ROWS_NUM[r];
      for (int c = 0; row[c]; c++) {
        char l[2] = { row[c], 0 };
        button(B_KEY0 + row[c], x0 + c * (kw + gap), top + r * (kh + gap), kw, kh, l, false, &fonts::FreeSansBold24pt7b);
      }
    }
    int xr = x0 + 3 * (kw + gap) + (SH > SW ? 10 : 40);
    int wr = (SH > SW) ? SW - 20 - xr : 260;
    button(B_KEY0 + 8,   xr, top,                   wr, kh, T("Cancella", "Delete"));
    button(B_KEY0 + 27,  xr, top + (kh + gap),      wr, kh, T("Annulla", "Cancel"));
    button(B_KEY0 + 13,  xr, top + 2 * (kh + gap),  wr, kh * 2 + gap, "OK  (kHz)", true, &fonts::FreeSansBold18pt7b);
  } else {
    int gap = 8, kw = (SW - 40 - 9 * gap) / 10, kh = (SH > SW) ? 100 : 88;
    if (kw > 112) kw = 112;
    const char **rows = kpLayer == 1 ? KP_ROWS_SHIFT : (kpLayer == 2 ? KP_ROWS_SYM : KP_ROWS_FULL);
    for (int r = 0; r < 4; r++) {
      const char *row = rows[r];
      int n = strlen(row);
      int x0 = (SW - (n * kw + (n - 1) * gap)) / 2;
      for (int c = 0; c < n; c++) {
        char l[2] = { row[c], 0 };
        button(B_KEY0 + row[c], x0 + c * (kw + gap), top + r * (kh + gap), kw, kh, l, false, &fonts::FreeSansBold18pt7b);
      }
    }
    int y = top + 4 * (kh + gap) + 6, x = 20, h = 80;
    if (SH > SW) {   // verticale: due righe di comandi
      int w3 = (SW - 40 - 2 * 10) / 3;
      button(B_KEY0 + 1,  x, y, w3, h, T("Maiusc", "Shift"), kpLayer == 1);
      button(B_KEY0 + 2,  x + w3 + 10, y, w3, h, "?123", kpLayer == 2);
      button(B_KEY0 + 32, x + 2 * (w3 + 10), y, w3, h, T("Spazio", "Space"));
      y += h + 10;
      button(B_KEY0 + 8,  x, y, w3, h, T("Cancella", "Delete"));
      button(B_KEY0 + 27, x + w3 + 10, y, w3, h, T("Annulla", "Cancel"));
      button(B_KEY0 + 13, x + 2 * (w3 + 10), y, w3, h, "OK", true, &fonts::FreeSansBold18pt7b);
    } else {
      button(B_KEY0 + 1,  x, y, 170, h, T("Maiusc", "Shift"), kpLayer == 1);  x += 180;
      button(B_KEY0 + 2,  x, y, 170, h, "?123", kpLayer == 2);    x += 180;
      button(B_KEY0 + 32, x, y, 280, h, T("Spazio", "Space"));    x += 290;
      button(B_KEY0 + 8,  x, y, 190, h, T("Cancella", "Delete")); x += 200;
      button(B_KEY0 + 27, x, y, 190, h, T("Annulla", "Cancel"));  x += 200;
      button(B_KEY0 + 13, x, y, SW - 20 - x, h, "OK", true, &fonts::FreeSansBold18pt7b);
    }
  }
}

static void openKeypad(bool numeric, const char *title, const char *initial, void (*done)(const char *)) {
  kpNumeric = numeric;
  kpLayer = 0;
  strlcpy(kpTitle, title, sizeof(kpTitle));
  strlcpy(kpBuf, initial, sizeof(kpBuf));
  kpDone = done;
  keypadReturn = screen;
  screen = SCR_KEYPAD;
  drawKeypad();
}

static void drawList();
static void drawRx();
static void drawWifi();
static void openWifi();
static void redrawScreen() {
  if (screen == SCR_RX) drawRx();
  else if (screen == SCR_WIFI) drawWifi();
  else drawList();
}

static void keypadTouch(int id) {
  if (id < B_KEY0) return;
  int k = id - B_KEY0;
  size_t n = strlen(kpBuf);
  if (k == 8) { if (n) kpBuf[n - 1] = 0; }
  else if (k == 27) { screen = keypadReturn; redrawScreen(); return; }
  else if (k == 1) { kpLayer = (kpLayer == 1) ? 0 : 1; drawKeypad(); return; }
  else if (k == 2) { kpLayer = (kpLayer == 2) ? 0 : 2; drawKeypad(); return; }
  else if (k == 13) { screen = keypadReturn; if (kpDone) kpDone(kpBuf); return; }
  else if (n < sizeof(kpBuf) - 1) { kpBuf[n] = (char)k; kpBuf[n + 1] = 0; }
  drawKeypadText();
}

// ----------------------------------------------------------------------------
//  Sintonia
// ----------------------------------------------------------------------------
static int findBand(float khz) {
  for (int b = 0; b < N_BANDS; b++) if (khz >= BANDS[b].lowKhz && khz <= BANDS[b].highKhz) return b;
  return -1;
}

static int currentBw() {
  if (mode == M_CW) return BW_CW[S.bwCw];
  if (mode == M_AM) return BW_AM[S.bwAm];
  return BW_SSB[S.bwSsb];
}

static void markDirty() { settingsDirty = true; settingsDirtyAt = millis(); }

static void drawFreq();
static void drawModeRow();
static void drawBandRow();
static void drawCwPanel(bool full);

static void applyTuning() {
  kiwiSetTuning(freqKhz, mode, currentBw());
  kiwiCwDecodeOn = S.cwDecoder;
}

// cambia frequenza; aggiorna banda, modo automatico e memoria di banda
static void setFreq(float khz, bool fromBandKey = false) {
  if (khz < 10) khz = 10;
  if (khz > 30000) khz = 30000;
  freqKhz = khz;
  int b = findBand(khz);
  bool bandChanged = (b != curBand);
  bool modeChanged = false;
  if (b >= 0) {
    curBand = b;
    S.band = b;
    if (S.autoMode && !fromBandKey) {
      uint8_t m = autoModeFor(b, khz);
      if (m != mode) { mode = m; modeChanged = true; }
    }
    S.bandFreq[b] = khz;
    S.bandMode[b] = mode;
  } else curBand = -1;
  applyTuning();
  markDirty();
  if (screen == SCR_RX) {
    drawFreq();
    specForce = true;
    if (bandChanged) drawBandRow();
    if (modeChanged) { drawModeRow(); drawCwPanel(true); kiwiCwReset = true; }
  }
}

static void tuneSteps(int nSteps) {
  int step = TUNE_STEPS[S.stepIdx];
  long hz = lroundf(freqKhz * 1000.0f);
  hz = (hz / step) * step + (long)nSteps * step;   // si allinea al passo
  setFreq(hz / 1000.0f);
}

static void selectBand(int b) {
  if (curBand >= 0) { S.bandFreq[curBand] = freqKhz; S.bandMode[curBand] = mode; }
  mode = S.bandMode[b];
  if (S.autoMode) mode = autoModeFor(b, S.bandFreq[b]);
  curBand = b;
  setFreq(S.bandFreq[b], true);
  drawBandRow(); drawModeRow(); drawCwPanel(true);
  kiwiCwReset = true;
}

static void freqEntered(const char *s) {
  float f = atof(s);
  if (f > 0 && f < 30000) setFreq(f);
  drawRx();
}

// ----------------------------------------------------------------------------
//  Schermata RICEZIONE
// ----------------------------------------------------------------------------
// Geometria: calcolata da layoutRx() per orizzontale (1280x720) o
// verticale (720x1280) - v0.5.
static const int TOP_H = 64;
static const int SP_SCALE_H = 18;                // riga della scala (frequenze)
static const int SP_W_MAX = 1240;
static int SP_X = 20, SP_Y = 70, SP_W = 1130, SP_H = 200;   // spettro + waterfall
static int SP_SPEC_H = 80;                       // altezza del grafico dello spettro
static int SP_WF_H = 102;                        // righe di waterfall
static int FQ_X = 280, FQ_Y = 278, FQ_W = 720, FQ_H = 110;   // frequenza (sprite)
static int ARW_Y = 278, ARW_H = 110;             // frecce di sintonia
static int SM_Y = 396, SM_H = 40;                // S-meter
static int BAND_Y = 444, BAND_H = 62, BAND_ROWS = 1;
static int MODE_Y = 514, MODE_H = 62, MODE2_Y = -1;   // MODE2_Y >= 0: seconda riga (verticale)
static int CW_Y = 584;
static bool portrait = false;

static void layoutRx() {
  portrait = SH > SW;
  if (!portrait) {
    SP_X = 20; SP_Y = 70; SP_W = 1130; SP_H = 200; SP_SPEC_H = 80;
    FQ_X = 280; FQ_Y = 278; FQ_W = 720; FQ_H = 110; ARW_Y = FQ_Y; ARW_H = FQ_H;
    SM_Y = 396; SM_H = 40;
    BAND_Y = 444; BAND_H = 62; BAND_ROWS = 1;
    MODE_Y = 514; MODE_H = 62; MODE2_Y = -1;
    CW_Y = 584;
  } else {
    SP_X = 20; SP_Y = 70; SP_W = SW - 150; SP_H = 320; SP_SPEC_H = 110;
    FQ_X = 20; FQ_Y = 400; FQ_W = SW - 40; FQ_H = 110;
    ARW_Y = 518; ARW_H = 80;
    SM_Y = 606; SM_H = 40;
    BAND_Y = 654; BAND_H = 62; BAND_ROWS = 2;
    MODE_Y = 794; MODE_H = 62; MODE2_Y = 864;
    CW_Y = 938;
  }
  SP_WF_H = SP_H - SP_SPEC_H - SP_SCALE_H;
}

static M5Canvas freqSpr(&M5.Display);
static bool freqSprOk = false;

static void drawTopBar() {
  D.fillRect(0, 0, SW, TOP_H, Col::PANEL);
  D.drawFastHLine(0, TOP_H - 1, SW, Col::BORDER);
  String nm = rxName;
  D.setFont(&fonts::FreeSansBold12pt7b);
  while (nm.length() > 3 && D.textWidth(nm) > SW - 590) nm.remove(nm.length() - 1);
  textAt(nm.c_str(), 20, 18, &fonts::FreeSansBold12pt7b, Col::ACCENT, Col::PANEL, textdatum_t::middle_left);
  button(B_OUT,  SW - 560, 8, 200, TOP_H - 16, outLabel(), S.audioOut != 0, &fonts::FreeSansBold12pt7b, hpIn ? Col::OK : Col::TEXT);
  button(B_ROT,  SW - 350, 8, 160, TOP_H - 16, rotLabel());
  button(B_BACK, SW - 180, 8, 160, TOP_H - 16, T("Ricevitori", "Receivers"), false, &fonts::FreeSansBold12pt7b, Col::ACCENT2);
}

static void drawStatusLine() {
  // seconda riga della barra in alto: stato connessione + WiFi
  char st[120];
  uint32_t col = Col::DIM;
  uint8_t ks = kiwiState;
  wifiInfoRefresh();
  if (ks == KS_RECEIVING && kiwiAudioFlowing) { snprintf(st, sizeof(st), T("In ricezione  -  WiFi %d dBm", "Receiving  -  WiFi %d dBm"), wifiRssiC); col = Col::OK; }
  else if (kiwiStatusMsg[0]) { snprintf(st, sizeof(st), "%s", kiwiStatusMsg); col = Col::WARN; }
  else if (ks == KS_CONNECTING || ks == KS_RECEIVING) { snprintf(st, sizeof(st), T("Connessione a %s...", "Connecting to %s..."), S.lastHost.c_str()); col = Col::WARN; }
  else snprintf(st, sizeof(st), "%s", T("Non connesso", "Not connected"));
  D.fillRect(20, 34, SW - 590, 28, Col::PANEL);
  D.setFont(&fonts::FreeSans9pt7b);
  { int l = strlen(st); while (l > 3 && D.textWidth(st) > SW - 600) st[--l] = 0; }
  textAt(st, 20, 48, &fonts::FreeSans9pt7b, col, Col::PANEL, textdatum_t::middle_left);
}

static void drawFreq() {
  char mhz[24];
  long hz10 = lroundf(freqKhz * 100.0f);   // in decine di Hz
  long mh = hz10 / 100000, kh = (hz10 / 100) % 1000, d = hz10 % 100;
  snprintf(mhz, sizeof(mhz), "%ld.%03ld.%02ld", mh, kh, d);
  char info[48];
  int bw = currentBw();
  if (bw >= 1000) snprintf(info, sizeof(info), "%s  %.1f kHz", MODE_LABEL[mode], bw / 1000.0f);
  else snprintf(info, sizeof(info), "%s  %d Hz", MODE_LABEL[mode], bw);

  lgfx::LovyanGFX *g = freqSprOk ? (lgfx::LovyanGFX *)&freqSpr : (lgfx::LovyanGFX *)&D;
  int ox = freqSprOk ? 0 : FQ_X, oy = freqSprOk ? 0 : FQ_Y;
  g->fillRect(ox, oy, FQ_W, FQ_H, Col::BG);
  g->drawRoundRect(ox, oy, FQ_W, FQ_H, 14, Col::BORDER);
  g->setFont(&fonts::Font7);
  g->setTextSize(1.4f);
  g->setTextDatum(textdatum_t::middle_center);
  g->setTextColor(Col::FREQ, Col::BG);
  g->drawString(mhz, ox + FQ_W / 2, oy + 42);
  g->setFont(&fonts::FreeSansBold12pt7b);
  g->setTextSize(1);
  g->setTextDatum(textdatum_t::bottom_left);
  g->setTextColor(Col::ACCENT, Col::BG);
  g->drawString(info, ox + 16, oy + FQ_H - 8);
  g->setTextDatum(textdatum_t::bottom_right);
  g->setTextColor(Col::DIM, Col::BG);
  g->drawString(curBand >= 0 ? (String(BANDS[curBand].label) + " m").c_str() : T("fuori banda", "out of band"), ox + FQ_W - 16, oy + FQ_H - 8);
  if (freqSprOk) freqSpr.pushSprite(FQ_X, FQ_Y);
}

static void drawStepButton() {
  char s[32];
  int st = TUNE_STEPS[S.stepIdx];
  if (st >= 1000) snprintf(s, sizeof(s), T("Passo %d kHz", "Step %d kHz"), st / 1000); else snprintf(s, sizeof(s), T("Passo %d Hz", "Step %d Hz"), st);
  button(B_STEP, SW - 300, SM_Y, 280, SM_H, s);
}

static float smDisp = -127;
static void drawSmeter(bool full) {
  int x = 20, w = SW - 340, y = SM_Y, h = SM_H;
  if (full) {
    D.fillRect(x, y, w, h, Col::BG);
    D.drawRoundRect(x, y, w, h, 8, Col::BORDER);
  }
  float dbm = kiwiRssiDbm;
  if (kiwiState != KS_RECEIVING || !kiwiAudioFlowing) dbm = -127;
  // salita veloce, discesa lenta (come uno strumento ad ago)
  smDisp = (dbm > smDisp) ? dbm : smDisp + (dbm - smDisp) * 0.25f;
  int barX = x + 160, barW = w - 180, barY = y + 12, barH = h - 24;
  float frac = (smDisp + 127.0f) / (127.0f - 33.0f);   // S0 .. S9+40
  if (frac < 0) frac = 0;
  if (frac > 1) frac = 1;
  int fill = (int)(barW * frac);
  int s9 = (int)(barW * (54.0f / 94.0f));
  D.fillRect(barX, barY, fill < s9 ? fill : s9, barH, Col::OK);
  if (fill > s9) D.fillRect(barX + s9, barY, fill - s9, barH, Col::ERR);
  D.fillRect(barX + fill, barY, barW - fill, barH, Col::PANEL2);
  char t[24]; rssiToS(smDisp, t, sizeof(t));
  D.fillRect(x + 8, y + 4, 148, h - 8, Col::BG);
  textAt(t, x + 16, y + h / 2, &fonts::FreeSansBold18pt7b, Col::TEXT, Col::BG, textdatum_t::middle_left);
}

static void drawBandRow() {
  int perRow = (N_BANDS + BAND_ROWS - 1) / BAND_ROWS;
  int gap = 8, w = (SW - 40 - (perRow - 1) * gap) / perRow;
  for (int b = 0; b < N_BANDS; b++) {
    int r = b / perRow, c = b % perRow;
    button(B_BAND0 + b, 20 + c * (w + gap), BAND_Y + r * (BAND_H + 8), w, BAND_H, BANDS[b].label, b == curBand, &fonts::FreeSansBold18pt7b);
  }
}

static void drawModeRow() {
  int gap = 10;
  int x = 20, w = portrait ? (SW - 40 - 3 * gap) / 4 : 120;
  for (int m = 0; m < M_COUNT; m++) {
    button(B_MODE0 + m, x, MODE_Y, w, MODE_H, MODE_LABEL[m], m == mode, &fonts::FreeSansBold18pt7b);
    x += w + gap;
  }
  int y2 = MODE_Y;
  if (portrait) { x = 20; y2 = MODE2_Y; }
  int wAuto = portrait ? 120 : 130, wFil = portrait ? 190 : 200, wV = portrait ? 90 : 100, wVal = portrait ? 110 : 150;
  button(B_AUTO, x, y2, wAuto, MODE_H, "AUTO", S.autoMode, &fonts::FreeSansBold12pt7b, S.autoMode ? Col::OK : Col::DIM);
  x += wAuto + gap;
  char f[24];
  int bw = currentBw();
  if (bw >= 1000) snprintf(f, sizeof(f), T("Filtro %.1fk", "Filter %.1fk"), bw / 1000.0f); else snprintf(f, sizeof(f), T("Filtro %d", "Filter %d"), bw);
  button(B_FILTER, x, y2, wFil, MODE_H, f);
  // volume, allineato a destra
  int vx = SW - 20 - wV - wVal - wV - 2 * gap;
  button(B_VOL_DN, vx, y2, wV, MODE_H, "Vol -");
  char v[16]; snprintf(v, sizeof(v), "%d%%", S.volume * 100 / 255);
  D.fillRect(vx + wV + gap, y2, wVal, MODE_H, Col::BG);
  textAt(v, vx + wV + gap + wVal / 2, y2 + MODE_H / 2, &fonts::FreeSansBold18pt7b, Col::TEXT, Col::BG, textdatum_t::middle_center);
  button(B_VOL_UP, vx + wV + gap + wVal + gap, y2, wV, MODE_H, "Vol +");
}

// --- pannello decoder CW (v0.5: righe variabili ed evidenza come CW Assist) ---
#define CW_MAXLINES 12
#define CW_MAXCOLS 90
static char cwLines[CW_MAXLINES][CW_MAXCOLS + 1];   // l'ultima e' la riga in corso
static int cwCol = 0;
static int cwVis = 2, cwCols = 84;                   // righe visibili e caratteri per riga
static const int CW_LINE_H = 30;
static int cwTxtY() { return CW_Y + 56; }

static void cwClear() { memset(cwLines, 0, sizeof(cwLines)); cwCol = 0; }

static void cwLayout() {
  int avail = SH - 10 - cwTxtY() - 8;
  cwVis = avail / CW_LINE_H;
  if (cwVis < 1) cwVis = 1;
  if (cwVis > CW_MAXLINES) cwVis = CW_MAXLINES;
  D.setFont(&fonts::FreeMonoBold12pt7b); D.setTextSize(1);
  int cw = D.textWidth("M"); if (cw <= 0) cw = 14;
  int cols = (SW - 70) / cw;
  if (cols > CW_MAXCOLS) cols = CW_MAXCOLS;
  if (cols != cwCols) { cwCols = cols; cwClear(); }
}

// --- riconoscimento parole (PORTATO da cw_smart.h di CW Assist, OLR Suite Tab5) ---
static bool cwIsLocator(const char *w, int n) {
  if (n != 4 && n != 6) return false;
  if (w[0] < 'A' || w[0] > 'R' || w[1] < 'A' || w[1] > 'R' || !isdigit((unsigned char)w[2]) || !isdigit((unsigned char)w[3])) return false;
  if (n == 6 && (w[4] < 'A' || w[4] > 'X' || w[5] < 'A' || w[5] > 'X')) return false;
  return true;
}
static bool cwIsCallsign(const char *w, int n) {
  if (n < 3 || n > 12 || cwIsLocator(w, n)) return false;
  // con "/" si guarda la parte piu' lunga (es. IU1OLR/P, EA8/IU1OLR)
  int bs = 0, bl = 0, st = 0;
  for (int i = 0; i <= n; i++) if (i == n || w[i] == '/') { if (i - st > bl) { bl = i - st; bs = st; } st = i + 1; }
  const char *b = w + bs; int len = bl;
  if (len < 3 || len > 8) return false;
  int ld = -1, digits = 0;
  for (int i = 0; i < len; i++) {
    if (!isalnum((unsigned char)b[i])) return false;
    if (isdigit((unsigned char)b[i])) { ld = i; digits++; }
  }
  if (ld < 1 || digits > 2) return false;
  int suf = len - ld - 1;
  if (suf < 1 || suf > 4) return false;
  for (int i = ld + 1; i < len; i++) if (!isalpha((unsigned char)b[i])) return false;
  int letters = 0;
  for (int i = 0; i < ld; i++) if (isalpha((unsigned char)b[i])) letters++;
  return letters > 0 && ld <= 3;
}
static bool cwIsRst(const char *w, int n) {
  if (n != 3 || w[0] < '1' || w[0] > '5') return false;
  for (int i = 1; i < 3; i++) if (!isdigit((unsigned char)w[i]) && w[i] != 'N') return false;
  return true;
}
static bool cwWordIs(const char *w, int n, const char *const *list) {
  for (int i = 0; list[i]; i++) if ((int)strlen(list[i]) == n && !strncmp(w, list[i], n)) return true;
  return false;
}
static const char *const CW_KEYWORDS[] = { "CQ", "DE", "K", "KN", "BK", "TU", "73", "88", "QRZ", "QRL", "QSL", "QRS", "QRQ", "AGN",
                                            "PSE", "TNX", "FB", "R", "RR", "SK", "AR", "UR", "ES", "POTA", "SOTA", "TEST", "DX", "GM", "GA", "GE", "HI", nullptr };
static const char *const CW_INFO[] = { "NAME", "NM", "OP", "QTH", "RIG", "ANT", "WX", "PWR", "TEMP", "AGE", nullptr };

static uint32_t cwWordColor(const char *w, int n, bool afterInfo) {
  if (w[0] == '<') return Col::WARN;                                     // prosegni <AR> <SK> <KN> <BT>
  if (S.callsign.length() && n >= (int)S.callsign.length() && strstr(String(w).substring(0, n).c_str(), S.callsign.c_str()))
    return Col::ACCENT2;                                                 // il mio nominativo
  if (cwIsRst(w, n)) return Col::OK;                                     // rapporto RST
  if (cwWordIs(w, n, CW_INFO)) return (uint32_t)0xC58BFF;                // NAME / QTH / OP ...
  if (afterInfo) return (uint32_t)0xE0C3FF;                              // ... e la parola che segue
  if (cwWordIs(w, n, CW_KEYWORDS)) return Col::WARN;                     // CQ DE K TU 73 ...
  if (cwIsCallsign(w, n)) return Col::ACCENT;                            // nominativi
  for (int i = 0; i < n; i++) if (w[i] == '*' || w[i] == '#') return Col::DIM;   // caratteri non riconosciuti
  return Col::TEXT;
}

static void drawCwLine(int vi) {   // vi = riga visibile 0..cwVis-1
  int li = CW_MAXLINES - cwVis + vi;
  int y = cwTxtY() + vi * CW_LINE_H;
  D.fillRect(30, y, SW - 60, CW_LINE_H, Col::PANEL);
  const char *line = cwLines[li];
  D.setFont(&fonts::FreeMonoBold12pt7b); D.setTextSize(1); D.setTextDatum(textdatum_t::top_left);
  int cw = D.textWidth("M"); if (cw <= 0) cw = 14;
  bool old = vi < cwVis - 1;
  bool afterInfo = false;
  int i = 0, len = strlen(line);
  while (i < len) {
    if (line[i] == ' ') { i++; continue; }
    int j = i; while (j < len && line[j] != ' ') j++;
    uint32_t col = cwWordColor(line + i, j - i, afterInfo);
    afterInfo = cwWordIs(line + i, j - i, CW_INFO);
    char word[CW_MAXCOLS + 1]; memcpy(word, line + i, j - i); word[j - i] = 0;
    if (old && col == Col::TEXT) col = Col::DIM;   // le righe vecchie un po' piu' spente
    D.setTextColor(col, Col::PANEL);
    D.drawString(word, 34 + i * cw, y + 2);
    i = j;
  }
}

static void drawCwHeader() {
  int wHdr = SW - 540;
  D.fillRect(30, CW_Y + 8, wHdr, 44, Col::PANEL);
  if (mode != M_CW) {
    textAt(portrait ? T("Decoder: modo CW", "Decoder: CW mode") : T("Decoder CW: si attiva in modo CW", "CW decoder: switch to CW mode"),
           34, CW_Y + 30, &fonts::FreeSans12pt7b, Col::DIM, Col::PANEL, textdatum_t::middle_left);
    return;
  }
  if (!S.cwDecoder) {
    textAt(T("Decoder CW spento", "CW decoder off"), 34, CW_Y + 30, &fonts::FreeSans12pt7b, Col::DIM, Col::PANEL, textdatum_t::middle_left);
    return;
  }
  char h[96];
  if (portrait) snprintf(h, sizeof(h), "%2.0f WPM  %3.0f Hz", (float)kiwiCwWpm, (float)kiwiCwTone);
  else snprintf(h, sizeof(h), T("CW  %2.0f WPM   tono %3.0f Hz   SNR %2.0f dB", "CW  %2.0f WPM   tone %3.0f Hz   SNR %2.0f dB"), (float)kiwiCwWpm, (float)kiwiCwTone, (float)kiwiCwSnr);
  D.fillCircle(46, CW_Y + 30, 10, kiwiCwKey ? Col::OK : Col::PANEL2);
  textAt(h, 70, CW_Y + 30, &fonts::FreeSans12pt7b, Col::ACCENT, Col::PANEL, textdatum_t::middle_left);
}

static void drawCwPanel(bool full) {
  if (full) {
    D.fillRoundRect(20, CW_Y, SW - 40, SH - CW_Y - 10, 12, Col::PANEL);
    D.drawRoundRect(20, CW_Y, SW - 40, SH - CW_Y - 10, 12, Col::BORDER);
    button(B_CWDEC, SW - 340, CW_Y + 8, 170, 44, S.cwDecoder ? "Decoder ON" : "Decoder OFF", S.cwDecoder,
           &fonts::FreeSansBold12pt7b, S.cwDecoder ? Col::OK : Col::DIM);
    button(B_CWCLR, SW - 160, CW_Y + 8, 130, 44, T("Pulisci", "Clear"));
    char pb[24];
    if (cwPitchAuto()) snprintf(pb, sizeof(pb), T("Nota Auto", "Pitch Auto"));
    else snprintf(pb, sizeof(pb), T("Nota %d", "Pitch %d"), CW_PITCH);
    button(B_PITCH, SW - 500, CW_Y + 8, 150, 44, pb, false, &fonts::FreeSansBold12pt7b, mode == M_CW ? Col::TEXT : Col::DIM);
    for (int i = 0; i < cwVis; i++) drawCwLine(i);
  }
  drawCwHeader();
}

static void cwNewLine();

// --- separazione delle parole attaccate (v0.7) ---
// Il decoder a volte non sente la pausa tra due parole e le scrive unite,
// es. "DEF5ROXF5ROX". Quando una parola e' finita, si prova a dividerla in
// pezzi tutti riconosciuti (parole chiave CQ/DE/TU..., nominativi, RST): se
// ci si riesce con un punteggio migliore della parola intera, si mostra
// divisa -> "DE F5ROX F5ROX". Regole prudenti, per non spezzare nomi e
// parole normali:
//  - ogni pezzo deve essere riconosciuto, nessun avanzo;
//  - serve almeno un nominativo, oppure la stessa parola chiave ripetuta (CQCQ);
//  - "K" da sola solo in fondo e "R" da sola solo all'inizio, con punteggio
//    basso (un nominativo che finisce per K, es. IK2ABK, resta intero).
static const char *const CW_SEG_WORDS[] = { "CQ", "DE", "TU", "73", "88", "QRZ", "QRL", "QSL", "QRS", "QRQ", "AGN", "PSE", "TNX",
                                            "FB", "RR", "UR", "ES", "POTA", "SOTA", "TEST", "DX", "GM", "GA", "GE", "HI", "BK", "KN",
                                            "SK", "NAME", "OP", "QTH", "RIG", "ANT", "WX", "PWR", "RST", "5NN", "599", "TNX", nullptr };
enum { SEG_NONE = 0, SEG_KEY, SEG_CALL, SEG_RST, SEG_K, SEG_R };

static int cwSegPieceScore(const char *w, int n, bool first, bool last, uint8_t *kind) {
  if (n == 1 && w[0] == 'K' && last && !first) { *kind = SEG_K; return 1; }
  if (n == 1 && w[0] == 'R' && first && !last) { *kind = SEG_R; return 1; }
  if (n >= 2 && cwWordIs(w, n, CW_SEG_WORDS)) { *kind = SEG_KEY; return 2 * n; }
  if (cwIsRst(w, n)) { *kind = SEG_RST; return 5; }
  if (n >= 4 && cwIsCallsign(w, n)) { *kind = SEG_CALL; return 10; }
  *kind = SEG_NONE;
  return -1000;
}

// Ritorna true e scrive in out la versione divisa (pezzi separati da spazio).
// Programmazione dinamica sulle coppie (fine, inizio dell'ultimo pezzo), cosi'
// si puo' premiare la ripetizione: "F5ROXF5ROX" diventa "F5ROX F5ROX" e non
// "F5RO XF5ROX" (anche XF5ROX ha la forma di un nominativo).
static bool cwSegment(const char *w, int n, char *out, size_t outSz) {
  if (n < 4 || n > 30) return false;
  for (int i = 0; i < n; i++) if (!isalnum((unsigned char)w[i]) && w[i] != '/') return false;
  const int NEG = -100000;
  static int best[31][31];          // best[i][j]: miglior punteggio fino a i, ultimo pezzo [j,i)
  static signed char prevStart[31][31];
  static uint8_t kindOf[31][31];
  for (int i = 0; i <= n; i++) for (int j = 0; j <= n; j++) { best[i][j] = NEG; prevStart[i][j] = -1; kindOf[i][j] = SEG_NONE; }
  for (int i = 1; i <= n; i++) {
    for (int j = 0; j < i; j++) {
      uint8_t k;
      int sc = cwSegPieceScore(w + j, i - j, j == 0, i == n, &k);
      if (sc < 0) continue;
      if (j == 0) { best[i][0] = sc - 1; kindOf[i][0] = k; continue; }
      for (int p = 0; p < j; p++) {   // pezzo precedente [p,j)
        if (best[j][p] == NEG) continue;
        int v = best[j][p] + sc - 1;
        if (j - p == i - j && !strncmp(w + p, w + j, i - j) && (k == SEG_CALL || k == SEG_KEY || k == SEG_RST)) v += 8;   // ripetizione
        if (v > best[i][j]) { best[i][j] = v; prevStart[i][j] = p; kindOf[i][j] = k; }
      }
    }
  }
  int bj = -1, bv = NEG;
  for (int j = 1; j < n; j++) if (best[n][j] > bv) { bv = best[n][j]; bj = j; }   // almeno due pezzi
  if (bj < 0) return false;
  // ricostruzione dei pezzi (dall'ultimo al primo)
  int st[31], en[31], kd[31], np = 0;
  for (int i = n, j = bj; i > 0;) {
    st[np] = j; en[np] = i; kd[np] = kindOf[i][j]; np++;
    if (j == 0) break;
    int p = prevStart[i][j];
    i = j; j = p;
  }
  bool hasCall = false, repeat = false, allKeys = true;
  for (int q = 0; q < np; q++) {
    if (kd[q] == SEG_CALL) hasCall = true;
    if (kd[q] != SEG_KEY && kd[q] != SEG_RST) allKeys = false;
    if (q + 1 < np && en[q] - st[q] == en[q + 1] - st[q + 1] && !strncmp(w + st[q], w + st[q + 1], en[q] - st[q])) repeat = true;
  }
  if (!hasCall && !repeat && !allKeys) return false;
  // se la parola intera ha gia' la forma di un nominativo (es. IK2ABK) la si
  // divide solo se comincia con una parola chiave (DEF5ROX) o c'e' una ripetizione
  uint8_t kw;
  int whole = cwSegPieceScore(w, n, true, true, &kw);
  if (whole > 0) {
    bool startsKey = (kd[np - 1] == SEG_KEY);
    if (!startsKey && !repeat) return false;
    if (whole - 1 >= bv) return false;
  }
  size_t o = 0;
  for (int q = np - 1; q >= 0; q--) {
    if (o && o < outSz - 1) out[o++] = ' ';
    for (int k = st[q]; k < en[q] && o < outSz - 1; k++) out[o++] = w[k];
  }
  out[o] = 0;
  return true;
}

// Controlla l'ultima parola della riga in corso appena finisce (spazio/a capo)
static bool cwFixLastWord(char *cur) {
  int end = cwCol;
  while (end > 0 && cur[end - 1] == ' ') end--;
  int st = end;
  while (st > 0 && cur[st - 1] != ' ') st--;
  if (end - st < 4) return false;
  char fixed[64];
  if (!cwSegment(cur + st, end - st, fixed, sizeof(fixed))) return false;
  int fl = strlen(fixed);
  if (st + fl > cwCols) {   // non ci sta nella riga: la parola corretta va a capo
    cur[st] = 0;
    while (st > 0 && cur[st - 1] == ' ') cur[--st] = 0;
    cwNewLine();
    strlcpy(cwLines[CW_MAXLINES - 1], fixed, CW_MAXCOLS + 1);
    cwCol = strlen(cwLines[CW_MAXLINES - 1]);
    return true;   // c'e' stato un a capo
  }
  memcpy(cur + st, fixed, fl);
  cwCol = st + fl;
  cur[cwCol] = 0;
  return false;
}

static void cwNewLine() {
  for (int l = 0; l < CW_MAXLINES - 1; l++) memcpy(cwLines[l], cwLines[l + 1], CW_MAXCOLS + 1);
  memset(cwLines[CW_MAXLINES - 1], 0, CW_MAXCOLS + 1);
  cwCol = 0;
}

// Aggiunge testo decodificato; a capo sulle parole (un nominativo non viene
// spezzato a meta' tra due righe).
static void cwAppend(const char *s, int n) {
  bool scrolled = false;
  char *cur = cwLines[CW_MAXLINES - 1];
  for (int i = 0; i < n; i++) {
    char c = s[i];
    if ((c == ' ' || c == '\n') && cwCol > 0 && cwFixLastWord(cur)) scrolled = true;
    if (c == '\n') { cwNewLine(); scrolled = true; continue; }
    if (cwCol == 0 && c == ' ') continue;
    if (cwCol >= cwCols) {
      int sp = -1;
      for (int k = cwCol - 1; k > 0; k--) if (cur[k] == ' ') { sp = k; break; }
      char tail[CW_MAXCOLS + 1] = "";
      if (sp > 0 && c != ' ') { strlcpy(tail, cur + sp + 1, sizeof(tail)); cur[sp] = 0; }
      cwNewLine(); scrolled = true;
      strlcpy(cur, tail, CW_MAXCOLS + 1); cwCol = strlen(cur);
      if (c == ' ') continue;
    }
    cur[cwCol++] = c; cur[cwCol] = 0;
  }
  if (screen != SCR_RX) return;
  if (scrolled) for (int l = 0; l < cwVis; l++) drawCwLine(l);
  else { drawCwLine(cwVis - 1); if (cwVis > 1) drawCwLine(cwVis - 2); }
}

// --- spettro -------------------------------------------------------------------
static M5Canvas specSpr(&M5.Display);
static bool specSprOk = false;
static float specAvg[SP_W_MAX];
static uint32_t specSeqDrawn = 0;
static const float SP_DB_MIN = -125.0f, SP_DB_MAX = -35.0f;

static int passbandCenterHz() {
  int bw = currentBw();
  if (mode == M_LSB) return -(SSB_LOW_CUT + bw / 2);
  if (mode == M_USB) return SSB_LOW_CUT + bw / 2;
  if (mode == M_CW) return 0;   // v0.6: in CW la frequenza mostrata e' quella del segnale
  return 0;
}

// Tavolozza del waterfall: nero -> blu -> azzurro -> giallo -> rosso -> bianco
static uint16_t wfLut[256];
static void wfInitLut() {
  struct { int v; uint8_t r, g, b; } st[] = { {0, 0, 0, 0}, {60, 0, 0, 90}, {110, 0, 90, 200}, {150, 0, 200, 200},
                                               {190, 230, 220, 0}, {225, 255, 60, 0}, {255, 255, 255, 255} };
  for (int i = 0; i < 256; i++) {
    int k = 0; while (k < 5 && i > st[k + 1].v) k++;
    float t = (float)(i - st[k].v) / (st[k + 1].v - st[k].v);
    uint8_t r = st[k].r + t * (st[k + 1].r - st[k].r), g = st[k].g + t * (st[k + 1].g - st[k].g), b = st[k].b + t * (st[k + 1].b - st[k].b);
    wfLut[i] = lgfx::color565(r, g, b);
  }
}

static M5Canvas wfSpr(&M5.Display);   // storico del waterfall (scorre verso il basso)
static bool wfSprOk = false;
static uint32_t wfRowSeq = 0;
static float wfRowCf = -1, wfRowSpan = -1;

// Aggiunge una riga al waterfall con il quadro piu' recente. Se cambiano
// centro o zoom lo storico non e' piu' allineato: si ricomincia da vuoto.
static void wfAddRow() {
  if (!wfSprOk || !kiwiWfAvailable || kiwiWfCount <= 0) return;
  float cf = kiwiWfCenterKhz, span = kiwiWfSpanKhz;
  if (cf != wfRowCf || span != wfRowSpan) { wfSpr.fillSprite(TFT_BLACK); wfRowCf = cf; wfRowSpan = span; }
  wfSpr.scroll(0, 1);
  int cnt = kiwiWfCount;
  for (int x = 0; x < SP_W; x++) {
    int b0 = x * cnt / SP_W, b1 = (x + 1) * cnt / SP_W;
    if (b1 <= b0) b1 = b0 + 1;
    int v = 0;
    for (int b = b0; b < b1 && b < cnt; b++) if (kiwiWfBins[b] > v) v = kiwiWfBins[b];
    float db = v - 255.0f;
    int idx = (int)((db - SP_DB_MIN) / (SP_DB_MAX - SP_DB_MIN) * 255.0f);
    if (idx < 0) idx = 0;
    if (idx > 255) idx = 255;
    wfSpr.drawPixel(x, 0, wfLut[idx]);
  }
}

static void drawSpectrum(bool force) {
  if (!specSprOk) return;
  uint32_t seq = kiwiWfSeq;
  if (seq != wfRowSeq) { wfRowSeq = seq; wfAddRow(); }
  else if (!force) return;
  specSeqDrawn = seq;
  uint32_t t0 = millis();
  M5Canvas &g = specSpr;
  const int w = SP_W, plotH = SP_SPEC_H;
  g.fillSprite(Col::BG);
  float span = kiwiWfSpanKhz, cf = kiwiWfCenterKhz;
  bool have = kiwiWfAvailable && kiwiWfCount > 0 && span > 0;
  int x1 = 0, x2 = 0, xc = -1;
  if (have) {   // banda passante
    int bw = currentBw(), pc = passbandCenterHz();
    float lo = freqKhz + (pc - bw / 2) / 1000.0f, hi = freqKhz + (pc + bw / 2) / 1000.0f;
    x1 = (int)((lo - (cf - span / 2)) / span * w); x2 = (int)((hi - (cf - span / 2)) / span * w);
    if (x2 - x1 < 2) x2 = x1 + 2;
    g.fillRect(x1, 0, x2 - x1, plotH, Col::ACCENT_D);
    xc = (int)((freqKhz - (cf - span / 2)) / span * w);
  }
  for (float db = -120; db <= SP_DB_MAX; db += 20) {   // griglia ogni 20 dB
    int y = plotH - (int)((db - SP_DB_MIN) / (SP_DB_MAX - SP_DB_MIN) * plotH);
    g.drawFastHLine(0, y, w, Col::PANEL2);
  }
  if (have) {
    int cnt = kiwiWfCount;
    int prevY = -1;
    for (int x = 0; x < w; x++) {
      int b0 = x * cnt / w, b1 = (x + 1) * cnt / w;
      if (b1 <= b0) b1 = b0 + 1;
      int v = 0;
      for (int b = b0; b < b1 && b < cnt; b++) if (kiwiWfBins[b] > v) v = kiwiWfBins[b];
      float db = v - 255.0f;
      specAvg[x] = force ? db : specAvg[x] * 0.5f + db * 0.5f;   // media leggera tra un quadro e l'altro
      int y = plotH - (int)((specAvg[x] - SP_DB_MIN) / (SP_DB_MAX - SP_DB_MIN) * plotH);
      if (y < 0) y = 0;
      if (y > plotH) y = plotH;
      g.drawFastVLine(x, y, plotH - y, (uint32_t)0x1F6F4F);
      if (prevY >= 0) g.drawLine(x - 1, prevY, x, y, Col::OK); else g.drawPixel(x, y, Col::OK);
      prevY = y;
    }
    g.drawFastVLine(xc, 0, plotH, Col::ERR);   // frequenza sintonizzata
    char l[24], r[24], m[48];
    snprintf(l, sizeof(l), "%.1f", cf - span / 2);
    snprintf(r, sizeof(r), "%.1f", cf + span / 2);
    if (span >= 10) snprintf(m, sizeof(m), T("span %.0f kHz  -  tocca un segnale", "span %.0f kHz  -  tap a signal"), span);
    else snprintf(m, sizeof(m), T("span %.1f kHz  -  tocca un segnale", "span %.1f kHz  -  tap a signal"), span);
    g.setFont(&fonts::FreeSans9pt7b); g.setTextSize(1);
    g.setTextColor(Col::DIM, Col::BG);
    int ty = plotH + SP_SCALE_H - 1;
    g.setTextDatum(textdatum_t::bottom_left);   g.drawString(l, 2, ty);
    g.setTextDatum(textdatum_t::bottom_right);  g.drawString(r, w - 2, ty);
    g.setTextDatum(textdatum_t::bottom_center); g.drawString(m, w / 2, ty);
  } else {
    g.setFont(&fonts::FreeSans12pt7b); g.setTextSize(1);
    g.setTextColor(Col::DIM, Col::BG);
    g.setTextDatum(textdatum_t::middle_center);
    g.drawString(kiwiState == KS_RECEIVING ? T("Spettro in arrivo...", "Waiting for spectrum...") : T("Spettro: non connesso", "Spectrum: not connected"), w / 2, SP_H / 2);
  }
  g.drawRect(0, 0, w, plotH + 1, Col::BORDER);
  // waterfall sotto la scala, con i bordi della banda passante
  if (wfSprOk) {
    wfSpr.pushSprite(&g, 0, plotH + SP_SCALE_H);
    if (have) {
      int yw = plotH + SP_SCALE_H;
      g.drawFastVLine(x1, yw, SP_WF_H, Col::ACCENT);
      g.drawFastVLine(x2, yw, SP_WF_H, Col::ACCENT);
    }
  }
  specSpr.pushSprite(SP_X, SP_Y);
  static int perfLeft = 5;
  if (perfLeft > 0) { perfLeft--; Serial.printf("[perf] spettro+waterfall disegnati in %lu ms\n", (unsigned long)(millis() - t0)); }
}

static void spectrumTap(int x) {
  float span = kiwiWfSpanKhz, cf = kiwiWfCenterKhz;
  if (!kiwiWfAvailable || span <= 0) return;
  float f = cf - span / 2 + (float)(x - SP_X) / SP_W * span;   // frequenza toccata
  f -= passbandCenterHz() / 1000.0f;                          // il segnale cade al centro della banda passante
  int step = TUNE_STEPS[S.stepIdx] < 100 ? TUNE_STEPS[S.stepIdx] : 100;
  long hz = lroundf(f * 1000.0f / step) * step;
  setFreq(hz / 1000.0f);
}

static void drawZoomButtons() {
  int x = SP_X + SP_W + 10, w = SW - 20 - x, h = (SP_H - 12) / 2;
  button(B_ZOOM_IN,  x, SP_Y,          w, h, "+", false, &fonts::FreeSansBold24pt7b);
  button(B_ZOOM_OUT, x, SP_Y + h + 12, w, h, "-", false, &fonts::FreeSansBold24pt7b);
}

// Sprite di frequenza, spettro e waterfall con le dimensioni del verso attuale
static int sprW = -1, sprH = -1;
static void ensureSprites() {
  if (sprW == SP_W && sprH == SP_H && freqSpr.width() == FQ_W) return;
  freqSpr.deleteSprite(); specSpr.deleteSprite(); wfSpr.deleteSprite();
  freqSprOk = freqSpr.createSprite(FQ_W, FQ_H) != nullptr;
  specSprOk = specSpr.createSprite(SP_W, SP_H) != nullptr;
  wfSprOk = wfSpr.createSprite(SP_W, SP_WF_H) != nullptr;
  if (wfSprOk) wfSpr.fillSprite(TFT_BLACK);
  wfRowCf = -1;
  sprW = SP_W; sprH = SP_H;
}

static void drawRx() {
  applyRotation();
  D.fillScreen(Col::BG);
  btnReset();
  drawTopBar();
  drawStatusLine();
  // frecce di sintonia ai lati della frequenza
  ensureSprites();
  cwLayout();
  if (!portrait) {
    button(B_DOWN_BIG, 20,   ARW_Y, 120, ARW_H, "<<", false, &fonts::FreeSansBold24pt7b);
    button(B_DOWN,     150,  ARW_Y, 120, ARW_H, "<",  false, &fonts::FreeSansBold24pt7b);
    button(B_UP,       1010, ARW_Y, 120, ARW_H, ">",  false, &fonts::FreeSansBold24pt7b);
    button(B_UP_BIG,   1140, ARW_Y, 120, ARW_H, ">>", false, &fonts::FreeSansBold24pt7b);
  } else {   // in verticale le frecce stanno sotto la frequenza
    int gap = 10, w = (SW - 40 - 3 * gap) / 4;
    button(B_DOWN_BIG, 20,                 ARW_Y, w, ARW_H, "<<", false, &fonts::FreeSansBold24pt7b);
    button(B_DOWN,     20 + (w + gap),     ARW_Y, w, ARW_H, "<",  false, &fonts::FreeSansBold24pt7b);
    button(B_UP,       20 + 2 * (w + gap), ARW_Y, w, ARW_H, ">",  false, &fonts::FreeSansBold24pt7b);
    button(B_UP_BIG,   20 + 3 * (w + gap), ARW_Y, w, ARW_H, ">>", false, &fonts::FreeSansBold24pt7b);
  }
  btnAdd(FQ_X, FQ_Y, FQ_W, FQ_H, B_FREQ);
  btnAdd(SP_X, SP_Y, SP_W, SP_H, B_SPEC);
  drawZoomButtons();
  drawSpectrum(true);
  drawFreq();
  drawSmeter(true);
  drawStepButton();
  drawBandRow();
  drawModeRow();
  drawCwPanel(true);
}

// trascinamento sulla frequenza
static bool dragging = false;
static int dragStartX = 0, dragLastSteps = 0, dragMaxMove = 0;
static const int DRAG_PX_PER_STEP = 22;

static void rxTouch(const TouchDetail &t) {
  if (t.wasPressed()) {
    int id = btnHit(t.x, t.y);
    if (id == B_FREQ) { dragging = true; dragStartX = t.x; dragLastSteps = 0; dragMaxMove = 0; return; }
    dragging = false;
    if (id < 0) return;
    if (id == B_SPEC) { spectrumTap(t.x); return; }
    if (id == B_ZOOM_IN) { kiwiSetWfZoom(kiwiWfZoom + 1); return; }
    if (id == B_ZOOM_OUT) { kiwiSetWfZoom(kiwiWfZoom - 1); return; }
    if (id >= B_BAND0 && id < B_BAND0 + N_BANDS) { selectBand(id - B_BAND0); return; }
    if (id >= B_MODE0 && id < B_MODE0 + M_COUNT) {
      mode = id - B_MODE0;
      if (S.autoMode) S.autoMode = false;   // scelta manuale: spegne il modo automatico
      if (curBand >= 0) S.bandMode[curBand] = mode;
      applyTuning(); markDirty(); kiwiCwReset = true;
      drawModeRow(); drawFreq(); drawCwPanel(true);
      return;
    }
    switch (id) {
      case B_BACK: kiwiRequestDisconnect(); settingsSave(); settingsDirty = false; screen = SCR_LIST; drawList(); break;
      case B_OUT:
        S.audioOut = (S.audioOut + 1) % 3; markDirty();
        applyAudioOut(); drawTopBar();
        break;
      case B_ROT:
        S.rotMode = (S.rotMode + 1) % 4; markDirty();
        curRot = wantedRot();
        drawRx();
        break;
      case B_DOWN: tuneSteps(-1); break;
      case B_UP: tuneSteps(1); break;
      case B_DOWN_BIG: tuneSteps(-10); break;
      case B_UP_BIG: tuneSteps(10); break;
      case B_STEP: S.stepIdx = (S.stepIdx + 1) % N_STEPS; markDirty(); drawStepButton(); break;
      case B_AUTO:
        S.autoMode = !S.autoMode; markDirty();
        if (S.autoMode && curBand >= 0) { mode = autoModeFor(curBand, freqKhz); applyTuning(); drawFreq(); drawCwPanel(true); }
        drawModeRow();
        break;
      case B_FILTER:
        if (mode == M_CW) S.bwCw = (S.bwCw + 1) % N_BW_CW;
        else if (mode == M_AM) S.bwAm = (S.bwAm + 1) % N_BW_AM;
        else S.bwSsb = (S.bwSsb + 1) % N_BW_SSB;
        applyTuning(); markDirty(); drawModeRow(); drawFreq();
        break;
      case B_VOL_DN: S.volume = S.volume > 15 ? S.volume - 15 : 0; M5.Speaker.setVolume(S.volume); markDirty(); drawModeRow(); break;
      case B_VOL_UP: S.volume = S.volume < 240 ? S.volume + 15 : 255; M5.Speaker.setVolume(S.volume); markDirty(); drawModeRow(); break;
      case B_CWDEC: S.cwDecoder = !S.cwDecoder; kiwiCwDecodeOn = S.cwDecoder; kiwiCwReset = true; markDirty(); drawCwPanel(true); break;
      case B_CWCLR: cwClear(); drawCwPanel(true); break;
      case B_PITCH: {
        // giro: 600 -> 700 -> 800 -> 900 -> Auto (nota 800) -> 600 ...
        if (cwPitchAuto()) { cwPitchAuto() = false; cwPitch() = CW_PITCHES[0]; }
        else {
          int k = 0;
          for (int i = 0; i < N_CW_PITCHES; i++) if (CW_PITCHES[i] == cwPitch()) k = i;
          if (k == N_CW_PITCHES - 1) { cwPitchAuto() = true; cwPitch() = 800; }
          else cwPitch() = CW_PITCHES[k + 1];
        }
        applyTuning(); kiwiCwReset = true; markDirty();
        drawCwPanel(true); specForce = true;
        break;
      }
    }
    return;
  }
  if (dragging && t.isPressed()) {
    int dx = t.x - dragStartX;
    if (abs(dx) > dragMaxMove) dragMaxMove = abs(dx);
    int steps = dx / DRAG_PX_PER_STEP;   // trascina a destra = frequenza su
    if (steps != dragLastSteps) { tuneSteps(steps - dragLastSteps); dragLastSteps = steps; }
    return;
  }
  if (dragging && t.wasReleased()) {
    dragging = false;
    if (dragMaxMove < 15) {   // tocco senza trascinare: inserimento diretto
      openKeypad(true, T("Frequenza in kHz (es. 14074)", "Frequency in kHz (e.g. 14074)"), "", freqEntered);
    }
  }
}

// ----------------------------------------------------------------------------
//  Schermata ELENCO RICEVITORI
// ----------------------------------------------------------------------------
static void connectTo(const char *name, const char *host, uint16_t port) {
  strlcpy(rxName, name, sizeof(rxName));
  S.lastHost = host; S.lastPort = port; S.lastName = name;
  settingsSave();
  // banda/modo dall'ultima sessione
  curBand = S.band;
  freqKhz = S.bandFreq[curBand];
  mode = S.bandMode[curBand];
  if (S.autoMode) mode = autoModeFor(curBand, freqKhz);
  cwClear();
  applyTuning();
  kiwiRequestConnect(host, port);
  screen = SCR_RX;
  drawRx();
}

static void manualEntered(const char *s) {
  String in = s; in.trim();
  if (!in.length()) { drawList(); return; }
  String host = in; uint16_t port = 8073;
  int c = in.lastIndexOf(':');
  if (c > 0) { host = in.substring(0, c); port = (uint16_t)in.substring(c + 1).toInt(); if (!port) port = 8073; }
  favAdd(host, host, port);
  connectTo(host.c_str(), host.c_str(), port);
}

// --- schede dell'elenco ---
enum { TAB_FAV = 0, TAB_NEAR, TAB_IT, TAB_EU, TAB_NA, TAB_SA, TAB_AS, TAB_OC, TAB_AF, N_TABS };
static const char *TAB_IT_L[N_TABS] = { "Preferiti", "Vicini", "Italia", "Europa", "Nord Am.", "Sud Am.", "Asia", "Oceania", "Africa" };
static const char *TAB_EN_L[N_TABS] = { "Favourites", "Nearby", "Italy", "Europe", "N. America", "S. America", "Asia", "Oceania", "Africa" };
static const uint8_t TAB_MASK[N_TABS] = { 0, 0, PR_IT, PR_EU, PR_NA, PR_SA, PR_AS, PR_OC, PR_AF };

static int16_t *tabIdx = nullptr;   // indici in pub[] della scheda attuale
static float *tabDist = nullptr;
static int tabCount = 0;
static int listPage = 0;
static int LIST_ROWS = 7;   // righe per pagina: 7 in orizzontale, di piu' in verticale
static bool listDownloaded = false;   // elenco gia' scaricato in questa sessione
static float myLat = NAN, myLon = NAN;

static void updateMyPos() {
  float la, lo;
  if (locatorToLatLon(S.locator, la, lo)) { myLat = la; myLon = lo; } else { myLat = NAN; myLon = NAN; }
}

static float rxDist(const PubRx &r) {
  if (isnan(myLat) || isnan(r.lat)) return NAN;
  return distKm(myLat, myLon, r.lat, r.lon);
}

static void buildTab() {
  tabCount = 0;
  if (listTab == TAB_FAV) return;
  if (!tabIdx) {
    tabIdx = (int16_t *)heap_caps_malloc(sizeof(int16_t) * PUB_MAX, MALLOC_CAP_SPIRAM);
    tabDist = (float *)heap_caps_malloc(sizeof(float) * PUB_MAX, MALLOC_CAP_SPIRAM);
    if (!tabIdx || !tabDist) return;
  }
  for (int i = 0; i < pubCount; i++) {
    if (listTab == TAB_NEAR) { if (isnan(myLat) || isnan(pub[i].lat)) continue; }
    else if (!(pubRegion(pub[i]) & TAB_MASK[listTab])) continue;
    tabIdx[tabCount] = i;
    tabDist[tabCount] = rxDist(pub[i]);
    tabCount++;
  }
  // ordine: per distanza se c'e' il locatore, altrimenti per nome
  for (int i = 1; i < tabCount; i++) {   // insertion sort: poche centinaia di voci
    int16_t ki = tabIdx[i]; float kd = tabDist[i];
    int j = i - 1;
    while (j >= 0) {
      bool after;
      if (!isnan(kd) || !isnan(tabDist[j])) after = isnan(tabDist[j]) ? true : (!isnan(kd) && tabDist[j] > kd);
      else after = strcasecmp(pub[tabIdx[j]].name, pub[ki].name) > 0;
      if (!after) break;
      tabIdx[j + 1] = tabIdx[j]; tabDist[j + 1] = tabDist[j]; j--;
    }
    tabIdx[j + 1] = ki; tabDist[j + 1] = kd;
  }
  if (listTab == TAB_NEAR && tabCount > 60) tabCount = 60;
}

static void listProgress(int n) {
  char m[64]; snprintf(m, sizeof(m), T("Scarico l'elenco... %d ricevitori", "Downloading list... %d receivers"), n);
  D.fillRect(350, TOP_H + 16, SW - 370, 40, Col::BG);
  textAt(m, 350, TOP_H + 36, &fonts::FreeSans12pt7b, Col::WARN, Col::BG, textdatum_t::middle_left);
}

static void downloadList() {
  listProgress(0);
  int n = pubDownload(listProgress);
  listDownloaded = true;
  if (n < 0) Serial.println("[list] download non riuscito");
  buildTab();
}

static void drawList() {
  applyRotation();
  D.fillScreen(Col::BG);
  btnReset();
  updateMyPos();
  D.fillRect(0, 0, SW, TOP_H, Col::PANEL);
  textAt(APP_NAME, 20, TOP_H / 2, &fonts::FreeSansBold18pt7b, Col::ACCENT2, Col::PANEL, textdatum_t::middle_left);
  button(B_LANG, 210, 8, 90, TOP_H - 16, langEn() ? "EN" : "IT", true);
  button(B_WIFI, 310, 8, 120, TOP_H - 16, "WiFi", false, &fonts::FreeSansBold12pt7b, Col::ACCENT);
  char lb[32]; snprintf(lb, sizeof(lb), "QTH %s", S.locator.length() ? S.locator.c_str() : "?");
  button(B_LOCATOR, 440, 8, 200, TOP_H - 16, lb, false, &fonts::FreeSansBold12pt7b, S.locator.length() ? Col::TEXT : Col::WARN);
  char w[80];
  wifiInfoRefresh();
  if (wifiOkC) snprintf(w, sizeof(w), "WiFi %s  %d dBm", wifiSsidC.c_str(), wifiRssiC);
  else snprintf(w, sizeof(w), "%s", T("WiFi non connesso", "WiFi not connected"));
  bool port = SH > SW;
  if (!port) textAt(w, SW - 20, TOP_H / 2, &fonts::FreeSans12pt7b, wifiOkC ? Col::OK : Col::ERR, Col::PANEL, textdatum_t::middle_right);

  int x, rw, ry, rh = 76;
  if (!port) {
    // colonna sinistra: ultimo usato, schede (2 colonne), manuale, aggiorna
    int y = TOP_H + 12;
    if (S.lastHost.length()) {
      button(B_LIST_LAST, 20, y, 310, 66, T("Riprendi ultimo", "Resume last"), true, &fonts::FreeSansBold12pt7b, Col::OK);
      char l[96]; snprintf(l, sizeof(l), "%s", S.lastName.length() ? S.lastName.c_str() : S.lastHost.c_str());
      textAt(l, 20, y + 72, &fonts::FreeSans9pt7b, Col::DIM, Col::BG);
      y += 100;
    }
    for (int t = 0; t < N_TABS; t++) {
      int col = t % 2, row = t / 2;
      button(B_LIST_TAB0 + t, 20 + col * 160, y + row * 64, 150, 56, T(TAB_IT_L[t], TAB_EN_L[t]), listTab == t);
    }
    y += ((N_TABS + 1) / 2) * 64 + 6;
    button(B_LIST_MANUAL, 20, y, 150, 56, T("Manuale", "Manual"), false, &fonts::FreeSansBold12pt7b, Col::ACCENT2);
    button(B_LIST_REFRESH, 180, y, 150, 56, T("Aggiorna", "Refresh"), false, &fonts::FreeSansBold12pt7b, Col::ACCENT);
    x = 350; rw = SW - x - 150; ry = TOP_H + 12;
    LIST_ROWS = 7;
  } else {
    // verticale: stato WiFi, ultimo usato e schede in alto (3 colonne), elenco sotto
    int y = TOP_H + 10;
    textAt(w, 20, y + 12, &fonts::FreeSans12pt7b, wifiOkC ? Col::OK : Col::ERR, Col::BG, textdatum_t::middle_left);
    y += 34;
    if (S.lastHost.length()) {
      char l[96]; snprintf(l, sizeof(l), "%s: %s", T("Riprendi", "Resume"), S.lastName.length() ? S.lastName.c_str() : S.lastHost.c_str());
      String ls = l; D.setFont(&fonts::FreeSansBold12pt7b);
      while (ls.length() > 3 && D.textWidth(ls) > SW - 70) ls.remove(ls.length() - 1);
      button(B_LIST_LAST, 20, y, SW - 40, 64, ls.c_str(), true, &fonts::FreeSansBold12pt7b, Col::OK);
      y += 74;
    }
    int tw = (SW - 40 - 2 * 10) / 3;
    for (int t = 0; t < N_TABS; t++) {
      int col = t % 3, row = t / 3;
      button(B_LIST_TAB0 + t, 20 + col * (tw + 10), y + row * 64, tw, 56, T(TAB_IT_L[t], TAB_EN_L[t]), listTab == t);
    }
    y += ((N_TABS + 2) / 3) * 64;
    int hw = (SW - 50) / 2;
    button(B_LIST_MANUAL, 20, y, hw, 56, T("Manuale", "Manual"), false, &fonts::FreeSansBold12pt7b, Col::ACCENT2);
    button(B_LIST_REFRESH, 30 + hw, y, hw, 56, T("Aggiorna", "Refresh"), false, &fonts::FreeSansBold12pt7b, Col::ACCENT);
    y += 70;
    x = 20; rw = SW - 40 - 130; ry = y;
    LIST_ROWS = (SH - ry - 32 - 10) / (rh + 6);
    if (LIST_ROWS < 3) LIST_ROWS = 3;
  }
  int count;
  if (listTab == TAB_FAV) count = S.favCount;
  else count = tabCount;
  char head[96];
  if (listTab == TAB_FAV) snprintf(head, sizeof(head), "%s", T("Preferiti", "Favourites"));
  else if (pubCount == 0) snprintf(head, sizeof(head), "%s", T("Elenco non scaricato: tocca Aggiorna", "List not downloaded: tap Refresh"));
  else snprintf(head, sizeof(head), T("%d ricevitori  (elenco: %d in tutto)", "%d receivers  (list: %d total)"), count, pubCount);
  textAt(head, x, ry + 12, &fonts::FreeSans12pt7b, Col::DIM, Col::BG, textdatum_t::middle_left);
  ry += 32;
  if (listTab == TAB_NEAR && isnan(myLat))
    textAt(T("Imposta il locatore (tasto QTH in alto)", "Set your locator (QTH button at the top)"), x, ry + 30, &fonts::FreeSans12pt7b, Col::WARN, Col::BG);
  else if (count == 0 && listTab == TAB_FAV)
    textAt(T("Nessun preferito: si aggiungono collegandosi", "No favourites yet: they are added when you connect"), x, ry + 30, &fonts::FreeSans12pt7b, Col::DIM, Col::BG);

  int pages = (count + LIST_ROWS - 1) / LIST_ROWS;
  if (listPage >= pages) listPage = pages > 0 ? pages - 1 : 0;
  int first = listPage * LIST_ROWS;
  for (int i = first; i < count && i < first + LIST_ROWS; i++) {
    const char *name, *host, *loc = ""; uint16_t port; char inf[64] = "";
    if (listTab == TAB_FAV) { name = S.favs[i].name.c_str(); host = S.favs[i].host.c_str(); port = S.favs[i].port; }
    else {
      const PubRx &r = pub[tabIdx[i]];
      name = r.name; host = r.host; port = r.port; loc = r.loc;
      float d = tabDist[i];
      char us[16];
      if (r.umax) snprintf(us, sizeof(us), "%u/%u", r.users, r.umax); else snprintf(us, sizeof(us), "?");
      if (!isnan(d)) snprintf(inf, sizeof(inf), "%s  %d km", us, (int)d);
      else snprintf(inf, sizeof(inf), "%s", us);
    }
    int yy = ry + (i - first) * (rh + 6);
    int wRow = (listTab == TAB_FAV) ? rw - 120 : rw;
    bool full = false;
    if (listTab != TAB_FAV) { const PubRx &r = pub[tabIdx[i]]; full = r.umax > 0 && r.users >= r.umax; }
    D.fillRoundRect(x, yy, wRow, rh, 10, Col::PANEL2);
    D.drawRoundRect(x, yy, wRow, rh, 10, Col::BORDER);
    D.setFont(&fonts::FreeSansBold12pt7b);
    String nm = name;
    while (nm.length() > 3 && D.textWidth(nm) > wRow - (port ? 150 : 200)) nm.remove(nm.length() - 1);
    textAt(nm.c_str(), x + 16, yy + 24, &fonts::FreeSansBold12pt7b, full ? Col::DIM : Col::TEXT, Col::PANEL2, textdatum_t::middle_left);
    char hp[120];
    if (loc[0]) snprintf(hp, sizeof(hp), "%s:%u  -  %s", host, port, loc); else snprintf(hp, sizeof(hp), "%s:%u", host, port);
    String hs = hp;
    D.setFont(&fonts::FreeSans9pt7b);
    while (hs.length() > 3 && D.textWidth(hs) > wRow - 40) hs.remove(hs.length() - 1);
    textAt(hs.c_str(), x + 16, yy + 56, &fonts::FreeSans9pt7b, Col::DIM, Col::PANEL2, textdatum_t::middle_left);
    if (inf[0]) textAt(inf, x + wRow - 16, yy + 24, &fonts::FreeSans12pt7b, full ? Col::ERR : Col::OK, Col::PANEL2, textdatum_t::middle_right);
    btnAdd(x, yy, wRow, rh, B_LIST_ROW0 + (i - first));
    if (listTab == TAB_FAV) button(B_LIST_DEL0 + i, x + wRow + 8, yy, port ? 100 : 112, rh, T("Togli", "Remove"), false, &fonts::FreeSansBold12pt7b, Col::ERR);
  }
  if (pages > 1) {
    int bx = SW - 130;
    if (listTab == TAB_FAV && port) bx = SW - 130;   // in verticale i preferiti hanno gia' "Togli" a destra: frecce sotto l'elenco
    button(B_LIST_UP, bx, ry, 110, 150, "^", listPage > 0, &fonts::FreeSansBold24pt7b);
    button(B_LIST_DN, bx, ry + 170, 110, 150, "v", listPage + 1 < pages, &fonts::FreeSansBold24pt7b);
    char pg[16]; snprintf(pg, sizeof(pg), "%d/%d", listPage + 1, pages);
    textAt(pg, bx + 55, ry + 350, &fonts::FreeSans12pt7b, Col::DIM, Col::BG, textdatum_t::middle_center);
  }
}

static void locatorEntered(const char *s) {
  String l = s; l.trim(); l.toUpperCase();
  float a, b;
  if (!l.length() || locatorToLatLon(l, a, b)) { S.locator = l; settingsSave(); }
  updateMyPos();
  buildTab();
  drawList();
}

static void listTouch(const TouchDetail &t) {
  if (!t.wasPressed()) return;
  int id = btnHit(t.x, t.y);
  if (id < 0) return;
  if (id == B_WIFI) { openWifi(); return; }
  if (id == B_LANG) { langEn() = !langEn(); S.lang = langEn() ? 1 : 0; settingsSave(); drawList(); return; }
  if (id == B_LOCATOR) { openKeypad(false, T("Locatore QTH (es. JN35TB)", "QTH locator (e.g. JN35TB)"), S.locator.c_str(), locatorEntered); return; }
  if (id == B_LIST_LAST) { connectTo(S.lastName.c_str(), S.lastHost.c_str(), S.lastPort); return; }
  if (id == B_LIST_MANUAL) { openKeypad(false, T("Indirizzo ricevitore (host:porta)", "Receiver address (host:port)"), "", manualEntered); return; }
  if (id == B_LIST_REFRESH) { downloadList(); drawList(); return; }
  if (id == B_LIST_UP) { if (listPage > 0) { listPage--; drawList(); } return; }
  if (id == B_LIST_DN) { listPage++; drawList(); return; }
  if (id >= B_LIST_TAB0 && id < B_LIST_TAB0 + N_TABS) {
    listTab = id - B_LIST_TAB0; listPage = 0;
    if (listTab != TAB_FAV && !listDownloaded && WiFi.status() == WL_CONNECTED) downloadList();
    else buildTab();
    drawList();
    return;
  }
  if (id >= B_LIST_DEL0 && id < B_LIST_DEL0 + MAX_FAVS) {
    int i = id - B_LIST_DEL0;
    for (int k = i; k < S.favCount - 1; k++) S.favs[k] = S.favs[k + 1];
    if (S.favCount > 0) S.favCount--;
    settingsSave(); drawList();
    return;
  }
  if (id >= B_LIST_ROW0 && id < B_LIST_ROW0 + LIST_ROWS) {
    int i = listPage * LIST_ROWS + (id - B_LIST_ROW0);
    if (listTab == TAB_FAV) {
      if (i >= S.favCount) return;
      FavHost f = S.favs[i];
      favAdd(f.name, f.host, f.port);
      connectTo(f.name.c_str(), f.host.c_str(), f.port);
    } else {
      if (i >= tabCount) return;
      const PubRx &r = pub[tabIdx[i]];
      favAdd(r.name, r.host, r.port);   // chi si usa finisce nei preferiti
      connectTo(r.name, r.host, r.port);
    }
  }
}

// ----------------------------------------------------------------------------
//  Schermata WIFI: ricerca automatica, tocco sulla rete, password, salvataggio
// ----------------------------------------------------------------------------
#define MAX_SCAN 30
struct ScanNet { String ssid; int32_t rssi; bool open; };
static ScanNet scanNets[MAX_SCAN];
static int scanCount = 0;
static int scanPage = 0;
static int WIFI_ROWS = 6;
static String wifiPendingSsid;
static char wifiMsg[96] = "";
static uint32_t wifiMsgCol = 0x7E8A93;

static void wifiStartScan() {
  WiFi.mode(WIFI_STA);
  WiFi.scanDelete();
  WiFi.scanNetworks(true);   // asincrona: l'interfaccia resta viva
  scanning = true;
  scanCount = 0; scanPage = 0;
}

static void wifiPollScan() {
  if (!scanning) return;
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  scanning = false;
  scanCount = 0;
  for (int i = 0; i < n && scanCount < MAX_SCAN; i++) {
    String id = WiFi.SSID(i);
    if (!id.length()) continue;   // reti nascoste
    bool dup = false;
    for (int k = 0; k < scanCount; k++) if (scanNets[k].ssid == id) { dup = true; if (WiFi.RSSI(i) > scanNets[k].rssi) scanNets[k].rssi = WiFi.RSSI(i); }
    if (dup) continue;
    scanNets[scanCount].ssid = id;
    scanNets[scanCount].rssi = WiFi.RSSI(i);
    scanNets[scanCount].open = WiFi.encryptionType(i) == WIFI_AUTH_OPEN;
    scanCount++;
  }
  WiFi.scanDelete();
  for (int i = 0; i < scanCount - 1; i++) for (int j = 0; j < scanCount - 1 - i; j++)
    if (scanNets[j].rssi < scanNets[j + 1].rssi) std::swap(scanNets[j], scanNets[j + 1]);
  if (screen == SCR_WIFI) drawWifi();
}

static void openWifi() {
  screen = SCR_WIFI;
  wifiMsg[0] = 0;
  wifiStartScan();
  drawWifi();
}

static void drawWifi() {
  applyRotation();
  D.fillScreen(Col::BG);
  btnReset();
  D.fillRect(0, 0, SW, TOP_H, Col::PANEL);
  bool port = SH > SW;
  textAt(port ? "WiFi" : T("Configurazione WiFi", "WiFi setup"), 20, TOP_H / 2, &fonts::FreeSansBold18pt7b, Col::ACCENT2, Col::PANEL, textdatum_t::middle_left);
  button(B_WIFI_SCAN, SW - 400, 8, 200, TOP_H - 16, T("Cerca reti", "Scan"), scanning);
  button(B_WIFI_BACK, SW - 190, 8, 170, TOP_H - 16, T("< Indietro", "< Back"), true, &fonts::FreeSansBold12pt7b, Col::OK);

  // stato connessione
  char st[96];
  wifiInfoRefresh();
  if (wifiOkC) snprintf(st, sizeof(st), T("Connesso a %s  (%d dBm)", "Connected to %s  (%d dBm)"), wifiSsidC.c_str(), wifiRssiC);
  else snprintf(st, sizeof(st), "%s", T("Non connesso", "Not connected"));
  textAt(st, 20, TOP_H + 26, &fonts::FreeSans12pt7b, wifiOkC ? Col::OK : Col::WARN, Col::BG, textdatum_t::middle_left);
  if (wifiMsg[0]) textAt(wifiMsg, 20, TOP_H + 60, &fonts::FreeSans12pt7b, wifiMsgCol, Col::BG, textdatum_t::middle_left);

  // colonna sinistra: reti salvate da KiwiSdr
  int y = TOP_H + 100;
  textAt(T("Reti salvate", "Saved networks"), 20, y, &fonts::FreeSansBold12pt7b, Col::DIM, Col::BG);
  y += 36;
  int saved = 0;
  for (int i = 0; i < MAX_WIFI; i++) {
    if (!S.own[i].ssid.length()) continue;
    D.fillRoundRect(20, y, 300, 70, 10, Col::PANEL2);
    D.drawRoundRect(20, y, 300, 70, 10, Col::BORDER);
    textAt(S.own[i].ssid.c_str(), 36, y + 35, &fonts::FreeSansBold12pt7b, Col::TEXT, Col::PANEL2, textdatum_t::middle_left);
    button(B_WIFI_FORGET0 + i, 330, y, 110, 70, T("Togli", "Forget"), false, &fonts::FreeSansBold12pt7b, Col::ERR);
    y += 80; saved++;
  }
  if (!saved) textAt(T("nessuna", "none"), 20, y + 10, &fonts::FreeSans12pt7b, Col::DIM, Col::BG);
  bool suiteAny = false;
  for (int i = 0; i < MAX_WIFI; i++) if (S.wifi[i].ssid.length()) suiteAny = true;
  if (suiteAny) textAt(T("+ reti della OLR Suite (SD)", "+ OLR Suite networks (SD)"), port ? 460 : 20, port ? TOP_H + 100 : SH - 40, &fonts::FreeSans9pt7b, Col::DIM, Col::BG);

  // reti trovate: colonna destra in orizzontale, sotto le salvate in verticale
  int x = 470, w = SW - x - 20, rh = 76;
  if (port) { x = 20; w = SW - 40; y += saved ? 16 : 50; WIFI_ROWS = (SH - y - 36 - 20) / (rh + 8); if (WIFI_ROWS < 3) WIFI_ROWS = 3; }
  else { y = TOP_H + 100; WIFI_ROWS = 6; }
  textAt(T("Reti trovate: tocca per collegarti", "Networks found: tap to connect"), x, y, &fonts::FreeSansBold12pt7b, Col::DIM, Col::BG);
  y += 36;
  if (scanning) { textAt(T("Ricerca in corso...", "Scanning..."), x, y + 20, &fonts::FreeSans12pt7b, Col::WARN, Col::BG); return; }
  if (!scanCount) { textAt(T("Nessuna rete trovata", "No networks found"), x, y + 20, &fonts::FreeSans12pt7b, Col::DIM, Col::BG); return; }
  int first = scanPage * WIFI_ROWS;
  for (int i = first; i < scanCount && i < first + WIFI_ROWS; i++) {
    int yy = y + (i - first) * (rh + 8);
    bool known = wifiKnown(scanNets[i].ssid);
    bool cur = wifiOkC && wifiSsidC == scanNets[i].ssid;
    uint32_t bg = cur ? Col::ACCENT_D : Col::PANEL2;
    D.fillRoundRect(x, yy, w - 130, rh, 10, bg);
    D.drawRoundRect(x, yy, w - 130, rh, 10, cur ? Col::ACCENT : Col::BORDER);
    textAt(scanNets[i].ssid.c_str(), x + 20, yy + rh / 2, &fonts::FreeSansBold12pt7b, Col::TEXT, bg, textdatum_t::middle_left);
    char inf[48];
    snprintf(inf, sizeof(inf), "%s%s  %d dBm", scanNets[i].open ? T("aperta", "open") : T("protetta", "secured"),
             known ? T("  salvata", "  saved") : "", (int)scanNets[i].rssi);
    textAt(inf, x + w - 150, yy + rh / 2, &fonts::FreeSans9pt7b, known ? Col::OK : Col::DIM, bg, textdatum_t::middle_right);
    btnAdd(x, yy, w - 130, rh, B_WIFI_NET0 + (i - first));
  }
  if (scanCount > WIFI_ROWS) {
    int bx = SW - 130;
    button(B_WIFI_UP, bx, y, 110, 120, "^", scanPage > 0, &fonts::FreeSansBold24pt7b);
    button(B_WIFI_DN, bx, y + 140, 110, 120, "v", (scanPage + 1) * WIFI_ROWS < scanCount, &fonts::FreeSansBold24pt7b);
    char pg[16]; snprintf(pg, sizeof(pg), "%d/%d", scanPage + 1, (scanCount + WIFI_ROWS - 1) / WIFI_ROWS);
    textAt(pg, bx + 55, y + 290, &fonts::FreeSans12pt7b, Col::DIM, Col::BG, textdatum_t::middle_center);
  }
}

// Prova a collegarsi; se ci riesce salva la rete nel file di KiwiSdr
static void wifiTryConnect(const String &ssid, const String &pass) {
  char m[96]; snprintf(m, sizeof(m), T("Connessione a %s ...", "Connecting to %s ..."), ssid.c_str());
  strlcpy(wifiMsg, m, sizeof(wifiMsg)); wifiMsgCol = Col::WARN;
  screen = SCR_WIFI;
  drawWifi();
  WiFi.disconnect();
  delay(200);
  WiFi.begin(ssid.c_str(), pass.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 12000) delay(100);
  wifiInfoRefresh(true);
  if (WiFi.status() == WL_CONNECTED) {
    wifiSaveOwn(ssid, pass);
    bool ok = settingsSave();
    snprintf(m, sizeof(m), ok ? T("Collegato e salvato: %s", "Connected and saved: %s")
                              : T("Collegato a %s (SD assente: non salvata)", "Connected to %s (no SD: not saved)"), ssid.c_str());
    wifiMsgCol = ok ? Col::OK : Col::WARN;
  } else {
    snprintf(m, sizeof(m), T("Non riesco a collegarmi a %s: password errata?", "Cannot connect to %s: wrong password?"), ssid.c_str());
    wifiMsgCol = Col::ERR;
  }
  strlcpy(wifiMsg, m, sizeof(wifiMsg));
  drawWifi();
}

static void wifiPasswordEntered(const char *pw) {
  wifiTryConnect(wifiPendingSsid, String(pw));
}

static void wifiTouch(const TouchDetail &t) {
  if (!t.wasPressed()) return;
  int id = btnHit(t.x, t.y);
  if (id < 0) return;
  if (id == B_WIFI_BACK) {
    if (scanning) { WiFi.scanDelete(); scanning = false; }   // non aspettare la fine della ricerca
    screen = SCR_LIST; drawList(); return;
  }
  if (id == B_WIFI_SCAN) { wifiMsg[0] = 0; wifiStartScan(); drawWifi(); return; }
  if (id == B_WIFI_UP && scanPage > 0) { scanPage--; drawWifi(); return; }
  if (id == B_WIFI_DN && (scanPage + 1) * WIFI_ROWS < scanCount) { scanPage++; drawWifi(); return; }
  if (id >= B_WIFI_FORGET0 && id < B_WIFI_FORGET0 + MAX_WIFI) {
    wifiForgetOwn(id - B_WIFI_FORGET0); settingsSave(); drawWifi(); return;
  }
  if (id >= B_WIFI_NET0 && id < B_WIFI_NET0 + WIFI_ROWS) {
    int i = scanPage * WIFI_ROWS + (id - B_WIFI_NET0);
    if (i >= scanCount) return;
    const ScanNet &n = scanNets[i];
    String known;
    if (n.open) { wifiTryConnect(n.ssid, ""); return; }
    wifiPendingSsid = n.ssid;
    char title[80]; snprintf(title, sizeof(title), T("Password per %s", "Password for %s"), n.ssid.c_str());
    wifiKnown(n.ssid, &known);
    openKeypad(false, title, known.c_str(), wifiPasswordEntered);
  }
}

// ----------------------------------------------------------------------------
//  setup / loop
// ----------------------------------------------------------------------------
// --- lettura del touch in un task separato (v0.3) ---------------------------
// Prima M5.update() girava nel ciclo principale: mentre il ciclo era occupato
// (ricerca reti WiFi tramite il modulo C6, disegno dello schermo) un tocco
// breve poteva cominciare e finire tra due letture e andava perso - per
// questo dalla pagina WiFi "non si usciva". Qui un task dedicato legge il
// touch ogni 10 ms e mette in coda gli eventi; il ciclo principale li
// consuma tutti, uno per uno. Stessa soluzione gia' usata nella OLR Suite Tab5.
static QueueHandle_t touchQ = nullptr;

static void touchTask(void *) {
  int16_t lx = -1, ly = -1;
  uint32_t lastMove = 0;
  for (;;) {
    M5.update();
    auto d = M5.Touch.getDetail();
    TouchDetail e;
    if (d.wasPressed()) {
      e = { 1, (int16_t)d.x, (int16_t)d.y }; xQueueSend(touchQ, &e, 0);
      lx = d.x; ly = d.y;
    } else if (d.wasReleased()) {
      e = { 3, (int16_t)d.x, (int16_t)d.y }; xQueueSend(touchQ, &e, 0);
    } else if (d.isPressed() && (d.x != lx || d.y != ly) && millis() - lastMove > 30) {
      e = { 2, (int16_t)d.x, (int16_t)d.y }; xQueueSend(touchQ, &e, 0);
      lx = d.x; ly = d.y; lastMove = millis();
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  Serial.begin(115200);
  delay(100);
  Serial.println("TABSdr " APP_VERSION);

  settingsLoad();
  // Schermata d'avvio nello stesso verso dell'interfaccia: in automatico
  // segue il giroscopio (con la tastiera agganciata il Tab5 sta in
  // orizzontale e l'avvio esce dritto). Qualche lettura per stabilizzarsi.
  curRot = (S.rotMode == 0) ? 1 : fixedRot(S.rotMode);
  if (S.rotMode == 0) for (int i = 0; i < 5; i++) { curRot = imuRot(curRot); delay(20); }
  applyRotation();
  drawSplash();
  if (!S.sdOk) splashStatus(T("SD non trovata: impostazioni di default", "No SD card: default settings"), Col::ERR);
  if (pubLoadCache() == 0) pubLoadBuiltin();   // elenco dell'ultima volta, o quello di scorta
  delay(600);

  freqSpr.setColorDepth(16); freqSpr.setPsram(true);
  specSpr.setColorDepth(16); specSpr.setPsram(true);
  wfSpr.setColorDepth(16);   wfSpr.setPsram(true);
  wfInitLut();   // gli sprite si creano in drawRx() (ensureSprites), con le misure del verso attuale

  M5.Speaker.begin();
  M5.Speaker.setVolume(S.volume);
  hpIn = readHeadphones();
  Serial.printf("[audio] ingresso cuffie (HP_DET) all'avvio: %d\n", hpIn ? 1 : 0);
  applyAudioOut();
  kiwiStartTask();

  bool ok = false;
  if (!wifiHasAny()) {
    splashStatus(T("Nessuna rete WiFi salvata", "No saved WiFi network"), Col::WARN);
    delay(1200);
  } else {
    ok = wifiConnectBest();
    splashStatus(ok ? T("WiFi connesso", "WiFi connected") : T("WiFi non connesso", "WiFi not connected"), ok ? Col::OK : Col::ERR);
    delay(ok ? 500 : 2000);
  }

  touchQ = xQueueCreate(32, sizeof(TouchDetail));
  xTaskCreatePinnedToCore(touchTask, "touch", 4096, nullptr, 2, nullptr, 1);

  listTab = TAB_FAV;
  updateMyPos();
  if (!ok) {   // nessuna rete nota o nessuna raggiungibile: si va a configurare il WiFi
    openWifi();
    if (!wifiHasAny()) { strlcpy(wifiMsg, T("Scegli la tua rete WiFi dall'elenco", "Choose your WiFi network from the list"), sizeof(wifiMsg)); wifiMsgCol = Col::ACCENT; }
    return;
  }
  screen = SCR_LIST;
  drawList();
}

static void dispatchTouch(const TouchDetail &t) {
  switch (screen) {
    case SCR_LIST:   listTouch(t); break;
    case SCR_WIFI:   wifiTouch(t); break;
    case SCR_KEYPAD: if (t.wasPressed()) keypadTouch(btnHit(t.x, t.y)); break;
    case SCR_RX:     rxTouch(t); break;
    default: break;
  }
}

void loop() {
  // tutti gli eventi di tocco arrivati dall'ultimo giro
  TouchDetail t;
  int guard = 0;
  while (touchQ && guard++ < 32 && xQueueReceive(touchQ, &t, 0) == pdTRUE) dispatchTouch(t);

  uint32_t now = millis();
  // rotazione automatica: si cambia verso solo se la nuova posizione resta
  // stabile per circa mezzo secondo (non sfarfalla mentre si maneggia)
  static uint32_t lastImu = 0;
  static uint8_t pendRot = 255; static int pendCnt = 0;
  if (S.rotMode == 0 && now - lastImu > 120) {
    lastImu = now;
    uint8_t r = imuRot(curRot);
    if (r == curRot) pendCnt = 0;
    else if (r == pendRot) { if (++pendCnt >= 4) { curRot = r; pendCnt = 0; if (screen == SCR_KEYPAD) drawKeypad(); else redrawScreen(); } }
    else { pendRot = r; pendCnt = 1; }
  }
  static uint32_t lastHp = 0;
  if (now - lastHp > 400) {   // cuffie inserite / tolte
    lastHp = now;
    bool h = readHeadphones();
    if (h != hpIn) {
      hpIn = h;
      Serial.printf("[audio] cuffie %s\n", hpIn ? "inserite" : "tolte");
      applyAudioOut();
      if (screen == SCR_RX) drawTopBar();
    }
  }
  if (screen == SCR_WIFI) {
    static uint32_t lastPoll = 0;
    if (now - lastPoll > 250) { lastPoll = now; wifiPollScan(); }
  }
  if (screen == SCR_RX) {
    static uint32_t lastSm = 0, lastSt = 0, lastCwHdr = 0, lastSpec = 0;
    if (now - lastSm > 120) { lastSm = now; drawSmeter(false); }
    if (now - lastSt > 1000) { lastSt = now; drawStatusLine(); }
    if (mode == M_CW && S.cwDecoder && now - lastCwHdr > 250) { lastCwHdr = now; drawCwHeader(); }
    if (now - lastSpec > 120 && (specForce || kiwiWfSeq != specSeqDrawn)) {
      lastSpec = now;
      drawSpectrum(specForce);
      specForce = false;
    }
    // Nota Auto: se il decoder sente bene una nota diversa da quella scelta,
    // si sposta la sintonia di quanto serve (al massimo ogni 2,5 s, solo con
    // segnale buono e tasto attivo di recente, a passi di 10 Hz)
    static uint32_t lastAfc = 0, lastKey = 0;
    if (kiwiCwKey) lastKey = now;
    if (mode == M_CW && S.cwDecoder && cwPitchAuto() && kiwiState == KS_RECEIVING && now - lastAfc > 2500 &&
        now - lastKey < 1500 && kiwiCwSnr > 8.0f && kiwiCwTone > 300.0f) {
      int delta = (int)lroundf((kiwiCwTone - CW_PITCH) / 10.0f) * 10;
      if (abs(delta) >= 30 && abs(delta) <= 600) {
        lastAfc = now;
        Serial.printf("[cw] nota auto: segnale a %.0f Hz, sposto la sintonia di %+d Hz\n", (float)kiwiCwTone, delta);
        long hz = lroundf(freqKhz * 1000.0f) + delta;
        setFreq(hz / 1000.0f);
      }
    }
    char buf[64];
    int n = kiwiCwRead(buf, sizeof(buf));
    if (n > 0) cwAppend(buf, n);
  }

  // salvataggio impostazioni ritardato (memorie di banda, volume, filtri...)
  if (settingsDirty && millis() - settingsDirtyAt > 5000) { settingsDirty = false; settingsSave(); }

  // WiFi caduto: un tentativo ogni 15 s (il task Kiwi riprova da solo dopo);
  // non durante la pagina WiFi, dove si sta scegliendo la rete a mano
  static uint32_t lastWifiTry = 0;
  if (screen != SCR_WIFI && WiFi.status() != WL_CONNECTED && wifiHasAny() && millis() - lastWifiTry > 15000) {
    lastWifiTry = millis();
    WiFi.reconnect();
  }
  delay(5);
}

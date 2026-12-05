// =============================================================================
//  KiwiSdr - ricevitore HF online (rete KiwiSDR) per M5Stack Tab5
//  IU1OLR - uso radioamatoriale: bande HF, SSB/CW, decoder CW integrato.
//
//  Basato su ADV SDR (Cardputer ADV) per il protocollo KiwiSDR e su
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
#include "kiwi_client.h"
#include "splash_image.h"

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

static bool settingsDirty = false;
static uint32_t settingsDirtyAt = 0;

// lista ricevitori: 0 = Preferiti, 1..N_REGIONS = zone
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

static void applyRotation() {
  D.setRotation(S.rotation);
  SW = D.width(); SH = D.height();
}

// ----------------------------------------------------------------------------
//  Avvio: splash + WiFi
// ----------------------------------------------------------------------------
static void splashStatus(const char *msg, uint32_t col = 0x283446) {
  const uint32_t bg = 0xF6F5F0;   // stesso colore di fondo dell'immagine
  D.fillRect(740, 600, SW - 740, 60, bg);
  textAt(msg, 748, 630, &fonts::FreeSans12pt7b, col, bg, textdatum_t::middle_left);
}

static void drawSplash() {
  D.drawJpg(kSplashJpg, kSplashJpgLen, 0, 0);
  textAt("v" APP_VERSION, SW - 20, SH - 16, &fonts::FreeSans9pt7b, 0x7E8A93, 0xF6F5F0, textdatum_t::bottom_right);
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
  D.fillScreen(Col::BG);
  btnReset();
  textAt(kpTitle, 40, 40, &fonts::FreeSansBold18pt7b, Col::ACCENT2, Col::BG, textdatum_t::middle_left);
  drawKeypadText();
  int top = 200;
  if (kpNumeric) {
    int kw = 150, kh = 100, gap = 12, x0 = (SW - (3 * kw + 2 * gap)) / 2 - 150;
    for (int r = 0; r < 4; r++) {
      const char *row = KP_ROWS_NUM[r];
      for (int c = 0; row[c]; c++) {
        char l[2] = { row[c], 0 };
        button(B_KEY0 + row[c], x0 + c * (kw + gap), top + r * (kh + gap), kw, kh, l, false, &fonts::FreeSansBold24pt7b);
      }
    }
    int xr = x0 + 3 * (kw + gap) + 40;
    button(B_KEY0 + 8,   xr, top,                   260, kh, T("Cancella", "Delete"));
    button(B_KEY0 + 27,  xr, top + (kh + gap),      260, kh, T("Annulla", "Cancel"));
    button(B_KEY0 + 13,  xr, top + 2 * (kh + gap),  260, kh * 2 + gap, "OK  (kHz)", true, &fonts::FreeSansBold18pt7b);
  } else {
    int kw = 112, kh = 88, gap = 8;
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
    button(B_KEY0 + 1,  x, y, 170, h, "Maiusc", kpLayer == 1);  x += 180;
    button(B_KEY0 + 2,  x, y, 170, h, "?123", kpLayer == 2);    x += 180;
    button(B_KEY0 + 32, x, y, 280, h, T("Spazio", "Space"));    x += 290;
    button(B_KEY0 + 8,  x, y, 190, h, T("Cancella", "Delete")); x += 200;
    button(B_KEY0 + 27, x, y, 190, h, T("Annulla", "Cancel"));  x += 200;
    button(B_KEY0 + 13, x, y, SW - 20 - x, h, "OK", true, &fonts::FreeSansBold18pt7b);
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
// Geometria (1280x720 orizzontale)
static const int TOP_H = 64;
static const int FQ_Y = 76, FQ_H = 170;
static const int FQ_X = 280, FQ_W = 720;          // area frequenza (sprite)
static const int SM_Y = 256, SM_H = 50;           // S-meter
static const int BAND_Y = 318, BAND_H = 84;
static const int MODE_Y = 414, MODE_H = 84;
static const int CW_Y = 510;

static M5Canvas freqSpr(&M5.Display);
static bool freqSprOk = false;

static void drawTopBar() {
  D.fillRect(0, 0, SW, TOP_H, Col::PANEL);
  D.drawFastHLine(0, TOP_H - 1, SW, Col::BORDER);
  textAt(rxName, 20, 18, &fonts::FreeSansBold12pt7b, Col::ACCENT, Col::PANEL, textdatum_t::middle_left);
  button(B_ROT,  SW - 330, 8, 140, TOP_H - 16, T("Ruota", "Rotate"));
  button(B_BACK, SW - 180, 8, 160, TOP_H - 16, T("Ricevitori", "Receivers"), false, &fonts::FreeSansBold12pt7b, Col::ACCENT2);
}

static void drawStatusLine() {
  // seconda riga della barra in alto: stato connessione + WiFi
  char st[120];
  uint32_t col = Col::DIM;
  uint8_t ks = kiwiState;
  if (ks == KS_RECEIVING && kiwiAudioFlowing) { snprintf(st, sizeof(st), T("In ricezione  -  WiFi %d dBm", "Receiving  -  WiFi %d dBm"), (int)WiFi.RSSI()); col = Col::OK; }
  else if (kiwiStatusMsg[0]) { snprintf(st, sizeof(st), "%s", kiwiStatusMsg); col = Col::WARN; }
  else if (ks == KS_CONNECTING || ks == KS_RECEIVING) { snprintf(st, sizeof(st), T("Connessione a %s...", "Connecting to %s..."), S.lastHost.c_str()); col = Col::WARN; }
  else snprintf(st, sizeof(st), "%s", T("Non connesso", "Not connected"));
  D.fillRect(20, 34, SW - 380, 28, Col::PANEL);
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
  g->setTextSize(2);
  g->setTextDatum(textdatum_t::middle_center);
  g->setTextColor(Col::FREQ, Col::BG);
  g->drawString(mhz, ox + FQ_W / 2, oy + FQ_H / 2 - 12);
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
  int gap = 8, w = (SW - 40 - (N_BANDS - 1) * gap) / N_BANDS;
  for (int b = 0; b < N_BANDS; b++)
    button(B_BAND0 + b, 20 + b * (w + gap), BAND_Y, w, BAND_H, BANDS[b].label, b == curBand, &fonts::FreeSansBold18pt7b);
}

static void drawModeRow() {
  int x = 20, w = 120, gap = 10;
  for (int m = 0; m < M_COUNT; m++) {
    button(B_MODE0 + m, x, MODE_Y, w, MODE_H, MODE_LABEL[m], m == mode, &fonts::FreeSansBold18pt7b);
    x += w + gap;
  }
  button(B_AUTO, x, MODE_Y, 130, MODE_H, "AUTO", S.autoMode, &fonts::FreeSansBold12pt7b, S.autoMode ? Col::OK : Col::DIM);
  x += 130 + gap;
  char f[24];
  int bw = currentBw();
  if (bw >= 1000) snprintf(f, sizeof(f), T("Filtro %.1fk", "Filter %.1fk"), bw / 1000.0f); else snprintf(f, sizeof(f), T("Filtro %d", "Filter %d"), bw);
  button(B_FILTER, x, MODE_Y, 200, MODE_H, f);
  x += 200 + gap;
  // volume
  int vx = SW - 20 - 100 - 150 - 100 - 2 * gap;
  button(B_VOL_DN, vx, MODE_Y, 100, MODE_H, "Vol -");
  char v[16]; snprintf(v, sizeof(v), "%d%%", S.volume * 100 / 255);
  D.fillRect(vx + 100 + gap, MODE_Y, 150, MODE_H, Col::BG);
  textAt(v, vx + 100 + gap + 75, MODE_Y + MODE_H / 2, &fonts::FreeSansBold18pt7b, Col::TEXT, Col::BG, textdatum_t::middle_center);
  button(B_VOL_UP, vx + 100 + gap + 150 + gap, MODE_Y, 100, MODE_H, "Vol +");
}

// --- pannello decoder CW ---
#define CW_LINES 5
#define CW_COLS 84
static char cwLines[CW_LINES][CW_COLS + 1];
static int cwCol = 0;
static const int CW_TXT_Y = CW_Y + 60, CW_LINE_H = 28;

static void cwClear() { memset(cwLines, 0, sizeof(cwLines)); cwCol = 0; }

static void drawCwLine(int i) {
  int y = CW_TXT_Y + i * CW_LINE_H;
  D.fillRect(30, y, SW - 60, CW_LINE_H, Col::PANEL);
  textAt(cwLines[i], 34, y + 2, &fonts::FreeMonoBold12pt7b, i == CW_LINES - 1 ? Col::TEXT : Col::DIM, Col::PANEL);
}

static void drawCwHeader() {
  D.fillRect(30, CW_Y + 8, SW - 380, 44, Col::PANEL);
  if (mode != M_CW) {
    textAt(T("Decoder CW: si attiva in modo CW", "CW decoder: switch to CW mode"), 34, CW_Y + 30, &fonts::FreeSans12pt7b, Col::DIM, Col::PANEL, textdatum_t::middle_left);
    return;
  }
  if (!S.cwDecoder) {
    textAt(T("Decoder CW spento", "CW decoder off"), 34, CW_Y + 30, &fonts::FreeSans12pt7b, Col::DIM, Col::PANEL, textdatum_t::middle_left);
    return;
  }
  char h[96];
  snprintf(h, sizeof(h), T("CW  %2.0f WPM   tono %3.0f Hz   SNR %2.0f dB", "CW  %2.0f WPM   tone %3.0f Hz   SNR %2.0f dB"), (float)kiwiCwWpm, (float)kiwiCwTone, (float)kiwiCwSnr);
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
    for (int i = 0; i < CW_LINES; i++) drawCwLine(i);
  }
  drawCwHeader();
}

static void cwAppend(const char *s, int n) {
  bool scrolled = false;
  for (int i = 0; i < n; i++) {
    char c = s[i];
    if (c == '\n' || cwCol >= CW_COLS) {
      for (int l = 0; l < CW_LINES - 1; l++) memcpy(cwLines[l], cwLines[l + 1], CW_COLS + 1);
      memset(cwLines[CW_LINES - 1], 0, CW_COLS + 1);
      cwCol = 0; scrolled = true;
      if (c == '\n') continue;
    }
    if (cwCol == 0 && c == ' ') continue;
    cwLines[CW_LINES - 1][cwCol++] = c;
  }
  if (screen != SCR_RX) return;
  if (scrolled) for (int l = 0; l < CW_LINES; l++) drawCwLine(l);
  else drawCwLine(CW_LINES - 1);
}

static void drawRx() {
  applyRotation();
  D.fillScreen(Col::BG);
  btnReset();
  drawTopBar();
  drawStatusLine();
  // frecce di sintonia ai lati della frequenza
  button(B_DOWN_BIG, 20,   FQ_Y, 120, FQ_H, "<<", false, &fonts::FreeSansBold24pt7b);
  button(B_DOWN,     150,  FQ_Y, 120, FQ_H, "<",  false, &fonts::FreeSansBold24pt7b);
  button(B_UP,       1010, FQ_Y, 120, FQ_H, ">",  false, &fonts::FreeSansBold24pt7b);
  button(B_UP_BIG,   1140, FQ_Y, 120, FQ_H, ">>", false, &fonts::FreeSansBold24pt7b);
  btnAdd(FQ_X, FQ_Y, FQ_W, FQ_H, B_FREQ);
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
      case B_ROT: S.rotation = (S.rotation == 1) ? 3 : 1; markDirty(); drawRx(); break;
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

static void drawList() {
  applyRotation();
  D.fillScreen(Col::BG);
  btnReset();
  D.fillRect(0, 0, SW, TOP_H, Col::PANEL);
  textAt(APP_NAME " Tab5", 20, TOP_H / 2, &fonts::FreeSansBold18pt7b, Col::ACCENT2, Col::PANEL, textdatum_t::middle_left);
  char w[80];
  if (WiFi.status() == WL_CONNECTED) snprintf(w, sizeof(w), "WiFi %s  %d dBm", WiFi.SSID().c_str(), (int)WiFi.RSSI());
  else snprintf(w, sizeof(w), "%s", T("WiFi non connesso", "WiFi not connected"));
  button(B_LANG, 330, 8, 110, TOP_H - 16, langEn() ? "EN" : "IT", true);
  button(B_WIFI, 450, 8, 140, TOP_H - 16, "WiFi", false, &fonts::FreeSansBold12pt7b, Col::ACCENT);
  textAt(w, SW - 20, TOP_H / 2, &fonts::FreeSans12pt7b, WiFi.status() == WL_CONNECTED ? Col::OK : Col::ERR, Col::PANEL, textdatum_t::middle_right);

  // colonna sinistra: ultimo usato + schede
  int y = TOP_H + 16;
  if (S.lastHost.length()) {
    char l[96]; snprintf(l, sizeof(l), T("Ultimo: %s", "Last: %s"), S.lastName.length() ? S.lastName.c_str() : S.lastHost.c_str());
    button(B_LIST_LAST, 20, y, 300, 90, T("Riprendi ultimo", "Resume last"), true, &fonts::FreeSansBold12pt7b, Col::OK);
    textAt(l, 20, y + 100, &fonts::FreeSans9pt7b, Col::DIM, Col::BG);
    y += 130;
  }
  button(B_LIST_TAB0, 20, y, 300, 70, T("Preferiti", "Favourites"), listTab == 0); y += 80;
  for (int r = 0; r < N_REGIONS; r++) { button(B_LIST_TAB0 + 1 + r, 20, y, 300, 70, T(REGIONS[r].labelIt, REGIONS[r].labelEn), listTab == 1 + r); y += 80; }
  button(B_LIST_MANUAL, 20, y, 300, 70, T("Manuale...", "Manual..."), false, &fonts::FreeSansBold12pt7b, Col::ACCENT2);

  // colonna destra: righe ricevitori
  int x = 350, rw = SW - x - 20, rh = 84, ry = TOP_H + 16;
  int count = (listTab == 0) ? S.favCount : REGIONS[listTab - 1].count;
  if (count == 0) {
    textAt(listTab == 0 ? T("Nessun preferito: usa \"Manuale...\" per aggiungerne uno", "No favourites yet: use \"Manual...\" to add one") : T("Nessun ricevitore in questa zona", "No receivers in this area"),
           x, ry + 30, &fonts::FreeSans12pt7b, Col::DIM, Col::BG);
  }
  for (int i = 0; i < count && i < 7; i++) {
    String name, host; uint16_t port;
    if (listTab == 0) { name = S.favs[i].name; host = S.favs[i].host; port = S.favs[i].port; }
    else { name = REGIONS[listTab - 1].hosts[i].name; host = REGIONS[listTab - 1].hosts[i].host; port = REGIONS[listTab - 1].hosts[i].port; }
    int yy = ry + i * (rh + 8);
    int wRow = (listTab == 0) ? rw - 130 : rw;
    D.fillRoundRect(x, yy, wRow, rh, 12, Col::PANEL2);
    D.drawRoundRect(x, yy, wRow, rh, 12, Col::BORDER);
    textAt(name.c_str(), x + 20, yy + 26, &fonts::FreeSansBold12pt7b, Col::TEXT, Col::PANEL2, textdatum_t::middle_left);
    char hp[96]; snprintf(hp, sizeof(hp), "%s:%u", host.c_str(), port);
    textAt(hp, x + 20, yy + 60, &fonts::FreeSans9pt7b, Col::DIM, Col::PANEL2, textdatum_t::middle_left);
    btnAdd(x, yy, wRow, rh, B_LIST_ROW0 + i);
    if (listTab == 0) button(B_LIST_DEL0 + i, x + wRow + 10, yy, 120, rh, T("Togli", "Remove"), false, &fonts::FreeSansBold12pt7b, Col::ERR);
  }
}

static void listTouch(const TouchDetail &t) {
  if (!t.wasPressed()) return;
  int id = btnHit(t.x, t.y);
  if (id < 0) return;
  if (id == B_WIFI) { openWifi(); return; }
  if (id == B_LANG) { langEn() = !langEn(); S.lang = langEn() ? 1 : 0; settingsSave(); drawList(); return; }
  if (id == B_LIST_LAST) { connectTo(S.lastName.c_str(), S.lastHost.c_str(), S.lastPort); return; }
  if (id == B_LIST_MANUAL) { openKeypad(false, T("Indirizzo ricevitore (host:porta)", "Receiver address (host:port)"), "", manualEntered); return; }
  if (id >= B_LIST_TAB0 && id <= B_LIST_TAB0 + N_REGIONS) { listTab = id - B_LIST_TAB0; drawList(); return; }
  if (id >= B_LIST_DEL0 && id < B_LIST_DEL0 + MAX_FAVS) {
    int i = id - B_LIST_DEL0;
    for (int k = i; k < S.favCount - 1; k++) S.favs[k] = S.favs[k + 1];
    if (S.favCount > 0) S.favCount--;
    settingsSave(); drawList();
    return;
  }
  if (id >= B_LIST_ROW0 && id < B_LIST_ROW0 + 16) {
    int i = id - B_LIST_ROW0;
    if (listTab == 0) {
      FavHost f = S.favs[i];
      favAdd(f.name, f.host, f.port);
      connectTo(f.name.c_str(), f.host.c_str(), f.port);
    } else {
      const KiwiHost &h = REGIONS[listTab - 1].hosts[i];
      connectTo(h.name, h.host, h.port);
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
static bool scanning = false;
static int scanPage = 0;
static const int WIFI_ROWS = 6;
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
  textAt(T("Configurazione WiFi", "WiFi setup"), 20, TOP_H / 2, &fonts::FreeSansBold18pt7b, Col::ACCENT2, Col::PANEL, textdatum_t::middle_left);
  button(B_WIFI_SCAN, SW - 400, 8, 200, TOP_H - 16, T("Cerca reti", "Scan"), scanning);
  button(B_WIFI_BACK, SW - 190, 8, 170, TOP_H - 16, T("Fatto", "Done"), true, &fonts::FreeSansBold12pt7b, Col::OK);

  // stato connessione
  char st[96];
  if (WiFi.status() == WL_CONNECTED) snprintf(st, sizeof(st), T("Connesso a %s  (%d dBm)", "Connected to %s  (%d dBm)"), WiFi.SSID().c_str(), (int)WiFi.RSSI());
  else snprintf(st, sizeof(st), "%s", T("Non connesso", "Not connected"));
  textAt(st, 20, TOP_H + 26, &fonts::FreeSans12pt7b, WiFi.status() == WL_CONNECTED ? Col::OK : Col::WARN, Col::BG, textdatum_t::middle_left);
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
  if (suiteAny) textAt(T("+ reti della OLR Suite (SD)", "+ OLR Suite networks (SD)"), 20, SH - 40, &fonts::FreeSans9pt7b, Col::DIM, Col::BG);

  // colonna destra: reti trovate
  int x = 470, w = SW - x - 20, rh = 76;
  y = TOP_H + 100;
  textAt(T("Reti trovate: tocca per collegarti", "Networks found: tap to connect"), x, y, &fonts::FreeSansBold12pt7b, Col::DIM, Col::BG);
  y += 36;
  if (scanning) { textAt(T("Ricerca in corso...", "Scanning..."), x, y + 20, &fonts::FreeSans12pt7b, Col::WARN, Col::BG); return; }
  if (!scanCount) { textAt(T("Nessuna rete trovata", "No networks found"), x, y + 20, &fonts::FreeSans12pt7b, Col::DIM, Col::BG); return; }
  int first = scanPage * WIFI_ROWS;
  for (int i = first; i < scanCount && i < first + WIFI_ROWS; i++) {
    int yy = y + (i - first) * (rh + 8);
    bool known = wifiKnown(scanNets[i].ssid);
    bool cur = WiFi.status() == WL_CONNECTED && WiFi.SSID() == scanNets[i].ssid;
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
  if (id == B_WIFI_BACK) { screen = SCR_LIST; drawList(); return; }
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
void setup() {
  auto cfg = M5.config();
  M5.begin(cfg);
  Serial.begin(115200);
  delay(100);
  Serial.println("KiwiSdr Tab5 " APP_VERSION);

  settingsLoad();
  applyRotation();
  drawSplash();
  if (!S.sdOk) splashStatus(T("SD non trovata: impostazioni di default", "No SD card: default settings"), Col::ERR);
  delay(600);

  freqSpr.setColorDepth(16);
  freqSpr.setPsram(true);
  freqSprOk = freqSpr.createSprite(FQ_W, FQ_H) != nullptr;

  M5.Speaker.begin();
  M5.Speaker.setVolume(S.volume);
  kiwiStartTask();

  bool ok = false;
  if (!wifiHasAny()) {
    splashStatus(T("Nessuna rete WiFi salvata", "No saved WiFi network"), Col::WARN);
    delay(1200);
  } else {
    ok = wifiConnectBest();
    splashStatus(ok ? T("WiFi connesso", "WiFi connected") : T("WiFi non connesso", "WiFi not connected"), ok ? 0x2E8B57 : Col::ERR);
    delay(ok ? 500 : 2000);
  }
  listTab = S.favCount > 0 ? 0 : 1;
  if (!ok) {   // nessuna rete nota o nessuna raggiungibile: si va a configurare il WiFi
    openWifi();
    if (!wifiHasAny()) { strlcpy(wifiMsg, T("Scegli la tua rete WiFi dall'elenco", "Choose your WiFi network from the list"), sizeof(wifiMsg)); wifiMsgCol = Col::ACCENT; }
    return;
  }
  screen = SCR_LIST;
  drawList();
}

void loop() {
  M5.update();
  auto t = M5.Touch.getDetail();

  switch (screen) {
    case SCR_LIST:
      listTouch(t);
      break;
    case SCR_WIFI:
      wifiPollScan();
      wifiTouch(t);
      break;
    case SCR_KEYPAD:
      if (t.wasPressed()) keypadTouch(btnHit(t.x, t.y));
      break;
    case SCR_RX: {
      rxTouch(t);
      if (screen != SCR_RX) break;
      static uint32_t lastSm = 0, lastSt = 0, lastCwHdr = 0;
      uint32_t now = millis();
      if (now - lastSm > 120) { lastSm = now; drawSmeter(false); }
      if (now - lastSt > 1000) { lastSt = now; drawStatusLine(); }
      if (mode == M_CW && S.cwDecoder && now - lastCwHdr > 250) { lastCwHdr = now; drawCwHeader(); }
      char buf[64];
      int n = kiwiCwRead(buf, sizeof(buf));
      if (n > 0) cwAppend(buf, n);
      break;
    }
    default: break;
  }

  // salvataggio impostazioni ritardato (memorie di banda, volume, filtri...)
  if (settingsDirty && millis() - settingsDirtyAt > 5000) { settingsDirty = false; settingsSave(); }

  // WiFi caduto: un tentativo ogni 15 s (il task Kiwi riprova da solo dopo)
  static uint32_t lastWifiTry = 0;
  if (WiFi.status() != WL_CONNECTED && wifiHasAny() && millis() - lastWifiTry > 15000) {
    lastWifiTry = millis();
    WiFi.reconnect();
  }
  delay(5);
}

// TABSdr - settings.h
// Lettura/scrittura impostazioni su SD.
//  - Reti WiFi: lette (solo lettura) da /suite_config.txt, lo stesso file
//    della OLR Suite Tab5/Cardputer (chiavi WIFIn_SSID / WIFIn_PASS), cosi'
//    non si reinserisce nulla. TABSdr non scrive mai quel file.
//  - Impostazioni proprie: /tabsdr.txt (chiave=valore, una per riga),
//    comprese le reti WiFi aggiunte dalla pagina WiFi di TABSdr, scritte con
//    la STESSA sintassi della Suite (WIFIn_SSID / WIFIn_PASS) ma in questo
//    file separato: chi installa solo TABSdr configura il WiFi da qui.

#pragma once
#include <SD.h>
#include "app_config.h"

#define SUITE_CFG_PATH "/suite_config.txt"
#define SUITE_CFG_OLD  "/OLR_TAB5/config.txt"
#define APP_CFG_PATH   "/tabsdr.txt"
#define APP_CFG_OLD    "/kiwisdr_tab5.txt"   // nome usato fino alla v0.3: letto una volta e poi riscritto col nome nuovo
#define MAX_WIFI 4

struct WifiCred { String ssid, pass; };

struct FavHost { String name, host; uint16_t port = 8073; };

struct AppSettings {
  WifiCred wifi[MAX_WIFI];   // reti lette dalla OLR Suite (sola lettura)
  WifiCred own[MAX_WIFI];    // reti salvate da TABSdr (pagina WiFi), la piu' recente per prima
  bool sdOk = false;

  uint8_t volume = 160;
  uint8_t rotMode = 0;       // 0 = automatica (giroscopio), 1 = orizzontale, 2 = orizzontale capovolta, 3 = verticale
  String callsign;           // nominativo (chiave CALL, come nella Suite): evidenziato nel decoder CW
  uint8_t audioOut = 0;      // 0 = automatico (cuffie inserite -> altoparlante spento), 1 = sempre altoparlante, 2 = solo cuffie
  bool hpInvert = false;     // HPINV=1 se il rilevamento cuffie risultasse al contrario
  uint8_t stepIdx = 1;       // indice in TUNE_STEPS
  bool autoMode = true;      // modo automatico secondo il segmento di banda
  bool cwDecoder = true;     // decoder CW attivo in modo CW
  int8_t lang = -1;          // -1 = come la Suite, 0 = italiano, 1 = inglese
  bool suiteEn = false;      // lingua letta da /suite_config.txt
  String locator;            // locatore QTH (chiave LOC, come nella Suite)
  String suiteLocator;       // locatore letto dalla Suite
  uint8_t band = 3;          // 40 m
  float bandFreq[N_BANDS];
  uint8_t bandMode[N_BANDS];
  uint8_t bwSsb = 2, bwCw = 1, bwAm = 0;
  String lastHost;
  uint16_t lastPort = 8073;
  String lastName;
  FavHost favs[MAX_FAVS];
  int favCount = 0;
};

static AppSettings S;

// Modo "naturale" per una frequenza dentro una banda
inline uint8_t autoModeFor(int band, float khz) {
  if (khz < BANDS[band].cwTopKhz) return M_CW;
  return (khz < 10000.0f) ? M_LSB : M_USB;
}

inline void settingsDefaults() {
  for (int b = 0; b < N_BANDS; b++) {
    S.bandFreq[b] = BANDS[b].defKhz;
    S.bandMode[b] = autoModeFor(b, BANDS[b].defKhz);
  }
}

static void parseLines(File &f, void (*kv)(const String &, const String &)) {
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length() == 0 || line[0] == '#') continue;
    int eq = line.indexOf('=');
    if (eq <= 0) continue;
    String k = line.substring(0, eq); k.trim();
    String v = line.substring(eq + 1); v.trim();
    kv(k, v);
  }
}

static void suiteKV(const String &k, const String &v) {
  if (k == "LANG") { String u = v; u.toUpperCase(); S.suiteEn = (u == "EN"); }
  if (k == "LOC") S.suiteLocator = v;
  if (k == "CALL" && !S.callsign.length()) S.callsign = v;
  for (int i = 0; i < MAX_WIFI; i++) {
    if (k == String("WIFI") + (i + 1) + "_SSID") S.wifi[i].ssid = v;
    else if (k == String("WIFI") + (i + 1) + "_PASS") S.wifi[i].pass = v;
  }
}

static void appKV(const String &k, const String &v) {
  for (int i = 0; i < MAX_WIFI; i++) {
    if (k == String("WIFI") + (i + 1) + "_SSID") { S.own[i].ssid = v; return; }
    if (k == String("WIFI") + (i + 1) + "_PASS") { S.own[i].pass = v; return; }
  }
  if (k == "LANG") { String u = v; u.toUpperCase(); S.lang = (u == "EN") ? 1 : 0; }
  else if (k == "LOC") S.locator = v;
  else if (k == "VOL") S.volume = (uint8_t)constrain(v.toInt(), 0, 255);
  else if (k == "ROT") S.rotMode = (v.toInt() == 3) ? 2 : 1;   // chiave delle versioni fino alla 0.4
  else if (k == "ROTMODE") S.rotMode = (uint8_t)constrain(v.toInt(), 0, 3);
  else if (k == "CALL") S.callsign = v;
  else if (k == "PITCHAUTO") cwPitchAuto() = v.toInt() != 0;
  else if (k == "OUT") S.audioOut = (uint8_t)constrain(v.toInt(), 0, 2);
  else if (k == "HPINV") S.hpInvert = v.toInt() != 0;
  else if (k == "PITCH") { int p = v.toInt(); if (p >= 300 && p <= 1200) cwPitch() = p; }
  else if (k == "STEP") S.stepIdx = (uint8_t)constrain(v.toInt(), 0, N_STEPS - 1);
  else if (k == "AUTO") S.autoMode = v.toInt() != 0;
  else if (k == "CWDEC") S.cwDecoder = v.toInt() != 0;
  else if (k == "BAND") S.band = (uint8_t)constrain(v.toInt(), 0, N_BANDS - 1);
  else if (k == "BWSSB") S.bwSsb = (uint8_t)constrain(v.toInt(), 0, N_BW_SSB - 1);
  else if (k == "BWCW") S.bwCw = (uint8_t)constrain(v.toInt(), 0, N_BW_CW - 1);
  else if (k == "BWAM") S.bwAm = (uint8_t)constrain(v.toInt(), 0, N_BW_AM - 1);
  else if (k == "LASTHOST") S.lastHost = v;
  else if (k == "LASTPORT") S.lastPort = (uint16_t)v.toInt();
  else if (k == "LASTNAME") S.lastName = v;
  else if (k.startsWith("BF")) {   // BFn = frequenza memorizzata banda n
    int b = k.substring(2).toInt();
    if (b >= 0 && b < N_BANDS) {
      float f = v.toFloat();
      if (f >= BANDS[b].lowKhz - 50 && f <= BANDS[b].highKhz + 50) S.bandFreq[b] = f;
    }
  } else if (k.startsWith("BM")) { // BMn = modo memorizzato banda n
    int b = k.substring(2).toInt();
    if (b >= 0 && b < N_BANDS) S.bandMode[b] = (uint8_t)constrain(v.toInt(), 0, M_COUNT - 1);
  } else if (k.startsWith("FAV") && S.favCount < MAX_FAVS) {   // FAVn=nome|host|porta
    int p1 = v.indexOf('|'), p2 = v.lastIndexOf('|');
    if (p1 > 0 && p2 > p1) {
      FavHost &fh = S.favs[S.favCount++];
      fh.name = v.substring(0, p1);
      fh.host = v.substring(p1 + 1, p2);
      fh.port = (uint16_t)v.substring(p2 + 1).toInt();
      if (fh.port == 0) fh.port = 8073;
    }
  }
}

inline void settingsLoad() {
  settingsDefaults();
  S.sdOk = SD.begin();
  if (!S.sdOk) { Serial.println("[cfg] SD non disponibile: impostazioni di default"); langEn() = false; return; }
  const char *suitePath = SD.exists(SUITE_CFG_PATH) ? SUITE_CFG_PATH : SUITE_CFG_OLD;
  File f = SD.open(suitePath, FILE_READ);
  if (f) { parseLines(f, suiteKV); f.close(); Serial.printf("[cfg] reti WiFi lette da %s\n", suitePath); }
  else Serial.println("[cfg] file della Suite non trovato: nessuna rete WiFi nota");
  File g = SD.open(SD.exists(APP_CFG_PATH) ? APP_CFG_PATH : APP_CFG_OLD, FILE_READ);
  if (g) { parseLines(g, appKV); g.close(); Serial.println("[cfg] impostazioni TABSdr lette"); }
  langEn() = (S.lang >= 0) ? (S.lang == 1) : S.suiteEn;
  if (!S.locator.length()) S.locator = S.suiteLocator;
  // primo avvio: il ricevitore confermato sul campo come primo preferito
  if (S.favCount == 0 && !SD.exists(APP_CFG_PATH) && !SD.exists(APP_CFG_OLD)) {
    S.favs[0].name = "82.85.225.234 (IT)"; S.favs[0].host = "82.85.225.234"; S.favs[0].port = 8073; S.favCount = 1;
  }
}

inline bool settingsSave() {
  if (!S.sdOk) return false;
  const char *tmp = "/tabsdr.tmp";
  SD.remove(tmp);
  File f = SD.open(tmp, FILE_WRITE);
  if (!f) return false;
  f.printf("# TABSdr %s - impostazioni\n", APP_VERSION);
  if (S.lang >= 0) f.printf("LANG=%s\n", S.lang == 1 ? "EN" : "IT");
  if (S.locator.length()) f.printf("LOC=%s\n", S.locator.c_str());
  f.printf("VOL=%u\nROTMODE=%u\nSTEP=%u\nAUTO=%d\nCWDEC=%d\nBAND=%u\n",
           S.volume, S.rotMode, S.stepIdx, S.autoMode ? 1 : 0, S.cwDecoder ? 1 : 0, S.band);
  f.printf("BWSSB=%u\nBWCW=%u\nBWAM=%u\nPITCH=%d\n", S.bwSsb, S.bwCw, S.bwAm, cwPitch());
  f.printf("OUT=%u\nHPINV=%d\nPITCHAUTO=%d\n", S.audioOut, S.hpInvert ? 1 : 0, cwPitchAuto() ? 1 : 0);
  f.printf("LASTHOST=%s\nLASTPORT=%u\nLASTNAME=%s\n", S.lastHost.c_str(), S.lastPort, S.lastName.c_str());
  for (int i = 0; i < MAX_WIFI; i++) {
    f.printf("WIFI%d_SSID=%s\n", i + 1, S.own[i].ssid.c_str());
    f.printf("WIFI%d_PASS=%s\n", i + 1, S.own[i].pass.c_str());
  }
  for (int b = 0; b < N_BANDS; b++) f.printf("BF%d=%.2f\nBM%d=%u\n", b, S.bandFreq[b], b, S.bandMode[b]);
  for (int i = 0; i < S.favCount; i++)
    f.printf("FAV%d=%s|%s|%u\n", i, S.favs[i].name.c_str(), S.favs[i].host.c_str(), S.favs[i].port);
  f.close();
  SD.remove(APP_CFG_PATH);
  return SD.rename(tmp, APP_CFG_PATH);
}

// Aggiunge (o sposta in cima) un ricevitore nei preferiti
inline void favAdd(const String &name, const String &host, uint16_t port) {
  int found = -1;
  for (int i = 0; i < S.favCount; i++)
    if (S.favs[i].host == host && S.favs[i].port == port) { found = i; break; }
  FavHost fh; fh.name = name; fh.host = host; fh.port = port;
  int last = (found >= 0) ? found : (S.favCount < MAX_FAVS ? S.favCount++ : MAX_FAVS - 1);
  for (int i = last; i > 0; i--) S.favs[i] = S.favs[i - 1];
  S.favs[0] = fh;
}

inline bool wifiHasAny() {
  for (int i = 0; i < MAX_WIFI; i++) if (S.wifi[i].ssid.length() || S.own[i].ssid.length()) return true;
  return false;
}

// Password nota per una rete (prima quelle di TABSdr, poi quelle della Suite)
inline bool wifiKnown(const String &ssid, String *pass = nullptr) {
  for (int i = 0; i < MAX_WIFI; i++) if (S.own[i].ssid.length() && S.own[i].ssid == ssid) { if (pass) *pass = S.own[i].pass; return true; }
  for (int i = 0; i < MAX_WIFI; i++) if (S.wifi[i].ssid.length() && S.wifi[i].ssid == ssid) { if (pass) *pass = S.wifi[i].pass; return true; }
  return false;
}

// Salva una rete tra quelle di TABSdr: in cima all'elenco, togliendo un
// eventuale doppione; se l'elenco e' pieno esce la meno recente.
inline void wifiSaveOwn(const String &ssid, const String &pass) {
  int found = -1;
  for (int i = 0; i < MAX_WIFI; i++) if (S.own[i].ssid == ssid) { found = i; break; }
  int last = (found >= 0) ? found : MAX_WIFI - 1;
  for (int i = last; i > 0; i--) S.own[i] = S.own[i - 1];
  S.own[0].ssid = ssid; S.own[0].pass = pass;
}

inline void wifiForgetOwn(int idx) {
  if (idx < 0 || idx >= MAX_WIFI) return;
  for (int i = idx; i < MAX_WIFI - 1; i++) S.own[i] = S.own[i + 1];
  S.own[MAX_WIFI - 1] = WifiCred();
}

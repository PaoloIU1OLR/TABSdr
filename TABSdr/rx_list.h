// TABSdr - rx_list.h
// Elenco pubblico dei ricevitori web. Si scarica dal file dati della mappa
// pubblica rx.linkfanel.net (progetto open source "dyatlov"), che lo
// rigenera ogni 30 minuti e lo pubblica apposta per essere letto dalle mappe.
// (La pagina originale dell'elenco ora ha una schermata anti-automazione: non
// la si usa e non la si aggira.) Formato, un campo per riga:
//   var ... = [ {  "name":"...",  "users":"2",  "users_max":"8",
//                  "gps":"(45.07, 7.68)",  "loc":"...",  "offline":"no",
//                  "status":"active",  "bands":"0-30000000",
//                  "url":"http://host:8073"  }, ... ];
// Il file e' grande (~900 KB): si legge riga per riga senza tenerlo in
// memoria e si salva solo il riassunto su SD (/tabsdr_list.txt). Si scarica
// solo quando l'utente lo chiede (o la prima volta), mai in automatico.

#pragma once
#include <Arduino.h>
#include <SD.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <math.h>
#include "app_config.h"

#define PUB_MAX 1500
#define PUB_CACHE "/tabsdr_list.txt"
#define PUB_URL "http://rx.linkfanel.net/kiwisdr_com.js"

struct PubRx {
  char name[56];
  char host[64];
  uint16_t port;
  float lat, lon;     // NAN se il ricevitore non ha posizione GPS
  uint8_t users, umax;
  char loc[40];
};

static PubRx *pub = nullptr;
static int pubCount = 0;

inline bool pubAlloc() {
  if (pub) return true;
  pub = (PubRx *)heap_caps_malloc(sizeof(PubRx) * PUB_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return pub != nullptr;
}

// --- geografia -------------------------------------------------------------
// Locatore Maidenhead (4 o 6 caratteri) -> centro del quadrato, gradi
inline bool locatorToLatLon(const String &locIn, float &lat, float &lon) {
  String l = locIn; l.trim(); l.toUpperCase();
  if (l.length() < 4) return false;
  if (l[0] < 'A' || l[0] > 'R' || l[1] < 'A' || l[1] > 'R' || !isDigit(l[2]) || !isDigit(l[3])) return false;
  lon = (l[0] - 'A') * 20.0f - 180.0f + (l[2] - '0') * 2.0f;
  lat = (l[1] - 'A') * 10.0f - 90.0f + (l[3] - '0') * 1.0f;
  if (l.length() >= 6 && l[4] >= 'A' && l[4] <= 'X' && l[5] >= 'A' && l[5] <= 'X') {
    lon += (l[4] - 'A') * (2.0f / 24.0f) + 1.0f / 24.0f;
    lat += (l[5] - 'A') * (1.0f / 24.0f) + 0.5f / 24.0f;
  } else { lon += 1.0f; lat += 0.5f; }
  return true;
}

inline float distKm(float la1, float lo1, float la2, float lo2) {
  const float R = 6371.0f, D = 0.0174532925f;
  float dla = (la2 - la1) * D, dlo = (lo2 - lo1) * D;
  float a = sinf(dla / 2) * sinf(dla / 2) + cosf(la1 * D) * cosf(la2 * D) * sinf(dlo / 2) * sinf(dlo / 2);
  return 2 * R * atan2f(sqrtf(a), sqrtf(1 - a));
}

enum PubRegion : uint8_t { PR_IT = 1, PR_EU = 2, PR_NA = 4, PR_SA = 8, PR_AS = 16, PR_OC = 32, PR_AF = 64 };

static bool icontains(const char *hay, const char *needle) {
  size_t n = strlen(needle);
  for (const char *p = hay; *p; p++) if (strncasecmp(p, needle, n) == 0) return true;
  return false;
}

inline uint8_t pubRegion(const PubRx &r) {
  uint8_t m = 0;
  bool hasPos = !isnan(r.lat) && !isnan(r.lon);
  if (icontains(r.loc, "ital") || icontains(r.name, "italy") || icontains(r.name, "italia")) m |= PR_IT | PR_EU;
  if (!hasPos) return m;
  float la = r.lat, lo = r.lon;
  // Italia: riquadro grezzo, escludendo i paesi confinanti citati nella posizione
  if (la > 36.5f && la < 47.1f && lo > 6.6f && lo < 18.6f &&
      !icontains(r.loc, "fran") && !icontains(r.loc, "switz") && !icontains(r.loc, "suisse") &&
      !icontains(r.loc, "austri") && !icontains(r.loc, "sloven") && !icontains(r.loc, "croat") &&
      !icontains(r.loc, "hrvat") && !icontains(r.loc, "tunis") && !icontains(r.loc, "malta") &&
      !icontains(r.loc, "monaco") && !icontains(r.loc, "bosn") && !icontains(r.loc, "montenegro") &&
      !icontains(r.loc, "albania"))
    m |= PR_IT;
  if (la > 34.0f && la < 72.0f && lo > -25.0f && lo < 45.0f) m |= PR_EU;
  else if (la >= 13.0f && lo > -170.0f && lo < -50.0f) m |= PR_NA;
  else if (la < 13.0f && lo > -95.0f && lo < -30.0f) m |= PR_SA;
  else if (la > -37.0f && la <= 34.0f && lo > -20.0f && lo < 52.0f) m |= PR_AF;
  else if ((la < -10.0f && lo > 110.0f) || lo < -150.0f || (la < 0 && lo > 150.0f)) m |= PR_OC;
  else if (lo >= 25.0f) m |= PR_AS;
  return m;
}

// --- cache su SD -------------------------------------------------------------
static void pubSanitize(char *s) { for (; *s; s++) if (*s == '|' || *s == '\n' || *s == '\r') *s = ' '; }

inline bool pubSaveCache() {
  File f = SD.open(PUB_CACHE, FILE_WRITE);
  if (!f) return false;
  for (int i = 0; i < pubCount; i++) {
    PubRx &r = pub[i];
    f.printf("%s|%s|%u|%.4f|%.4f|%u|%u|%s\n", r.name, r.host, r.port, r.lat, r.lon, r.users, r.umax, r.loc);
  }
  f.close();
  return true;
}

inline int pubLoadCache() {
  if (!pubAlloc()) return 0;
  pubCount = 0;
  File f = SD.open(PUB_CACHE, FILE_READ);
  if (!f) return 0;
  char line[256];
  while (f.available() && pubCount < PUB_MAX) {
    int n = f.readBytesUntil('\n', line, sizeof(line) - 1);
    line[n] = 0;
    char *fld[8]; int k = 0; char *p = line;
    fld[k++] = p;
    while (*p && k < 8) { if (*p == '|') { *p = 0; fld[k++] = p + 1; } p++; }
    if (k < 8) continue;
    PubRx &r = pub[pubCount];
    strlcpy(r.name, fld[0], sizeof(r.name));
    strlcpy(r.host, fld[1], sizeof(r.host));
    r.port = (uint16_t)atoi(fld[2]);
    r.lat = (strncmp(fld[3], "nan", 3) == 0) ? NAN : atof(fld[3]);
    r.lon = (strncmp(fld[4], "nan", 3) == 0) ? NAN : atof(fld[4]);
    r.users = (uint8_t)atoi(fld[5]); r.umax = (uint8_t)atoi(fld[6]);
    strlcpy(r.loc, fld[7], sizeof(r.loc));
    if (r.host[0] && r.port) pubCount++;
  }
  f.close();
  Serial.printf("[list] %d ricevitori dalla cache SD\n", pubCount);
  return pubCount;
}

// --- elenco di scorta, incluso nel firmware -------------------------------------
// Ricevitori italiani presi dall'elenco pubblico il 05/12/2026: servono finche'
// l'elenco non e' stato scaricato almeno una volta (o senza internet per il
// download). Utenti a 0: il numero vero si vede solo nell'elenco scaricato.
struct BuiltinRx { const char *name, *host; uint16_t port; float lat, lon; const char *loc; };
static const BuiltinRx BUILTIN_RX[] = {
  { "ARI Isola d'Ischia M.te Epomeo", "82.85.225.234", 8073, 40.730f, 13.902f, "Ischia, Italy" },
  { "KiwiSDR Alvito (solare)", "iz6198swl.proxy.kiwisdr.com", 80, 41.695f, 13.759f, "Alvito, Italy" },
  { "IZ0INA Roma", "kiwisdr-iz0ina.ns0.it", 8073, 41.911f, 12.575f, "Rome, Italy" },
  { "IK8SUT Salerno", "21443.proxy.kiwisdr.com", 80, 40.688f, 14.771f, "Salerno, Italy" },
  { "IZ3EAW Padova", "iz3eaw.ddns.net", 8073, 45.363f, 11.937f, "Padova, Italy" },
  { "IW3HBX Noale", "sdr1.iw3hbx.uk", 80, 45.549f, 12.063f, "Noale, Italy" },
  { "I1FQH Casale Monferrato", "i1fqh.proxy.kiwisdr.com", 80, 45.130f, 8.470f, "Conzano, Italy" },
  { "IK1YRA Lago di Viverone", "21262.proxy.kiwisdr.com", 80, 45.430f, 8.060f, "Viverone, Italy" },
  { "I1CRA/IZ1GLG Cassine", "kiwisdr.briata.org", 8073, 44.779f, 8.531f, "Cassine, Italy" },
  { "Milano SDR", "milano1602.dyndns.org", 8073, 45.480f, 9.186f, "Milano, Italy" },
  { "IW2KPL Bergamo", "www.dxcluster.world", 8073, 45.690f, 9.660f, "Bergamo, Italy" },
  { "IK2BIY Botticino", "ik2biy.proxy.kiwisdr.com", 80, 45.709f, 10.213f, "Brescia, Italy" },
  { "IK4MTC Collecchio", "21887.proxy.kiwisdr.com", 80, 44.740f, 10.190f, "Collecchio, Italy" },
  { "I0080PR Parma Nord", "21882.proxy.kiwisdr.com", 80, 44.810f, 10.270f, "Parma, Italy" },
  { "IV3HZR Muggia 1", "21699.proxy.kiwisdr.com", 80, 45.610f, 13.740f, "Muggia, Italy" },
  { "IV3HZR Muggia 2", "93.43.217.147", 8075, 45.610f, 13.740f, "Muggia, Italy" },
  { "IZ6BYY Martinsicuro", "iz6byy.k1fm.us", 80, 42.880f, 13.894f, "Martinsicuro, Italy" },
  { "San Benedetto del Tronto", "fabrys.proxy.kiwisdr.com", 80, 42.980f, 13.870f, "San Benedetto, Italy" },
  { "Cagliari 1HS1322", "sergiocorda.synology.me", 28073, 39.224f, 9.134f, "Cagliari, Italy" },
  { "San Marino", "22416.proxy.kiwisdr.com", 80, 43.938f, 12.445f, "San Marino" },
};
#define N_BUILTIN_RX (int)(sizeof(BUILTIN_RX) / sizeof(BUILTIN_RX[0]))

inline void pubLoadBuiltin() {
  if (!pubAlloc()) return;
  pubCount = 0;
  for (int i = 0; i < N_BUILTIN_RX && i < PUB_MAX; i++) {
    PubRx &r = pub[pubCount++];
    memset(&r, 0, sizeof(r));
    strlcpy(r.name, BUILTIN_RX[i].name, sizeof(r.name));
    strlcpy(r.host, BUILTIN_RX[i].host, sizeof(r.host));
    r.port = BUILTIN_RX[i].port;
    r.lat = BUILTIN_RX[i].lat; r.lon = BUILTIN_RX[i].lon;
    r.users = 0; r.umax = 0;
    strlcpy(r.loc, BUILTIN_RX[i].loc, sizeof(r.loc));
  }
}

// --- download e lettura dell'elenco ---------------------------------------------
static void htmlUnescape(char *s) {
  static const struct { const char *e; char c; } E[] = { {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&#39;", '\''}, {"&apos;", '\''} };
  char *w = s;
  for (char *r = s; *r;) {
    bool done = false;
    if (*r == '&') for (auto &x : E) { size_t n = strlen(x.e); if (strncmp(r, x.e, n) == 0) { *w++ = x.c; r += n; done = true; break; } }
    if (!done) *w++ = *r++;
  }
  *w = 0;
}

// "http://host:port/..." -> host, port (8073 se manca la porta su http)
static bool parseRxUrl(const char *u, char *host, size_t hsz, uint16_t &port) {
  bool https = strncasecmp(u, "https://", 8) == 0;
  const char *p = strstr(u, "://");
  p = p ? p + 3 : u;
  size_t i = 0;
  while (*p && *p != ':' && *p != '/' && i < hsz - 1) host[i++] = *p++;
  host[i] = 0;
  if (!i) return false;
  if (*p == ':') port = (uint16_t)atoi(p + 1);
  else port = https ? 443 : 80;   // nell'elenco, senza porta = porta standard http
  return port != 0 && !https;   // i Kiwi via https non sono gestiti dal client a socket grezzo
}

// Scarica e analizza l'elenco. progress(n) viene chiamata ogni tanto con il
// numero di ricevitori letti finora (per aggiornare lo schermo).
inline int pubDownload(void (*progress)(int)) {
  if (!pubAlloc() || WiFi.status() != WL_CONNECTED) return -1;
  String url = PUB_URL;
  HTTPClient http;
  WiFiClient plain;
  NetworkClientSecure secure;
  secure.setInsecure();   // solo un elenco pubblico in lettura: nessun dato sensibile
  const char *hdrs[] = { "Location" };
  int code = -1;
  for (int hop = 0; hop < 4; hop++) {
    http.end();
    bool isHttps = url.startsWith("https://");
    bool ok = isHttps ? http.begin(secure, url) : http.begin(plain, url);
    if (!ok) return -1;
    http.setTimeout(15000);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    http.setUserAgent("TABSdr/" APP_VERSION " (IU1OLR)");
    http.collectHeaders(hdrs, 1);
    code = http.GET();
    Serial.printf("[list] GET %s -> %d\n", url.c_str(), code);
    if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
      String loc = http.header("Location");
      if (!loc.length()) break;
      if (loc.startsWith("/")) {   // redirect relativo
        int s = url.indexOf("://"); int e = url.indexOf('/', s + 3);
        loc = url.substring(0, e < 0 ? url.length() : e) + loc;
      }
      url = loc;
      continue;
    }
    break;
  }
  if (code != 200) { http.end(); return -1; }

  NetworkClient *st = http.getStreamPtr();
  int total = http.getSize();
  int readBytes = 0;
  int n = 0;
  bool inEntry = false, skip = false;
  PubRx cur;
  char line[640];
  long bandLo = -1, bandHi = -1;
  uint32_t lastData = millis();
  while ((http.connected() || st->available()) && (total < 0 || readBytes < total) && n < PUB_MAX) {
    if (!st->available()) {
      if (millis() - lastData > 15000) break;
      delay(5);
      continue;
    }
    lastData = millis();
    int len = st->readBytesUntil('\n', line, sizeof(line) - 1);
    readBytes += len + 1;
    line[len] = 0;
    char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (p[0] == '{') {   // inizio ricevitore
      inEntry = true; skip = false; bandLo = bandHi = -1;
      memset(&cur, 0, sizeof(cur));
      cur.lat = NAN; cur.lon = NAN; cur.umax = 4;
      continue;
    }
    if (!inEntry) continue;
    if (p[0] == '}') {   // fine ricevitore
      inEntry = false;
      if (bandLo >= 0 && bandHi - bandLo < 5000000) skip = true;   // non copre l'HF
      if (!skip && cur.host[0]) {
        if (!cur.name[0]) strlcpy(cur.name, cur.host, sizeof(cur.name));
        pub[n++] = cur;
        if (progress && (n % 25) == 0) progress(n);
      }
      continue;
    }
    // "chiave":"valore",
    if (p[0] != '"') continue;
    char *kEnd = strstr(p + 1, "\":\"");
    if (!kEnd) continue;
    *kEnd = 0;
    const char *key = p + 1;
    char *val = kEnd + 3;
    char *vEnd = strrchr(val, '"');
    if (!vEnd) continue;
    *vEnd = 0;
    if (!strcmp(key, "name")) { strlcpy(cur.name, val, sizeof(cur.name)); pubSanitize(cur.name); }
    else if (!strcmp(key, "users")) cur.users = (uint8_t)atoi(val);
    else if (!strcmp(key, "users_max")) cur.umax = (uint8_t)atoi(val);
    else if (!strcmp(key, "loc")) { strlcpy(cur.loc, val, sizeof(cur.loc)); pubSanitize(cur.loc); }
    else if (!strcmp(key, "gps")) { float a, b; if (sscanf(val, " (%f, %f)", &a, &b) == 2 || sscanf(val, "%f %f", &a, &b) == 2) { cur.lat = a; cur.lon = b; } }
    else if (!strcmp(key, "offline")) { if (!strcmp(val, "yes")) skip = true; }
    else if (!strcmp(key, "status")) { if (strcmp(val, "active") != 0) skip = true; }
    else if (!strcmp(key, "bands")) { sscanf(val, "%ld-%ld", &bandLo, &bandHi); }
    else if (!strcmp(key, "url")) { if (!parseRxUrl(val, cur.host, sizeof(cur.host), cur.port)) skip = true; }
  }
  http.end();
  Serial.printf("[list] %d ricevitori letti\n", n);
  if (n > 20) {   // sotto questa soglia e' quasi certamente una pagina cambiata: si tiene la cache
    pubCount = n;
    pubSaveCache();
  } else {
    // l'array e' stato sovrascritto in parte: si ricarica la cache (o la scorta)
    if (pubLoadCache() == 0) pubLoadBuiltin();
  }
  return n;
}

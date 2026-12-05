// KiwiSdr - kiwi_list.h
// Elenco pubblico dei ricevitori KiwiSDR, scaricato da http://kiwisdr.com/public/
// (la stessa pagina da cui rx.linkfanel.net costruisce la sua mappa).
// Formato della pagina (vedi kiwisdr_com-parse del progetto "dyatlov"):
//   <div class='cl-info'>
//   <!-- name=... -->  <!-- users=2 -->  <!-- users_max=4 -->
//   <!-- loc=... -->   <!-- gps=(45.07, 7.68) -->  <!-- offline=no --> ...
//   ...>http://host:8073</a>
// La pagina e' grande (centinaia di ricevitori): si legge riga per riga senza
// tenerla in memoria, e si salva solo il riassunto su SD (/kiwisdr_list.txt),
// cosi' all'avvio successivo l'elenco c'e' anche prima di riscaricarlo.

#pragma once
#include <Arduino.h>
#include <SD.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <math.h>
#include "app_config.h"

#define PUB_MAX 1500
#define PUB_CACHE "/kiwisdr_list.txt"
#define PUB_URL "http://kiwisdr.com/public/"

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

// --- download e lettura della pagina ------------------------------------------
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
  else port = https ? 443 : 8073;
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
    http.setUserAgent("KiwiSdr-Tab5/" APP_VERSION " (IU1OLR)");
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
    if (strstr(line, "<div class='cl-info'>")) {
      inEntry = true; skip = false;
      memset(&cur, 0, sizeof(cur));
      cur.lat = NAN; cur.lon = NAN; cur.umax = 4;
      continue;
    }
    if (!inEntry) continue;
    char *c = strstr(line, "<!-- ");
    if (c) {
      char *eq = strchr(c + 5, '=');
      char *end = strstr(c, " -->");
      if (eq && end && eq < end) {
        *eq = 0; *end = 0;
        const char *key = c + 5, *val = eq + 1;
        if (!strcmp(key, "name")) { strlcpy(cur.name, val, sizeof(cur.name)); htmlUnescape(cur.name); pubSanitize(cur.name); }
        else if (!strcmp(key, "users")) cur.users = (uint8_t)atoi(val);
        else if (!strcmp(key, "users_max")) cur.umax = (uint8_t)atoi(val);
        else if (!strcmp(key, "loc")) { strlcpy(cur.loc, val, sizeof(cur.loc)); htmlUnescape(cur.loc); pubSanitize(cur.loc); }
        else if (!strcmp(key, "gps")) { float a, b; if (sscanf(val, " (%f, %f)", &a, &b) == 2 || sscanf(val, "%f %f", &a, &b) == 2) { cur.lat = a; cur.lon = b; } }
        else if (!strcmp(key, "offline")) { if (!strcmp(val, "yes")) skip = true; }
        else if (!strcmp(key, "status")) { if (!strcmp(val, "offline") || !strcmp(val, "inactive")) skip = true; }
      }
      continue;
    }
    char *a = strstr(line, "</a>");
    if (a) {
      *a = 0;
      char *gt = strrchr(line, '>');
      if (gt && !skip && parseRxUrl(gt + 1, cur.host, sizeof(cur.host), cur.port)) {
        if (!cur.name[0]) strlcpy(cur.name, cur.host, sizeof(cur.name));
        pub[n++] = cur;
        if (progress && (n % 25) == 0) progress(n);
      }
      inEntry = false;
    }
  }
  http.end();
  Serial.printf("[list] %d ricevitori letti\n", n);
  if (n > 20) {   // sotto questa soglia e' quasi certamente una pagina cambiata: si tiene la cache
    pubCount = n;
    pubSaveCache();
  } else {
    pubLoadCache();   // l'array e' stato sovrascritto in parte: si ricarica la cache
  }
  return n;
}

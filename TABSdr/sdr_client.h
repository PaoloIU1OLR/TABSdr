// TABSdr - sdr_client.h
// Client per ricevitori web (protocollo KiwiSDR) per il Tab5. Protocollo PORTATO da ADV SDR (Cardputer ADV),
// dove e' stato verificato sul campo riga per riga (vedi i commenti storici
// nel kiwi_client.h di ADV SDR): WebSocket a socket grezzo (niente libreria
// WebSockets, che i Kiwi pubblici rifiutano), audio ADPCM, keepalive ogni
// secondo, redirect seguiti, riconnessione automatica.
//
// Differenze rispetto ad ADV SDR:
//  - Tutta la rete e l'audio girano in un TASK FreeRTOS dedicato (core 0):
//    loop() puo' disegnare lo schermo quanto vuole senza far saltare l'audio.
//    L'interfaccia comunica col task solo tramite richieste (kiwiRequest*)
//    e variabili di stato in sola lettura (kiwiState, kiwiRssiDbm, ...).
//  - Uscita audio su M5.Speaker (M5Unified) con 3 buffer a rotazione: un
//    blocco si accoda solo quando l'altoparlante ne ha meno di 2 in coda
//    (regola indicata nella documentazione di Speaker_Class.hpp), quindi il
//    ritmo lo detta l'hardware e non un timer.
//  - Decoder CW (cw_decoder.h di CW Assist) alimentato direttamente
//    dall'audio del Kiwi, ricampionato da 12 kHz a 8 kHz.

#pragma once
#include <M5Unified.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <esp_system.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "app_config.h"
#include "cw_decoder.h"

// ======================= stato condiviso con l'interfaccia ===================
enum KiwiState : uint8_t { KS_IDLE = 0, KS_CONNECTING, KS_RECEIVING, KS_RETRY_WAIT };
static volatile uint8_t kiwiState = KS_IDLE;
static volatile float   kiwiRssiDbm = -127.0f;
static volatile bool    kiwiAudioFlowing = false;   // arrivano frame SND
static volatile int     kiwiUnderruns = 0;          // diagnostica: buchi nell'audio
static char kiwiStatusMsg[64] = "";                 // scritto dal task, letto dall'interfaccia

// Sintonia (scritta dall'interfaccia, letta dal task quando kiwiTuneDirty)
static volatile float   kiwiFreqKhz = 7100.0f;
static volatile uint8_t kiwiMode = M_LSB;
static volatile int     kiwiLowCut = -2700, kiwiHighCut = -200;
static volatile bool    kiwiTuneDirty = false;
// Cio' che si manda davvero al ricevitore: in CW si usa USB spostato della
// nota (frequenza mostrata = frequenza del segnale, come sulle radio).
static volatile float   kiwiSendFreqKhz = 7100.0f;
static const char *volatile kiwiSendMode = "lsb";

// Decoder CW
static volatile bool kiwiCwDecodeOn = false;
static volatile bool kiwiCwReset = false;
static volatile float kiwiCwWpm = 0, kiwiCwSnr = 0, kiwiCwTone = 0;
static volatile bool kiwiCwKey = false;
// coda caratteri decodificati: un solo scrittore (task) e un solo lettore (loop)
#define CWQ_SIZE 512
static char cwQ[CWQ_SIZE];
static volatile uint16_t cwQHead = 0, cwQTail = 0;

inline int kiwiCwRead(char *out, int max) {
  int k = 0;
  while (cwQTail != cwQHead && k < max) { out[k++] = cwQ[cwQTail]; cwQTail = (cwQTail + 1) % CWQ_SIZE; }
  return k;
}

// Spettro (connessione W/F): bin 0-255 (dBm circa = valore - 255)
#define KIWI_WF_BINS 1024
static volatile uint8_t kiwiWfBins[KIWI_WF_BINS];
static volatile int kiwiWfCount = 0;
static volatile uint32_t kiwiWfSeq = 0;
static volatile bool kiwiWfAvailable = false;
static volatile int kiwiWfZoom = 9;                 // span = 30 MHz / 2^zoom (9 = circa 59 kHz)
static volatile float kiwiWfCenterKhz = 0, kiwiWfSpanKhz = 0;

// Richieste dall'interfaccia al task
static volatile bool kiwiReqConnect = false;
static volatile bool kiwiReqDisconnect = false;
static char kiwiReqHost[64];
static volatile uint16_t kiwiReqPort = 8073;

// Imposta modo + banda passante + frequenza (chiamata dall'interfaccia)
inline void kiwiSetTuning(float khz, uint8_t mode, int bwHz) {
  int lo, hi;
  switch (mode) {
    case M_LSB: lo = -(SSB_LOW_CUT + bwHz); hi = -SSB_LOW_CUT; break;
    case M_USB: lo = SSB_LOW_CUT; hi = SSB_LOW_CUT + bwHz; break;
    case M_CW:  lo = CW_PITCH - bwHz / 2; hi = CW_PITCH + bwHz / 2; if (lo < 50) lo = 50; break;   // in USB, centrato sulla nota
    default:    lo = -bwHz / 2; hi = bwHz / 2; break;
  }
  kiwiFreqKhz = khz; kiwiMode = mode; kiwiLowCut = lo; kiwiHighCut = hi;
  if (mode == M_CW) { kiwiSendMode = "usb"; kiwiSendFreqKhz = khz - CW_PITCH / 1000.0f; }
  else { kiwiSendMode = MODE_KIWI[mode]; kiwiSendFreqKhz = khz; }
  kiwiTuneDirty = true;
}

inline void kiwiRequestConnect(const char *host, uint16_t port) {
  strlcpy(kiwiReqHost, host, sizeof(kiwiReqHost));
  kiwiReqPort = port;
  kiwiReqDisconnect = false;
  kiwiReqConnect = true;
}
inline void kiwiRequestDisconnect() { kiwiReqConnect = false; kiwiReqDisconnect = true; }

// ============================ parte privata del task ========================
namespace kiwi_ {

static char hostBuf[64];
static uint16_t portBuf = 8073;
static bool wantRetry = false;
static uint32_t discAt = 0;
static const uint32_t RETRY_MS = 4000;
static int sndDebugLeft = 5;

static inline void setStatus(const char *s) { strlcpy(kiwiStatusMsg, s, sizeof(kiwiStatusMsg)); }

// Rispetto per chi gestisce i ricevitori (v0.4): se il ricevitore dice che e'
// pieno NON si riprova da soli; se la connessione cade si riprova con attese
// sempre piu' lunghe (4, 8, 16, 32, 60 s) e dopo 6 tentativi ci si ferma.
static bool busyRefused = false;
static int retryCount = 0;
static const int RETRY_MAX = 6;
static uint32_t retryDelay() { uint32_t d = RETRY_MS << (retryCount > 4 ? 4 : retryCount); return d > 60000 ? 60000 : d; }
static void scheduleRetry(const char *msg) {
  if (busyRefused) {
    setStatus(T("Ricevitore pieno: scegline un altro dall'elenco", "Receiver full: pick another one from the list"));
    wantRetry = false; kiwiState = KS_IDLE; return;
  }
  if (retryCount >= RETRY_MAX) {
    setStatus(T("Ricevitore non raggiungibile: scegline un altro", "Receiver unreachable: pick another one"));
    wantRetry = false; kiwiState = KS_IDLE; return;
  }
  setStatus(msg);
  wantRetry = true; discAt = millis(); kiwiState = KS_RETRY_WAIT;
}

// ---------- IMA-ADPCM (identico ad ADV SDR) ----------
static int32_t adpPred = 0, adpIndex = 0;
static bool adpFirst = true;
static inline void adpcmReset() { adpPred = 0; adpIndex = 0; adpFirst = true; }
static inline int16_t adpcmOne(uint8_t code) {
  static const int16_t STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73,
    80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494,
    544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499,
    2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
  static const int8_t ADJ[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
  int32_t step = STEP[adpIndex];
  int32_t diff = step >> 3;
  if (code & 1) diff += step >> 2;
  if (code & 2) diff += step >> 1;
  if (code & 4) diff += step;
  if (code & 8) diff = -diff;
  adpPred += diff;
  if (adpPred > 32767) adpPred = 32767;
  if (adpPred < -32768) adpPred = -32768;
  adpIndex += ADJ[code & 7];
  if (adpIndex < 0) adpIndex = 0;
  if (adpIndex > 88) adpIndex = 88;
  return (int16_t)adpPred;
}

// ---------- cuscinetto audio (anello in PSRAM-free RAM interna) ----------
// 12 kHz mono. CHUNK = 40 ms, avvio dopo 200 ms di scorta (il Tab5 ha RAM
// in abbondanza: un cuscinetto piu' grande di quello del Cardputer copre
// meglio i ricevitori lontani). Tetto 2 s, oltre si scarta.
static const int SR = 12000;
static const int CHUNK = 480;
static const int TARGET = SR / 5;
static const int RING_CAP = SR * 2;
static int16_t *ring = nullptr;
static int ringHead = 0, ringTail = 0, ringCount = 0;
static bool playing = false;
static int16_t chunkBuf[3][CHUNK];
static int chunkIdx = 0;
// --- livello audio automatico (v0.5) ---
// In CW l'audio arrivava bassissimo e distorto anche al 100%: il filtro
// stretto lascia passare poca energia (livello basso) e i picchi del tono,
// moltiplicati per l'amplificazione dell'altoparlante del Tab5 (x4 in
// M5Unified), andavano in saturazione. Qui un controllo automatico porta
// sempre il segnale a un livello fisso (attacco immediato, rilascio lento)
// con un limitatore morbido: il volume del Tab5 diventa davvero il volume.
static float agcEnv = 1000.0f, agcGain = 1.0f;
static const float AGC_TARGET = 5500.0f;   // picco desiderato (x4 dell'altoparlante = vicino al fondo scala)
static const float AGC_MAX_GAIN = 16.0f;   // +24 dB al massimo, per non gonfiare il fruscio
static const float AGC_LIMIT = 6500.0f;    // oltre questo il limitatore arrotonda i picchi (massimo 8000)
static inline int16_t agcProcess(int16_t in) {
  float x = in, a = fabsf(x);
  agcEnv = (a > agcEnv) ? a : agcEnv * 0.99985f;          // inviluppo: sale subito, scende in ~0,5 s
  float target = AGC_TARGET / (agcEnv < 50.0f ? 50.0f : agcEnv);
  if (target > AGC_MAX_GAIN) target = AGC_MAX_GAIN;
  agcGain += (target < agcGain ? 0.05f : 0.0008f) * (target - agcGain);   // giu' veloce, su lento
  float y = x * agcGain;
  float ay = fabsf(y);
  if (ay > AGC_LIMIT) {   // limitatore morbido
    float over = (ay - AGC_LIMIT) / 3000.0f;
    ay = AGC_LIMIT + 1500.0f * over / (1.0f + over);
    y = (y < 0) ? -ay : ay;
  }
  return (int16_t)y;
}

static inline void audioReset() {
  ringHead = ringTail = ringCount = 0;
  playing = false;
}

static inline void audioPush(const int16_t *s, int n) {
  if (ringCount + n > RING_CAP) return;   // pieno: meglio perdere un blocco che sfasare
  for (int i = 0; i < n; i++) { ring[ringTail] = s[i]; ringTail = (ringTail + 1) % RING_CAP; }
  ringCount += n;
}

static inline void audioService() {
  if (!playing) {
    if (ringCount < TARGET) return;
    playing = true;
  }
  // l'altoparlante tiene al massimo 2 blocchi in coda per canale: si
  // accoda solo se c'e' posto, cosi' il ritmo lo da' l'uscita I2S
  while (M5.Speaker.isPlaying(0) < 2) {
    if (ringCount < CHUNK) {
      if (M5.Speaker.isPlaying(0) == 0) { playing = false; kiwiUnderruns++; }
      return;
    }
    int16_t *c = chunkBuf[chunkIdx];
    chunkIdx = (chunkIdx + 1) % 3;
    for (int i = 0; i < CHUNK; i++) { c[i] = ring[ringHead]; ringHead = (ringHead + 1) % RING_CAP; }
    ringCount -= CHUNK;
    M5.Speaker.playRaw(c, CHUNK, SR, false, 1, 0, false);
  }
}

// ---------- decoder CW: 12 kHz -> 24 kHz (zeri) -> filtro + /3 -> 8 kHz ----------
static cwdec::Decim6 cwDecim;
static cwdec::Decoder cwDec;
static int16_t cwUp[8192];
static int16_t cwOut[3000];

static inline void cwBegin() {
  cwDecim.begin(3, 24000.0f);
  cwDec.begin(8000.0f, (float)CW_PITCH, 20);
  cwDec.setToneMode(cwPitchAuto() ? cwdec::Decoder::TONE_AUTO : cwdec::Decoder::TONE_NEAR);
}

static inline void cwFeed(const int16_t *pcm, int n) {
  if (n * 2 > (int)(sizeof(cwUp) / sizeof(cwUp[0]))) n = sizeof(cwUp) / sizeof(cwUp[0]) / 2;
  for (int i = 0; i < n; i++) {
    int32_t v = pcm[i] * 2;
    if (v > 32767) v = 32767;
    if (v < -32768) v = -32768;
    cwUp[2 * i] = (int16_t)v;
    cwUp[2 * i + 1] = 0;
  }
  int m = cwDecim.process(cwUp, n * 2, cwOut);
  cwDec.process(cwOut, m);
  char tmp[64];
  int k = cwDec.read(tmp, sizeof(tmp));
  for (int i = 0; i < k; i++) {
    uint16_t nx = (cwQHead + 1) % CWQ_SIZE;
    if (nx == cwQTail) break;   // coda piena: l'interfaccia e' indietro
    cwQ[cwQHead] = tmp[i];
    cwQHead = nx;
  }
  kiwiCwWpm = cwDec.wpm();
  kiwiCwSnr = cwDec.snrDb();
  kiwiCwTone = cwDec.toneHz();
  kiwiCwKey = cwDec.keyDown() && !cwDec.squelched();
}

// ---------- connessione WebSocket generica (audio SND e spettro W/F) ----------
// Il parser dei frame e' lo stesso di ADV SDR, raccolto in una struttura cosi'
// serve per entrambe le connessioni senza duplicare il codice.
struct WsConn {
  WiFiClient cl;
  bool connected = false;
  uint32_t lastKeepalive = 0;
  // parser
  uint8_t st = 0, hdr[2], ext[8], hdrHave = 0, extNeed = 0, extHave = 0;
  uint8_t op = 0, fin = 0, masked = 0, mkey[4];
  uint32_t len = 0, got = 0;
  uint8_t rx[4096];
  size_t rxLen = 0;
  uint8_t ctl[128];
  void reset() { st = 0; hdrHave = 0; rxLen = 0; }
};
static WsConn snd, wf;

// ---------- spettro (W/F) ----------
static volatile bool wfEnabled = true;
static volatile bool wfDirtyZoom = false;
static float wfSentCf = -1;
static int wfDebugLeft = 3;

static void handleMsg(uint8_t *p, size_t n) {
  char buf[200];
  size_t k = n < sizeof(buf) - 1 ? n : sizeof(buf) - 1;
  memcpy(buf, p, k); buf[k] = 0;
  Serial.printf("[rx-msg] %s\n", buf);
  if (strstr(buf, "too_busy=1")) busyRefused = true;
  if (strstr(buf, "too_busy=1")) setStatus(T("Server occupato (tutti gli slot pieni)", "Server busy (all slots in use)"));
  else if (strstr(buf, "down=1")) setStatus(T("Ricevitore in manutenzione", "Receiver down for maintenance"));
  else if (strstr(buf, "badp=1")) setStatus(T("Il ricevitore chiede una password", "This receiver requires a password"));
  else if (strstr(buf, "redirect")) setStatus(T("Il ricevitore chiede un redirect", "The receiver asked for a redirect"));
}

static void handleSnd(uint8_t *p, size_t n) {
  if (sndDebugLeft > 0) { sndDebugLeft--; Serial.printf("[rx-snd] len=%u flags=%02X\n", (unsigned)n, n ? p[0] : 0); }
  if (n < 7) return;
  uint8_t flags = p[0];
  uint16_t sm = (uint16_t(p[5]) << 8) | p[6];
  kiwiRssiDbm = sm * 0.1f - 127.0f;
  kiwiAudioFlowing = true;
  retryCount = 0;   // audio arrivato: la connessione funziona
  uint8_t *s = p + 7;
  size_t sb = n - 7;
  static int16_t pcm[4096];
  size_t ns;
  if (flags & 0x10) {   // ADPCM: 1 byte -> 2 campioni
    bool skip = adpFirst; adpFirst = false;
    if (sb > 2048) sb = 2048;
    for (size_t i = 0; i < sb; i++) { pcm[2 * i] = adpcmOne(s[i] & 0x0F); pcm[2 * i + 1] = adpcmOne(s[i] >> 4); }
    ns = sb * 2;
    if (skip) return;
  } else {              // PCM 16 bit big endian
    ns = sb / 2;
    if (ns > 4096) ns = 4096;
    for (size_t i = 0; i < ns; i++) pcm[i] = (int16_t)((uint16_t(s[2 * i]) << 8) | s[2 * i + 1]);
  }
  if (!ns) return;
  if (kiwiCwDecodeOn && kiwiMode == M_CW) cwFeed(pcm, (int)ns);
  for (size_t i = 0; i < ns; i++) pcm[i] = agcProcess(pcm[i]);
  audioPush(pcm, (int)ns);
}

// Frame "W/F": dopo il tag, 1 byte + 12 byte di header (x_bin, flags/zoom,
// seq: 3 interi a 32 bit), poi i bin da 1 byte. Header di 13 byte gia'
// confermato sul campo con ADV SDR, e uguale a kiwiclient (_process_wf).
// Con "SET maxdb=0 mindb=-100" e wf_comp=0: dBm circa = valore - 255.
static void handleWf(uint8_t *p, size_t n) {
  if (wfDebugLeft > 0) { wfDebugLeft--; Serial.printf("[rx-wf] len=%u\n", (unsigned)n); }
  if (n <= 13) return;
  size_t nb = n - 13;
  if (nb > KIWI_WF_BINS) nb = KIWI_WF_BINS;
  memcpy((void *)kiwiWfBins, p + 13, nb);
  kiwiWfCount = (int)nb;
  kiwiWfSeq++;
}

static bool sendFrame(WsConn &c, uint8_t op, const uint8_t *p, size_t n) {
  if (!c.connected && op != 8) return false;
  uint8_t buf[320];
  if (n > 300) return false;
  size_t o = 0;
  buf[o++] = 0x80 | op;
  if (n < 126) buf[o++] = 0x80 | (uint8_t)n;
  else { buf[o++] = 0x80 | 126; buf[o++] = (uint8_t)(n >> 8); buf[o++] = (uint8_t)n; }
  uint32_t r = esp_random();
  uint8_t k[4] = { (uint8_t)r, (uint8_t)(r >> 8), (uint8_t)(r >> 16), (uint8_t)(r >> 24) };
  memcpy(buf + o, k, 4); o += 4;
  for (size_t i = 0; i < n; i++) buf[o + i] = p[i] ^ k[i & 3];
  o += n;
  return c.cl.write(buf, o) == o;
}
static inline void sendTxt(WsConn &c, const char *s) { sendFrame(c, 1, (const uint8_t *)s, strlen(s)); }

static int agcModeSent = -1;
static void sendTune() {
  char buf[120];
  // AGC del ricevitore secondo il modo: in CW soglia piu' bassa (-130 dBm),
  // altrimenti con il filtro stretto i segnali deboli restano sotto la soglia
  // e l'AGC non interviene (audio bassissimo).
  int agcMode = (kiwiMode == M_CW) ? 1 : 0;
  if (agcMode != agcModeSent) {
    agcModeSent = agcMode;
    sendTxt(snd, agcMode ? "SET agc=1 hang=0 thresh=-130 slope=6 decay=500 manGain=50"
                         : "SET agc=1 hang=1 thresh=-100 slope=3 decay=3000 manGain=50");
  }
  snprintf(buf, sizeof(buf), "SET mod=%s low_cut=%d high_cut=%d freq=%.3f",
           kiwiSendMode, (int)kiwiLowCut, (int)kiwiHighCut, (float)kiwiSendFreqKhz);
  sendTxt(snd, buf);
  Serial.printf("[rx] %s\n", buf);
}

// centro dello spettro = frequenza sintonizzata, tenuto dentro 0-30 MHz
static float wfCenter() {
  float span = 30000.0f / (float)(1 << kiwiWfZoom);
  float cf = kiwiFreqKhz;
  if (cf < span / 2) cf = span / 2;
  if (cf > 30000.0f - span / 2) cf = 30000.0f - span / 2;
  return cf;
}

static void sendWfZoom() {
  float cf = wfCenter();
  char buf[64];
  snprintf(buf, sizeof(buf), "SET zoom=%d cf=%.3f", (int)kiwiWfZoom, cf);
  sendTxt(wf, buf);
  wfSentCf = cf;
  kiwiWfCenterKhz = cf;
  kiwiWfSpanKhz = 30000.0f / (float)(1 << kiwiWfZoom);
}

// ---------- apertura: handshake HTTP minimale + redirect ----------
static void b64(const uint8_t *in, int n, char *out) {
  static const char T64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  int o = 0;
  for (int i = 0; i < n; i += 3) {
    uint32_t v = (uint32_t)in[i] << 16;
    if (i + 1 < n) v |= (uint32_t)in[i + 1] << 8;
    if (i + 2 < n) v |= in[i + 2];
    out[o++] = T64[(v >> 18) & 63]; out[o++] = T64[(v >> 12) & 63];
    out[o++] = (i + 1 < n) ? T64[(v >> 6) & 63] : '=';
    out[o++] = (i + 2 < n) ? T64[v & 63] : '=';
  }
  out[o] = 0;
}

// Apre la connessione WebSocket "c" su host:port/path. Segue fino a 3
// redirect; in caso di successo scrive l'indirizzo reale in outHost/outPort.
static bool openRaw(WsConn &c, const char *host, uint16_t port, const char *path,
                    char *outHost, size_t outHostSz, uint16_t *outPort) {
  char curHost[64]; uint16_t curPort = port; char curPath[64];
  strlcpy(curHost, host, sizeof(curHost));
  strlcpy(curPath, path, sizeof(curPath));
  WiFiClient &cl = c.cl;
  for (int hop = 0; hop < 3; hop++) {
    cl.stop();
    if (!cl.connect(curHost, curPort, 5000)) {
      Serial.printf("[rx] TCP non apre verso %s:%u\n", curHost, curPort);
      return false;
    }
    cl.setNoDelay(true);
    uint8_t rnd[16];
    for (int i = 0; i < 16; i += 4) { uint32_t r = esp_random(); memcpy(rnd + i, &r, 4); }
    char key[32]; b64(rnd, 16, key);
    char req[256];
    int n = snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
                     curPath, curHost, (unsigned)curPort, key);
    cl.write((const uint8_t *)req, n);

    char line[160]; size_t ll = 0; char loc[96] = "";
    bool gotStatus = false, isRedir = false, got101 = false;
    uint32_t t0 = millis();
    while (millis() - t0 < 5000) {
      if (!cl.available()) { if (!cl.connected()) break; vTaskDelay(2); continue; }
      int ch = cl.read();
      if (ch < 0 || ch == '\r') continue;
      if (ch == '\n') {
        line[ll] = 0;
        if (!gotStatus) {
          gotStatus = true;
          got101 = strstr(line, " 101") != nullptr;
          isRedir = strstr(line, " 301") || strstr(line, " 302") || strstr(line, " 307") || strstr(line, " 308");
          Serial.printf("[rx] handshake %s:%u%s -> \"%s\"\n", curHost, curPort, curPath, line);
        } else if (isRedir && strncasecmp(line, "Location:", 9) == 0) {
          const char *q = line + 9; while (*q == ' ') q++;
          strlcpy(loc, q, sizeof(loc));
        }
        if (ll == 0) break;
        ll = 0; continue;
      }
      if (ll < sizeof(line) - 1) line[ll++] = (char)ch;
    }
    if (got101) {
      if (outHost) strlcpy(outHost, curHost, outHostSz);
      if (outPort) *outPort = curPort;
      c.reset();
      c.connected = true;
      c.lastKeepalive = millis();
      return true;
    }
    if (isRedir && loc[0]) {
      cl.stop();
      const char *q = loc;
      const char *se = strstr(q, "://");
      if (se) q = se + 3; else if (q[0] == '/' && q[1] == '/') q += 2;
      if (q[0] != '/') {
        char hp[80]; size_t i = 0;
        while (*q && *q != '/' && i < sizeof(hp) - 1) hp[i++] = *q++;
        hp[i] = 0;
        char *colon = strchr(hp, ':');
        if (colon) { *colon = 0; curPort = (uint16_t)atoi(colon + 1); } else curPort = 80;
        strlcpy(curHost, hp, sizeof(curHost));
      }
      if (*q) strlcpy(curPath, q, sizeof(curPath));
      Serial.printf("[rx] redirect -> %s:%u%s\n", curHost, curPort, curPath);
      continue;
    }
    cl.stop();
    return false;
  }
  cl.stop();
  return false;
}

static void closeConn(WsConn &c) {
  if (c.connected) sendFrame(c, 8, (const uint8_t *)"\x03\xE8", 2);
  c.cl.stop();
  c.connected = false;
}

// Spettro: seconda connessione sullo STESSO identificativo temporale
// dell'audio (/kiwi/<ts>/SND e /kiwi/<ts>/W/F), come fa il browser: cosi'
// il Kiwi la considera lo stesso utente e non occupa un altro posto.
// (In ADV SDR si usava un numero diverso: probabile causa dei "server
// occupato" visti allora.) Se non si apre, l'audio continua lo stesso.
static uint32_t connTs = 0;

static void wfOpen() {
  if (!wfEnabled || !snd.connected) return;
  char path[48];
  snprintf(path, sizeof(path), "/kiwi/%lu/W/F", (unsigned long)connTs);
  char h[64]; uint16_t pt;
  if (!openRaw(wf, hostBuf, portBuf, path, h, sizeof(h), &pt)) {
    Serial.println("[rx] spettro non disponibile su questo ricevitore");
    kiwiWfAvailable = false;
    return;
  }
  kiwiWfAvailable = true;
  wfDebugLeft = 3;
  sendTxt(wf, "SET auth t=kiwi p=");
  sendTxt(wf, "SERVER DE CLIENT TABSDR W/F");
  sendWfZoom();
  sendTxt(wf, "SET maxdb=0 mindb=-100");
  sendTxt(wf, "SET wf_speed=3");
  sendTxt(wf, "SET wf_comp=0");
}

static void beginConnection(const char *host, uint16_t port) {
  closeConn(snd); closeConn(wf);
  kiwiAudioFlowing = false;
  kiwiWfAvailable = false;
  kiwiWfCount = 0;
  audioReset();
  adpcmReset();
  cwBegin();
  sndDebugLeft = 5;
  setStatus(T("Connessione...", "Connecting..."));
  kiwiState = KS_CONNECTING;
  strlcpy(hostBuf, host, sizeof(hostBuf));   // riserva per il riprovo (bug visto in ADV SDR)
  portBuf = port;

  if (WiFi.status() != WL_CONNECTED) {
    setStatus(T("WiFi non connesso, riprovo...", "WiFi not connected, retrying..."));
    wantRetry = true; discAt = millis(); kiwiState = KS_RETRY_WAIT;
    return;
  }
  connTs = millis();
  char path[48];
  snprintf(path, sizeof(path), "/kiwi/%lu/SND", (unsigned long)connTs);
  if (!openRaw(snd, host, port, path, hostBuf, sizeof(hostBuf), &portBuf)) {
    scheduleRetry(T("Ricevitore non raggiungibile, riprovo...", "Receiver unreachable, retrying..."));
    return;
  }
  kiwiState = KS_RECEIVING;
  setStatus("");
  sendTxt(snd, "SET auth t=kiwi p=");
  sendTxt(snd, "SERVER DE CLIENT TABSDR SND");
  sendTxt(snd, "SET AR OK in=12000 out=44100");
  sendTxt(snd, "SET squelch=0 max=0");
  sendTxt(snd, "SET genattn=0");
  sendTxt(snd, "SET gen=0 mix=-1");
  sendTxt(snd, "SET compression=1");
  sendTxt(snd, "SET ident_user=IU1OLR-Tab5");
  agcModeSent = -1;   // l'AGC giusto per il modo lo manda sendTune()
  sendTune();
  kiwiTuneDirty = false;
  wfOpen();
}

static void disconnect() {
  busyRefused = false; retryCount = 0;
  closeConn(snd); closeConn(wf);
  wantRetry = false;
  kiwiAudioFlowing = false;
  kiwiWfAvailable = false;
  audioReset();
  adpcmReset();
  M5.Speaker.stop(0);
  kiwiState = KS_IDLE;
  setStatus("");
}

static void lostConnection(const char *why) {
  Serial.printf("[rx] connessione persa: %s\n", why);
  closeConn(snd); closeConn(wf);
  kiwiAudioFlowing = false;
  scheduleRetry(T("Connessione persa, riprovo...", "Connection lost, retrying..."));
}

// Legge i frame in arrivo su "c"; per ogni messaggio completo chiama onApp.
// Ritorna false se la connessione e' stata chiusa dal server.
static bool pollConn(WsConn &c, void (*onApp)(WsConn &)) {
  if (!c.connected) return true;
  int guard = 0;
  while (c.cl.available() && guard++ < 400) {
    if (c.st == 0) {
      int r = c.cl.read(c.hdr + c.hdrHave, 2 - c.hdrHave);
      if (r <= 0) break;
      c.hdrHave += r;
      if (c.hdrHave < 2) continue;
      c.fin = c.hdr[0] >> 7; c.op = c.hdr[0] & 15; c.masked = c.hdr[1] >> 7;
      uint8_t l7 = c.hdr[1] & 127;
      c.extNeed = (l7 == 126 ? 2 : (l7 == 127 ? 8 : 0)) + (c.masked ? 4 : 0);
      c.extHave = 0; c.len = l7; c.got = 0;
      if (c.extNeed) c.st = 1;
      else if (c.len == 0) { if (c.op <= 2) { onApp(c); c.rxLen = 0; } c.hdrHave = 0; }
      else c.st = 2;
    } else if (c.st == 1) {
      int r = c.cl.read(c.ext + c.extHave, c.extNeed - c.extHave);
      if (r <= 0) break;
      c.extHave += r;
      if (c.extHave < c.extNeed) continue;
      uint8_t l7 = c.hdr[1] & 127, o = 0;
      if (l7 == 126) { c.len = (c.ext[0] << 8) | c.ext[1]; o = 2; }
      else if (l7 == 127) {
        if (c.ext[0] | c.ext[1] | c.ext[2] | c.ext[3]) c.len = 0xFFFFFFF0u;
        else c.len = ((uint32_t)c.ext[4] << 24) | ((uint32_t)c.ext[5] << 16) | ((uint32_t)c.ext[6] << 8) | c.ext[7];
        o = 8;
      }
      if (c.masked) memcpy(c.mkey, c.ext + o, 4);
      c.got = 0;
      if (c.len == 0) { if (c.op <= 2) { onApp(c); c.rxLen = 0; } c.st = 0; c.hdrHave = 0; }
      else c.st = 2;
    } else {
      bool isCtl = c.op >= 8;
      uint32_t want = c.len - c.got;
      uint8_t *dst; size_t room;
      if (isCtl) { room = (c.len > sizeof(c.ctl)) ? 0 : want; dst = c.ctl + c.got; }
      else if (c.rxLen + c.len > sizeof(c.rx)) {   // troppo grande: scartato
        uint8_t scratch[128];
        size_t tr = want < sizeof(scratch) ? want : sizeof(scratch);
        int r = c.cl.read(scratch, tr);
        if (r <= 0) break;
        c.got += r;
        if (c.got >= c.len) { c.rxLen = 0; c.st = 0; c.hdrHave = 0; }
        continue;
      } else { room = want; dst = c.rx + c.rxLen + c.got; }
      if (room > want) room = want;
      if (room == 0) { c.got = c.len; continue; }
      int r = c.cl.read(dst, room);
      if (r <= 0) break;
      c.got += r;
      if (c.got >= c.len) {
        if (c.masked) { uint8_t *b = isCtl ? c.ctl : (c.rx + c.rxLen); for (uint32_t i = 0; i < c.len; i++) b[i] ^= c.mkey[i & 3]; }
        bool app = false;
        if (c.op <= 2) { c.rxLen += c.len; if (c.fin) { onApp(c); c.rxLen = 0; app = true; } }
        else if (c.op == 8) { c.st = 0; c.hdrHave = 0; return false; }
        else if (c.op == 9) sendFrame(c, 10, c.ctl, c.len);
        c.st = 0; c.hdrHave = 0;
        if (app) break;   // un messaggio per giro: il task torna a servire l'audio
      }
    }
  }
  return c.cl.connected();
}

static void onSndApp(WsConn &c) {
  if (c.rxLen < 3) return;
  if (memcmp(c.rx, "MSG", 3) == 0) handleMsg(c.rx + 3, c.rxLen - 3);
  else if (memcmp(c.rx, "SND", 3) == 0) handleSnd(c.rx + 3, c.rxLen - 3);
}
static void onWfApp(WsConn &c) {
  if (c.rxLen < 3) return;
  if (memcmp(c.rx, "W/F", 3) == 0) handleWf(c.rx + 3, c.rxLen - 3);
}

static void taskFn(void *) {
  for (;;) {
    if (kiwiReqDisconnect) { kiwiReqDisconnect = false; disconnect(); }
    if (kiwiReqConnect) {
      kiwiReqConnect = false;
      kiwiStatusMsg[0] = 0;
      busyRefused = false; retryCount = 0;   // nuova scelta dell'utente: si riparte da zero
      beginConnection(kiwiReqHost, kiwiReqPort);
    }
    if (snd.connected) {
      if (!pollConn(snd, onSndApp)) { lostConnection("SND chiuso dal server"); }
      else {
        if (kiwiTuneDirty) {
          kiwiTuneDirty = false; sendTune();
          if (wf.connected && fabsf(wfCenter() - wfSentCf) > 0.001f) sendWfZoom();
        }
        if (millis() - snd.lastKeepalive > 1000) { sendTxt(snd, "SET keepalive"); snd.lastKeepalive = millis(); }
      }
    }
    if (wf.connected) {
      if (!pollConn(wf, onWfApp)) { closeConn(wf); kiwiWfAvailable = false; Serial.println("[rx] spettro chiuso dal server"); }
      else {
        if (wfDirtyZoom) { wfDirtyZoom = false; sendWfZoom(); }
        if (millis() - wf.lastKeepalive > 1000) { sendTxt(wf, "SET keepalive"); wf.lastKeepalive = millis(); }
      }
    }
    audioService();
    if (kiwiCwReset) { kiwiCwReset = false; cwBegin(); }
    if (wantRetry && !snd.connected && millis() - discAt >= retryDelay()) {
      wantRetry = false;
      if (WiFi.status() == WL_CONNECTED) retryCount++;
      Serial.println("[rx] riprovo...");
      kiwiStatusMsg[0] = 0;
      beginConnection(hostBuf, portBuf);
    }
    // pausa di 1 tick: cede sempre la CPU (anche al task idle del core 0,
    // altrimenti scatta il watchdog), ma abbastanza breve da non perdere dati
    vTaskDelay(1);
  }
}

} // namespace kiwi_

inline void kiwiSetWfZoom(int z) {
  if (z < 4) z = 4;
  if (z > 13) z = 13;
  kiwiWfZoom = z;
  kiwi_::wfDirtyZoom = true;
}

inline void kiwiStartTask() {
  kiwi_::ring = (int16_t *)heap_caps_malloc(kiwi_::RING_CAP * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!kiwi_::ring) kiwi_::ring = (int16_t *)malloc(kiwi_::RING_CAP * sizeof(int16_t));
  kiwi_::cwBegin();
  xTaskCreatePinnedToCore(kiwi_::taskFn, "rx", 12288, nullptr, 5, nullptr, 0);
}

// S-meter: dBm -> testo "S7" / "S9+10"
inline void rssiToS(float dbm, char *out, size_t n) {
  float s = (dbm + 127.0f) / 6.0f;   // S0 = -127 dBm, 6 dB per unita' (HF)
  if (s < 0) s = 0;
  if (s <= 9.0f) snprintf(out, n, "S%d", (int)(s + 0.5f));
  else snprintf(out, n, "S9+%d", (int)(dbm + 73.0f + 0.5f));
}

// TABSdr - app_config.h
// Costanti dell'app: colori, bande radioamatoriali, modi/filtri, ricevitori.
// Progetto: ricevitore HF via internet per M5Stack Tab5, uso radioamatoriale.
// Autore: IU1OLR. Base del protocollo: ADV SDR (Cardputer ADV).

#pragma once
#include <Arduino.h>
#include <M5Unified.h>

// Evento di tocco. Deve stare in un header: Arduino IDE mette i prototipi
// delle funzioni del .ino in cima al file, prima dei tipi definiti nel .ino.
// v0.3: il touch si legge in un task separato (vedi KiwiSdr.ino) e arriva al
// ciclo principale come eventi: cosi' un tocco breve non si perde mentre il
// ciclo e' occupato (WiFi, disegno). Stessa idea della OLR Suite Tab5.
struct TouchDetail {
  uint8_t type;   // 1 = appoggio, 2 = trascinamento, 3 = rilascio
  int16_t x, y;
  bool wasPressed() const { return type == 1; }
  bool isPressed() const { return type == 2; }
  bool wasReleased() const { return type == 3; }
};

#define APP_NAME    "TABSdr"
#define APP_VERSION "0.7"   // da alzare a ogni versione consegnata

// Data e ora di compilazione, in formato italiano (es. "05/12/2026 12:30"):
// cambiano da sole a ogni compilazione, cosi' sullo schermo d'avvio si vede
// sempre quale build e' installata.
static const char *buildDateIt() {
  static char out[12];
  const char *d = __DATE__;   // "Dec  5 2026"
  static const char *M = "JanFebMarAprMayJunJulAugSepOctNovDec";
  int mon = 0;
  for (int i = 0; i < 12; i++) if (!strncmp(d, M + i * 3, 3)) mon = i + 1;
  snprintf(out, sizeof(out), "%02d/%02d/%.4s", atoi(d + 4), mon, d + 7);
  return out;
}
#define BUILD_DATE buildDateIt()
#define BUILD_TIME __TIME__

// --- Lingua (italiano / inglese) --------------------------------------------
// T("italiano", "English"): sceglie a runtime. La lingua parte da quella
// della OLR Suite (chiave LANG in /suite_config.txt) e si cambia dal bottone
// IT/EN nella schermata dei ricevitori (salvata in /kiwisdr_tab5.txt).
inline bool &langEn() { static bool v = false; return v; }
#define T(it, en) (langEn() ? (en) : (it))

// --- Colori (stessa palette della OLR Suite Tab5, RGB888 come uint32_t) ----
namespace Col {
  constexpr uint32_t BG       = 0x101418;
  constexpr uint32_t PANEL    = 0x181D22;
  constexpr uint32_t PANEL2   = 0x1D2A36;
  constexpr uint32_t BORDER   = 0x263544;
  constexpr uint32_t ACCENT   = 0x3FB6FF;
  constexpr uint32_t ACCENT_D = 0x1E4A66;
  constexpr uint32_t ACCENT2  = 0xFF8C3C;
  constexpr uint32_t TEXT     = 0xE8EEF2;
  constexpr uint32_t DIM      = 0x7E8A93;
  constexpr uint32_t OK       = 0x4FE080;
  constexpr uint32_t WARN     = 0xFFB020;
  constexpr uint32_t ERR      = 0xFF4F4F;
  constexpr uint32_t FREQ     = 0xFFD166;   // cifre della frequenza
}

// --- Modi -------------------------------------------------------------------
enum ModeId : uint8_t { M_LSB = 0, M_USB, M_CW, M_AM, M_COUNT };
static const char *MODE_LABEL[M_COUNT] = { "LSB", "USB", "CW", "AM" };
static const char *MODE_KIWI[M_COUNT]  = { "lsb", "usb", "cw", "am" };

// Larghezze di banda selezionabili per modo (Hz). Il filtro lo applica il
// server KiwiSDR stesso (low_cut/high_cut nel comando SET mod=...), quindi
// e' un vero filtro di canale, non un'elaborazione locale.
static const int BW_SSB[] = { 1800, 2400, 2700, 3000 };
static const int BW_CW[]  = { 1000, 500, 250, 100 };
static const int BW_AM[]  = { 6000, 9000 };
#define N_BW_SSB (int)(sizeof(BW_SSB) / sizeof(BW_SSB[0]))
#define N_BW_CW  (int)(sizeof(BW_CW)  / sizeof(BW_CW[0]))
#define N_BW_AM  (int)(sizeof(BW_AM)  / sizeof(BW_AM[0]))
#define SSB_LOW_CUT 200      // Hz, bordo basso della banda passante SSB
// Nota del CW (Hz), regolabile dal tasto "Nota" nel pannello CW (v0.6).
// Prima era fissa a 500 Hz (la nota dei ricevitori in modo "cw"): troppo
// bassa per il piccolo altoparlante del Tab5, che sotto i 700-800 Hz rende
// pochissimo - per questo in CW anche un S9 si sentiva appena, mentre la
// fonia (300-3000 Hz) andava bene. Ora il CW si riceve in USB spostato
// della nota scelta, come su una radio vera.
static const int CW_PITCHES[] = { 600, 700, 800, 900 };
#define N_CW_PITCHES (int)(sizeof(CW_PITCHES) / sizeof(CW_PITCHES[0]))
inline int &cwPitch() { static int v = 800; return v; }
// "Nota Auto" (v0.7): il decoder cerca da solo la nota in tutta la banda
// passante e la sintonia si corregge piano piano finche' il segnale cade
// sulla nota scelta (come lo "zero beat" automatico delle radio).
inline bool &cwPitchAuto() { static bool v = false; return v; }
#define CW_PITCH (cwPitch())

// --- Bande HF radioamatoriali (i ricevitori web coprono 0-30 MHz) -----------------
// cwTop: fine del segmento CW (IARU R1) - sotto quel valore il modo
// automatico mette CW, sopra LSB (< 10 MHz) o USB (>= 10 MHz).
struct BandDef {
  const char *label;
  float lowKhz, highKhz;
  float cwTopKhz;
  float defKhz;      // frequenza iniziale se non c'e' memoria su SD
};
static const BandDef BANDS[] = {
  { "160", 1810,  2000,  1838,   1850 },
  { "80",  3500,  3800,  3570,   3700 },
  { "60",  5351.5, 5366.5, 5354, 5357 },
  { "40",  7000,  7200,  7040,   7100 },
  { "30",  10100, 10150, 10130,  10120 },
  { "20",  14000, 14350, 14070,  14200 },
  { "17",  18068, 18168, 18095,  18130 },
  { "15",  21000, 21450, 21070,  21250 },
  { "12",  24890, 24990, 24915,  24940 },
  { "10",  28000, 29700, 28070,  28500 },
};
#define N_BANDS (int)(sizeof(BANDS) / sizeof(BANDS[0]))

// Passi di sintonia (Hz)
static const int TUNE_STEPS[] = { 10, 100, 500, 1000, 5000 };
#define N_STEPS (int)(sizeof(TUNE_STEPS) / sizeof(TUNE_STEPS[0]))

// --- Ricevitori ---------------------------------------------------------------
// L'elenco pubblico si scarica da internet (vedi rx_list.h). Al primo avvio il
// ricevitore confermato sul campo viene messo nei Preferiti (settings.h).
#define MAX_FAVS 8   // preferiti (ricevitori inseriti a mano), salvati su SD

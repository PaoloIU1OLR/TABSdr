// KiwiSdr - app_config.h
// Costanti dell'app: colori, bande radioamatoriali, modi/filtri, ricevitori.
// Progetto: ricevitore SDR online (rete KiwiSDR) per M5Stack Tab5, uso radioamatoriale.
// Autore: IU1OLR. Base del protocollo: ADV SDR (Cardputer ADV).

#pragma once
#include <Arduino.h>
#include <M5Unified.h>

// Tipo del tocco di M5Unified. Deve stare in un header: Arduino IDE mette i
// prototipi delle funzioni del .ino in cima al file, prima di qualunque
// "using" scritto nel .ino stesso (errore "TouchDetail does not name a type").
using TouchDetail = m5::Touch_Class::touch_detail_t;

#define APP_NAME    "KiwiSdr"
#define APP_VERSION "0.2"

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
#define CW_PITCH    500      // Hz, nota del CW (offset BFO di default dei KiwiSDR)

// --- Bande HF radioamatoriali (i KiwiSDR coprono 0-30 MHz) -----------------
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
struct KiwiHost { const char *name; const char *host; uint16_t port; };

// Elenchi curati a mano, come in ADV SDR. Solo il primo e' confermato sul
// campo; gli altri arrivano da un vecchio elenco pubblico. Si aggiungono
// facilmente qui, oppure da "Manuale" sul Tab5 (finiscono nei Preferiti).
static const KiwiHost HOSTS_ITALIA[] = {
  { "82.85.x (confermato)", "82.85.225.234", 8073 },
};
static const KiwiHost HOSTS_EUROPA[] = {
  { "82.85.x (confermato)", "82.85.225.234", 8073 },
};
static const KiwiHost HOSTS_AMERICA[] = {
  { "w1eqx CT/MA (non verificato)", "sdr.w1eqx.com",     8073 },
  { "k3fef PA (non verificato)",    "kiwisdr.k3fef.com", 8073 },
};

struct Region { const char *labelIt; const char *labelEn; const KiwiHost *hosts; int count; };
static const Region REGIONS[] = {
  { "Italia",  "Italy",   HOSTS_ITALIA,  (int)(sizeof(HOSTS_ITALIA)  / sizeof(KiwiHost)) },
  { "Europa",  "Europe",  HOSTS_EUROPA,  (int)(sizeof(HOSTS_EUROPA)  / sizeof(KiwiHost)) },
  { "America", "America", HOSTS_AMERICA, (int)(sizeof(HOSTS_AMERICA) / sizeof(KiwiHost)) },
};
#define N_REGIONS (int)(sizeof(REGIONS) / sizeof(REGIONS[0]))

#define MAX_FAVS 8   // preferiti (ricevitori inseriti a mano), salvati su SD

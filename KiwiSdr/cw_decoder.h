// cw_decoder.h - decoder CW dall'audio per CW Assist, PORTATO (identico)
// dal file cwdecoder.h della OLR Suite Cardputer v2.8 dell'utente.
//
// Ingresso: campioni a 16 bit, 8000 Hz (l'audio a frequenza piu' alta si
// riduce prima con Decim6). Catena: filtro Goertzel con finestra di Hann
// sul tono -> inviluppo -> soglia adattiva (rumore di fondo e picco del
// segnale) -> durate di tono e pausa -> punti, linee, spazi -> caratteri,
// compresi i prosegni (<AR> <SK> <KN> <BK> <BT> <AS>). La velocita' (WPM)
// si stima da sola dalle ultime durate dei segni.
//
// Nessuna dipendenza da Arduino/M5Stack: solo stdint/string/math, quindi
// nessuna modifica necessaria per il Tab5 - e' lo stesso identico motore
// gia' verificato sul Cardputer.
#pragma once
#include <stdint.h>
#include <string.h>
#include <math.h>

namespace cwdec {

static const float PI_F = 3.14159265358979f;

// ---------------------------------------------------------------------------
//  Riduzione a 8 kHz (filtro FIR passa-basso, 48 coefficienti, taglio 3 kHz): da 48 kHz o da 16 kHz
// ---------------------------------------------------------------------------
struct Decim6 {
    static const int NT = 48;
    float h[NT];
    float hist[NT];
    int pos = 0, phase = 0;

    int M = 6;                              // fattore di riduzione

    // m = fattore (6: 48 -> 8 kHz, 2: 16 -> 8 kHz), fsIn = frequenza di ingresso
    void begin(int m = 6, float fsIn = 48000.0f) {
        M = m;
        const float fc = 3000.0f / fsIn;
        float sum = 0;
        for (int i = 0; i < NT; i++) {
            float m = i - (NT - 1) / 2.0f;
            float s = (fabsf(m) < 1e-6f) ? 2.0f * fc : sinf(2.0f * PI_F * fc * m) / (PI_F * m);
            float w = 0.42f - 0.5f * cosf(2.0f * PI_F * i / (NT - 1)) + 0.08f * cosf(4.0f * PI_F * i / (NT - 1));   // Blackman
            h[i] = s * w;
            sum += h[i];
        }
        for (int i = 0; i < NT; i++) h[i] /= sum;
        memset(hist, 0, sizeof(hist));
        pos = 0; phase = 0;
    }

    // n campioni in ingresso -> fino a n/M+1 campioni a 8 kHz in uscita
    int process(const int16_t* in, int n, int16_t* out) {
        int k = 0;
        for (int i = 0; i < n; i++) {
            hist[pos] = in[i];
            pos = (pos + 1) % NT;
            if (++phase >= M) {
                phase = 0;
                float acc = 0;
                int p = pos;
                for (int t = 0; t < NT; t++) { acc += h[t] * hist[p]; if (++p >= NT) p = 0; }
                if (acc > 32767.f) acc = 32767.f;
                if (acc < -32768.f) acc = -32768.f;
                out[k++] = (int16_t)acc;
            }
        }
        return k;
    }
};

// ---------------------------------------------------------------------------
//  Tabella Morse (segni -> testo). I prosegni si scrivono tra < >.
// ---------------------------------------------------------------------------
struct MorseEntry { const char* code; const char* txt; };
static const MorseEntry MORSE[] = {
    {".-", "A"}, {"-...", "B"}, {"-.-.", "C"}, {"-..", "D"}, {".", "E"}, {"..-.", "F"}, {"--.", "G"},
    {"....", "H"}, {"..", "I"}, {".---", "J"}, {"-.-", "K"}, {".-..", "L"}, {"--", "M"}, {"-.", "N"},
    {"---", "O"}, {".--.", "P"}, {"--.-", "Q"}, {".-.", "R"}, {"...", "S"}, {"-", "T"}, {"..-", "U"},
    {"...-", "V"}, {".--", "W"}, {"-..-", "X"}, {"-.--", "Y"}, {"--..", "Z"},
    {"-----", "0"}, {".----", "1"}, {"..---", "2"}, {"...--", "3"}, {"....-", "4"}, {".....", "5"},
    {"-....", "6"}, {"--...", "7"}, {"---..", "8"}, {"----.", "9"},
    {".-.-.-", "."}, {"--..--", ","}, {"..--..", "?"}, {"-..-.", "/"}, {"-....-", "-"}, {"---...", ":"},
    {".----.", "'"}, {"-.--.-", ")"}, {".-..-.", "\""}, {"-.-.--", "!"}, {".--.-.", "@"},
    {".-.-.", "<AR>"}, {"...-.-", "<SK>"}, {"-.--.", "<KN>"}, {"-...-.-", "<BK>"}, {"-...-", "<BT>"},
    {".-...", "<AS>"}, {"...-.", "<SN>"}, {"........", "<HH>"}, {"-.-.-", "<KA>"},
};

static const char* morseLookup(const char* code) {
    for (unsigned i = 0; i < sizeof(MORSE) / sizeof(MORSE[0]); i++)
        if (strcmp(MORSE[i].code, code) == 0) return MORSE[i].txt;
    return nullptr;
}

static const char* morseOf(char c) {
    if (c >= 'a' && c <= 'z') c -= 32;
    char s[2] = {c, 0};
    for (unsigned i = 0; i < sizeof(MORSE) / sizeof(MORSE[0]); i++)
        if (strcmp(MORSE[i].txt, s) == 0) return MORSE[i].code;
    return nullptr;
}

// ---------------------------------------------------------------------------
//  Decoder
// ---------------------------------------------------------------------------
class Decoder {
public:
    static const int NMAX = 160;        // finestra di Goertzel: da 8 a 20 ms secondo la velocita'
    static const int NMIN = 64;
    static const int HOP = 24;          // un passo ogni 3 ms
    static const int HIST = 1024;       // storico dell'inviluppo per il grafico (circa 3 s)
    static const int ABINS = 36;        // ricerca automatica del tono: 350..1225 Hz a passi di 25 Hz
    enum { TONE_FIXED = 0, TONE_NEAR = 1, TONE_AUTO = 2 };   // fisso / vicino al pitch (+/-150 Hz) / tutta la banda
    static const int AN = 256;          // finestra della ricerca automatica (32 ms)

    // ---- lettura per lo schermo
    float wpm() const { return 1200.0f / (dit * hopMs); }
    float toneHz() const { return tone; }
    bool  keyDown() const { return state; }
    bool  squelched() const { return sq; }
    float snrDb() const { return 20.0f * log10f((peak + 1e-3f) / (noise + 1e-3f)); }
    float levelDb() const { return 20.0f * log10f(env + 1e-3f); }
    float noiseDb() const { return 20.0f * log10f(noise + 1e-3f); }
    float peakDb() const { return 20.0f * log10f(peak + 1e-3f); }
    const char* partial() const { return elems; }   // segni del carattere in corso, es. ".-."
    int   toneMode() const { return tmode; }
    float pitch() const { return pitchHz; }
    int   sens() const { return sensLevel; }

    // storico: valori in dB*2 (0..255) di inviluppo, soglia e stato (bit 0 = tasto giu')
    struct HistPoint { uint8_t env, thr, noise, key; };
    HistPoint hist[HIST];
    uint32_t histCount = 0;             // passi totali (l'indice di scrittura e' histCount % HIST)

    void begin(float fs = 8000.0f, float toneHz = 600.0f, int initWpm = 20) {
        this->fs = fs;
        hopMs = 1000.0f * HOP / fs;
        for (int i = 0; i < NMAX; i++) win[i] = 0.5f - 0.5f * cosf(2.0f * PI_F * i / (NMAX - 1));
        for (int i = 0; i < AN; i++) awin[i] = 0.5f - 0.5f * cosf(2.0f * PI_F * i / (AN - 1));
        memset(buf, 0, sizeof(buf));
        bpos = 0; hopCnt = 0; aHopCnt = 0;
        pitchHz = toneHz;
        setTone(toneHz);
        setWpm(initWpm);
        setSens(sensLevel);
        noise = 1.0f; peak = 1.0f; env = 0; warm = 0;
        nGaps = 0; gapPos = 0; letterGap = 3.0f * dit; wordGap = 8.3f * dit;   // soglia iniziale 5 punti
        updateWindow();
        state = false; sq = true; stateLen = 0; pendLen = 0;
        elems[0] = 0; nElems = 0; spaceSent = true; letterSent = true;
        nMarks = 0; markPos = 0;
        outH = outT = 0;
        memset(abPow, 0, sizeof(abPow));
        autoBin = -1;
        histCount = 0;
    }

    void setTone(float hz) {
        if (hz < 200) hz = 200;
        if (hz > 2000) hz = 2000;
        tone = hz;
        float w = 2.0f * PI_F * hz / fs;
        coef = 2.0f * cosf(w);
    }
    // modo di ricerca del tono e pitch di riferimento (quello del CW della radio)
    void setToneMode(int m) { tmode = m; autoBin = -1; memset(abPow, 0, sizeof(abPow)); if (m != TONE_AUTO) setTone(pitchHz); }
    void setPitch(float hz) {
        if (fabsf(hz - pitchHz) < 1.0f) return;
        pitchHz = hz;
        autoBin = -1; memset(abPow, 0, sizeof(abPow));
        if (tmode != TONE_AUTO) setTone(hz);
    }
    void setWpm(int w) {
        if (w < 5) w = 5;
        if (w > 60) w = 60;
        dit = 1200.0f / w / hopMs;
    }
    // 1 (soglia alta, solo segnali forti) .. 9 (soglia bassa, anche segnali deboli)
    void setSens(int s) {
        if (s < 1) s = 1;
        if (s > 9) s = 9;
        sensLevel = s;
        thrFrac = 0.62f - 0.04f * (s - 1);        // 0.62 .. 0.30
        snrMin = 4.6f - 0.25f * (s - 1);          // 13 dB .. 8 dB sopra la media del rumore (in ampiezza)
    }

    // Nuovi campioni a 8 kHz
    void process(const int16_t* x, int n) {
        for (int i = 0; i < n; i++) {
            buf[bpos] = x[i];
            bpos = (bpos + 1) & (BUF - 1);
            if (++hopCnt >= HOP) { hopCnt = 0; step(); }
        }
    }

    // Testo decodificato in attesa (caratteri, spazi e prosegni). Ritorna quanti byte.
    int read(char* out, int max) {
        int k = 0;
        while (outT != outH && k < max) { out[k++] = outQ[outT]; outT = (outT + 1) & (OQ - 1); }
        return k;
    }

    // Svuota il carattere in corso (es. quando si cambia frequenza)
    void resetLetter() { nElems = 0; elems[0] = 0; }

private:
    static const int BUF = 512;         // potenza di 2, >= AN
    static const int OQ = 256;
    static const int NM = 24;           // ultime durate dei segni per stimare la velocita'

    float fs = 8000, hopMs = 3, tone = 600, coef = 0;
    float win[NMAX], awin[AN];
    int nw = 96;                        // lunghezza attuale della finestra
    int warm = 0;                       // passi dall'avvio (assestamento del rumore)
    static const int NG = 16;
    float gaps[NG];
    int nGaps = 0, gapPos = 0;
    float letterGap = 9;                // pausa tipica tra caratteri (passi)
    float wordGap = 21;                 // pausa tipica tra parole (passi)
    float buf[BUF];
    int bpos = 0, hopCnt = 0, aHopCnt = 0;

    float env = 0, noise = 1, peak = 1;
    float thrFrac = 0.46f, snrMin = 2.8f;
    int sensLevel = 5;
    int tmode = TONE_NEAR;
    float pitchHz = 600;

    bool state = false, sq = true;
    int stateLen = 0;                   // durata (passi) dello stato confermato attuale
    int pendLen = 0;                    // da quanti passi lo stato grezzo e' diverso
    float dit = 20;                     // durata del punto in passi

    char elems[12];
    int nElems = 0;
    bool spaceSent = true, letterSent = true;

    float marks[NM];
    int nMarks = 0, markPos = 0;

    char outQ[OQ];
    int outH = 0, outT = 0;

    float abPow[ABINS];
    int autoBin = -1;

    void emit(const char* s) {
        for (; *s; s++) {
            int nx = (outH + 1) & (OQ - 1);
            if (nx == outT) return;      // coda piena: si perde il resto
            outQ[outH] = *s;
            outH = nx;
        }
    }

    static uint8_t db2(float v) {
        float d = 20.0f * log10f(v + 1e-3f);   // circa -60 .. +90 dB
        int q = (int)((d + 30.0f) * 2.0f);
        return (uint8_t)(q < 0 ? 0 : (q > 255 ? 255 : q));
    }

    // finestra di Hann lunga n presa dalla tabella w (lunga wn)
    float goertzel(float c, const float* w, int n, int wn) {
        float s1 = 0, s2 = 0;
        int p = (bpos - n) & (BUF - 1);
        float k = (float)(wn - 1) / (float)(n - 1);
        for (int i = 0; i < n; i++) {
            float s0 = buf[p] * w[(int)(i * k + 0.5f)] + c * s1 - s2;
            s2 = s1; s1 = s0;
            p = (p + 1) & (BUF - 1);
        }
        float pw = s1 * s1 + s2 * s2 - c * s1 * s2;
        return pw > 0 ? sqrtf(pw) : 0;
    }

    // ricerca del tono piu' forte (solo in modo automatico)
    void autoStep() {
        int best = 0;
        float bestP = 0;
        float lo = 350.0f;
        int nb = ABINS;
        if (tmode == TONE_NEAR) { lo = pitchHz - 150.0f; nb = 13; }
        for (int b = 0; b < nb; b++) {
            float hz = lo + 25.0f * b;
            float c = 2.0f * cosf(2.0f * PI_F * hz / fs);
            float m = goertzel(c, awin, AN, AN);
            float p = m * m;
            // media a salire veloce e scendere lenta: ricorda le stazioni che trasmettono a tratti
            if (p > abPow[b]) abPow[b] += (p - abPow[b]) * 0.30f;
            else abPow[b] += (p - abPow[b]) * 0.02f;
            if (abPow[b] > bestP) { bestP = abPow[b]; best = b; }
        }
        // mediana come stima del rumore
        float tmp[ABINS];
        memcpy(tmp, abPow, sizeof(tmp));
        for (int i = 1; i < nb; i++) { float v = tmp[i]; int j = i - 1; while (j >= 0 && tmp[j] > v) { tmp[j + 1] = tmp[j]; j--; } tmp[j + 1] = v; }
        float med = tmp[nb / 3] + 1e-6f;
        if (bestP < med * 6.0f) return;                       // niente di evidente: si resta dove si e'
        if (autoBin >= 0 && autoBin != best && abPow[autoBin] * 2.0f > bestP) return;   // isteresi
        // affinamento con interpolazione parabolica sui logaritmi
        float off = 0;
        if (best > 0 && best < nb - 1) {
            float a = logf(abPow[best - 1] + 1e-6f), b = logf(abPow[best] + 1e-6f), c = logf(abPow[best + 1] + 1e-6f);
            float den = a - 2 * b + c;
            if (fabsf(den) > 1e-6f) off = 0.5f * (a - c) / den;
            if (off > 0.5f) off = 0.5f;
            if (off < -0.5f) off = -0.5f;
        }
        float hz = lo + 25.0f * (best + off);
        if (autoBin != best || fabsf(hz - tone) > 12.0f) {
            autoBin = best;
            setTone(hz);
        }
    }

    void pushMark(float m) {
        marks[markPos] = m;
        markPos = (markPos + 1) % NM;
        if (nMarks < NM) nMarks++;
    }

    // stima della velocita': divide le ultime durate in due gruppi (punti e linee)
    void updateSpeed() {
        if (nMarks < 3) return;
        float s[NM];
        int n = nMarks;
        for (int i = 0; i < n; i++) s[i] = marks[i];
        for (int i = 1; i < n; i++) { float v = s[i]; int j = i - 1; while (j >= 0 && s[j] > v) { s[j + 1] = s[j]; j--; } s[j + 1] = v; }
        float pre[NM + 1];
        pre[0] = 0;
        for (int i = 0; i < n; i++) pre[i + 1] = pre[i] + s[i];
        float bestCost = 1e30f;
        int bestK = -1;
        for (int k = 1; k < n; k++) {           // gruppo corto: s[0..k-1], gruppo lungo: s[k..n-1]
            float m1 = pre[k] / k, m2 = (pre[n] - pre[k]) / (n - k);
            float cost = 0;
            for (int i = 0; i < k; i++) cost += (s[i] - m1) * (s[i] - m1);
            for (int i = k; i < n; i++) cost += (s[i] - m2) * (s[i] - m2);
            if (cost < bestCost) { bestCost = cost; bestK = k; }
        }
        float newDit = -1;
        if (bestK > 0) {
            float m1 = pre[bestK] / bestK, m2 = (pre[n] - pre[bestK]) / (n - bestK);
            float r = m2 / (m1 + 1e-6f);
            if (r >= 1.8f && r <= 5.5f && bestK >= 1 && n - bestK >= 1)
                newDit = 0.6f * m1 + 0.4f * (m2 / 3.0f);
        }
        if (newDit < 0) {
            // tutti simili: sono tutti punti o tutte linee? si confronta con la stima attuale
            float m = pre[n] / n;
            if (m < 1.8f * dit) newDit = m;
            else if (m > 2.2f * dit) newDit = m / 3.0f;
            else return;
        }
        float minDit = 1200.0f / 60.0f / hopMs, maxDit = 1200.0f / 5.0f / hopMs;
        if (newDit < minDit) newDit = minDit;
        if (newDit > maxDit) newDit = maxDit;
        float old = dit;
        dit += (newDit - dit) * (nMarks < 10 ? 0.7f : 0.35f);   // all'inizio si adegua piu' in fretta
        // le pause apprese seguono la velocita' (sono in proporzione al punto)
        letterGap *= dit / old;
        wordGap *= dit / old;
        updateWindow();
    }

    // finestra circa meta' del punto: piu' lunga = piu' selettiva, ma serve tempo per i segni brevi
    void updateWindow() {
        int n = (int)(dit * HOP * 0.5f);
        if (n < NMIN) n = NMIN;
        if (n > NMAX) n = NMAX;
        nw = n;
    }

    // pause lunghe (tra caratteri o tra parole): due gruppi trovati con k-medie in scala
    // logaritmica, partendo dalle stime precedenti (pausa tipica tra caratteri e tra parole).
    // La soglia sta a meta' (logaritmica) tra i due. Le pause molto lunghe non contano.
    void pushGap(float g) {
        if (g > 25.0f * dit) return;
        gaps[gapPos] = g;
        gapPos = (gapPos + 1) % NG;
        if (nGaps < NG) nGaps++;
        if (nGaps < 3) return;
        float c1 = logf(letterGap), c2 = logf(wordGap);
        float lv[NG];
        for (int i = 0; i < nGaps; i++) lv[i] = logf(gaps[i]);
        int n1 = 0, n2 = 0;
        for (int it = 0; it < 4; it++) {
            float t = 0.5f * (c1 + c2), s1 = 0, s2 = 0;
            n1 = n2 = 0;
            for (int i = 0; i < nGaps; i++) { if (lv[i] < t) { s1 += lv[i]; n1++; } else { s2 += lv[i]; n2++; } }
            if (n1) c1 = s1 / n1;
            if (n2) c2 = s2 / n2;
        }
        // le pause tra caratteri sono la maggioranza: se il gruppo corto e' vuoto o troppo piccolo,
        // le pause sono quasi tutte tra caratteri (es. Farnsworth, o la velocita' stimata e' cambiata)
        if (n1 * 10 < nGaps * 3 || n2 == 0) {
            float m = 0;
            for (int i = 0; i < nGaps; i++) m += lv[i];
            m /= nGaps;
            c1 = m;
            c2 = m + 0.85f;                     // x 2,33 come 7/3
        }
        float lg = expf(c1), wg = expf(c2);
        float a = nGaps < 8 ? 0.7f : 0.4f;
        letterGap += (lg - letterGap) * a;
        wordGap += (wg - wordGap) * a;
        if (letterGap < 2.2f * dit) letterGap = 2.2f * dit;
        if (letterGap > 15.0f * dit) letterGap = 15.0f * dit;
        if (wordGap < 1.4f * letterGap) wordGap = 1.4f * letterGap;
        if (wordGap > 3.5f * letterGap && wordGap > 8.0f * dit) wordGap = (3.5f * letterGap > 8.0f * dit) ? 3.5f * letterGap : 8.0f * dit;
    }
    float wordThr() const {
        float w = sqrtf(letterGap * wordGap);   // meta' strada (logaritmica) tra le due pause tipiche
        if (w < 1.25f * letterGap) w = 1.25f * letterGap;
        if (w < 4.0f * dit) w = 4.0f * dit;
        return w;
    }

    void endMark(int len) {
        float m = (float)len;
        if (m * hopMs > 1500.0f) {                 // portante lunga (accordo, tune): si ignora
            nElems = 0; elems[0] = 0;
            return;
        }
        pushMark(m);
        updateSpeed();
        char e = (m < 2.0f * dit) ? '.' : '-';
        if (nElems < (int)sizeof(elems) - 1) { elems[nElems++] = e; elems[nElems] = 0; }
        else { nElems = 0; elems[0] = 0; }        // troppi segni: carattere non valido
        letterSent = false;
        spaceSent = false;
    }

    void flushLetter() {
        if (nElems == 0) return;
        const char* t = morseLookup(elems);
        emit(t ? t : "*");
        nElems = 0; elems[0] = 0;
        letterSent = true;
    }

    void step() {
        // ---- inviluppo sul tono
        float m = goertzel(coef, win, nw, NMAX) * (2.0f / nw);
        env = m;
        if (tmode != TONE_FIXED && ++aHopCnt >= 8) { aHopCnt = 0; autoStep(); }

        // ---- rumore di fondo (segue i minimi) e picco del segnale
        if (warm < 100) {                       // primi 0,3 s: il rumore si misura in fretta
            warm++;
            noise += (m - noise) * (warm < 10 ? 0.5f : 0.1f);
            peak = noise;
        } else if (!state || stateLen * hopMs > 1500.0f) {
            // media del rumore misurata solo a tasto alzato (scende piu' in fretta di quanto sale)
            noise += (m - noise) * (m < noise ? 0.03f : 0.01f);
        }
        if (noise < 0.5f) noise = 0.5f;
        if (m > peak) peak += (m - peak) * 0.5f;
        else peak += (noise - peak) * (1.0f / (10.0f * dit));   // scende in ~10 punti: segue l'evanescenza
        if (peak < noise) peak = noise;

        sq = peak < noise * snrMin;
        float span = peak - noise;
        float thrOn = noise + span * (thrFrac + 0.06f);
        float thrOff = noise + span * (thrFrac - 0.06f);
        bool raw = sq ? false : (state ? (m > thrOff) : (m > thrOn));

        // ---- storico per il grafico
        HistPoint& h = hist[histCount % HIST];
        h.env = db2(m);
        h.thr = db2(noise + span * thrFrac);
        h.noise = db2(noise);
        h.key = state ? 1 : 0;
        histCount++;

        // ---- antirimbalzo: un cambio vale solo se dura almeno ~1/4 di punto
        int minHops = (int)(dit * 0.25f);
        if (minHops < 1) minHops = 1;
        if (minHops > 6) minHops = 6;
        if (raw != state) {
            if (++pendLen >= minHops) {
                int doneLen = stateLen - (pendLen - 1);
                if (doneLen < 1) doneLen = 1;
                if (state) endMark(doneLen);
                else if (doneLen > 2.0f * dit && nMarks > 0) pushGap((float)doneLen);
                state = raw;
                stateLen = pendLen;
                pendLen = 0;
            } else {
                stateLen++;
            }
        } else {
            pendLen = 0;
            stateLen++;
        }

        // ---- pause: fine carattere e fine parola, senza aspettare il segno successivo
        if (!state) {
            float sp = (float)stateLen;
            if (!letterSent && sp > 2.0f * dit) flushLetter();
            if (!spaceSent && letterSent && sp > wordThr()) { emit(" "); spaceSent = true; }
        }
    }
};

// 03/12/2026: PORTATO dal Cardputer (cwdecoder.h v2.8) per la Demo di CW Assist.
// ---------------------------------------------------------------------------
//  Generatore di CW di prova (per la modalita' demo e per le prove sul PC)
//  Il testo si trasforma in un elenco di tratti (tono / silenzio, in ms) e si ripete.
// ---------------------------------------------------------------------------
struct Synth {
    float fs = 8000, hz = 600, wpm = 20, eff = 20, amp = 8000, noiseAmp = 1500, jitter = 0;
    float qsbDepth = 0, qsbHz = 0.2f;            // evanescenza: profondita' 0..1 e frequenza
    float wordUnits = 7;                         // pausa tra parole (7 = standard, a mano spesso 5)
    float letterUnits = 3;                       // pausa tra caratteri (3 = standard, a mano spesso di piu')
    static const int NEV = 1600;
    uint16_t evMs[NEV];
    uint8_t evOn[NEV];
    int nEv = 0, ev = 0;
    uint32_t passes = 0;   // 03/12/2026 (Tab5): giri completi del testo, per fermare la Demo dopo uno
    int remain = 0;
    float ph = 0, gain = 0, qph = 0;
    uint32_t rnd = 12345;

    float frand() { rnd = rnd * 1664525u + 1013904223u; return ((rnd >> 8) & 0xFFFF) / 65535.0f; }
    float grand() { float s = 0; for (int i = 0; i < 6; i++) s += frand(); return (s - 3.0f) * 1.41f; }

    void add(float units, bool on, bool space) {
        if (nEv >= NEV) return;
        float d = 1200.0f / wpm;
        if (space && eff < wpm) d = (60000.0f / eff - 31.0f * d) / 19.0f;    // Farnsworth
        float ms = units * d;
        if (jitter > 0) ms *= 1.0f + jitter * grand();
        if (ms < 5) ms = 5;
        if (ms > 60000) ms = 60000;
        evMs[nEv] = (uint16_t)ms;
        evOn[nEv] = on;
        nEv++;
    }

    void set(const char* t) {
        // 03/12/2026 (Tab5): ev parte da -1 - prima il primo tratto (la prima
        // linea della "C" di CQ) veniva saltato e la demo iniziava con "Q CQ".
        nEv = 0; ev = -1; remain = 0; passes = 0;
        add(14, false, true);   // 03/12/2026 (Tab5): breve silenzio iniziale, il decoder stima il rumore prima della prima lettera
        for (const char* p = t; *p; p++) {
            if (*p == ' ') { add(wordUnits - letterUnits, false, true); continue; }   // 3 gia' messi + 4 = 7
            if (*p == '|') { add(60, false, true); continue; }    // pausa lunga (cambio di passaggio)
            const char* c = morseOf(*p);
            if (!c) continue;
            for (int i = 0; c[i]; i++) {
                add(c[i] == '.' ? 1 : 3, true, false);
                add(1, false, false);
            }
            add(letterUnits - 1, false, true);                     // 1 + 2 = 3 tra caratteri
        }
        add(14, false, true);                                      // pausa prima di ripetere
    }

    void render(int16_t* out, int n) {
        float dphi = 2.0f * PI_F * hz / fs;
        float ramp = 1.0f / (0.005f * fs);                         // fronti di 5 ms
        bool on = false;
        for (int i = 0; i < n; i++) {
            if (nEv == 0) { out[i] = (int16_t)(noiseAmp * grand()); continue; }
            while (remain <= 0) {
                ev = ev + 1;
                if (ev >= nEv) { ev = 0; passes++; }
                remain = (int)(evMs[ev] * fs / 1000.0f);
            }
            on = evOn[ev];
            remain--;
            if (on) { gain += ramp; if (gain > 1) gain = 1; }
            else { gain -= ramp; if (gain < 0) gain = 0; }
            ph += dphi;
            if (ph > 2 * PI_F) ph -= 2 * PI_F;
            float g = 0.5f - 0.5f * cosf(PI_F * gain);
            float a = amp;
            if (qsbDepth > 0) {
                qph += 2.0f * PI_F * qsbHz / fs;
                if (qph > 2 * PI_F) qph -= 2 * PI_F;
                a *= 1.0f - qsbDepth * (0.5f + 0.5f * sinf(qph));
            }
            float v = a * g * sinf(ph) + noiseAmp * grand();
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            out[i] = (int16_t)v;
        }
    }
};


} // namespace cwdec

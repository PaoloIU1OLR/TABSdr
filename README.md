# TABSdr

**IT** · [EN](#english)

![TABSdr](TABSdr/splash.jpg)

Ricevitore HF via internet per **M5Stack Tab5**, pensato per l'uso radioamatoriale: bande HF, SSB/CW, spettro e decoder CW integrato. Non serve hardware radio: l'audio arriva via WiFi dai ricevitori web pubblici.

Progetto di IU1OLR.

## Funzioni (v0.7)
- **WiFi**: pagina con ricerca automatica delle reti; si tocca la rete, si scrive la password e viene salvata in `/tabsdr.txt` sulla SD (stessa sintassi `WIFIn_SSID`/`WIFIn_PASS` della OLR Suite). Usa anche le reti già salvate dalla OLR Suite (`/suite_config.txt`), senza modificare quel file.
- **Ricevitori**: elenco pubblico scaricato su richiesta dal file dati della mappa [rx.linkfanel.net](http://rx.linkfanel.net) e salvato su SD; circa 20 ricevitori italiani sono già inclusi nel firmware, così l'elenco non è mai vuoto. Schede Preferiti, Vicini (dal locatore QTH), Italia, Europa, Nord e Sud America, Asia, Oceania, Africa, con utenti collegati e distanza. Inserimento manuale `host:porta`.
- **Spettro e waterfall** sopra la frequenza: banda passante evidenziata, zoom +/−, si tocca un segnale per sintonizzarlo.
- **Frequenza**: si trascina col dito per sintonizzare, si tocca per scriverla in kHz; frecce `<` `>` `<<` `>>`; passo da 10 Hz a 5 kHz.
- **Bande** 160–10 m, con memoria di frequenza e modo per ogni banda.
- **Modi** LSB/USB/CW/AM, con modo AUTO in base al segmento di banda.
- **Filtri** applicati dal ricevitore remoto: SSB 1,8–3,0 kHz, CW 1000–100 Hz, AM 6/9 kHz.
- **CW** ricevuto come sulle radio: la frequenza mostrata è quella del segnale, nota regolabile 600/700/800/900 Hz (predefinita 800, adatta all'altoparlante del Tab5) oppure **Auto**: il decoder cerca da solo la nota e la sintonia si corregge fino a portare il segnale sulla nota (zero beat automatico).
- **Cuffie**: inserendo le cuffie l'altoparlante si spegne da solo; dal tasto in alto si può scegliere Auto / Altoparlante / Cuffie.
- S-meter e volume con livello audio automatico (niente audio basso o distorto in CW).
- **Rotazione automatica** col giroscopio (orizzontale, orizzontale capovolto, verticale), oppure fissa dal tasto in alto.
- Versione e data di compilazione sulla schermata d'avvio.
- **Decoder CW** sull'audio ricevuto (WPM, tono e SNR a schermo), con evidenza colorata di nominativi, RST, parole chiave (CQ, DE, K, 73...) e informazioni (NAME, QTH...), come in CW Assist. Le parole che il decoder scrive attaccate vengono separate da sole quando sono riconoscibili (es. `DEF5ROXF5ROX` → `DE F5ROX F5ROX`).
- Interfaccia in **italiano e inglese**.
- **Rispetto dei ricevitori**: se un ricevitore è pieno non si riprova da soli; se la connessione cade si riprova con attese crescenti e poi ci si ferma.

## Installazione (file già compilati)
Nella cartella [`bin`](bin):
- **`TABSdr_v0.7.bin`**: solo l'applicazione, per M5Launcher (da SD) o da scrivere all'indirizzo `0x10000`.
- **`TABSdr_v0.7_full.bin`**: immagine completa da 16 MB, per M5Burner/esptool all'indirizzo `0x0` (cancella eventuali launcher). Anche M5Launcher la accetta.

## Compilazione
Arduino IDE 2.x, core **M5Stack esp32 3.3.x**, scheda **M5Stack Tab5**, PSRAM abilitata, Flash 16 MB, partizione di default. Librerie: M5Unified, M5GFX. Aprire `TABSdr/TABSdr.ino`.

## Nota
TABSdr è un progetto indipendente. Si collega a ricevitori web gestiti da terzi, compatibili con il protocollo KiwiSDR, e non è affiliato né approvato dai produttori di KiwiSDR né dai gestori dei ricevitori. Usate i ricevitori pubblici con rispetto: liberate il posto quando non ascoltate.

## Licenza
Uso non commerciale (PolyForm Noncommercial). Per usare o modificare parti sostanziali del codice contattare IU1OLR (GitHub @PaoloIU1OLR).

---

## English

HF receiver over the internet for the **M5Stack Tab5**, designed for amateur radio use: HF bands, SSB/CW, spectrum and a built-in CW decoder. No radio hardware needed: the audio comes over WiFi from public web receivers.

Project by IU1OLR.

### Features (v0.7)
- **WiFi** page with automatic scan; tap a network, type the password, saved in `/tabsdr.txt`. Networks saved by OLR Suite (`/suite_config.txt`) are used too, never modified.
- **Receivers**: public list downloaded on request from the data file of the [rx.linkfanel.net](http://rx.linkfanel.net) map and cached on SD; about 20 Italian receivers are built into the firmware. Tabs: Favourites, Nearby (from your QTH locator), Italy, Europe, N/S America, Asia, Oceania, Africa, with users and distance. Manual `host:port` entry.
- **Spectrum and waterfall** above the frequency: passband shown, zoom +/−, tap a signal to tune it.
- **Frequency**: drag to tune, tap to type it in kHz; 10 Hz – 5 kHz steps.
- **Bands** 160–10 m with per-band memory; LSB/USB/CW/AM with AUTO mode; receiver-side filters.
- Headphones: the speaker turns off automatically when headphones are plugged in (Auto / Speaker / Phones button).
- S-meter, automatic audio level, **automatic rotation** (gyro) or fixed, **CW decoder** with coloured callsigns/RST/keywords, build version on the boot screen, Italian/English interface.
- **Fair use of receivers**: no automatic retry when a receiver is full; increasing delays then stop when the connection drops.

### Install
In [`bin`](bin): `TABSdr_v0.7.bin` (app only, M5Launcher or `0x10000`), `TABSdr_v0.7_full.bin` (full 16 MB image at `0x0`).

### Build
Arduino IDE 2.x, **M5Stack esp32 3.3.x** core, **M5Stack Tab5**, PSRAM enabled, 16 MB flash, default partition. Open `TABSdr/TABSdr.ino`.

### Note
TABSdr is an independent project. It connects to third-party web receivers compatible with the KiwiSDR protocol and is not affiliated with or endorsed by the KiwiSDR makers or the receiver operators.

### License
Non-commercial use (PolyForm Noncommercial). Contact IU1OLR before using or modifying substantial parts of the code.

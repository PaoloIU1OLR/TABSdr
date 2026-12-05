# KiwiSdr Tab5

![KiwiSdr Tab5](KiwiSdr/splash.jpg)

**IT** · [EN](#english)

Ricevitore HF via rete **KiwiSDR** per **M5Stack Tab5**, pensato per l'uso radioamatoriale: bande HF, SSB/CW e decoder CW integrato. Non serve hardware radio: l'audio arriva via WiFi da un KiwiSDR pubblico o privato.

Progetto di IU1OLR. Il protocollo KiwiSDR viene da *ADV SDR* (Cardputer ADV), il decoder CW da *CW Assist* (OLR Suite).

## Funzioni (v0.3)
- Pagina WiFi: ricerca automatica delle reti, tocco sulla rete, password, salvataggio in `/kiwisdr_tab5.txt` (stessa sintassi `WIFIn_SSID`/`WIFIn_PASS` della OLR Suite). Usa anche le reti già salvate dalla OLR Suite (`/suite_config.txt`), senza modificarlo
- Elenco pubblico dei ricevitori scaricato da kiwisdr.com/public (salvato su SD): schede Preferiti, Vicini (dal locatore QTH), Italia, Europa, Nord/Sud America, Asia, Oceania, Africa; utenti collegati e distanza; inserimento manuale `host:porta`
- Spettro sopra la frequenza: banda passante evidenziata, zoom +/-, si tocca un segnale per sintonizzarlo
- Frequenza grande: si trascina col dito per sintonizzare, si tocca per scriverla in kHz; frecce `<` `>` e `<<` `>>`; passo 10 Hz - 5 kHz
- Bande 160-10 m con memoria di frequenza e modo per ogni banda
- Modi LSB/USB/CW/AM; modo **AUTO** in base al segmento di banda (CW nei segmenti CW, LSB sotto 10 MHz, USB sopra)
- Filtri applicati dal server KiwiSDR: SSB 1.8/2.4/2.7/3.0 kHz, CW 1000/500/250/100 Hz, AM 6/9 kHz
- S-meter, volume, rotazione schermo 180°
- Decoder CW sull'audio del Kiwi (WPM, tono e SNR a schermo)
- Interfaccia in italiano e inglese (bottone IT/EN; parte con la lingua della OLR Suite)
- Impostazioni salvate su SD in `/kiwisdr_tab5.txt`

## Installazione (file già compilati)
Nella cartella [`bin`](bin):
- **`KiwiSdr_Tab5_v0.2_full.bin`**: immagine completa da 16 MB, da scrivere all'indirizzo `0x0` (M5Burner o esptool). È la strada più semplice per una prima installazione.
- **`KiwiSdr_Tab5_v0.2.bin`**: solo l'applicazione, per M5Launcher o per scriverla all'indirizzo `0x10000`.

Esempio con esptool:
```
esptool --chip esp32p4 --port COMx write-flash 0x0 KiwiSdr_Tab5_v0.2_full.bin
```

## Compilazione
Arduino IDE 2.x, core **M5Stack esp32 3.3.x**, scheda **M5Stack Tab5**, PSRAM abilitata, Flash 16 MB, partizione di default (le stesse impostazioni della OLR Suite Tab5). Librerie: M5Unified, M5GFX.

## Licenza
Uso non commerciale (PolyForm Noncommercial). Per usare o modificare parti sostanziali del codice contattare IU1OLR (GitHub @PaoloIU1OLR).

---

## English

HF receiver for the **M5Stack Tab5** that listens through the **KiwiSDR** network, designed for amateur radio use: HF bands, SSB/CW and a built-in CW decoder. No radio hardware is needed: the audio arrives over WiFi from a public or private KiwiSDR.

Project by IU1OLR. The KiwiSDR protocol comes from *ADV SDR* (Cardputer ADV), the CW decoder from *CW Assist* (OLR Suite).

### Features (v0.3)
- WiFi page: automatic scan, tap a network, enter the password, saved in `/kiwisdr_tab5.txt`. Networks already saved by OLR Suite (`/suite_config.txt`) are used too, never modified
- Public receiver list downloaded from kiwisdr.com/public (cached on SD): Favourites, Nearby (from your QTH locator), Italy, Europe, N/S America, Asia, Oceania, Africa; users and distance; manual `host:port` entry
- Spectrum above the frequency: passband shown, zoom +/-, tap a signal to tune it
- Large frequency display: drag to tune, tap to type it in kHz; `<` `>` `<<` `>>` buttons; 10 Hz - 5 kHz steps
- 160-10 m bands with per-band frequency and mode memory
- LSB/USB/CW/AM; **AUTO** mode from the band segment
- Server-side KiwiSDR filters: SSB 1.8-3.0 kHz, CW 1000-100 Hz, AM 6/9 kHz
- S-meter, volume, 180° screen rotation
- CW decoder on the Kiwi audio (WPM, tone and SNR shown)
- Italian and English interface
- Settings saved on SD in `/kiwisdr_tab5.txt`

### Install (prebuilt files)
In the [`bin`](bin) folder:
- **`KiwiSdr_Tab5_v0.2_full.bin`**: full 16 MB image, write it at address `0x0` (M5Burner or esptool). Easiest for a first install.
- **`KiwiSdr_Tab5_v0.2.bin`**: application only, for M5Launcher or to write at `0x10000`.

```
esptool --chip esp32p4 --port COMx write-flash 0x0 KiwiSdr_Tab5_v0.2_full.bin
```

### Build
Arduino IDE 2.x, **M5Stack esp32 3.3.x** core, **M5Stack Tab5** board, PSRAM enabled, 16 MB flash, default partition. Libraries: M5Unified, M5GFX.

### License
Non-commercial use (PolyForm Noncommercial). Contact IU1OLR before using or modifying substantial parts of the code.

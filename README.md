# Rete LoRa mesh per l'Internet of Things

Andrea Altomonte, esame di Internet of Things, 11 novembre 2026.
Progetto di partenza: https://github.com/seedingcode/lora-mesh-network



## Cosa c'è nella cartella

- `relazione/`: la relazione in PDF (30 pagine).
- `presentazione/`: le slide dell'esame (20 slide).
- `firmware/`: versione finale (v8) di gateway, nodo (sender e relay) e `setNodeId`, più `ISTRUZIONI_v8.md` con i comandi usati nelle uscite. In `firmware/versioni/` ci sono le versioni intermedie.
- `analisi/`: il logger MQTT (`mqtt_logger_v4.py`), gli script che lanciano le prove in casa e quelli che le analizzano. In `analisi/versioni/` le versioni vecchie.
- `dati/`: i dati grezzi, una cartella per giornata di prove (CSV del logger, log seriali, tracce GPX). Come leggerli è scritto in `dati/LEGGIMI.txt`.
- `log_prove.md`: le prove in ordine di lavoro, con condizioni, risultati e limiti.

## Il sistema

Tre schede LILYGO TTGO T3 V1.6.1 (ESP32, radio SX1276 a 868 MHz, display OLED):

- nodo 1: gateway, con Wi-Fi e MQTT
- nodo 2: relay
- nodo 3: sender, con sensore DHT22 (temperatura e umidità)

Il sender manda il dato in LoRa al gateway, direttamente o passando dal relay (RadioHead `RHMesh`). Il gateway lo pubblica su un broker MQTT (`test.mosquitto.org`, topic `unirc/iot/loramesh`) e un logger Python lo salva in CSV.

Parametri radio: 868,0 MHz, banda 125 kHz, coding rate 4/5, 14 dBm su PA_BOOST, un invio ogni 20 s, 3 ritrasmissioni. Lo spreading factor parte da 7 e si cambia da monitor seriale (`sf 9`, `sf 12`).

## Come rifare le prove

1. ID dei nodi, una volta sola per scheda: in `firmware/setNodeId/src/setNodeId_EEPROM.cpp` si imposta `nodeId` (1, 2, 3), si compila e si carica, cambiando scheda ogni volta.
2. Gateway (scheda 1): in `firmware/gateway/src` si copia `credentials.h.example` in `credentials.h`, si scrivono SSID e password del Wi-Fi, poi si compila e si carica.
3. Relay (scheda 2): in `firmware/nodo/src/node_x_con_DHT22_v8.cpp` si mette `singlehop = false` e `multihop = true`.
4. Sender (scheda 3): lo stesso file con `singlehop = true` e `multihop = true`.
5. Logger: `pip install paho-mqtt`, poi `python analisi/mqtt_logger_v4.py`.
6. Prove in casa: `analisi/t1_ping.py` per quelle sul ping e `analisi/stress_a.py` per il carico. Ogni script scrive in un CSV gli orari dei blocchi, che si analizzano con `analizza_t1.py`, `analizza_t2.py` e `analizza_stress.py`.
7. Uscite sul percorso: SF e potenza si impostano dal monitor seriale come in `firmware/ISTRUZIONI_v8.md`. Il monitor del gateway deve registrare l'orario (`monitor_filters = time, log2file` in `platformio.ini`), perché i pacchetti si abbinano alla traccia GPX con quell'orario.

## Comandi

Gateway (monitor seriale a 115200 baud o topic `unirc/iot/loramesh/gw/cmd`): `ping on|off|<ms>`, `retries <n>`, `sf <7..12>`, `power <dBm>`, `status`.
Nodo (solo monitor seriale): `period <ms>` (minimo 1500), `retries <n>`, `upd on|off`, `sf <7..12>`, `power <dBm>`, `status`.

Il gateway pubblica `nodeN/temperature`, `nodeN/humidity`, `nodeN/link` (RSSI, SNR, ultimo hop, next hop), `gw/routes` (255 vuol dire nessuna rotta) e `gw/status`.

## Cose da sapere

- Le prove con SF9 e SF12 e quelle di stress con periodo da 8 s in giù superano il limite di duty cycle dell'1 % a 868 MHz. Sono prove sperimentali di portata e di carico e il firmware non controlla il duty cycle (relazione, sezione 12).
- Nelle uscite sul percorso il nodo non era collegato al PC: l'analisi usa il log del gateway e la traccia GPX, quindi non si distingue un dato perso da un ACK perso. Le uscite sono una per condizione e in giorni diversi, i risultati sono ordini di grandezza.
- La potenza di 14 dBm è quella richiesta al firmware, non è stata misurata all'antenna.
- `credentials.h` non c'è perché contiene le credenziali Wi-Fi di chi compila.
- I `platformio.ini` li ho scritti per la consegna e non li ho compilati; i `.cpp` sono quelli caricati sulle schede.
- `analisi/mappe_v2.py` costruisce le mappe delle uscite e richiede un'immagine di base (`basemap.py`) che non è inclusa; è lì per documentare il metodo.

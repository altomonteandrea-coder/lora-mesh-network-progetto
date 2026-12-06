# Istruzioni v8: prove sul percorso con SF variabile

Novità rispetto alla v7 (solo queste):
- Nuovi comandi `sf N` (7..12) e `power N` (PA_BOOST 5..20 dBm) sia sul nodo sia sul gateway. La scheda li salva in flash: restano anche dopo uno spegnimento (per esempio quando passi dal PC al power bank).
- Il timeout dell'ACK ora dipende dall'SF. A SF11 e SF12 l'ACK dura 0,5-0,8 s, mentre quello standard di RadioHead (200-400 ms) lo avrebbe dichiarato perso sempre.
- Potenza di default 14 dBm in PA_BOOST (prima il valore -1 veniva portato a +5).
- Gateway: ping spento di default. Nodo: pacchetti UPD spenti di default (nodo 2 spento = ogni invio aspetterebbe i timeout).
- Periodo di invio di default 20 s (prima 16 s).
- Riga CFG più ricca: SF, potenza, timeout ACK, tempo in aria dei pacchetti, bit LDRO (deve valere 1 a SF11 e SF12).
- Riga TX con 2 colonne in più alla fine: `sf,toa_ms`.

## Prima di tutto, una volta sola
1. Copia `node_gtw_v8.cpp` nel progetto del gateway e `node_x_con_DHT22_v8.cpp` in `src/` per il nodo 3 (stesse impostazioni sensore e RFO false già presenti: `TX_USE_RFO false`, `SENSOR_SIMULATED 0`).
2. Compila e carica il gateway (nodo 1) e il nodo 3. Il nodo 2 resta spento.
3. Orari nei log: apri `platformio.ini` e guarda la riga `monitor_filters`. Deve contenere `time` (esempio: `monitor_filters = time, log2file`). Senza orario nel log non si possono abbinare i pacchetti al GPS.

## Per ogni SF (esempio SF9)
Gateway, a casa, prima di uscire:
1. Collega il gateway al PC, apri il monitor, scrivi `sf 9` e premi invio.
2. Controlla che la riga `CFGCHG` mostri `SF=9`. (A SF11/SF12 deve mostrare anche `ldro=1`.)
3. Staccalo dal PC e collegalo al power bank, nel punto fisso scelto.

Nodo 3, con il portatile:
1. Collega il nodo al portatile, apri il monitor (con il log attivo) e scrivi `sf 9`.
2. Controlla `CFGCHG` con `SF=9`.
3. Aspetta qualche riga `TX,...,S,...` (S = consegnato) con il nodo vicino al gateway.
4. Avvia GPS Logger, aspetta 1 minuto che si stabilizzi, poi cammina sul percorso 1 fino a circa 1,3 km e torna.
5. Ferma GPS e monitor. Salva i file con nome chiaro: `SF9_log.log` e `SF9_traccia.gpx`.

## Cose da sapere
- Se il nodo si riavvia, ricorda l'ultimo SF dato, ma controlla comunque la riga `CFG` all'accensione.
- Tempi in aria (pacchetto dati da circa 45 byte): SF7 108 ms, SF8 195 ms, SF9 349 ms, SF10 657 ms, SF11 1397 ms, SF12 2466 ms.
- Duty cycle (limite 1% nella banda 868.0-868.6 MHz): un pacchetto ogni 20 s è già oltre il limite da SF9 in su (SF9: 349 ms / 20 s = 1,7%). Per la tesina è un risultato da discutere, non un errore.
- Se a un certo SF il nodo scrive quasi solo `F` anche vicino al gateway, controlla che SF di nodo e gateway siano uguali (riga `CFG`).
- Valore RSSI/SNR nella riga TX: è quello dell'ACK che il nodo riceve dal gateway (collegamento gateway -> nodo). Quello nodo -> gateway lo pubblica il gateway su MQTT (topic `link`), ma solo se il gateway ha il Wi-Fi.

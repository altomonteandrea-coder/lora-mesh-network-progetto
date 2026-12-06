# Log delle prove, in ordine di lavoro

Le date sono indicative. Ogni prova riporta condizioni, risultato e limiti.

## 1. Costruzione e prime verifiche (temperatura simulata)
- Catena completa verificata con un sottoscrittore da terminale e con MQTT Explorer.
- Wireshark: handshake TCP, Connect, Subscribe, Publish e keep-alive MQTT sulla porta 1883.
- Collegamento diretto, relay spento: 26 invii su 26 (RSSI circa -101 dBm).
- Attenuazione con schermatura dell'antenna: 102 su 106 (96,2 %) a circa -114 dBm; collegamento diretto perso a circa -122 dBm.
- Multi-hop: passaggio al relay non osservato in modo stabile. Risultato parziale.

## 2. Sensore reale (DHT22)
- Reattività: con un dito sul sensore, +7,7 gradi in circa 2 minuti, 63 % della salita in circa 50 s.
- Durata: circa 138 minuti, consegna stimata circa 91 %; poi circa 90 minuti, circa 94 %.
- Frame a zero del sensore e riavvii dovuti al contatto non saldato; filtro nel firmware.
- Umidità aggiunta al messaggio; prova con un soffio sul sensore: da circa 58 % a 81 %.

## 3. Strumentazione e diagnosi
- Prova di circa 2 ore: contatore del nodo 92,9 %; perdita lato radio stimata circa 18 %.
- Prova di 30 minuti con registrazione per ciclo: 107 pacchetti su circa 114 (93,9 %); perdite attribuite una per una.
- Su 117 invii con segnale forte, 8 falliti, tutti sovrapposti a un ping del gateway.
- Periodo di uplink debole del nodo 3 (circa -105 dBm a 25 cm) risolto da solo; causa non identificata.

## 4. Prova dei ping (quattro blocchi da 15 minuti: ping spento, acceso, spento, acceso)
Condizioni: schede a circa 30 cm, periodo di invio 16 s, RSSI circa -30 dBm, SNR circa +9 dB.

Nodo 2 spento (T1):

| Blocco | Ping | Arrivati | Attesi | Persi % | Intervallo max (s) |
| --- | --- | --- | --- | --- | --- |
| 1 | spento | 56 | 56 | 0,5 | 18,0 |
| 2 | acceso | 34 | 56 | 39,6 | 63,5 |
| 3 | spento | 58 | 56 | -3,1 | 18,0 |
| 4 | acceso | 33 | 56 | 41,3 | 50,4 |

Nodo 2 acceso (T2):

| Blocco | Ping | Arrivati | Attesi | Persi % | Intervallo max (s) |
| --- | --- | --- | --- | --- | --- |
| 1 | spento | 57 | 56 | -1,3 | 18,0 |
| 2 | acceso | 55 | 57 | 4,0 | 32,9 |
| 3 | spento | 35 | 56 | 37,8 | 357,7 |
| 4 | acceso | 54 | 56 | 4,0 | 32,0 |

Lettura: con il nodo 2 spento il ping verso di lui blocca il gateway circa 4 s (half-duplex, non ascolta) e si perdono circa 4 pacchetti su 10; con il nodo 2 acceso il ping dura circa 85 ms e la perdita scende a circa 4 %.
Limiti: una sola sessione per prova. Nel blocco 3 di T2 c'è un'interruzione isolata di circa 6 minuti, con ping spento, di cui non è nota la causa. I valori negativi indicano che gli attesi sono una stima (periodo casuale 14-18 s).

## 5. Stress di carico (Prova A, 20 ottobre)
Due sender vicini (nodi 2 e 3), gateway in un'altra stanza, SF7, periodo medio 8, 4, 2 e 1,5 s, 3 ritrasmissioni (un blocco a 1,5 s con una sola). Un solo run di 5-10 minuti per blocco.
- Perdita sui cicli sotto il 4 % fino a 4 s; 17,9 % a 1,5 s con 3 ritrasmissioni, 31,6 % con una.
- Circa il 60 % dei singoli tentativi fallisce a 2 e 1,5 s, contro circa il 25 % dell'ALOHA puro sui soli pacchetti dati.
- A 8 s i tentativi falliti sono il 23,5 % (atteso 4,6 %): non tutto si spiega con le collisioni.
- Limiti: run singoli, sensore del nodo 2 simulato, periodi da 8 s in giù oltre il limite di duty cycle dell'1 %.

## 6. Attenuazione e multi-hop (19 e 20 ottobre)
Ping del gateway spento, firmware v7, periodo 16 s, 3 ritrasmissioni, relay a circa 40 cm dal nodo 3 (19 ottobre e Prova B) o a metà strada (Prova C).
- 19 ottobre, antenna del nodo 3 scollegata: diretto regge fino a circa -128 dBm; finestra stabile col relay di 25,6 minuti, 97 pacchetti su 97.
- Prova B (20 ottobre): traffico dal relay per 30,4 minuti, 110 pacchetti su circa 115 (96 %); passaggio diretto-relay in 28 s senza pacchetti persi.
- Prova C (20 ottobre), gateway attenuato: passaggio dopo 17,8 s dall'ultimo pacchetto diretto; nella finestra 13 pacchetti su circa 22 (59 %) con uno stallo di 157 s; su tutta la prova 90 su circa 101 (89 %).
- Il cambio di rotta avviene solo dopo un invio non confermato; lo stallo di Prova C resta senza causa verificata.

## 7. RFO contro PA_BOOST (22 e 23 ottobre)
Nodi 1 e 3 a circa 30 cm, nodo 2 spento, cambiata solo l'uscita del nodo 3.
- Con RFO il segnale arriva 65-80 dB sotto PA_BOOST (23 ottobre: -114 contro -47 dBm).
- Non consegnati dopo 3 ritrasmissioni: 0 % con PA_BOOST, 5 % con RFO (il 22 ottobre 6 % e 26 %).
- Conclusione: la potenza non dà un'attenuazione ripetibile; per ridurre il segnale si usa l'attenuazione fisica dell'antenna.
- Anomalie: riavvio del nodo 3 per watchdog durante la lettura del DHT22, DHT22 instabile, campione piccolo.

## 8. Uscite sul percorso con GPS (23-25 ottobre)
Gateway a casa, nodo 3 sul cruscotto dell'auto, 868,0 MHz, BW 125 kHz, CR 4/5, 14 dBm in PA_BOOST, un pacchetto ogni 20 s, 3 ritrasmissioni, ping spento. Abbinamento dei pacchetti al GPS per secondo. Firmware v8.

| Uscita | Data | Portata con dati, senza relay | Note |
| --- | --- | --- | --- |
| SF7 | 23 ottobre | 411 m | 61 pacchetti ricevuti; sosta di 3 minuti al punto più lontano (1,35 km), nessun pacchetto |
| SF9 | 24 ottobre | 284 m | pioggia leggera |
| SF12 | 24 ottobre | 764 m | pioggia leggera; al punto più lontano (circa 1,29 km) nessun pacchetto con dati |
| Relay SF12 | 24 ottobre | non valida | il gateway ha perso Internet e la riconnessione MQTT bloccante lo ha tenuto fuori dall'ascolto oltre il 90 % del tempo |
| Relay SF12 | 25 ottobre | fino a circa 1,35 km | 45 pacchetti su 49 (92 %); 17 via relay, 28 diretti; Wi-Fi del gateway disattivato |
| SF9 ripetuta | 25 ottobre | 686 m | senza pioggia |

- Tempi in aria (45 byte): SF7 108 ms, SF9 349 ms, SF12 2466 ms; duty cycle a un pacchetto ogni 20 s: circa 0,5 %, 1,7 %, 12,3 %. SF9 e SF12 superano il limite dell'1 %, valori minimi che non contano ACK e ritrasmissioni.
- Il relay migliora il margine ma non è dimostrato indispensabile, perché al punto più lontano sono arrivati anche pacchetti diretti.
- Limiti: una sola uscita per condizione, giorni diversi, nodo in auto, relay fuori dal veicolo. Le differenze tra 686 m e 764 m sono inferiori all'intervallo tra due pacchetti (120-170 m).

La discussione completa e le avvertenze sono nella tesina, sezioni 11 e 12 (`relazione/`).

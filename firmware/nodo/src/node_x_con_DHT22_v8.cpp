// node_x_con_DHT22_v8.cpp - nodo sender/relay con sensore DHT22
// v8: SF (7..12) e potenza modificabili da comando, timeout ACK adattato all'SF.
//
// Sender: singlehop = true, multihop = true. Relay: singlehop = false, multihop = true.
// Ogni sender invia il proprio dato al gateway; tutti i nodi con multihop ascoltano
// e inoltrano i pacchetti degli altri.
//
// Comandi dal monitor seriale (scrivere la riga e premere invio, senza ricaricare il firmware):
//   period 8000        periodo medio di invio in ms (minimo 1500)
//   retries 0          ritrasmissioni RadioHead (0..10)
//   upd on | upd off   pacchetti "temp" verso gli altri nodi dopo ogni ciclo
//   sf 9               spreading factor (7..12); ricalcola anche il timeout dell'ACK
//   power 14           potenza in dBm (PA_BOOST 5..20; RFO -1..14)
//   (sf e power vengono salvati in flash: restano anche dopo lo spegnimento)
//   status             stampa la configurazione
//
// Con SENSOR_SIMULATED 1 il nodo usa valori simulati (per le schede senza DHT22).
// La riga CFG lo dichiara: quei dati non sono misure reali.

#include <Arduino.h>
#include <SPI.h>
#include <RH_RF95.h>
#include <U8x8lib.h>
#include <EEPROM.h>
#include <RHRouter.h>
#include <RHMesh.h>
#include <Preferences.h>
#include <algorithm>
#include <ArduinoJson.h>
#include <vector>
#include <DHT.h>
#include <set>

// ================= PARAMETRI DI PROVA =================
bool singlehop = true;   // true = il nodo invia i propri dati al gateway (sender); false = relay
bool multihop  = true;   // true = il nodo ascolta/inoltra (relay) e invia i pacchetti UPD
bool debug     = true;   // true = messaggi di debug in seriale

#define SENSOR_SIMULATED 0        // 0 = DHT22 reale, 1 = valori simulati
#define TX_POWER_DBM 14           // potenza di trasmissione in dBm (14 = limite di legge a 868.0-868.6 MHz)
#define SF_DEFAULT 7              // spreading factor iniziale (cambiabile con il comando "sf N")
#define TX_USE_RFO false         // true = uscita RFO (minimo -1 dBm), false = PA_BOOST (minimo 5 dBm)
#define TX_PERIOD_MS_DEFAULT 20000UL   // periodo medio di invio (a SF alti il pacchetto dura secondi)
#define TX_RETRIES_DEFAULT 3      // ritrasmissioni RadioHead per ogni invio
#define UPD_ENABLED_DEFAULT 0     // 1 = dopo ogni ciclo manda "temp" agli altri nodi (aggiorna le rotte).
                                  // 0 per le prove single hop: il nodo 2 e' spento e ogni UPD aspetterebbe i timeout
// ======================================================

#define RH_HAVE_SERIAL
#define LED 25
#define N_NODES 3

#define DHTPIN 4
#define DHTTYPE DHT22
DHT dht(DHTPIN, DHTTYPE);
float lastValidTemp = 25.0;
float lastValidHum = 50.0;
bool haveValidTemp = false;
uint8_t rejectCount = 0;
uint32_t cycleNo = 0;

#ifdef ARDUINO_HELTEC_WIFI_LORA_32_V2
    #define SS    18
    #define RST   14
    #define DI0   26
    #define SCK   5
    #define MISO  19
    #define MOSI  27
    #define OLED_SCL 15
    #define OLED_SDA 4
    #define OLED_RST 16
#else
    // TTGO T3 v1.6.1
    #define SS    18
    #define RST   23
    #define DI0   26
    #define SCK   5
    #define MISO  19
    #define MOSI  27
    #define OLED_SCL 22
    #define OLED_SDA 21
    #define OLED_RST -1
#endif

RH_RF95 rf95(SS, DI0);
U8X8_SSD1306_128X64_NONAME_SW_I2C u8x8(/* clock=*/OLED_SCL, /* data=*/OLED_SDA, /* reset=*/OLED_RST);

uint8_t nodeId;
uint8_t tmp_nodeId;
uint8_t routes[N_NODES];
int16_t rssi[N_NODES];
char TempValues[64];     // [{"n":[tt.t,hh.h],"route":r}][destD,nextN]
char RandToUpdate[5];
unsigned long randomValue;
unsigned long nextTxOpp = 0;
unsigned long nextUpdate = 0;
bool firstTime;
unsigned long txSuccess = 0;
unsigned long txUnsuccess = 0;
unsigned long txDuration = 0;

// parametri modificabili a caldo
uint32_t txPeriodMs = TX_PERIOD_MS_DEFAULT;
uint8_t  txRetries  = TX_RETRIES_DEFAULT;
bool     updEnabled = (UPD_ENABLED_DEFAULT != 0);

RHMesh *manager;
char buf[RH_MESH_MAX_MESSAGE_LEN];

// ---------- parametri radio modificabili a caldo (v8) ----------
uint8_t sfNow = SF_DEFAULT;          // spreading factor in uso (7..12)
int8_t  txPowerNow = TX_POWER_DBM;   // potenza richiesta in dBm

// Tempo in aria (ms) di un pacchetto LoRa BW125 kHz, CR 4/5, header esplicito, CRC, preambolo 8.
// payloadLen = byte totali trasmessi (applicativo + intestazioni RadioHead).
uint32_t toaMs(uint16_t payloadLen, uint8_t sf)
{
  float tsym = (float)(1UL << sf) / 125.0f;               // ms
  int de = (tsym > 16.0f) ? 1 : 0;                          // low data rate optimize
  float num = 8.0f * payloadLen - 4.0f * sf + 28.0f + 16.0f;
  float den = 4.0f * (sf - 2 * de);
  int nPay = 8 + (int)(ceilf(num / den) * 5.0f);            // 5 = CR 4/5 + 4
  if (nPay < 8) nPay = 8;
  return (uint32_t)((12.25f + nPay) * tsym + 0.5f);
}
// pacchetto dati visto dalla radio: applicativo + 5 (RHRouter) + 1 (RHMesh) + 4 (RHGenericDriver)
uint32_t toaDataMs(uint16_t appLen, uint8_t sf) { return toaMs(appLen + 10, sf); }

// timeout dell'ACK: l'ACK (5 byte) dura toaMs(5) e RadioHead aspetta tra T e 2T.
// Con T = 1.3 * durata ACK + 80 ms il primo ACK non viene mai dichiarato perso per errore.
uint16_t ackTimeoutFor(uint8_t sf)
{
  uint32_t t = (uint32_t)(toaMs(5, sf) * 1.3f) + 80;
  if (t < 200) t = 200;   // valore standard RadioHead
  return (uint16_t)t;
}

// applica SF, potenza e timeout (la radio va messa in idle prima di cambiare i registri)
void applyRadio()
{
  rf95.setModeIdle();
  rf95.setTxPower(txPowerNow, TX_USE_RFO);
  rf95.setSpreadingFactor(sfNow);
  manager->setTimeout(ackTimeoutFor(sfNow));
}

// la scheda ricorda l'ultimo SF e l'ultima potenza dati con i comandi "sf" e "power" (memoria flash):
// restano validi anche dopo uno spegnimento (per esempio quando si passa dal PC al power bank).
Preferences radioPrefs;
void loadRadioPrefs()
{
  radioPrefs.begin("loraradio", false);
  sfNow = radioPrefs.getUChar("sf", SF_DEFAULT);
  txPowerNow = radioPrefs.getChar("pw", txPowerNow);
  if (sfNow < 7 || sfNow > 12) sfNow = SF_DEFAULT;
}
void saveRadioPrefs()
{
  radioPrefs.putUChar("sf", sfNow);
  radioPrefs.putChar("pw", txPowerNow);
}

float generateTempValue();
bool dhtFrameValid(float t, float h);

int freeMem() { return ESP.getFreeHeap(); }

// intervallo casuale tra 7/8 e 9/8 del periodo (con 16000 ms: 14000..18000)
unsigned long randomInterval()
{
  uint32_t lo = txPeriodMs - txPeriodMs / 8;
  uint32_t hi = txPeriodMs + txPeriodMs / 8;
  return (unsigned long)random(lo, hi + 1);
}

void printCfg(const char *tag)
{
  int ldro = (rf95.spiRead(0x26) & 0x08) ? 1 : 0;   // bit low data rate optimize (SF11/12 a 125 kHz)
  Serial.printf("%s,freq_MHz=868.0,SF=%u,BW=125kHz,CR=4/5,tx_dBm_req=%d,RFO=%d,CAD_ms=500,retries=%u,"
                "ack_timeout_ms=%u-%u,toa_dati45B_ms=%lu,toa_ack_ms=%lu,ldro=%d,period_ms=%lu,upd=%d,sensor=%s,"
                "singlehop=%d,multihop=%d,node=%u\n",
      tag, (unsigned)sfNow, (int)txPowerNow, (int)TX_USE_RFO, (unsigned)txRetries,
      (unsigned)ackTimeoutFor(sfNow), (unsigned)(2 * ackTimeoutFor(sfNow)),
      (unsigned long)toaDataMs(45, sfNow), (unsigned long)toaMs(5, sfNow), ldro,
      (unsigned long)txPeriodMs, (int)updEnabled, SENSOR_SIMULATED ? "SIMULATO" : "DHT22",
      (int)singlehop, (int)multihop, (unsigned)nodeId);
}

// comandi dal monitor seriale (una riga, terminata da invio)
void handleCommand(String cmd)
{
  cmd.trim();
  if (cmd.length() == 0) return;
  if (cmd.startsWith("period "))
  {
    long v = cmd.substring(7).toInt();
    if (v >= 1500 && v <= 600000)
    {
      txPeriodMs = (uint32_t)v;
      nextTxOpp = millis() + randomInterval();
      printCfg("CFGCHG");
    }
    else Serial.println(F("CMD: period fuori range (1500..600000 ms)"));
  }
  else if (cmd.startsWith("retries "))
  {
    long v = cmd.substring(8).toInt();
    if (v >= 0 && v <= 10)
    {
      txRetries = (uint8_t)v;
      manager->setRetries(txRetries);
      printCfg("CFGCHG");
    }
    else Serial.println(F("CMD: retries fuori range (0..10)"));
  }
  else if (cmd.startsWith("sf "))
  {
    long v = cmd.substring(3).toInt();
    if (v >= 7 && v <= 12)
    {
      sfNow = (uint8_t)v;
      applyRadio();
      saveRadioPrefs();
      printCfg("CFGCHG");
    }
    else Serial.println(F("CMD: sf fuori range (7..12)"));
  }
  else if (cmd.startsWith("power "))
  {
    long v = cmd.substring(6).toInt();
    long lo = TX_USE_RFO ? -1 : 5;
    long hi = TX_USE_RFO ? 14 : 20;
    if (v >= lo && v <= hi)
    {
      txPowerNow = (int8_t)v;
      applyRadio();
      saveRadioPrefs();
      printCfg("CFGCHG");
    }
    else Serial.println(F("CMD: power fuori range (PA_BOOST 5..20, RFO -1..14)"));
  }
  else if (cmd == "upd off") { updEnabled = false; printCfg("CFGCHG"); }
  else if (cmd == "upd on")  { updEnabled = true;  printCfg("CFGCHG"); }
  else if (cmd == "status")  { printCfg("CFG"); }
  else Serial.println(F("CMD sconosciuto. Validi: period N | retries N | sf N | power N | upd on|off | status"));
}

String serialLine = "";
void pollSerial()
{
  while (Serial.available())
  {
    char c = (char)Serial.read();
    if (c == '\n' || c == '\r')
    {
      if (serialLine.length() > 0) { handleCommand(serialLine); serialLine = ""; }
    }
    else if (serialLine.length() < 40) serialLine += c;
  }
}

void setup()
{
  randomSeed(analogRead(0));
  pinMode(LED, OUTPUT);
  Serial.begin(115200);
  Serial.printf("\ngetMaxAllocHeap: %d bytes\n", ESP.getMaxAllocHeap());
  SPI.begin(SCK, MISO, MOSI, SS);
  while (!Serial)
    ;
  u8x8.begin();

#if !SENSOR_SIMULATED
  dht.begin();
  Serial.println("DHT22 inizializzato");
  // riscaldamento: fino a 5 tentativi per avere un frame valido come riferimento del filtro
  for (uint8_t i = 0; i < 5 && !haveValidTemp; i++)
  {
    delay(2100);
    float t0 = dht.readTemperature();
    float h0 = dht.readHumidity();
    if (dhtFrameValid(t0, h0) && t0 > -40.0 && t0 < 80.0)
    {
      lastValidTemp = t0;
      lastValidHum = h0;
      haveValidTemp = true;
      Serial.printf("DHT22: prima lettura valida %.1f C (umidita %.1f %%)\n", t0, h0);
    }
    else
    {
      Serial.printf("DHT22: tentativo %d senza frame valido (t=%.1f h=%.1f)\n", i + 1, t0, h0);
    }
  }
#else
  haveValidTemp = true;
  lastValidTemp = 24.0;
  lastValidHum = 50.0;
  Serial.println("SENSORE SIMULATO: i valori NON sono misure reali");
#endif

  firstTime = true;
  u8x8.setFont(u8x8_font_chroma48medium8_r);
  u8x8.drawString(0, 0, "LoRaMeshNode");

  EEPROM.begin(1);
  nodeId = EEPROM.read(0);
  Serial.printf("LoRa Mesh Node %d\n", nodeId);
  if (nodeId > N_NODES)
  {
    Serial.print(F("EEPROM nodeId invalid: "));
    Serial.println(nodeId);
    nodeId = N_NODES + 1;
  }
  u8x8.setCursor(14, 0);
  u8x8.print(nodeId);

  Serial.println("Starting LoRa initialization...");
  if (!rf95.init())
  {
    Serial.println("RF95 init failed - Check your wiring!");
    while (1)
      ;
  }
  Serial.println("RF95 init succeeded");

  manager = new RHMesh(rf95, nodeId);
  if (!manager->init())
  {
    Serial.println("Mesh manager init failed");
  }
  else
  {
    Serial.println("Mesh manager init succeeded");
    manager->clearRoutingTable();
  }

  loadRadioPrefs();
  delay(50);
  rf95.setTxPower(txPowerNow, TX_USE_RFO);
  delay(50);
  rf95.setFrequency(868.0);
  delay(100);
  rf95.setCADTimeout(500);
  rf95.setSpreadingFactor(sfNow);
  manager->setTimeout(ackTimeoutFor(sfNow));
  manager->setRetries(txRetries);
  delay(50);

  Serial.println(F("RF95 & Mesh ready"));
  printCfg("CFG");
  Serial.println(F("FORMAT,TX=ms,ciclo,rotta_inizio,sonda,sonda_retx,esito,errore,retx,durata_ms,len,rssi,snr,sf,toa_ms|UPD=ms,dest,errore,retx,durata_ms|RX=ms,from,len,rssi,snr"));
  Serial.println(F("COMANDI: period N | retries N | sf N | power N | upd on|off | status"));

  for (uint8_t n = 1; n <= N_NODES; n++)
  {
    routes[n - 1] = 0;
    rssi[n - 1] = 0;
  }
  Serial.printf("FreeHeap after setup : %d\n", freeMem());
}

const __FlashStringHelper *getErrorString(uint8_t error)
{
  switch (error)
  {
  case 1: return F("invalid length");
  case 2: return F("no route");
  case 3: return F("timeout");
  case 4: return F("no reply");
  case 5: return F("unable to deliver");
  }
  return F("unknown");
}

void updateRoutingTable()
{
  Serial.println("Updating routing table...");
  for (uint8_t n = 1; n <= N_NODES; n++)
  {
    RHRouter::RoutingTableEntry *route = manager->getRouteTo(n);
    if (route == NULL)
    {
      Serial.printf("Checkpoint - route is null for node: %d\n", n);
      routes[n - 1] = 255;
      continue;
    }
    Serial.printf("Found route to node %d via next hop %d\n", n, route->next_hop);
    if (n == tmp_nodeId)
    {
      routes[n - 1] = 255;
    }
    else
    {
      routes[n - 1] = route->next_hop;
      if (routes[n - 1] == 0) rssi[n - 1] = 0;
    }
  }
}

// Frame DHT22 valido solo se t e h sono numeri e 0 < h <= 100 (scarta il frame di soli zeri).
bool dhtFrameValid(float t, float h)
{
  return !(isnan(t) || isnan(h) || h <= 0.0 || h > 100.0);
}

// Temperatura: frame non valido o anomalo (fuori -40..80 o salto > 5 C) -> ultimo valore valido;
// se l'anomalia persiste per 3 chiamate su frame validi, il nuovo valore viene accettato.
float generateTempValue()
{
#if SENSOR_SIMULATED
  lastValidTemp += (float)random(-3, 4) / 10.0;
  lastValidHum += (float)random(-5, 6) / 10.0;
  if (lastValidTemp < 18.0) lastValidTemp = 18.0;
  if (lastValidTemp > 32.0) lastValidTemp = 32.0;
  if (lastValidHum < 35.0) lastValidHum = 35.0;
  if (lastValidHum > 75.0) lastValidHum = 75.0;
  return lastValidTemp;
#else
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!dhtFrameValid(t, h))
  {
    Serial.printf("DHT22: frame non valido (t=%.1f h=%.1f), uso ultimo valore valido\n", t, h);
    return lastValidTemp;
  }
  if (haveValidTemp && (t < -40.0 || t > 80.0 || fabs(t - lastValidTemp) > 5.0))
  {
    rejectCount++;
    if (rejectCount < 3)
    {
      Serial.printf("DHT22: lettura anomala %.1f scartata (ultimo valido %.1f)\n", t, lastValidTemp);
      return lastValidTemp;
    }
  }
  rejectCount = 0;
  haveValidTemp = true;
  lastValidTemp = t;
  lastValidHum = h;
  return t;
#endif
}

void getDataString(char *p, int nodeNum)
{
  float res = generateTempValue();
  RHRouter::RoutingTableEntry *route = manager->getRouteTo(1);
  uint8_t next_hop = (route != NULL) ? route->next_hop : 0;

  p[0] = '\0';
  strcat(p, "[{\"");
  sprintf(p + strlen(p), "%d", nodeNum);
  strcat(p, "\":[");
  strcat(p, String(res, 1).c_str());
  strcat(p, ",");
  strcat(p, String(lastValidHum, 1).c_str());
  strcat(p, "],\"route\":");
  sprintf(p + strlen(p), "%d", next_hop);
  strcat(p, "}]");
}

void getRandomString(char *p)
{
  p[0] = '\0';
  strcat(p, "temp");
}

void getRouteStatToGw(char *p, uint8_t destTo1, uint8_t next_hopTo1)
{
  strcat(p, "[dest");
  sprintf(p + strlen(p), "%d", destTo1);
  strcat(p, ",next");
  sprintf(p + strlen(p), "%d", next_hopTo1);
  strcat(p, "]");
}

void loop()
{
  pollSerial();

  u8x8.drawString(0, 1, "T: ");
  u8x8.setCursor(3, 1);
  u8x8.print(millis());

  if (firstTime)
  {
    randomValue = (unsigned long)random(14000, 17000);
    nextUpdate = millis() + randomValue;
    updateRoutingTable();
    firstTime = false;
    nextTxOpp = millis() + randomInterval();
  }
  if (millis() >= nextUpdate)
  {
    updateRoutingTable();
    randomValue = (unsigned long)random(10000, 13000);
    nextUpdate += randomValue;
    if (nextUpdate < millis()) nextUpdate = millis() + randomValue;
  }

  if (millis() >= nextTxOpp)
  {
    unsigned long iv = randomInterval();
    nextTxOpp += iv;
    if (nextTxOpp < millis()) nextTxOpp = millis() + iv; // se in ritardo, niente raffiche di recupero
    Serial.println(F(""));

    tmp_nodeId = EEPROM.read(0);
    getDataString(TempValues, tmp_nodeId);
    Serial.printf("%s -> %s\n", SENSOR_SIMULATED ? "SIM" : "DHT22", TempValues);

    uint8_t dest_to1 = 1;
    uint8_t next_hopto1 = 0;
    RHRouter::RoutingTableEntry *route = manager->getRouteTo(1);
    if (route == NULL)
      Serial.printf("No route found to node 1 from node %d\n", nodeId);
    else
      next_hopto1 = route->next_hop;

    // variabili di strumentazione del ciclo
    cycleNo++;
    uint8_t  logRt0 = next_hopto1;
    int      logProbe = -1;
    uint32_t logProbeRetx = 0;
    char     logRes = 'N';       // S = inviato e confermato, F = inviato e non confermato, N = non inviato
    uint8_t  logErr = 0;
    uint32_t logRetx = 0;
    unsigned long logDur = 0;
    int      logSnr = 0;
    int      logRssi = 0;

    if (singlehop)
    {
      // route assente: sonda breve, RHMesh lancia da solo la ricerca e la ricrea
      if (next_hopto1 == 0)
      {
        Serial.println(F("Route verso nodo 1 assente: invio sonda per farla riscoprire"));
        getRandomString(RandToUpdate);
        uint32_t pr0 = manager->retransmissions();
        logProbe = manager->sendtoWait((uint8_t *)RandToUpdate, strlen(RandToUpdate), dest_to1);
        logProbeRetx = manager->retransmissions() - pr0;
        route = manager->getRouteTo(1);
        if (route != NULL)
        {
          next_hopto1 = route->next_hop;
          getDataString(TempValues, tmp_nodeId);
        }
      }
      if (next_hopto1 != 0 && !haveValidTemp)
        Serial.println(F("DHT22: nessuna lettura valida finora, dato non inviato"));
      if (next_hopto1 != 0 && haveValidTemp)
      {
        getRouteStatToGw(TempValues, dest_to1, next_hopto1);
        txDuration = millis();
        uint32_t dr0 = manager->retransmissions();
        unsigned long ds0 = millis();
        uint8_t error = manager->sendtoWait((uint8_t *)TempValues, strlen(TempValues), dest_to1);
        logDur = millis() - ds0;
        logRetx = manager->retransmissions() - dr0;
        logErr = error;
        logRes = (error == RH_ROUTER_ERROR_NONE) ? 'S' : 'F';
        logRssi = rf95.lastRssi();
        logSnr = rf95.lastSNR();
        if (error != RH_ROUTER_ERROR_NONE)
        {
          txDuration = 0;
          u8x8.drawString(0, 6, "Tx_time: XXX ms");
          Serial.print(F("Error in sending! Cause: "));
          Serial.println(getErrorString(error));
          u8x8.drawString(0, 3, "Err in sending! ");
          txUnsuccess += 1;
          u8x8.drawString(7, 4, "Uns");
          u8x8.setCursor(10, 4);
          u8x8.print(txUnsuccess);
        }
        else
        {
          txDuration = millis() - txDuration;
          u8x8.drawString(0, 6, "Tx_time:     ms");
          u8x8.setCursor(9, 6);
          u8x8.print(txDuration);
          u8x8.drawString(0, 3, "                ");
          txSuccess += 1;
          u8x8.drawString(0, 4, "Suc");
          u8x8.setCursor(4, 4);
          u8x8.print(txSuccess);
          u8x8.drawString(0, 3, "To 1            ");
          u8x8.setCursor(5, 3);
          u8x8.print(rf95.lastRssi());
        }
      }
      // TX,ms,ciclo,rotta_inizio,sonda,sonda_retx,esito,errore,retx,durata_ms,len,rssi,snr,sf,toa_ms
      // (rssi/snr = ultimo pacchetto ricevuto dal nodo = l'ACK del gateway, quindi misura il collegamento gateway -> nodo)
      Serial.printf("TX,%lu,%lu,%u,%d,%lu,%c,%u,%lu,%lu,%u,%d,%d,%u,%lu\n",
          millis(), (unsigned long)cycleNo, logRt0, logProbe, (unsigned long)logProbeRetx,
          logRes, logErr, (unsigned long)logRetx, logDur, (unsigned)strlen(TempValues), logRssi, logSnr,
          (unsigned)sfNow, (unsigned long)toaDataMs(strlen(TempValues), sfNow));
    }

    // pacchetti "temp" verso gli altri nodi: servono ad aggiornare le tabelle di routing
    if (multihop && updEnabled)
    {
      Serial.println("[RX] Listening...");
      u8x8.drawString(0, 5, "In rx mode...");
      for (uint8_t n = 2; n <= N_NODES; n++)
      {
        if (n == tmp_nodeId) continue;
        getRandomString(RandToUpdate);
        uint32_t up0 = manager->retransmissions();
        unsigned long ups = millis();
        uint8_t error = manager->sendtoWait((uint8_t *)RandToUpdate, strlen(RandToUpdate), n);
        // UPD,ms,nodo_destinazione,errore,retx,durata_ms
        Serial.printf("UPD,%lu,%u,%u,%lu,%lu\n", millis(), n, error,
            (unsigned long)(manager->retransmissions() - up0), millis() - ups);
        if (error == RH_ROUTER_ERROR_NONE)
        {
          RHRouter::RoutingTableEntry *r2 = manager->getRouteTo(n);
          if ((r2 != NULL) && (r2->next_hop != 0)) rssi[r2->next_hop - 1] = rf95.lastRssi();
        }
        else if (debug)
        {
          Serial.print(F("MH - Error in sending! Cause: "));
          Serial.println(getErrorString(error));
        }
      }
    }
  }

  // ascolto fino alla prossima opportunita' di invio o di aggiornamento
  if (multihop)
  {
    unsigned long nextEvt = std::min(nextUpdate, nextTxOpp);
    if (nextEvt > millis() + 300)
    {
      unsigned long waitTime = nextEvt - millis() - 300;
      if (waitTime > 1000) waitTime = 1000; // rientra spesso nel loop per leggere i comandi seriali
      uint8_t from;
      uint8_t len = sizeof(buf);
      if (manager->recvfromAckTimeout((uint8_t *)buf, &len, waitTime, &from))
      {
        buf[len] = '\0';
        // RX,ms,mittente,len,rssi,snr
        Serial.printf("RX,%lu,%u,%u,%d,%d\n", millis(), from, len, rf95.lastRssi(), rf95.lastSNR());
        u8x8.drawString(0, 3, "From interm         ");
        u8x8.setCursor(12, 3);
        u8x8.print(from);
        if (debug) Serial.printf("From  %d -> received this: %s\n", from, buf);
        RHRouter::RoutingTableEntry *r3 = manager->getRouteTo(from);
        if ((r3 != NULL) && (r3->next_hop != 0)) rssi[r3->next_hop - 1] = rf95.lastRssi();
      }
    }
  }
}

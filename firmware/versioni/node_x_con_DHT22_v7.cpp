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

bool singlehop = true;
bool multihop  = true;
bool debug     = true;

#define SENSOR_SIMULATED 0
#define TX_POWER_DBM -1
#define TX_USE_RFO false
#define TX_PERIOD_MS_DEFAULT 16000UL
#define TX_RETRIES_DEFAULT 3
#define UPD_ENABLED_DEFAULT 1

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
U8X8_SSD1306_128X64_NONAME_SW_I2C u8x8(OLED_SCL, OLED_SDA, OLED_RST);

uint8_t nodeId;
uint8_t tmp_nodeId;
uint8_t routes[N_NODES];
int16_t rssi[N_NODES];
char TempValues[64];
char RandToUpdate[5];
unsigned long randomValue;
unsigned long nextTxOpp = 0;
unsigned long nextUpdate = 0;
bool firstTime;
unsigned long txSuccess = 0;
unsigned long txUnsuccess = 0;
unsigned long txDuration = 0;

uint32_t txPeriodMs = TX_PERIOD_MS_DEFAULT;
uint8_t  txRetries  = TX_RETRIES_DEFAULT;
bool     updEnabled = (UPD_ENABLED_DEFAULT != 0);

RHMesh *manager;
char buf[RH_MESH_MAX_MESSAGE_LEN];

float generateTempValue();
bool dhtFrameValid(float t, float h);

int freeMem() { return ESP.getFreeHeap(); }

unsigned long randomInterval()
{
  uint32_t lo = txPeriodMs - txPeriodMs / 8;
  uint32_t hi = txPeriodMs + txPeriodMs / 8;
  return (unsigned long)random(lo, hi + 1);
}

void printCfg(const char *tag)
{
  Serial.printf("%s,freq_MHz=868.0,SF=7,BW=125kHz,CR=4/5,tx_dBm_req=%d,RFO=%d,CAD_ms=500,retries=%u,"
                "ack_timeout_ms=200-400(default RadioHead),period_ms=%lu,upd=%d,sensor=%s,"
                "singlehop=%d,multihop=%d,node=%u\n",
      tag, (int)TX_POWER_DBM, (int)TX_USE_RFO, (unsigned)txRetries, (unsigned long)txPeriodMs,
      (int)updEnabled, SENSOR_SIMULATED ? "SIMULATO" : "DHT22", (int)singlehop, (int)multihop,
      (unsigned)nodeId);
}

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
  else if (cmd == "upd off") { updEnabled = false; printCfg("CFGCHG"); }
  else if (cmd == "upd on")  { updEnabled = true;  printCfg("CFGCHG"); }
  else if (cmd == "status")  { printCfg("CFG"); }
  else Serial.println(F("CMD sconosciuto. Validi: period N | retries N | upd on|off | status"));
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

  delay(50);
  rf95.setTxPower(TX_POWER_DBM, TX_USE_RFO);
  delay(50);
  rf95.setFrequency(868.0);
  delay(100);
  rf95.setCADTimeout(500);
  rf95.setSpreadingFactor(7);
  manager->setRetries(txRetries);
  delay(50);

  Serial.println(F("RF95 & Mesh ready"));
  printCfg("CFG");
  Serial.println(F("FORMAT,TX=ms,ciclo,rotta_inizio,sonda,sonda_retx,esito,errore,retx,durata_ms,len,rssi,snr|UPD=ms,dest,errore,retx,durata_ms|RX=ms,from,len,rssi,snr"));
  Serial.println(F("COMANDI: period N | retries N | upd on|off | status"));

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

bool dhtFrameValid(float t, float h)
{
  return !(isnan(t) || isnan(h) || h <= 0.0 || h > 100.0);
}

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
    if (nextTxOpp < millis()) nextTxOpp = millis() + iv;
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

    cycleNo++;
    uint8_t  logRt0 = next_hopto1;
    int      logProbe = -1;
    uint32_t logProbeRetx = 0;
    char     logRes = 'N';
    uint8_t  logErr = 0;
    uint32_t logRetx = 0;
    unsigned long logDur = 0;
    int      logSnr = 0;
    int      logRssi = 0;

    if (singlehop)
    {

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

      Serial.printf("TX,%lu,%lu,%u,%d,%lu,%c,%u,%lu,%lu,%u,%d,%d\n",
          millis(), (unsigned long)cycleNo, logRt0, logProbe, (unsigned long)logProbeRetx,
          logRes, logErr, (unsigned long)logRetx, logDur, (unsigned)strlen(TempValues), logRssi, logSnr);
    }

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

  if (multihop)
  {
    unsigned long nextEvt = std::min(nextUpdate, nextTxOpp);
    if (nextEvt > millis() + 300)
    {
      unsigned long waitTime = nextEvt - millis() - 300;
      if (waitTime > 1000) waitTime = 1000;
      uint8_t from;
      uint8_t len = sizeof(buf);
      if (manager->recvfromAckTimeout((uint8_t *)buf, &len, waitTime, &from))
      {
        buf[len] = '\0';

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

// node_gtw_v8.cpp - gateway LoRa -> WiFi -> MQTT
// v8: SF (7..12) e potenza modificabili da comando, timeout ACK adattato all'SF.
//
// Riceve via LoRa i dati dei nodi e li pubblica su MQTT. A intervalli casuali manda
// un ping ai nodi, per tenere aggiornate le rotte.
//
// Comandi (da monitor seriale o da MQTT, sul topic <MQTT_TOPIC_BASE>/gw/cmd):
//   ping on | ping off | ping 12000   (intervallo medio in ms)
//   retries N
//   sf 9        spreading factor (7..12); ricalcola anche il timeout dell'ACK
//   power 14    potenza in dBm (PA_BOOST 5..20; RFO -1..14)
//   (sf e power vengono salvati in flash: restano anche dopo lo spegnimento)
//   status
//
// Topic MQTT pubblicati:
//   <base>/node<N>/temperature e <base>/node<N>/humidity
//   <base>/node<N>/link   "rssi,snr,ultimo_hop,next_hop"
//   <base>/gw/routes      "n2:<next hop>,n3:<next hop>"  (255 = nessuna rotta)
//   <base>/gw/status      stato di ping e ritrasmissioni
//
// "ultimo_hop" e' il mittente fisico dell'ultimo pacchetto: se e' diverso dal nodo di
// origine, il messaggio e' passato da un relay. RSSI e SNR sono quelli dell'ultimo hop.

#include <Arduino.h>
#include <SPI.h>

#define RADIOHEAD_DISABLE_HTON

#include <RH_RF95.h>
#include <U8x8lib.h>
#include <EEPROM.h>
#include <RHRouter.h>
#include <RHMesh.h>
#include <Preferences.h>

#include <WiFi.h>
#include <WiFiMulti.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

#include "credentials.h"  // WIFI_SSID, WIFI_PASSWORD, MQTT_BROKER, MQTT_PORT, MQTT_TOPIC_BASE
#include "parser.h"       // parseLoraMessage(): temperatura e umidita'

// ================= PARAMETRI DI PROVA =================
#define GW_TX_DBM 14          // potenza di trasmissione in dBm (14 = limite di legge a 868.0-868.6 MHz)
#define SF_DEFAULT 7          // spreading factor iniziale (cambiabile con il comando "sf N")
#define GW_USE_RFO false       // true = uscita RFO (minimo -1 dBm), false = PA_BOOST (minimo 5 dBm)
#define PING_ENABLED_DEFAULT 0   // 0 per le prove single hop: il nodo 2 e' spento e ogni ping bloccherebbe l'ascolto
#define PING_INTERVAL_MS_DEFAULT 11500UL   // intervallo medio tra i ping
#define GW_RETRIES_DEFAULT 3
// ======================================================

WiFiMulti wifiMulti;
WiFiClient espClient;
PubSubClient mqttClient(espClient);

bool debug = false;
bool debug_route = false;
bool routeInfoToGrafana = true;
bool enableWiFi = true;

#define RH_HAVE_SERIAL
#define LED 25
#define N_NODES 3

#define SS    18
#define RST   23
#define DI0   26
#define SCK   5
#define MISO  19
#define MOSI  27

RH_RF95 rf95(SS, DI0);
U8X8_SSD1306_128X64_NONAME_SW_I2C u8x8(/* clock=*/22, /* data=*/21, /* reset=*/-1);

uint8_t nodeId;
uint8_t routes[N_NODES];
int16_t rssi[N_NODES];
float res = 0;
float resHum = NAN;
unsigned long randomValue;

long next_hopTo1From2 = 0;
long next_hopTo1From3 = 0;

unsigned long nextUpdate;
bool firstTime;
unsigned long rxSuccess = 0;
unsigned long rxUnsuccess = 0;

bool pingEnabled = (PING_ENABLED_DEFAULT != 0);
uint32_t pingIntervalMs = PING_INTERVAL_MS_DEFAULT;
uint8_t gwRetries = GW_RETRIES_DEFAULT;
bool statusPending = false;   // true = da pubblicare lo stato (dopo un comando)

RHMesh *manager;
char buf[RH_MESH_MAX_MESSAGE_LEN + 1];

// ---------- parametri radio modificabili a caldo (v8) ----------
uint8_t sfNow = SF_DEFAULT;          // spreading factor in uso (7..12)
int8_t  txPowerNow = GW_TX_DBM;   // potenza richiesta in dBm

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
  rf95.setTxPower(txPowerNow, GW_USE_RFO);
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

int freeMem() { return ESP.getFreeHeap(); }

void printGwCfg(const char *tag)
{
  int ldro = (rf95.spiRead(0x26) & 0x08) ? 1 : 0;   // bit low data rate optimize (SF11/12 a 125 kHz)
  Serial.printf("%s,freq_MHz=868.0,SF=%u,BW=125kHz,CR=4/5,tx_dBm_req=%d,RFO=%d,CAD_ms=500,retries=%u,"
                "ack_timeout_ms=%u-%u,toa_dati45B_ms=%lu,toa_ack_ms=%lu,ldro=%d,ping=%d,ping_interval_ms=%lu,node=%u\n",
      tag, (unsigned)sfNow, (int)txPowerNow, (int)GW_USE_RFO, (unsigned)gwRetries,
      (unsigned)ackTimeoutFor(sfNow), (unsigned)(2 * ackTimeoutFor(sfNow)),
      (unsigned long)toaDataMs(45, sfNow), (unsigned long)toaMs(5, sfNow), ldro,
      (int)pingEnabled, (unsigned long)pingIntervalMs, (unsigned)nodeId);
}

// comando (da seriale o da MQTT): ping on|off|<ms>, retries N, sf N, power N, status
void handleCommand(String cmd)
{
  cmd.trim();
  if (cmd.length() == 0) return;
  if (cmd == "ping off") { pingEnabled = false; }
  else if (cmd == "ping on") { pingEnabled = true; }
  else if (cmd.startsWith("ping "))
  {
    long v = cmd.substring(5).toInt();
    if (v >= 3000 && v <= 600000) { pingIntervalMs = (uint32_t)v; pingEnabled = true; }
    else { Serial.println(F("CMD: intervallo ping fuori range (3000..600000 ms)")); return; }
  }
  else if (cmd.startsWith("retries "))
  {
    long v = cmd.substring(8).toInt();
    if (v >= 0 && v <= 10) { gwRetries = (uint8_t)v; manager->setRetries(gwRetries); }
    else { Serial.println(F("CMD: retries fuori range (0..10)")); return; }
  }
  else if (cmd.startsWith("sf "))
  {
    long v = cmd.substring(3).toInt();
    if (v >= 7 && v <= 12) { sfNow = (uint8_t)v; applyRadio(); saveRadioPrefs(); }
    else { Serial.println(F("CMD: sf fuori range (7..12)")); return; }
  }
  else if (cmd.startsWith("power "))
  {
    long v = cmd.substring(6).toInt();
    long lo = GW_USE_RFO ? -1 : 5;
    long hi = GW_USE_RFO ? 14 : 20;
    if (v >= lo && v <= hi) { txPowerNow = (int8_t)v; applyRadio(); saveRadioPrefs(); }
    else { Serial.println(F("CMD: power fuori range (PA_BOOST 5..20, RFO -1..14)")); return; }
  }
  else if (cmd != "status")
  {
    Serial.println(F("CMD sconosciuto. Validi: ping on|off|N | retries N | sf N | power N | status"));
    return;
  }
  printGwCfg("CFGCHG");
  statusPending = true;
}

void onMqttMessage(char *topic, byte *payload, unsigned int length)
{
  String cmd;
  for (unsigned int i = 0; i < length && i < 40; i++) cmd += (char)payload[i];
  Serial.printf("MQTT,%lu,cmd,%s\n", millis(), cmd.c_str());
  handleCommand(cmd);
}

void publishStatus()
{
  if (!mqttClient.connected()) return;
  char topic[80];
  snprintf(topic, sizeof(topic), "%s/gw/status", MQTT_TOPIC_BASE);
  char payload[96];
  snprintf(payload, sizeof(payload), "ping=%d,ping_interval_ms=%lu,retries=%u,tx_dBm=%d,rfo=%d,sf=%u",
      (int)pingEnabled, (unsigned long)pingIntervalMs, (unsigned)gwRetries, (int)txPowerNow, (int)GW_USE_RFO,
      (unsigned)sfNow);
  mqttClient.publish(topic, payload);
  statusPending = false;
}

void reconnectMQTT()
{
  int attempts = 0;
  unsigned long mqttStart = millis();
  Serial.printf("MQTT,%lu,reconnect_start,wifi=%d\n", millis(), (int)WiFi.status());
  while (!mqttClient.connected() && attempts < 5)
  {
    Serial.print("Connecting to MQTT broker...");
    String clientId = "LoRaGateway-" + String(random(0xffff), HEX);
    if (mqttClient.connect(clientId.c_str()))
    {
      Serial.println("connected");
      char cmdTopic[80];
      snprintf(cmdTopic, sizeof(cmdTopic), "%s/gw/cmd", MQTT_TOPIC_BASE);
      mqttClient.subscribe(cmdTopic);
      statusPending = true;
    }
    else
    {
      Serial.print("failed, rc=");
      Serial.print(mqttClient.state());
      Serial.println(" retrying in 2 seconds");
      delay(2000);
      attempts++;
    }
  }
  // MQTT,ms,reconnect_end,durata_ms,connesso(1/0)  -> durata = tempo in cui il gateway non ascolta la radio
  Serial.printf("MQTT,%lu,reconnect_end,%lu,%d\n", millis(), millis() - mqttStart, (int)mqttClient.connected());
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
  while (!Serial)
    ;

  SPI.begin(SCK, MISO, MOSI, SS);
  u8x8.begin();

  firstTime = true;
  u8x8.setFont(u8x8_font_chroma48medium8_r);
  Serial.println("LoRa Mesh Node");
  u8x8.drawString(0, 0, "LoRaMeshNode");

  EEPROM.begin(1);
  nodeId = EEPROM.read(0);
  if (nodeId > 10)
  {
    Serial.print(F("EEPROM nodeId invalid: "));
    Serial.println(nodeId);
    nodeId = 1;
  }
  u8x8.setCursor(14, 0);
  u8x8.print(nodeId);

  // manager viene creato piu' sotto, la callback MQTT lo usa solo dopo il setup
  if ((nodeId == 1) && (enableWiFi))
  {
    WiFi.mode(WIFI_STA);
    wifiMulti.addAP(WIFI_SSID, WIFI_PASSWORD);
    Serial.print("Connecting to wifi");
    int wifiAttempts = 0;
    while (wifiMulti.run() != WL_CONNECTED && wifiAttempts < 40)
    {
      Serial.print(".");
      delay(250);
      wifiAttempts++;
    }
    Serial.println();
    if (wifiMulti.run() == WL_CONNECTED)
    {
      Serial.println("WiFi connected!");
      Serial.print("IP address: ");
      Serial.println(WiFi.localIP());
      mqttClient.setServer(MQTT_BROKER, MQTT_PORT);
      mqttClient.setCallback(onMqttMessage);
    }
    else
    {
      Serial.println("WiFi connection failed!");
    }
  }

  Serial.println("Starting LoRa initialization...");
  nodeId = 1; // il gateway e' sempre il nodo 1
  Serial.printf("Initializing Gateway as Node %d\n", nodeId);

  manager = new RHMesh(rf95, nodeId);
  if (!manager->init())
  {
    Serial.println("Gateway Mesh manager init failed");
  }
  else
  {
    Serial.println("Gateway Mesh manager init succeeded");
    manager->clearRoutingTable();
  }

  loadRadioPrefs();
  delay(50);
  rf95.setTxPower(txPowerNow, GW_USE_RFO);
  delay(50);
  rf95.setFrequency(868.0);
  delay(100);
  rf95.setCADTimeout(500);
  rf95.setSpreadingFactor(sfNow);
  manager->setTimeout(ackTimeoutFor(sfNow));
  manager->setRetries(gwRetries);
  delay(50);

  Serial.println(F("RF95 & Mesh ready"));
  printGwCfg("CFG");
  Serial.println(F("FORMAT,RX=ms,from,len,rssi,snr,parse_ok|PING=ms,nodo,errore,retx,durata_ms|MQTT=ms,evento,..."));
  Serial.println(F("COMANDI: ping on|off|N | retries N | sf N | power N | status  (anche su MQTT: <base>/gw/cmd)"));

  for (uint8_t n = 1; n <= N_NODES; n++)
  {
    routes[n - 1] = 0;
    rssi[n - 1] = 0;
  }
  Serial.printf("FreeHeap after setup: %d\n", freeMem());

  // connessione MQTT dopo la creazione di manager, perche' la callback puo' usarlo subito
  if ((nodeId == 1) && enableWiFi && WiFi.status() == WL_CONNECTED) reconnectMQTT();
}

void updateRoutingTable()
{
  Serial.println("Gateway - Updating routing table...");
  for (uint8_t n = 1; n <= N_NODES; n++)
  {
    RHRouter::RoutingTableEntry *route = manager->getRouteTo(n);
    if (route == NULL)
    {
      Serial.printf("Gateway - No route to node: %d\n", n);
      routes[n - 1] = 255;
      continue;
    }
    Serial.printf("Gateway - Found route to node %d via next hop %d\n", n, route->next_hop);
    routes[n - 1] = route->next_hop;
    if (routes[n - 1] == 0) rssi[n - 1] = 0;
  }
}

void publishRoutes()
{
  if (!(enableWiFi && mqttClient.connected())) return;
  char topic[80];
  snprintf(topic, sizeof(topic), "%s/gw/routes", MQTT_TOPIC_BASE);
  char payload[48];
  snprintf(payload, sizeof(payload), "n2:%u,n3:%u", (unsigned)routes[1], (unsigned)routes[2]);
  mqttClient.publish(topic, payload);
}

void loop()
{
  pollSerial();

  u8x8.drawString(0, 1, "T: ");
  u8x8.setCursor(3, 1);
  u8x8.print(millis());

  if ((nodeId == 1) && enableWiFi)
  {
    if (!mqttClient.connected()) reconnectMQTT();
    mqttClient.loop();
    if (statusPending) publishStatus();
  }

  if (firstTime)
  {
    firstTime = false;
    randomValue = (unsigned long)random(14000, 17000);
    nextUpdate = millis() + randomValue;
    updateRoutingTable();
  }

  if (millis() >= nextUpdate)
  {
    updateRoutingTable();
    publishRoutes();

    if (pingEnabled)
    {
      for (uint8_t n = 2; n <= N_NODES; n++)
      {
        char ping[5] = "ping";
        uint32_t pg0 = manager->retransmissions();
        unsigned long pgs = millis();
        uint8_t error = manager->sendtoWait((uint8_t *)ping, strlen(ping), n);
        // PING,ms,nodo,errore,retx,durata_ms  (durata = tempo in cui il gateway non ascolta la radio)
        Serial.printf("PING,%lu,%u,%u,%lu,%lu\n", millis(), n, error,
            (unsigned long)(manager->retransmissions() - pg0), millis() - pgs);
        if (error == RH_ROUTER_ERROR_NONE) Serial.printf("Gateway - Ping successful to node %d\n", n);
      }
    }

    // intervallo casuale tra 0.87 e 1.13 volte l'intervallo medio (con 11500 ms: 10000..13000)
    randomValue = (unsigned long)random(pingIntervalMs - pingIntervalMs * 13 / 100,
                                        pingIntervalMs + pingIntervalMs * 13 / 100 + 1);
    nextUpdate += randomValue;
    if (nextUpdate < millis()) nextUpdate = millis() + randomValue;
  }

  u8x8.drawString(0, 5, "In rx mode...");
  uint8_t from;
  uint8_t len = RH_MESH_MAX_MESSAGE_LEN;
  String tmp3_1 = "";
  long tmp5 = 0;
  bool new_value = false;
  int lastHopRssi = 0, lastHopSnr = 0;
  uint8_t lastHop = 0;

  // attesa massima di 1 s, cosi' seriale e MQTT vengono letti spesso
  if (manager->recvfromAckTimeout((uint8_t *)buf, &len, 1000, &from))
  {
    if (len < sizeof(buf)) buf[len] = 0; else buf[sizeof(buf) - 1] = 0;
    lastHopRssi = rf95.lastRssi();
    lastHopSnr = rf95.lastSNR();
    lastHop = rf95.headerFrom();   // mittente fisico dell'ultimo pacchetto
    Serial.printf("\n[RX] Raw message from Node %d: %s\n", from, buf);

    LoraMsg msg;
    bool parsedOk = parseLoraMessage(buf, msg);
    // RX,ms,mittente,len,rssi,snr,parse_ok  (parse_ok=0 per messaggi di servizio come "temp")
    Serial.printf("RX,%lu,%u,%u,%d,%d,%d\n", millis(), from, len, lastHopRssi, lastHopSnr, (int)parsedOk);
    if (parsedOk)
    {
      tmp3_1 = String(msg.nodeId);
      Serial.printf("Node ID in message: %s\n", tmp3_1.c_str());
      rxSuccess += 1;
      u8x8.drawString(0, 4, "Suc");
      u8x8.setCursor(4, 4);
      u8x8.print(rxSuccess);

      res = msg.temp;
      resHum = msg.hum;
      new_value = true;
      String tmp2 = String(msg.temp, 1);

      u8x8.drawString(0, 6, "From ");
      u8x8.setCursor(4, 6);
      u8x8.print(from);
      u8x8.drawString(5, 6, "-");
      u8x8.setCursor(6, 6);
      u8x8.print(tmp3_1);
      u8x8.drawString(7, 6, ":");
      u8x8.setCursor(8, 6);
      u8x8.print(tmp2);
      u8x8.drawString(0, 7, "H:        ");
      if (!isnan(msg.hum))
      {
        u8x8.setCursor(3, 7);
        u8x8.print(String(msg.hum, 1));
      }

      if (routeInfoToGrafana)
      {
        tmp5 = msg.nextHop;
        Serial.println(tmp5);
        u8x8.drawString(0, 2, "N:");
        u8x8.setCursor(2, 2);
        u8x8.print(from);
        u8x8.drawString(3, 2, " D:");
        u8x8.setCursor(6, 2);
        u8x8.print(msg.dest);
        u8x8.drawString(7, 2, " next:");
        u8x8.setCursor(13, 2);
        u8x8.print(tmp5);
        if (msg.dest == 1)
        {
          if (from == 2) next_hopTo1From2 = tmp5;
          if (from == 3) next_hopTo1From3 = tmp5;
        }
      }
    }
    else
    {
      Serial.println("Failed format check (messaggio non riconosciuto)");
    }

    RHRouter::RoutingTableEntry *route = manager->getRouteTo(from);
    if ((route != NULL) && (route->next_hop != 0))
    {
      if (debug_route)
      {
        Serial.print("dest: ");
        Serial.print(route->dest);
        Serial.print(" next_hop: ");
        Serial.println(route->next_hop);
        rssi[route->next_hop - 1] = rf95.lastRssi();
      }
      u8x8.drawString(0, 0, "Dest");
      u8x8.setCursor(4, 0);
      u8x8.print(route->dest);
      u8x8.drawString(5, 0, "-Next   ");
      u8x8.setCursor(10, 0);
      u8x8.print(route->next_hop);
    }
  }

  // pubblicazione su MQTT
  if (new_value && (nodeId == 1) && enableWiFi && mqttClient.connected())
  {
    char topic[80];
    snprintf(topic, sizeof(topic), "%s/node%s/temperature", MQTT_TOPIC_BASE, tmp3_1.c_str());
    char payload[16];
    dtostrf(res, 4, 1, payload);
    bool ok = mqttClient.publish(topic, payload);
    Serial.printf("MQTT,%lu,publish_temp,%d\n", millis(), (int)ok);
    if (ok) Serial.printf("MQTT published: %s = %s\n", topic, payload);
    else Serial.println("MQTT publish failed");

    if (!isnan(resHum))
    {
      char topicH[80];
      snprintf(topicH, sizeof(topicH), "%s/node%s/humidity", MQTT_TOPIC_BASE, tmp3_1.c_str());
      char payloadH[16];
      dtostrf(resHum, 4, 1, payloadH);
      if (mqttClient.publish(topicH, payloadH)) Serial.printf("MQTT published: %s = %s\n", topicH, payloadH);
      else Serial.println("MQTT publish (humidity) failed");
    }

    // dati di rete per questo messaggio: rssi, snr, ultimo hop, next hop dichiarato dal nodo
    char topicL[80];
    snprintf(topicL, sizeof(topicL), "%s/node%s/link", MQTT_TOPIC_BASE, tmp3_1.c_str());
    char payloadL[48];
    snprintf(payloadL, sizeof(payloadL), "%d,%d,%u,%ld", lastHopRssi, lastHopSnr, (unsigned)lastHop, tmp5);
    mqttClient.publish(topicL, payloadL);
  }
}

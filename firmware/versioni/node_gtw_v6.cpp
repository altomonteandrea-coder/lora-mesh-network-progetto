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

#include "credentials.h"
#include "parser.h"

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

#ifdef ARDUINO_HELTEC_WIFI_LORA_32_V2
    #define SS    18
    #define RST   14
    #define DI0   26
    #define SCK   5
    #define MISO  19
    #define MOSI  27
#else
    #define SS    18
    #define RST   23
    #define DI0   26
    #define SCK   5
    #define MISO  19
    #define MOSI  27
#endif

RH_RF95 rf95(SS, DI0);
int led = 25;

U8X8_SSD1306_128X64_NONAME_SW_I2C u8x8(22, 21, -1);

uint8_t nodeId;
uint8_t routes[N_NODES];
int16_t rssi[N_NODES];
float res = 0;
float resHum = NAN;
char TempValue[5];
unsigned long randomValue;

long next_hopTo1From2 = 0;
long next_hopTo1From3 = 0;

unsigned long nextUpdate;
bool firstTime;
unsigned long rxSuccess = 0;
unsigned long rxUnsuccess = 0;

RHMesh *manager;
char buf[RH_MESH_MAX_MESSAGE_LEN];

Preferences preferences;
String ssid;
String password;

int freeMem()
{
  return ESP.getFreeHeap();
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

  Serial.printf("MQTT,%lu,reconnect_end,%lu,%d\n", millis(), millis() - mqttStart, (int)mqttClient.connected());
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
  Serial.println(F("firstTime_SETUP : "));
  Serial.print(firstTime);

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

  Serial.printf("\nEEPROM size: %d\n", EEPROM.length());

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
      reconnectMQTT();
    }
    else
    {
      Serial.println("WiFi connection failed!");
    }
  }

  Serial.println("Starting LoRa initialization...");
  Serial.print("Board: ");
  #ifdef ARDUINO_HELTEC_WIFI_LORA_32_V2
      Serial.println("Heltec V2");
  #else
      Serial.println("TTGO T3");
  #endif
  Serial.print("Node ID: ");
  Serial.println(nodeId);

  nodeId = 1;
  Serial.printf("Initializing Gateway as Node %d\n", nodeId);

  manager = new RHMesh(rf95, nodeId);
  if (!manager->init()) {
    Serial.println("Gateway Mesh manager init failed");
  } else {
    Serial.println("Gateway Mesh manager init succeeded");
    manager->clearRoutingTable();
  }

  delay(50);
  rf95.setTxPower(-1, false);
  delay(50);
  rf95.setFrequency(868.0);
  delay(100);
  rf95.setCADTimeout(500);
  rf95.setSpreadingFactor(7);

  boolean longRange = false;
  if (longRange)
  {
    RH_RF95::ModemConfig modem_config = {
        0x78,
        0xC4,
        0x08
    };
    rf95.setModemRegisters(&modem_config);
    if (!rf95.setModemConfig(RH_RF95::Bw125Cr48Sf4096))
    {
      Serial.println(F("set config failed"));
    }
  }

  delay(50);
  Serial.println(F("RF95 & Mesh ready"));
  Serial.printf("CFG,freq_MHz=868.0,SF=7,BW=125kHz,CR=4/5,tx_dBm_req=-1,PA_BOOST=1(min 2 dBm),CAD_ms=500,retries=%u,ack_timeout_ms=200-400(default RadioHead),node=%u\n",
      (unsigned)manager->retries(), (unsigned)nodeId);
  Serial.println(F("FORMAT,RX=ms,from,len,rssi,snr,parse_ok|PING=ms,nodo,errore,retx,durata_ms|MQTT=ms,evento,..."));

  for (uint8_t n = 1; n <= N_NODES; n++)
  {
    routes[n - 1] = 0;
    rssi[n - 1] = 0;
  }

  Serial.printf("FreeHeap after setup: %d\n", freeMem());
}

const __FlashStringHelper *getErrorString(uint8_t error)
{
  switch (error)
  {
  case 1:
    return F("invalid length");
  case 2:
    return F("no route");
  case 3:
    return F("timeout");
  case 4:
    return F("no reply");
  case 5:
    return F("unable to deliver");
  }
  return F("unknown");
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
    if (routes[n - 1] == 0)
    {
      rssi[n - 1] = 0;
    }
  }
}

void loop()
{
  u8x8.drawString(0, 1, "T: ");
  u8x8.setCursor(3, 1);
  u8x8.print(millis());

  if ((nodeId == 1) && enableWiFi)
  {
    if (!mqttClient.connected())
    {
      reconnectMQTT();
    }
    mqttClient.loop();
  }

  if (firstTime)
  {
    firstTime = false;
    randomValue = (unsigned long)random(14000, 17000);
    nextUpdate = millis() + randomValue;
    updateRoutingTable();
  }

  if (millis() >= nextUpdate) {
    updateRoutingTable();

    for (uint8_t n = 2; n <= N_NODES; n++) {
      char ping[5] = "ping";
      uint32_t pg0 = manager->retransmissions();
      unsigned long pgs = millis();
      uint8_t error = manager->sendtoWait((uint8_t *)ping, strlen(ping), n);

      Serial.printf("PING,%lu,%u,%u,%lu,%lu\n", millis(), n, error,
          (unsigned long)(manager->retransmissions() - pg0), millis() - pgs);
      if (error == RH_ROUTER_ERROR_NONE) {
        Serial.printf("Gateway - Ping successful to node %d\n", n);
      }
    }

    randomValue = (unsigned long)random(10000, 13000);
    nextUpdate += randomValue;
  }

  u8x8.drawString(0, 5, "In rx mode...");
  uint8_t from;
  uint8_t len = sizeof(buf);
  String tmp3_1 = "";
  long tmp5 = 0;
  bool new_value = false;

  if (manager->recvfromAckTimeout((uint8_t *)buf, &len, 6000, &from))
  {
    Serial.printf("\n[RX] Raw message from Node %d: %s\n", from, buf);

    if (len < sizeof(buf)) buf[len] = 0; else buf[sizeof(buf) - 1] = 0;

    LoraMsg msg;
    bool parsedOk = parseLoraMessage(buf, msg);

    Serial.printf("RX,%lu,%u,%u,%d,%d,%d\n", millis(), from, len, rf95.lastRssi(), rf95.lastSNR(), (int)parsedOk);
    if (parsedOk) {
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
        if (!isnan(msg.hum)) {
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
    } else {
        Serial.println("Failed format check (messaggio non riconosciuto)");
    }

    RHRouter::RoutingTableEntry *route = manager->getRouteTo(from);
    if ((route != NULL) && (route->next_hop != 0))
    {
      if (debug_route)
      {
        Serial.println(F(""));
        Serial.print("dest: ");
        Serial.print(route->dest);
        Serial.print(" next_hop: ");
        Serial.print(route->next_hop);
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

  if (new_value && (nodeId == 1) && enableWiFi && mqttClient.connected())
  {
    char topic[80];
    snprintf(topic, sizeof(topic), "%s/node%s/temperature", MQTT_TOPIC_BASE, tmp3_1.c_str());

    char payload[16];
    dtostrf(res, 4, 1, payload);

    bool ok = mqttClient.publish(topic, payload);
    Serial.printf("MQTT,%lu,publish_temp,%d\n", millis(), (int)ok);
    if (ok)
    {
      Serial.printf("MQTT published: %s = %s\n", topic, payload);
    }
    else
    {
      Serial.println("MQTT publish failed");
    }

    if (!isnan(resHum))
    {
      char topicH[80];
      snprintf(topicH, sizeof(topicH), "%s/node%s/humidity", MQTT_TOPIC_BASE, tmp3_1.c_str());
      char payloadH[16];
      dtostrf(resHum, 4, 1, payloadH);
      if (mqttClient.publish(topicH, payloadH))
      {
        Serial.printf("MQTT published: %s = %s\n", topicH, payloadH);
      }
      else
      {
        Serial.println("MQTT publish (humidity) failed");
      }
    }
  }
}

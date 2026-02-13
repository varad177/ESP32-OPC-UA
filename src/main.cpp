#include <WiFi.h>
#include <WiFiUdp.h>
#include <ArduinoJson.h>
#include <OneWire.h>
#include <DallasTemperature.h>

// ================= WIFI CONFIG =================
const char* ssid = "WB-301";
const char* password = "@Ur&@81$%G$";

// ================= DISCOVERY CONFIG =================
WiFiUDP udp;
const uint16_t DISCOVERY_PORT = 8888;

// ================= MULTI-GATEWAY CONFIG =================
#define MAX_GATEWAYS 5

struct Gateway {
    String ip;
    uint16_t port;
};

Gateway gateways[MAX_GATEWAYS];
int gatewayCount = 0;

// ================= MULTI TCP CLIENT =================
WiFiClient clients[MAX_GATEWAYS];
bool clientConnected[MAX_GATEWAYS];

// ================= SENSOR PINS =================
#define TEMP_PIN   14
#define ROT_CLK    18
#define ROT_DT     19

// ================= TEMP SENSOR =================
OneWire oneWire(TEMP_PIN);
DallasTemperature sensors(&oneWire);

// ================= VARIABLES =================
float voltage     = 24.0;
float temperature = 25.0;

// ================= ROTARY ENCODER =================
volatile int encoderCount = 0;
volatile int lastEncoded = 0;

// ================= FUNCTIONS =================

void connectToWiFi() {
    WiFi.begin(ssid, password);
    Serial.print("Connecting to WiFi");

    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
    }

    Serial.println("\nWiFi connected");
    Serial.print("ESP32 IP: ");
    Serial.println(WiFi.localIP());
}

// -------- UDP DISCOVERY --------

bool discoverGateways() {

    udp.begin(DISCOVERY_PORT);
    gatewayCount = 0;

    Serial.println("Searching for Gateways...");

    for (int i = 0; i < 5; i++) {

        udp.beginPacket("255.255.255.255", DISCOVERY_PORT);
        udp.print("WHO_IS_GATEWAY?");
        udp.endPacket();

        unsigned long start = millis();

        while (millis() - start < 1000) {

            int size = udp.parsePacket();
            if (!size) continue;

            char buf[128];
            int len = udp.read(buf, sizeof(buf) - 1);
            buf[len] = 0;

            String reply(buf);
            Serial.println("Reply: " + reply);

            if (reply.startsWith("I_AM_GATEWAY")) {

                int p1 = reply.indexOf(":");
                int p2 = reply.lastIndexOf(":");

                if (p1 < 0 || p2 < 0) continue;

                String ip = reply.substring(p1 + 1, p2);
                uint16_t port = reply.substring(p2 + 1).toInt();

                bool exists = false;
                for (int k = 0; k < gatewayCount; k++) {
                    if (gateways[k].ip == ip) {
                        exists = true;
                        break;
                    }
                }

                if (!exists && gatewayCount < MAX_GATEWAYS) {
                    gateways[gatewayCount++] = { ip, port };
                    Serial.printf("Gateway Found: %s:%d\n",
                                  ip.c_str(), port);
                }
            }
        }
        delay(100);
    }

    return gatewayCount > 0;
}

// -------- CONNECT TO ALL GATEWAYS --------

void connectToServers() {

    if (gatewayCount == 0) {
        if (!discoverGateways()) {
            Serial.println("No gateways found.");
            return;
        }
    }

    for (int i = 0; i < gatewayCount; i++) {

        if (clients[i].connected()) {
            clientConnected[i] = true;
            continue;
        }

        Serial.printf("Connecting to %s:%d\n",
                      gateways[i].ip.c_str(),
                      gateways[i].port);

        if (clients[i].connect(gateways[i].ip.c_str(),
                                gateways[i].port)) {
            clientConnected[i] = true;
            Serial.printf("Connected → %s\n", gateways[i].ip.c_str());
        } else {
            clientConnected[i] = false;
            Serial.printf("Failed → %s\n", gateways[i].ip.c_str());
        }
    }
}

// -------- ROTARY ISR --------

void IRAM_ATTR readEncoder() {
    int MSB = digitalRead(ROT_CLK);
    int LSB = digitalRead(ROT_DT);

    int encoded = (MSB << 1) | LSB;
    int sum = (lastEncoded << 2) | encoded;

    if (sum == 0b1101 || sum == 0b0100 ||
        sum == 0b0010 || sum == 0b1011)
        encoderCount++;

    if (sum == 0b1110 || sum == 0b0111 ||
        sum == 0b0001 || sum == 0b1000)
        encoderCount--;

    lastEncoded = encoded;
}

// ================= SETUP =================

void setup() {

    Serial.begin(115200);

    pinMode(ROT_CLK, INPUT_PULLUP);
    pinMode(ROT_DT,  INPUT_PULLUP);

    attachInterrupt(digitalPinToInterrupt(ROT_CLK), readEncoder, CHANGE);
    attachInterrupt(digitalPinToInterrupt(ROT_DT),  readEncoder, CHANGE);

    sensors.begin();

    connectToWiFi();
    connectToServers();
}

// ================= LOOP =================

void loop() {

    connectToServers();

    // ---- ROTARY → VOLTAGE ----
    static int lastCount = 0;

    if (encoderCount != lastCount) {
        int diff = encoderCount - lastCount;
        voltage += diff * 0.1;
        lastCount = encoderCount;
    }

    voltage = constrain(voltage, 15.0, 30.0);

    // ---- TEMPERATURE ----
    static unsigned long lastTempRead = 0;

    if (millis() - lastTempRead >= 1000) {
        sensors.requestTemperatures();
        float t = sensors.getTempCByIndex(0);
        if (t != DEVICE_DISCONNECTED_C) {
            temperature = t;
        }
        lastTempRead = millis();
    }

    // ---- JSON PACKET ----
    StaticJsonDocument<256> doc;

    doc["deviceId"] = "ESP32_01";
    doc["timestamp"] = millis();

    doc["ns=2;s=Plant=MUMBAI_PLANT/Line=ASSEMBLY_01/Machine=CNC_02/Signal=VOLTAGE"]
        = voltage;

    doc["ns=2;s=Plant=MUMBAI_PLANT/Line=ASSEMBLY_01/Machine=CNC_02/Signal=TEMP"]
        = temperature;

    char buffer[256];
    size_t len = serializeJson(doc, buffer);

    // ---- SEND TO ALL GATEWAYS ----
    for (int i = 0; i < gatewayCount; i++) {
        if (clientConnected[i] && clients[i].connected()) {
            clients[i].write((uint8_t*)buffer, len);
            clients[i].write('\n');
        }
    }

    Serial.printf("Sent → %.2f V | %.2f °C → %d gateways\n",
                  voltage, temperature, gatewayCount);

    delay(1000);
}

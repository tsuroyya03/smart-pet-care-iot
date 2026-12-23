/*
 * Firmware Smart Pet Care IoT - ESP32 DevKit V1
 * Komponen: Load Cell + HX711 (di bawah mangkuk), 2x Float Switch,
 *           DHT22, RTC DS3231, Servo MG996R (Paddle Wheel/Ulir), Relay Pompa 5V
 * Komunikasi: MQTT (Eclipse Mosquitto) + NVS/EEPROM + NTP Sync
 */

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <HX711.h>
#include <DHT.h>
#include <Wire.h>
#include <RTClib.h>
#include <ESP32Servo.h>
#include <Preferences.h>
#include <time.h>

// --- Konfigurasi Wi-Fi & MQTT ---
const char* WIFI_SSID     = "NAMA_WIFI_RUMAH";
const char* WIFI_PASS     = "PASSWORD_WIFI";
const char* MQTT_BROKER   = "192.168.1.100"; // IP PC/Server Mosquitto
const int   MQTT_PORT     = 1883;
const char* DEVICE_ID     = "unit01";

// --- Topik MQTT ---
const char* TOPIC_PAKAN    = "smartpetcare/unit01/sensor/pakan";
const char* TOPIC_AIR      = "smartpetcare/unit01/sensor/air";
const char* TOPIC_LINGK    = "smartpetcare/unit01/sensor/lingkungan";
const char* TOPIC_AKTUATOR = "smartpetcare/unit01/status/aktuator";
const char* TOPIC_KONTROL  = "smartpetcare/unit01/kontrol/pakan";
const char* TOPIC_KONEKSI  = "smartpetcare/unit01/status/koneksi";

// --- Pin Hardware ---
#define HX711_DT_PIN     32
#define HX711_SCK_PIN    33
#define FLOAT_MIN_PIN    25
#define FLOAT_MAX_PIN    26
#define DHT_PIN          27
#define DHT_TYPE         DHT22
#define SERVO_PIN        18
#define RELAY_POMPA_PIN  19

// --- Batas Operasional & Pengaman ---
const float BOWL_FULL_THRESHOLD_G = 120.0;      // Batas mangkuk penuh (gram)
const unsigned long PUMP_TIMEOUT_MS = 15000;    // Pump timeout 15 detik
const unsigned long TELEMETRY_INTERVAL_MS = 5000;

WiFiClient espClient;
PubSubClient mqtt(espClient);
HX711 scale;
DHT dht(DHT_PIN, DHT_TYPE);
RTC_DS3231 rtc;
Servo feederServo;
Preferences prefs;

String lastCommandId = "";
bool pumpRunning = false;
unsigned long pumpStartMs = 0;
unsigned long lastTelemetryMs = 0;

// Jadwal tersimpan di NVS (default: 07:00 & 18:00)
int schedHour1 = 7, schedMin1 = 0;
int schedHour2 = 18, schedMin2 = 0;
int defaultPortion = 1;
int lastFedMinute = -1;

void publishActuatorStatus(const char* actuator, const char* trigger,
                           const char* status, const char* cmdId, int portion) {
  StaticJsonDocument<256> doc;
  doc["device_id"]  = DEVICE_ID;
  doc["actuator"]   = actuator;
  doc["trigger"]    = trigger;
  doc["status"]     = status;
  doc["command_id"] = cmdId;
  doc["portion"]    = portion;

  char buf[256];
  serializeJson(doc, buf);
  mqtt.publish(TOPIC_AKTUATOR, buf, false);
}

void dispenseFood(int portion, const char* trigger, const char* cmdId) {
  float currentWeight = scale.is_ready() ? scale.get_units(5) : 0.0;
  if (currentWeight < 0) currentWeight = 0.0;

  if (currentWeight >= BOWL_FULL_THRESHOLD_G) {
    publishActuatorStatus("servo", trigger, "SKIPPED_FULL", cmdId, portion);
    return;
  }

  // Putar mekanisme paddle wheel / ulir sesuai jumlah porsi
  for (int i = 0; i < portion; i++) {
    feederServo.write(90);
    delay(600);
    feederServo.write(0);
    delay(300);
  }
  publishActuatorStatus("servo", trigger, "SUCCESS", cmdId, portion);
}

void mqttCallback(char* topic, byte* payload, unsigned int length) {
  StaticJsonDocument<256> doc;
  if (deserializeJson(doc, payload, length)) return;

  if (String(topic) == TOPIC_KONTROL) {
    String action = doc["action"] | "";
    String cmdId  = doc["command_id"] | "";

    // Deduplikasi command_id agar tidak eksekusi ganda (FR-17)
    if (cmdId.length() > 0 && cmdId == lastCommandId) return;
    if (cmdId.length() > 0) lastCommandId = cmdId;

    if (action == "FEED_NOW") {
      int portion = doc["portion"] | defaultPortion;
      dispenseFood(portion, "manual", cmdId.c_str());
    } else if (action == "UPDATE_SCHEDULE") {
      schedHour1     = doc["hour1"] | schedHour1;
      schedMin1      = doc["min1"]  | schedMin1;
      schedHour2     = doc["hour2"] | schedHour2;
      schedMin2      = doc["min2"]  | schedMin2;
      defaultPortion = doc["portion"] | defaultPortion;

      prefs.begin("petcare", false);
      prefs.putInt("h1", schedHour1);
      prefs.putInt("m1", schedMin1);
      prefs.putInt("h2", schedHour2);
      prefs.putInt("m2", schedMin2);
      prefs.putInt("portion", defaultPortion);
      prefs.end();

      publishActuatorStatus("servo", "schedule_update", "SAVED", cmdId.c_str(), defaultPortion);
    }
  }
}

void connectMQTT() {
  if (mqtt.connected()) return;
  // LWT: otomatis kirim OFFLINE jika koneksi putus mendadak (FR-16)
  const char* lwtPayload = "{\"device_id\":\"unit01\",\"online\":0}";
  if (mqtt.connect("ESP32_SmartPetCare_01", TOPIC_KONEKSI, 1, true, lwtPayload)) {
    mqtt.publish(TOPIC_KONEKSI, "{\"device_id\":\"unit01\",\"online\":1}", true);
    mqtt.subscribe(TOPIC_KONTROL, 1);
  }
}

void handleWaterControl() {
  int fMin = digitalRead(FLOAT_MIN_PIN) == LOW ? 1 : 0; // 1 = air di bawah batas min
  int fMax = digitalRead(FLOAT_MAX_PIN) == LOW ? 1 : 0; // 1 = air mencapai batas max

  if (!pumpRunning && fMin == 1 && fMax == 0) {
    digitalWrite(RELAY_POMPA_PIN, HIGH);
    pumpRunning = true;
    pumpStartMs = millis();
  }

  if (pumpRunning) {
    if (fMax == 1) {
      digitalWrite(RELAY_POMPA_PIN, LOW);
      pumpRunning = false;
      publishActuatorStatus("pump", "auto", "SUCCESS", "auto_water", 0);
    } else if (millis() - pumpStartMs >= PUMP_TIMEOUT_MS) {
      digitalWrite(RELAY_POMPA_PIN, LOW);
      pumpRunning = false;
      publishActuatorStatus("pump", "auto", "TIMEOUT", "auto_water", 0);
    }
  }
}

void publishTelemetry() {
  float weight = scale.is_ready() ? scale.get_units(3) : 0.0;
  bool validWeight = (weight >= 0.0 && weight <= 5000.0);
  if (weight < 0) weight = 0.0;

  StaticJsonDocument<192> pakanDoc;
  pakanDoc["device_id"]    = DEVICE_ID;
  pakanDoc["weight_grams"] = round(weight * 10.0) / 10.0;
  pakanDoc["bowl_full"]    = (weight >= BOWL_FULL_THRESHOLD_G);
  pakanDoc["is_valid"]     = validWeight;
  char pakanBuf[192];
  serializeJson(pakanDoc, pakanBuf);
  mqtt.publish(TOPIC_PAKAN, pakanBuf);

  int fMin = digitalRead(FLOAT_MIN_PIN) == LOW ? 1 : 0;
  int fMax = digitalRead(FLOAT_MAX_PIN) == LOW ? 1 : 0;
  int statusCode = (fMax == 1) ? 2 : ((fMin == 1) ? 0 : 1); // 0=MIN, 1=NORMAL, 2=MAX

  StaticJsonDocument<160> airDoc;
  airDoc["device_id"]   = DEVICE_ID;
  airDoc["float_min"]   = fMin;
  airDoc["float_max"]   = fMax;
  airDoc["status_code"] = statusCode;
  char airBuf[160];
  serializeJson(airDoc, airBuf);
  mqtt.publish(TOPIC_AIR, airBuf);

  float temp = dht.readTemperature();
  float hum  = dht.readHumidity();
  if (!isnan(temp) && !isnan(hum)) {
    StaticJsonDocument<160> envDoc;
    envDoc["device_id"]     = DEVICE_ID;
    envDoc["temperature_c"] = round(temp * 10.0) / 10.0;
    envDoc["humidity_pct"]  = round(hum * 10.0) / 10.0;
    char envBuf[160];
    serializeJson(envDoc, envBuf);
    mqtt.publish(TOPIC_LINGK, envBuf);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(FLOAT_MIN_PIN, INPUT_PULLUP);
  pinMode(FLOAT_MAX_PIN, INPUT_PULLUP);
  pinMode(RELAY_POMPA_PIN, OUTPUT);
  digitalWrite(RELAY_POMPA_PIN, LOW);

  feederServo.attach(SERVO_PIN);
  feederServo.write(0);

  scale.begin(HX711_DT_PIN, HX711_SCK_PIN);
  scale.set_scale(420.0); // Faktor kalibrasi awal
  scale.tare();

  dht.begin();
  Wire.begin();
  rtc.begin();

  // Muat jadwal dari memori non-volatil (tahan mati lampu)
  prefs.begin("petcare", true);
  schedHour1     = prefs.getInt("h1", 7);
  schedMin1      = prefs.getInt("m1", 0);
  schedHour2     = prefs.getInt("h2", 18);
  schedMin2      = prefs.getInt("m2", 0);
  defaultPortion = prefs.getInt("portion", 1);
  prefs.end();

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setCallback(mqttCallback);
}

void loop() {
  if (WiFi.status() == WL_CONNECTED) {
    connectMQTT();
    mqtt.loop();
  }

  handleWaterControl();

  // Cek jadwal makan lokal berbasis RTC DS3231
  DateTime now = rtc.now();
  int currentMinuteKey = now.hour() * 60 + now.minute();
  if (currentMinuteKey != lastFedMinute) {
    if ((now.hour() == schedHour1 && now.minute() == schedMin1) ||
        (now.hour() == schedHour2 && now.minute() == schedMin2)) {
      lastFedMinute = currentMinuteKey;
      dispenseFood(defaultPortion, "schedule", "rtc_local");
    }
  }

  if (millis() - lastTelemetryMs >= TELEMETRY_INTERVAL_MS) {
    lastTelemetryMs = millis();
    if (mqtt.connected()) publishTelemetry();
  }
}

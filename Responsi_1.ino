// ESP32 IoT - Rain sensor + DHT22 (improved)
// - Averaging for ADC
// - DHT read with retry
// - WiFi debug + longer timeout
// - Calibrate dry/wet via Serial ('c' = dry, 'w' = wet) and save in NVS (Preferences)

#include <WiFi.h>
#include <WebServer.h>
#include "DHT.h"
#include <Preferences.h>

//////////////////// CONFIG ////////////////////
const char* ssid     = "Pall";
const char* password = "122333444455555";

#define RAIN_PIN 34         // use ADC1 pins: 32,33,34,35,36,39 (ADC1 recommended when WiFi active)
#define DHT_PIN  4          // digital pin for DHT22
#define DHT_TYPE DHT22

// ADC samples for averaging
const int RAIN_SAMPLES = 12;
const int ADC_DELAY_MS = 8; // delay between ADC samples

// WiFi
const unsigned long WIFI_TIMEOUT_MS = 60000UL; // 60s

// Preferences keys
Preferences prefs;
const char* PREF_NAMESPACE = "sensors";
const char* KEY_DRY = "dryRaw";
const char* KEY_WET = "wetRaw";

////////////////// Globals //////////////////////
DHT dht(DHT_PIN, DHT_TYPE);
WebServer server(80);

int dryRaw = 3500;   // fallback defaults (will be overwritten by stored prefs if any)
int wetRaw  = 800;

////////////////// Helpers //////////////////////

// read averaged ADC to smooth noise
int readRainAvg(int samples = RAIN_SAMPLES) {
  long sum = 0;
  for (int i = 0; i < samples; ++i) {
    sum += analogRead(RAIN_PIN);
    delay(ADC_DELAY_MS);
  }
  return (int)(sum / samples);
}

// DHT read with small retry attempts
bool readDHTonce(float &outTemp, float &outHum, int attempts = 4, int waitMs = 250) {
  for (int i = 0; i < attempts; ++i) {
    outHum  = dht.readHumidity();
    outTemp = dht.readTemperature();
    if (!isnan(outTemp) && !isnan(outHum)) return true;
    delay(waitMs);
  }
  return false;
}

// convert raw ADC -> percent (0=dry,100=wet) using calibrated bounds
float rawToPercent(int raw) {
  int r = raw;
  // clamp using stored bounds (ensure dryRaw > wetRaw)
  int d = dryRaw, w = wetRaw;
  if (d <= w) { // safety: if invalid calibration, fallback
    d = 3500; w = 800;
  }
  if (r > d) r = d;
  if (r < w) r = w;
  float pct = (float)(d - r) / (float)(d - w) * 100.0f;
  if (pct < 0) pct = 0; if (pct > 100) pct = 100;
  return pct;
}

void handleRoot() {
  float t = NAN, h = NAN;
  int rainRaw = readRainAvg();
  float rainPct = rawToPercent(rainRaw);
  readDHTonce(t,h);

  String html = "<!doctype html><html><head><meta charset='utf-8'><title>ESP32 IoT - Sensor</title>"
                "<meta name='viewport' content='width=device-width,initial-scale=1'></head><body>";
  html += "<h2>ESP32 IoT - Sensor Hujan & DHT22</h2>";
  html += "<p>Rain raw: " + String(rainRaw) + " | Rain %: " + String(rainPct,1) + "%</p>";
  if (!isnan(t)) html += "<p>Temperature: " + String(t,1) + " &deg;C</p>"; else html += "<p>Temperature: N/A</p>";
  if (!isnan(h)) html += "<p>Humidity: " + String(h,1) + " %</p>"; else html += "<p>Humidity: N/A</p>";
  html += "<p>dryRaw: " + String(dryRaw) + " | wetRaw: " + String(wetRaw) + "</p>";
  html += "<p><a href='/data'>Get JSON data</a></p>";
  html += "</body></html>";

  server.send(200, "text/html", html);
}

void handleData() {
  float t = NAN, h = NAN;
  int rainRaw = readRainAvg();
  float rainPct = rawToPercent(rainRaw);
  readDHTonce(t,h);

  String json = "{";
  json += "\"rain_raw\":" + String(rainRaw) + ",";
  json += "\"rain_pct\":" + String(rainPct,1) + ",";
  if (!isnan(t)) json += "\"temperature\":" + String(t,1) + ","; else json += "\"temperature\":null,";
  if (!isnan(h)) json += "\"humidity\":" + String(h,1); else json += "\"humidity\":null";
  json += "}";
  server.send(200, "application/json", json);
}

void handleNotFound(){ server.send(404, "text/plain", "Not found"); }

void saveCalibration() {
  prefs.begin(PREF_NAMESPACE, false);
  prefs.putInt(KEY_DRY, dryRaw);
  prefs.putInt(KEY_WET, wetRaw);
  prefs.end();
}

void loadCalibration() {
  prefs.begin(PREF_NAMESPACE, true);
  if (prefs.isKey(KEY_DRY)) dryRaw = prefs.getInt(KEY_DRY, dryRaw);
  if (prefs.isKey(KEY_WET))  wetRaw  = prefs.getInt(KEY_WET, wetRaw);
  prefs.end();
}

void printStartupHelp() {
  Serial.println(F("=== ESP32 Sensor (improved) ==="));
  Serial.println(F("Serial commands:"));
  Serial.println(F("  c  -> calibrate DRY (take readings when sensor is dry)"));
  Serial.println(F("  w  -> calibrate WET  (take readings when sensor is fully wet)"));
  Serial.println(F("  s  -> print current sensor readings"));
  Serial.println();
  Serial.println(F("Wiring reminders:"));
  Serial.println(F(" - DHT22: VCC->3.3V, DATA->GPIO4, GND->GND (use 4.7k-10k pull-up DATA->VCC if no breakout)"));
  Serial.println(F(" - Rain module: VCC->3.3V, GND->GND, AO->GPIO34 (ADC1). If module is 5V, use level-adapter or ensure AO <=3.3V"));
  Serial.println();
}

void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println();
  Serial.println("Starting...");

  // load persisted calibration
  loadCalibration();

  // init sensors
  pinMode(DHT_PIN, INPUT_PULLUP); // help if no external pull-up (breakout may include one)
  dht.begin();

  // ADC safe attenuation for 3.3V signals
  analogSetPinAttenuation(RAIN_PIN, ADC_11db);

  // WiFi scan (debug)
  Serial.println("Scanning WiFi...");
  int n = WiFi.scanNetworks();
  Serial.printf("Found %d networks\n", n);
  for (int i=0;i<n;i++){
    Serial.printf(" %d: %s (RSSI: %d)\n", i+1, WiFi.SSID(i).c_str(), WiFi.RSSI(i));
  }

  // Connect WiFi
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  Serial.printf("Connecting to WiFi '%s' ...\n", ssid);
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_TIMEOUT_MS) {
    Serial.print(".");
    delay(500);
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Connected! IP: ");
    Serial.println(WiFi.localIP());
    Serial.print("RSSI: ");
    Serial.println(WiFi.RSSI());
  } else {
    Serial.println("Failed to connect within timeout. Check SSID/password/2.4GHz.");
  }

  // web routes
  server.on("/", handleRoot);
  server.on("/data", handleData);
  server.onNotFound(handleNotFound);
  server.begin();
  Serial.println("HTTP server started (routes: / and /data)");

  printStartupHelp();
}

void loop() {
  server.handleClient();

  // Periodic print every 2s
  static unsigned long last = 0;
  if (millis() - last > 2000) {
    last = millis();
    int r = readRainAvg();
    float pct = rawToPercent(r);
    float t= NAN, h = NAN;
    readDHTonce(t,h);
    Serial.printf("Rain raw: %d | Rain%%: %.1f%% | Temp: %s | Hum: %s\n",
                  r,
                  pct,
                  isnan(t) ? "N/A" : String(t,1).c_str(),
                  isnan(h) ? "N/A" : String(h,1).c_str());
  }

  // Serial commands handling (non-blocking)
  if (Serial.available()) {
    char c = Serial.read();
    if (c == 'c') {
      Serial.println("Calibrating DRY: make sure sensor is completely dry. Taking samples...");
      delay(500);
      int v = readRainAvg(30);
      dryRaw = v;
      saveCalibration();
      Serial.printf("dryRaw saved = %d\n", dryRaw);
    } else if (c == 'w') {
      Serial.println("Calibrating WET: make sure sensor is fully wet. Taking samples...");
      delay(500);
      int v = readRainAvg(30);
      wetRaw = v;
      saveCalibration();
      Serial.printf("wetRaw saved = %d\n", wetRaw);
    } else if (c == 's') {
      int v = readRainAvg();
      float pct = rawToPercent(v);
      float t= NAN, h = NAN;
      readDHTonce(t,h);
      Serial.printf("Sample -> Rain raw: %d | Rain%%: %.1f%% | Temp: %s | Hum: %s\n",
                    v, pct,
                    isnan(t) ? "N/A" : String(t,1).c_str(),
                    isnan(h) ? "N/A" : String(h,1).c_str());
      Serial.printf("Current calibration: dryRaw=%d, wetRaw=%d\n", dryRaw, wetRaw);
    }
  }
}

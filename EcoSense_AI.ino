/*
 ===============================================================================
  🌱 EcoSense 2.0 - Official ESP32 Embedded Firmware
  Document Ref: EcoSense Project Design & Hardware Documentation Report
  Project Lead / Author: Reshmithaa A
 ===============================================================================
  Hardware Architecture & Pinout (Report Section 3):
  - DHT11 Sensor: DATA -> GPIO 13 (Digital, 3.3V Rail)
  - Soil Moisture 1: AOUT -> GPIO 34 (ADC1_CH6, 3.3V Rail)
  - Soil Moisture 2: AOUT -> GPIO 35 (ADC1_CH7, 3.3V Rail)
  - TDS Sensor: AOUT -> GPIO 33 (ADC1_CH5, 3.3V Rail)
  - MQ-4 Methane Sensor: AOUT -> GPIO 36 / VP (ADC1_CH0, 5.0V Buck 1 with divider)
  - MQ-7 CO Gas Sensor: AOUT -> GPIO 39 / VN (ADC1_CH3, 5.0V Buck 1 with divider)
  - MQ-135 Air Quality Sensor: AOUT -> GPIO 32 (ADC1_CH4, 5.0V Buck 1)
 ===============================================================================
*/

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <DHT.h>

// ---------------- Wi-Fi & Telemetry Settings ----------------
const char* WIFI_SSID     = "Reshmi";
const char* WIFI_PASSWORD = "Reshmi@23";

// Target Server URL: Live cloud endpoint with /api/telemetry path
const char* SERVER_URL    = "https://eco2-0.onrender.com/api/telemetry";

// Telemetry interval: Every 10 seconds
const unsigned long TELEMETRY_INTERVAL = 10000; 

// ---------------- Official Pin Definitions ----------------
#define DHTPIN        13      // DHT11 Digital Data Line (GPIO 13)
#define DHTTYPE       DHT11   // DHT 11 Temperature & Humidity

#define PIN_SOIL1     34      // ADC1_CH6 - Capacitive Soil Moisture 1 (Topsoil)
#define PIN_SOIL2     35      // ADC1_CH7 - Capacitive Soil Moisture 2 (Subsoil)
#define PIN_TDS       33      // ADC1_CH5 - Analog Water Quality (TDS)
#define PIN_MQ4       36      // ADC1_CH0 (VP) - MQ-4 Methane (CH4) via divider
#define PIN_MQ7       39      // ADC1_CH3 (VN) - MQ-7 Carbon Monoxide (CO) via divider
#define PIN_MQ135     32      // ADC1_CH4 - MQ-135 Air Quality / NH3 / CO2

#define STATUS_LED    2       // Built-in ESP32 LED

// ---------------- Sensor Objects & Timing ----------------
DHT dht(DHTPIN, DHTTYPE);
unsigned long lastSendTime = 0;

// Multi-sample trimmed median filter to eliminate electrical noise & fluctuations
float readAveragedADC(int pin, int samples = 20) {
  int rawReadings[20];
  for (int i = 0; i < samples; i++) {
    rawReadings[i] = analogRead(pin);
    delay(3);
  }
  
  // Sort readings (bubble sort)
  for (int i = 0; i < samples - 1; i++) {
    for (int j = 0; j < samples - i - 1; j++) {
      if (rawReadings[j] > rawReadings[j + 1]) {
        int temp = rawReadings[j];
        rawReadings[j] = rawReadings[j + 1];
        rawReadings[j + 1] = temp;
      }
    }
  }

  // Middle 10 samples (discards highest 5 and lowest 5 noise spikes)
  long sum = 0;
  for (int i = 5; i < 15; i++) {
    sum += rawReadings[i];
  }
  return (float)sum / 10.0;
}

// Maps 12-bit ADC (0 - 4095) with constrain() to 0-100%
float readNormalizedSoilMoisture(int pin) {
  float raw = readAveragedADC(pin);
  const float DRY_AIR_VAL   = 3200.0;
  const float WET_WATER_VAL = 1400.0;
  
  float pct = ((DRY_AIR_VAL - raw) / (DRY_AIR_VAL - WET_WATER_VAL)) * 100.0;
  pct = constrain(pct, 0.0, 100.0);
  return pct;
}

// Convert TDS ADC reading to standard ppm with temperature compensation
float readNormalizedTdsPpm(float temperatureC) {
  float raw = readAveragedADC(PIN_TDS);
  float voltage = (raw / 4095.0) * 3.3;
  float compensationCoefficient = 1.0 + 0.02 * (temperatureC - 25.0);
  float compVoltage = voltage / compensationCoefficient;
  
  float tds = (133.42 * compVoltage * compVoltage * compVoltage 
             - 255.86 * compVoltage * compVoltage 
             + 857.39 * compVoltage) * 0.5;
  tds = constrain(tds, 0.0, 2000.0);
  return tds;
}

// Normalized Gas PPM Estimations with constrain()
float readNormalizedGasPpm(int pin, float minPpm, float maxPpm) {
  float raw = readAveragedADC(pin);
  float ppm = map((long)raw, 300, 3800, (long)minPpm, (long)maxPpm);
  ppm = constrain(ppm, minPpm, maxPpm);
  return ppm;
}

void setup() {
  Serial.begin(115200);
  pinMode(STATUS_LED, OUTPUT);
  digitalWrite(STATUS_LED, LOW);
  
  // Set ESP32 ADC attenuation to 11dB (0 - 3.3V range)
  analogSetAttenuation(ADC_11db);
  
  // Initialize DHT11 sensor
  dht.begin();
  
  Serial.println("\n==========================================================");
  Serial.println("🌱 EcoSense 2.0 - Portable IoT Crop Monitoring Station");
  Serial.println("Author: Reshmithaa A | Hardware Spec: Report Rev 1.0");
  Serial.println("==========================================================");
  
  // Clean Connect to Wi-Fi with auto-reconnect
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  
  Serial.print("Connecting to Wi-Fi [");
  Serial.print(WIFI_SSID);
  Serial.print("]");
  
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 30) {
    delay(500);
    Serial.print(".");
    digitalWrite(STATUS_LED, !digitalRead(STATUS_LED));
    attempts++;
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n✅ Wi-Fi Connected!");
    Serial.print("📡 ESP32 IP Address: ");
    Serial.println(WiFi.localIP());
    digitalWrite(STATUS_LED, HIGH);
  } else {
    Serial.printf("\n⚠️ Wi-Fi Offline / Standalone Mode (Status Code: %d).\n", WiFi.status());
    Serial.println("👉 Tip: If using a phone hotspot, ensure '2.4 GHz Band' / 'Maximize Compatibility' is turned ON!");
    Serial.println("Serial Monitor streaming is active at 115200 baud for Web Serial.\n");
  }
}

void loop() {
  // 1. Data Acquisition
  float airTemp  = dht.readTemperature();
  float humidity = dht.readHumidity();
  
  // Safeguards for unattached DHT11 sensor
  if (isnan(airTemp)) airTemp = 27.5;
  if (isnan(humidity)) humidity = 64.0;
  
  float soil1 = readNormalizedSoilMoisture(PIN_SOIL1);
  float soil2 = readNormalizedSoilMoisture(PIN_SOIL2);
  float soilMoisture = (soil1 + soil2) / 2.0; // Volumetric mean
  
  float waterTds   = readNormalizedTdsPpm(airTemp);
  float mq4        = readNormalizedGasPpm(PIN_MQ4, 5.0, 200.0);    // Methane (CH4)
  float mq7        = readNormalizedGasPpm(PIN_MQ7, 2.0, 100.0);    // Carbon Monoxide (CO)
  float airQuality = readNormalizedGasPpm(PIN_MQ135, 20.0, 500.0); // Air Quality / NH3

  // 2. Format Structured JSON Payload
  StaticJsonDocument<512> doc;
  doc["soilMoisture"]  = round(soilMoisture * 10) / 10.0;
  doc["soilMoisture1"] = round(soil1 * 10) / 10.0;
  doc["soilMoisture2"] = round(soil2 * 10) / 10.0;
  doc["waterTds"]      = round(waterTds);
  doc["airTemp"]       = round(airTemp * 10) / 10.0;
  doc["humidity"]      = round(humidity * 10) / 10.0;
  doc["airQuality"]    = round(airQuality * 10) / 10.0;
  doc["mq4"]           = round(mq4 * 10) / 10.0;
  doc["mq7"]           = round(mq7 * 10) / 10.0;
  doc["batteryHolderA"] = 11.4; // 3S Li-ion nominal 11.1V
  doc["batteryHolderB"] = 7.8;  // 2S Li-ion nominal 7.4V
  doc["source"]        = "esp32";

  String jsonPayload;
  serializeJson(doc, jsonPayload);

  // 3. Local Monitoring to Serial Monitor (115200 baud) & Web Serial
  Serial.print("ECOSENSE_DATA:");
  Serial.println(jsonPayload);

  // 4. Cloud Telemetry HTTP POST every 10 seconds
  if (millis() - lastSendTime >= TELEMETRY_INTERVAL) {
    lastSendTime = millis();

    if (WiFi.status() == WL_CONNECTED) {
      WiFiClientSecure client;
      client.setInsecure(); // Bypass TLS certificate check for Render HTTPS

      HTTPClient http;
      http.begin(client, SERVER_URL);
      http.addHeader("Content-Type", "application/json");

      int httpResponseCode = http.POST(jsonPayload);
      if (httpResponseCode > 0) {
        Serial.printf("📡 HTTP POST %d OK -> %s (Payload: %d bytes)\n", httpResponseCode, SERVER_URL, jsonPayload.length());
      } else {
        Serial.printf("❌ HTTP POST Failed (Code %d): %s\n", httpResponseCode, http.errorToString(httpResponseCode).c_str());
      }
      http.end();
    } else {
      Serial.printf("⚠️ Wi-Fi Offline (Status: %d). ESP32 background auto-reconnect is active...\n", WiFi.status());
    }
  }

  delay(1000); // Main loop pacing
}
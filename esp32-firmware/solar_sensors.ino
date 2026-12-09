/**
 * ============================================================================
 * Solar Panel Monitor - ESP32 Sensor Firmware
 * ============================================================================
 * Hardware Wiring:
 *   - INA219 (Voltage / Current Sensor via I2C):
 *       SDA -> GPIO 21
 *       SCL -> GPIO 22
 *       VCC -> 3.3V
 *       GND -> GND
 *   - DHT11 (Temperature & Humidity Sensor):
 *       DATA -> GPIO 26 (use a 4.7k-10k pull-up resistor to 3.3V if bare sensor)
 *       VCC  -> 3.3V
 *       GND  -> GND
 *   - Future LDR (Light Dependent Resistor via 10k-ohm Voltage Divider):
 *       Analog Out -> GPIO 34 (ADC1_CH6, input-only; safe to use with Wi-Fi)
 *       Divider    -> 3.3V -- [LDR] --+-- [10k Resistor] -- GND
 *                                     |
 *                                  GPIO 34
 *
 * Required Arduino Libraries (install via Arduino Library Manager):
 *   1. Adafruit INA219 (by Adafruit)
 *   2. Adafruit BusIO  (installed automatically with Adafruit INA219)
 *   3. DHT sensor library (by Adafruit)
 *   4. Adafruit Unified Sensor (required by DHT sensor library)
 * ============================================================================
 */

// ============================================================================
// 1. INCLUDES & LIBRARIES
// ============================================================================
#include <Wire.h>
#include <Adafruit_INA219.h>
#include <DHT.h>

// Transport selection:
//   ENABLE_USB_SERIAL_JSON = 1 -> Send JSON lines over USB Serial (for jSerialComm)
//   ENABLE_WIFI_UPLOAD     = 0 -> Wi-Fi HTTP POST kept disabled as backup transport
#define ENABLE_USB_SERIAL_JSON 1
#define ENABLE_WIFI_UPLOAD     0

#if ENABLE_WIFI_UPLOAD
#include <WiFi.h>
#include <HTTPClient.h>
#endif

// ============================================================================
// 2. PIN DEFINITIONS & HARDWARE CONSTANTS
// ============================================================================
// I2C pins for INA219
constexpr uint8_t I2C_SDA_PIN = 21;
constexpr uint8_t I2C_SCL_PIN = 22;

// Digital pin and model type for DHT11
constexpr uint8_t DHT_PIN  = 26;
constexpr uint8_t DHT_TYPE = DHT11;

// Analog input pin for LDR voltage divider (ADC1 channel; works alongside Wi-Fi)
constexpr uint8_t LDR_PIN                 = 34;
constexpr float   LDR_FIXED_RESISTOR_OHMS = 10000.0f; // 10 kOhm divider resistor
constexpr uint8_t LDR_SAMPLE_COUNT        = 10;       // Samples averaged per read

// ESP32 ADC configuration (12-bit: 0..4095 over ~3.3V)
constexpr float ADC_MAX_VALUE   = 4095.0f;
constexpr float ADC_REF_VOLTAGE = 3.3f;

// Serial Monitor & sampling timing
constexpr unsigned long SERIAL_BAUD_RATE   = 115200;
constexpr unsigned long SAMPLE_INTERVAL_MS = 3000; // >= 2000 ms for DHT11 stability

// ============================================================================
// 3. TRANSPORT & BACKUP WI-FI / SPRING BOOT CONFIGURATION
// ============================================================================
// Active mode: USB Serial JSON ("DATA:{...}") at 115200 baud for jSerialComm.
// Backup mode: Set ENABLE_WIFI_UPLOAD to 1 above, enter your local Wi-Fi
// credentials below (never commit real credentials), and ensure ESP32 + laptop
// share the same Wi-Fi network.
constexpr const char* WIFI_SSID     = "YOUR_WIFI_SSID";
constexpr const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
constexpr const char* SERVER_URL    = "http://10.208.117.16:8080/api/solar/data";

constexpr unsigned long WIFI_CONNECT_TIMEOUT_MS = 15000;
constexpr unsigned long WIFI_RETRY_INTERVAL_MS  = 10000;
constexpr unsigned long HTTP_TIMEOUT_MS         = 5000;

// ============================================================================
// 4. SHARED SENSOR DATA MODEL (DECOUPLED FROM TRANSPORT LAYER)
// ============================================================================
// All sensor-reading functions populate this struct. Presentation (Serial) and
// network transport (HTTP POST to Spring Boot) consume this struct without
// modifying any sensor-reading code.
struct SolarSensorData {
  // INA219 electrical readings
  bool  ina219Valid;
  float busVoltageV;     // Voltage at V- relative to GND (V)
  float shuntVoltageMV;  // Voltage drop across shunt resistor (mV)
  float loadVoltageV;    // Total panel/load voltage = bus + shunt/1000 (V)
  float currentMA;       // Current in milliamps (mA)
  float currentA;        // Current in amps (A)
  float powerW;          // Calculated electrical power = V * I (W)

  // DHT11 environmental readings
  bool  dhtValid;
  float temperatureC;    // Ambient temperature (deg C)
  float humidityPct;     // Relative humidity (%)

  // LDR light readings (GPIO34 + 10kOhm divider)
  int   ldrRaw;          // Averaged 12-bit ADC value (0..4095)
  float ldrVoltageV;     // Measured divider midpoint voltage (V)
  float ldrResistanceOhms; // Estimated LDR resistance (ohms), -1 if open/saturated
  float lightPercent;    // Normalized relative light level (0..100%)

  // Timing metadata
  unsigned long timestampMs;
};

// ============================================================================
// 5. GLOBAL SENSOR INSTANCES & STATE
// ============================================================================
Adafruit_INA219 ina219; // Default I2C address 0x40
DHT dht(DHT_PIN, DHT_TYPE);

bool ina219Initialized = false;
unsigned long lastSampleTimeMs = 0;
unsigned long lastWifiRetryMs  = 0;

// ============================================================================
// 6. SENSOR INITIALIZATION
// ============================================================================
void initSensors() {
  // Initialize I2C bus on GPIO21 (SDA) and GPIO22 (SCL)
  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);

  // Initialize INA219 sensor
  ina219Initialized = ina219.begin(&Wire);
  if (ina219Initialized) {
    // Default calibration is 32V / 2A.
    // For smaller panels (<16V, <400mA), ina219.setCalibration_16V_400mA()
    // can be enabled here for higher current resolution.
    Serial.println(F("[INIT] INA219 initialized successfully on I2C (0x40)."));
  } else {
    Serial.println(F("[WARN] INA219 not found! Check SDA (GPIO21), SCL (GPIO22), and power."));
  }

  // Initialize DHT11 sensor on GPIO26
  dht.begin();
  Serial.println(F("[INIT] DHT11 initialized on GPIO26."));

  // Configure ADC for future/connected LDR on GPIO34
  pinMode(LDR_PIN, INPUT);
  analogReadResolution(12);
  analogSetPinAttenuation(LDR_PIN, ADC_11db); // Full ~3.3V input range
  Serial.println(F("[INIT] LDR analog input configured on GPIO34 (12-bit ADC)."));
}

// ============================================================================
// 7. SENSOR READING FUNCTIONS (INDEPENDENT OF WI-FI / HTTP)
// ============================================================================
void readINA219(SolarSensorData& data) {
  // Retry initialization automatically if the sensor was not ready at boot
  if (!ina219Initialized) {
    ina219Initialized = ina219.begin(&Wire);
  }

  if (!ina219Initialized) {
    data.ina219Valid    = false;
    data.busVoltageV    = 0.0f;
    data.shuntVoltageMV = 0.0f;
    data.loadVoltageV   = 0.0f;
    data.currentMA      = 0.0f;
    data.currentA       = 0.0f;
    data.powerW         = 0.0f;
    return;
  }

  data.busVoltageV    = ina219.getBusVoltage_V();
  data.shuntVoltageMV = ina219.getShuntVoltage_mV();
  data.loadVoltageV   = data.busVoltageV + (data.shuntVoltageMV / 1000.0f);
  data.currentMA      = ina219.getCurrent_mA();
  data.currentA       = data.currentMA / 1000.0f;

  // Calculate power in Watts directly from measured load voltage and current
  data.powerW         = data.loadVoltageV * data.currentA;
  data.ina219Valid    = true;
}

void readDHT11(SolarSensorData& data) {
  float humidity    = dht.readHumidity();
  float temperature = dht.readTemperature(); // Celsius

  if (isnan(humidity) || isnan(temperature)) {
    data.dhtValid     = false;
    data.temperatureC = NAN;
    data.humidityPct  = NAN;
    return;
  }

  data.dhtValid     = true;
  data.temperatureC = temperature;
  data.humidityPct  = humidity;
}

void readLDR(SolarSensorData& data) {
  // Average multiple ADC samples to smooth out ESP32 ADC noise
  long adcSum = 0;
  for (uint8_t i = 0; i < LDR_SAMPLE_COUNT; i++) {
    adcSum += analogRead(LDR_PIN);
    delay(2);
  }

  data.ldrRaw      = static_cast<int>(adcSum / LDR_SAMPLE_COUNT);
  data.ldrVoltageV = (static_cast<float>(data.ldrRaw) / ADC_MAX_VALUE) * ADC_REF_VOLTAGE;

  // Normalized percentage (assuming top-LDR / bottom-10k divider: brighter = higher ADC)
  data.lightPercent = (static_cast<float>(data.ldrRaw) / ADC_MAX_VALUE) * 100.0f;

  // Estimate LDR resistance for a 3.3V -> LDR -> GPIO34 -> 10kOhm -> GND divider:
  // V_out = V_in * R_fixed / (R_ldr + R_fixed)  =>  R_ldr = R_fixed * (V_in - V_out) / V_out
  if (data.ldrVoltageV > 0.01f && data.ldrVoltageV < (ADC_REF_VOLTAGE - 0.01f)) {
    data.ldrResistanceOhms =
        LDR_FIXED_RESISTOR_OHMS * ((ADC_REF_VOLTAGE - data.ldrVoltageV) / data.ldrVoltageV);
  } else {
    data.ldrResistanceOhms = -1.0f;
  }
}

// Collect all sensor values into a single snapshot struct
SolarSensorData readAllSensors() {
  SolarSensorData data{};
  data.timestampMs = millis();

  readINA219(data);
  readDHT11(data);
  readLDR(data);

  return data;
}

// ============================================================================
// 8. SERIAL MONITOR OUTPUT
// ============================================================================
void printReadingsToSerial(const SolarSensorData& data) {
  Serial.println(F("=================================================="));
  Serial.print(F("Timestamp (ms) : "));
  Serial.println(data.timestampMs);

  // --- INA219 Electrical Output ---
  if (data.ina219Valid) {
    Serial.print(F("Bus Voltage    : "));
    Serial.print(data.busVoltageV, 2);
    Serial.println(F(" V"));

    Serial.print(F("Shunt Voltage  : "));
    Serial.print(data.shuntVoltageMV, 2);
    Serial.println(F(" mV"));

    Serial.print(F("Panel Voltage  : "));
    Serial.print(data.loadVoltageV, 2);
    Serial.println(F(" V"));

    Serial.print(F("Current        : "));
    Serial.print(data.currentA, 3);
    Serial.print(F(" A ("));
    Serial.print(data.currentMA, 1);
    Serial.println(F(" mA)"));

    Serial.print(F("Power          : "));
    Serial.print(data.powerW, 3);
    Serial.println(F(" W"));
  } else {
    Serial.println(F("INA219         : [ERROR] Sensor not detected"));
  }

  // --- DHT11 Environmental Output ---
  if (data.dhtValid) {
    Serial.print(F("Temperature    : "));
    Serial.print(data.temperatureC, 1);
    Serial.println(F(" C"));

    Serial.print(F("Humidity       : "));
    Serial.print(data.humidityPct, 1);
    Serial.println(F(" %"));
  } else {
    Serial.println(F("DHT11          : [ERROR] Failed to read sensor (check GPIO26)"));
  }

  // --- LDR Analog Output (GPIO34) ---
  // Note: If no LDR is connected yet, GPIO34 floats and raw values reflect noise.
  Serial.print(F("LDR Raw ADC    : "));
  Serial.print(data.ldrRaw);
  Serial.print(F(" / 4095 | Divider V: "));
  Serial.print(data.ldrVoltageV, 2);
  Serial.print(F(" V | Light: "));
  Serial.print(data.lightPercent, 1);
  Serial.println(F(" %"));
}

// ============================================================================
// 9. DASHBOARD TRANSPORT LAYER (USB SERIAL PRIMARY + WI-FI HTTP BACKUP)
// ============================================================================
// Consumes the SolarSensorData struct populated by Section 7 without altering
// any INA219, DHT11, or LDR sensor-reading logic.

// Shared JSON serializer used by both USB Serial and backup Wi-Fi HTTP POST
String buildDashboardJson(const SolarSensorData& data) {
  // Clamp voltage >= 0 to avoid SolarDataService rejecting tiny negative noise
  float voltageForApi = (data.loadVoltageV < 0.0f) ? 0.0f : data.loadVoltageV;
  float powerForApi   = (data.loadVoltageV >= 0.0f) ? data.powerW : (voltageForApi * data.currentA);

  // Map LDR percentage (0..100%) to the dashboard's lightLevel range (0..100000)
  float lightLevelForApi = data.lightPercent * 1000.0f;
  if (lightLevelForApi < 0.0f) {
    lightLevelForApi = 0.0f;
  } else if (lightLevelForApi > 150000.0f) {
    lightLevelForApi = 150000.0f;
  }

  // {"voltage":<V>,"current":<A>,"power":<W>,"lightLevel":<val>,"temperature":<C|null>,"humidity":<%|null>}
  String jsonPayload = "{";
  jsonPayload += "\"voltage\":" + String(voltageForApi, 3) + ",";
  jsonPayload += "\"current\":" + String(data.currentA, 4) + ",";
  jsonPayload += "\"power\":" + String(powerForApi, 3) + ",";
  jsonPayload += "\"lightLevel\":" + String(lightLevelForApi, 1) + ",";
  jsonPayload += "\"temperature\":" + (data.dhtValid ? String(data.temperatureC, 1) : String("null")) + ",";
  jsonPayload += "\"humidity\":" + (data.dhtValid ? String(data.humidityPct, 1) : String("null"));
  jsonPayload += "}";
  return jsonPayload;
}

void initTransport() {
#if ENABLE_USB_SERIAL_JSON
  Serial.println(F("[SERIAL] USB Serial JSON transport active (115200 baud)."));
#endif

#if ENABLE_WIFI_UPLOAD
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.print(F("[NET] Connecting to Wi-Fi SSID: "));
  Serial.println(WIFI_SSID);

  unsigned long startMs = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - startMs) < WIFI_CONNECT_TIMEOUT_MS) {
    delay(500);
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println(F("[NET] Wi-Fi connected!"));
    Serial.print(F("[NET] ESP32 Local IP : "));
    Serial.println(WiFi.localIP());
    Serial.print(F("[NET] Signal (RSSI)  : "));
    Serial.print(WiFi.RSSI());
    Serial.println(F(" dBm"));
  } else {
    Serial.print(F("[NET] Wi-Fi connection timed out (status="));
    Serial.print(static_cast<int>(WiFi.status()));
    Serial.println(F("). Will retry in background."));
  }
#endif
}

void sendReadingsOverSerial(const SolarSensorData& data) {
  if (!data.ina219Valid) {
    Serial.println(F("[SERIAL] Skipping DATA JSON: INA219 reading not valid."));
    return;
  }

  // Prefix "DATA:" lets the Spring Boot jSerialComm reader distinguish JSON
  // sensor frames from human-readable debug lines on the same COM port.
  Serial.print(F("DATA:"));
  Serial.println(buildDashboardJson(data));
}

void sendReadingsToDashboardHttp(const SolarSensorData& data) {
#if ENABLE_WIFI_UPLOAD
  if (WiFi.status() != WL_CONNECTED) {
    unsigned long now = millis();
    if (now - lastWifiRetryMs >= WIFI_RETRY_INTERVAL_MS) {
      lastWifiRetryMs = now;
      Serial.println(F("[NET] Wi-Fi disconnected. Attempting reconnect..."));
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    }
    Serial.println(F("[NET] Skipping HTTP POST: Wi-Fi not connected."));
    return;
  }

  if (!data.ina219Valid) {
    Serial.println(F("[NET] Skipping HTTP POST: INA219 reading not valid."));
    return;
  }

  String jsonPayload = buildDashboardJson(data);

  HTTPClient http;
  http.setTimeout(HTTP_TIMEOUT_MS);
  if (!http.begin(SERVER_URL)) {
    Serial.print(F("[NET] Invalid SERVER_URL: "));
    Serial.println(SERVER_URL);
    return;
  }

  http.addHeader("Content-Type", "application/json");
  int httpCode = http.POST(jsonPayload);

  if (httpCode > 0) {
    Serial.print(F("[NET] POST "));
    Serial.print(SERVER_URL);
    Serial.print(F(" -> HTTP "));
    Serial.println(httpCode);
    if (httpCode >= 400) {
      Serial.print(F("[NET] Server response: "));
      Serial.println(http.getString());
    }
  } else {
    Serial.print(F("[NET] HTTP POST failed: "));
    Serial.println(http.errorToString(httpCode));
  }

  http.end();
#else
  (void)data;
#endif
}

void sendReadingsToDashboard(const SolarSensorData& data) {
#if ENABLE_USB_SERIAL_JSON
  sendReadingsOverSerial(data);
#endif

#if ENABLE_WIFI_UPLOAD
  sendReadingsToDashboardHttp(data);
#endif
}

// ============================================================================
// 10. ARDUINO ENTRY POINTS (SETUP & LOOP)
// ============================================================================
void setup() {
  Serial.begin(SERIAL_BAUD_RATE);
  delay(1000); // Allow Serial Monitor & sensors to stabilize after power-up

  Serial.println();
  Serial.println(F("Starting Solar Panel Monitor ESP32 Firmware..."));

  initSensors();
  initTransport();

  // Trigger an immediate first reading on the first loop iteration
  lastSampleTimeMs = millis() - SAMPLE_INTERVAL_MS;
}

void loop() {
  unsigned long now = millis();
  if (now - lastSampleTimeMs < SAMPLE_INTERVAL_MS) {
    return;
  }
  lastSampleTimeMs = now;

  SolarSensorData readings = readAllSensors();
  printReadingsToSerial(readings);
  sendReadingsToDashboard(readings);
}

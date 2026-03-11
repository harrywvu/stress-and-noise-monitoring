/*
 * ============================================================
 *  IoT Noise Pollution Monitor — Full Version
 *  Hardware : ESP8266 NodeMCU v3
 *  Sensors  : KY-038 (Sound) + DHT11 (Temp/Humidity)
 *  Display  : LCD 16x2 I2C
 * ============================================================
 *  Pin Map:
 *    KY-038 AO   → A0
 *    KY-038 VCC  → 3V3
 *    KY-038 GND  → GND
 *    DHT11 DATA  → D4  (GPIO2)
 *    DHT11 VCC   → 3V3
 *    DHT11 GND   → GND
 *    LCD SDA     → D2  (GPIO4)
 *    LCD SCL     → D1  (GPIO5)
 *    LCD VCC     → VIN (5V)
 *    LCD GND     → GND
 *
 *  Required Libraries:
 *    - DHT sensor library        (Adafruit)
 *    - Adafruit Unified Sensor   (Adafruit)
 *    - ArduinoJson               (Benoit Blanchon, v6.x)
 *    - LiquidCrystal I2C         (Frank de Brabander)
 *    - NTPClient                 (Fabrice Weinberg)
 * ============================================================
 */

#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClient.h>
#include <WiFiUdp.h>
#include <NTPClient.h>
#include <DHT.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>

// ── User Configuration ─────────────────────────────────────
const char* WIFI_SSID  = "eyo";
const char* WIFI_PASS  = "password";
const char* SERVER_URL = "http://172.20.10.2:5000/api/data";
const char* DEVICE_ID  = "noise-monitor-01";

// UTC+8 for Philippines
const long  UTC_OFFSET = 8 * 3600;

// Quiet hours: 11PM (23) to 7AM (7)
const int QUIET_START = 11;
const int QUIET_END   = 13;

// Noise alert threshold in dB
const float ALERT_DB = 60.0;
// ───────────────────────────────────────────────────────────

// ── Pin Definitions ────────────────────────────────────────
#define DHTPIN      D4
#define DHTTYPE     DHT11
#define SOUND_AO    A0
// ───────────────────────────────────────────────────────────

// ── Timing ─────────────────────────────────────────────────
const unsigned long POST_INTERVAL = 5000;
const int           NOISE_SAMPLES = 200;
const unsigned long HOLD_MS       = 3000;
// ───────────────────────────────────────────────────────────

DHT dht(DHTPIN, DHTTYPE);
LiquidCrystal_I2C lcd(0x27, 16, 2);

WiFiUDP   ntpUDP;
NTPClient ntp(ntpUDP, "pool.ntp.org", UTC_OFFSET, 60000);

unsigned long lastPost  = 0;
float         heldPeak  = 30.0;
unsigned long heldUntil = 0;

// ── Stress Index (0–100) ───────────────────────────────────
// Noise 60% + Temperature 20% + Humidity 20%
float calcStressIndex(float noiseDb, float temp, float humidity) {
  float n = constrain((noiseDb  - 30.0) / 60.0, 0.0, 1.0);
  float t = constrain((temp     - 20.0) / 20.0, 0.0, 1.0);
  float h = constrain((humidity - 30.0) / 60.0, 0.0, 1.0);
  return (n * 0.6 + t * 0.2 + h * 0.2) * 100.0;
}

// ── Stress category label ──────────────────────────────────
const char* stressLabel(float idx) {
  if (idx <= 30) return "QUIET";
  if (idx <= 60) return "MODERATE";
  if (idx <= 80) return "NOISY";
  return "DISTURBANCE!";
}

// ── Is it quiet hours right now? ──────────────────────────
bool isQuietHours(int hour) {
  if (QUIET_START > QUIET_END) {
    return hour >= QUIET_START || hour < QUIET_END;
  }
  return hour >= QUIET_START && hour < QUIET_END;
}

// ── Read peak noise over N samples ────────────────────────
int readNoisePeak() {
  int peak = 0;
  for (int i = 0; i < NOISE_SAMPLES; i++) {
    int val = analogRead(SOUND_AO);
    if (val > peak) peak = val;
    delay(2);
  }
  return peak;
}

// ── Raw ADC → approximate dB ──────────────────────────────
float mapToDecibels(int raw) {
  const float RAW_MIN = 20.0;
  const float RAW_MAX = 300.0;
  float clamped = constrain((float)raw, RAW_MIN, RAW_MAX);
  return 30.0 + ((clamped - RAW_MIN) / (RAW_MAX - RAW_MIN)) * 60.0;
}

// ── Update LCD ─────────────────────────────────────────────
void updateLCD(float stressIdx, float noiseDb, bool quietHours, bool violation) {
  lcd.clear();

  // Row 0: stress label, or violation warning
  lcd.setCursor(0, 0);
  if (violation) {
    lcd.print("!! VIOLATION  !!");
  } else {
    const char* label = stressLabel(stressIdx);
    lcd.print(label);
  }

  // Row 1: dB value + quiet hours indicator
  lcd.setCursor(0, 1);
  lcd.print("dB:");
  lcd.print(noiseDb, 1);
  lcd.print(quietHours ? "  [QUIET HR]" : "            ");
}

// ── POST to Flask ──────────────────────────────────────────
void postData(float temp, float humi, int noiseRaw, float noiseDb,
              bool alert, float stressIdx, bool violation, int currentHour) {

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[WARN] WiFi disconnected.");
    return;
  }

  WiFiClient client;
  HTTPClient http;
  http.begin(client, SERVER_URL);
  http.addHeader("Content-Type", "application/json");
  http.setTimeout(5000);

  StaticJsonDocument<384> doc;
  doc["device_id"]    = DEVICE_ID;
  doc["noise_raw"]    = noiseRaw;
  doc["noise_db"]     = round(noiseDb * 10) / 10.0;
  doc["noise_alert"]  = alert;
  doc["temperature"]  = round(temp * 10) / 10.0;
  doc["humidity"]     = round(humi * 10) / 10.0;
  doc["stress_index"] = round(stressIdx * 10) / 10.0;
  doc["violation"]    = violation;
  doc["hour"]         = currentHour;

  String payload;
  serializeJson(doc, payload);

  Serial.print("[POST] ");
  Serial.println(payload);

  int code = http.POST(payload);
  Serial.printf("[%s] HTTP %d\n", (code == 201 || code == 200) ? "OK" : "ERR", code);
  http.end();
}

// ──────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.println("\n== IoT Noise Monitor Booting ==");

  Wire.begin(D2, D1);
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0); lcd.print("Noise Monitor");
  lcd.setCursor(0, 1); lcd.print("Connecting...");

  dht.begin();

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  int retries = 0;
  while (WiFi.status() != WL_CONNECTED) {
    delay(500); Serial.print(".");
    if (++retries > 40) { ESP.restart(); }
  }
  Serial.println();
  Serial.print("[OK] IP: ");
  Serial.println(WiFi.localIP());

  ntp.begin();
  ntp.update();

  lcd.clear();
  lcd.setCursor(0, 0); lcd.print("WiFi OK!");
  lcd.setCursor(0, 1); lcd.print(WiFi.localIP());
  delay(2000);
}

// ──────────────────────────────────────────────────────────
void loop() {
  ntp.update();
  unsigned long now = millis();

  if (now - lastPost >= POST_INTERVAL) {
    lastPost = now;

    float temp = dht.readTemperature();
    float humi = dht.readHumidity();
    if (isnan(temp) || isnan(humi)) {
      Serial.println("[WARN] DHT11 read failed.");
      lcd.clear(); lcd.print("DHT11 ERROR");
      return;
    }

    int   noiseRaw = readNoisePeak();
    float noiseDb  = mapToDecibels(noiseRaw);

    // Peak hold with decay
    if (noiseDb >= heldPeak) {
      heldPeak  = noiseDb;
      heldUntil = millis() + HOLD_MS;
    } else if (millis() > heldUntil) {
      heldPeak = heldPeak * 0.7 + noiseDb * 0.3;
    }
    noiseDb = heldPeak;

    float stressIdx  = calcStressIndex(noiseDb, temp, humi);
    bool  alert      = (noiseDb >= ALERT_DB);
    int   currentHour = ntp.getHours();
    bool  quietHours  = isQuietHours(currentHour);
    bool  violation   = alert && quietHours;

    Serial.println("─────────────────────────");
    Serial.printf("Time      : %02d:%02d\n",    currentHour, ntp.getMinutes());
    Serial.printf("Noise dB  : %.1f dB\n",      noiseDb);
    Serial.printf("Stress Idx: %.1f (%s)\n",    stressIdx, stressLabel(stressIdx));
    Serial.printf("Temp      : %.1f C\n",        temp);
    Serial.printf("Humidity  : %.1f %%\n",       humi);
    Serial.printf("Quiet Hrs : %s\n",            quietHours ? "YES" : "no");
    Serial.printf("Violation : %s\n",            violation  ? "YES" : "no");

    updateLCD(stressIdx, noiseDb, quietHours, violation);
    postData(temp, humi, noiseRaw, noiseDb, alert, stressIdx, violation, currentHour);
  }
}

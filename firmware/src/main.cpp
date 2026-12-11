// Firmware trạm quan trắc ngập FloodSense HCM (ESP32 trên Wokwi), bản gọn một file.
//
// Mỗi giây: đo khoảng cách bằng HC-SR04 -> lọc trung vị 5 mẫu -> mực nước = 200 - khoảng cách
// -> phân loại SAFE / ALERT / WARNING / CRITICAL -> bật đèn, còi, LCD tại chỗ.
// Gửi telemetry lên ThingsBoard qua MQTT theo chu kỳ của mức ngập (30/10/5/2 s), gửi ngay khi đổi mức.
// Từ ThingsBoard: đổi ngưỡng qua shared attributes, RPC getStatus, muteSiren, testSiren.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <LiquidCrystal_I2C.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <Wire.h>

#include "config.h"

// ---------------- Mức ngập ----------------

enum Status { SAFE, ALERT, WARNING, CRITICAL, SENSOR_FAULT };
const char* STATUS_NAME[] = {"SAFE", "ALERT", "WARNING", "CRITICAL", "SENSOR_FAULT"};
const char* STATUS_SHORT[] = {"SAFE", "ALERT", "WARN", "CRIT", "FAULT"};
const uint32_t REPORT_SEC[] = {30, 10, 5, 2, 2};  // chu kỳ gửi theo mức

float alertCm = 20, warningCm = 35, criticalCm = 50;  // đổi được từ ThingsBoard
const float HYSTERESIS_CM = 2;                        // hạ mức phải xuống dưới ngưỡng 2 cm, tránh nhảy qua lại

Status levelOf(float h) {
  if (h >= criticalCm) return CRITICAL;
  if (h >= warningCm) return WARNING;
  if (h >= alertCm) return ALERT;
  return SAFE;
}

// ---------------- Trạng thái trạm ----------------

WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
LiquidCrystal_I2C lcd(LCD_I2C_ADDR, 16, 2);

float samples[5];  // 5 lần đo gần nhất để lọc trung vị
int sampleCount = 0;
float distanceCm = MOUNT_HEIGHT_CM;
float waterCm = 0;
int readErrors = 0;  // số lần đo hỏng liên tiếp, >= 5 thì báo SENSOR_FAULT
Status status = SAFE;
Status reportedStatus = SAFE;
bool sirenMuted = false;
uint32_t testSirenUntil = 0;  // RPC testSiren: đèn đỏ + còi tới thời điểm này

int rainTips = 0;  // số lần gáo lật từ lần gửi trước, mỗi lần 0,2 mm
float rainRateMmH = 0;
uint32_t lastReportMs = 0;
bool reportNow = true;

// ---------------- Cảm biến ----------------

// Trả về khoảng cách (cm), hoặc -1 nếu không nhận được xung ECHO.
float readDistanceCm() {
  if (digitalRead(PIN_FAULT_SENSOR) == LOW) return -1;  // công tắc giả lập hỏng cảm biến
  digitalWrite(PIN_US_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_US_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_US_TRIG, LOW);
  unsigned long us = pulseIn(PIN_US_ECHO, HIGH, 30000);
  if (us == 0) return -1;
  return us * SOUND_SPEED_M_S / 20000.0;  // âm thanh đi rồi về nên chia đôi quãng đường
}

float median5(int n) {
  float sorted[5];
  memcpy(sorted, samples, n * sizeof(float));
  for (int i = 1; i < n; i++)  // sắp xếp chèn, chỉ tối đa 5 phần tử
    for (int j = i; j > 0 && sorted[j] < sorted[j - 1]; j--) {
      float t = sorted[j];
      sorted[j] = sorted[j - 1];
      sorted[j - 1] = t;
    }
  return sorted[n / 2];
}

// Gáo lật = nút nhấn. Đọc trong loop(), chỉ đếm khi chân giữ LOW ổn định 15 ms (lọc dội phím).
void pollRainGauge() {
  static int lastRaw = HIGH, stable = HIGH;
  static uint32_t changedAt = 0;
  int raw = digitalRead(PIN_RAIN_TIP);
  if (raw != lastRaw) {
    lastRaw = raw;
    changedAt = millis();
  } else if (raw != stable && millis() - changedAt >= 15) {
    stable = raw;
    if (stable == LOW) rainTips++;
  }
}

void sample() {
  float d = readDistanceCm();
  if (d < 0) {
    readErrors++;
  } else {
    readErrors = 0;
    samples[sampleCount % 5] = d;
    sampleCount++;
    distanceCm = median5(min(sampleCount, 5));
    waterCm = max(0.0f, MOUNT_HEIGHT_CM - distanceCm);
  }

  Status next;
  if (readErrors >= 5) {
    next = SENSOR_FAULT;
  } else {
    next = levelOf(waterCm);
    // Hạ mức có trễ: chưa xuống dưới ngưỡng 2 cm thì giữ mức cũ.
    if (status != SENSOR_FAULT && next < status && levelOf(waterCm + HYSTERESIS_CM) >= status) next = status;
  }
  if (next != status) Serial.printf("%s -> %s (%.1f cm)\n", STATUS_NAME[status], STATUS_NAME[next], waterCm);
  status = next;
}

// ---------------- Đèn, còi, LCD ----------------

void updateAlarm() {
  bool testing = (int32_t)(testSirenUntil - millis()) > 0;
  bool blink = (millis() / 500) % 2 == 0;
  digitalWrite(PIN_LED_GREEN, !testing && status == SAFE);
  digitalWrite(PIN_LED_YELLOW, !testing && (status == ALERT || ((status == WARNING || status == SENSOR_FAULT) && blink)));
  digitalWrite(PIN_LED_RED, testing || status == CRITICAL);

  static bool toneOn = false;
  bool wantTone = testing || (status == CRITICAL && !sirenMuted && (millis() / 250) % 2 == 0);  // còi ngắt quãng
  if (wantTone != toneOn) {
    if (wantTone) tone(PIN_BUZZER, 2000);
    else noTone(PIN_BUZZER);
    toneOn = wantTone;
  }
}

void updateLcd() {
  char line1[17], line2[17];
  if (status == SENSOR_FAULT) snprintf(line1, sizeof line1, "%-16s", "SENSOR FAULT !");
  else snprintf(line1, sizeof line1, "H=%5.1fcm %-6s", waterCm, STATUS_SHORT[status]);
  const char* net = mqtt.connected() ? "MQTT" : WiFi.status() == WL_CONNECTED ? "NOMQTT" : "NOWIFI";
  snprintf(line2, sizeof line2, "R=%3dmm/h %-6s", (int)(rainRateMmH + 0.5f), net);
  lcd.setCursor(0, 0);
  lcd.print(line1);
  lcd.setCursor(0, 1);
  lcd.print(line2);
}

// ---------------- ThingsBoard ----------------

void publishJson(const char* topic, JsonDocument& doc) {
  char buf[512];
  size_t n = serializeJson(doc, buf, sizeof buf);
  mqtt.publish(topic, (const uint8_t*)buf, n);
}

float round1(float v) { return roundf(v * 10) / 10; }

// Cùng key với device-sim để backend, bản đồ và rule chain dùng chung.
void sendTelemetry() {
  float hours = (millis() - lastReportMs) / 3600000.0f;
  float rainMm = rainTips * 0.2f;
  rainRateMmH = (lastReportMs > 0 && hours > 0) ? rainMm / hours : 0;
  rainTips = 0;

  JsonDocument doc;
  doc["device_id"] = DEVICE_ID;
  doc["source"] = "wokwi";
  doc["water_level_cm"] = round1(waterCm);
  doc["distance_raw_cm"] = round1(distanceCm);
  doc["rainfall_mm"] = round1(rainRateMmH);  // cường độ mưa mm/h
  doc["rain_since_last_mm"] = round1(rainMm);
  doc["sensor_fault"] = status == SENSOR_FAULT;
  doc["status"] = STATUS_NAME[status];
  publishJson("v1/devices/me/telemetry", doc);
  Serial.printf("gửi: %s H=%.1f cm, mưa %.1f mm/h\n", STATUS_NAME[status], waterCm, rainRateMmH);
}

void applyThresholds(JsonVariantConst attrs) {
  float a = attrs["alert_cm"] | alertCm;
  float w = attrs["warning_cm"] | warningCm;
  float c = attrs["critical_cm"] | criticalCm;
  if (!(a > 0 && a < w && w < c)) return;  // bỏ qua ngưỡng không hợp lệ
  alertCm = a;
  warningCm = w;
  criticalCm = c;
  Serial.printf("ngưỡng mới: %.0f / %.0f / %.0f cm\n", a, w, c);
}

void onMessage(char* topic, byte* payload, unsigned int length) {
  String t = topic;  // chép ra trước khi publish, PubSubClient dùng chung bộ đệm
  JsonDocument doc;
  if (deserializeJson(doc, (const char*)payload, length)) return;

  if (t == "v1/devices/me/attributes") {  // ThingsBoard đẩy khi đổi shared attribute
    applyThresholds(doc.as<JsonVariantConst>());
  } else if (t.startsWith("v1/devices/me/attributes/response/")) {  // trả lời yêu cầu lúc kết nối
    applyThresholds(doc["shared"]);
  } else if (t.startsWith("v1/devices/me/rpc/request/")) {
    String method = doc["method"] | "";
    JsonDocument res;
    if (method == "getStatus") {
      res["status"] = STATUS_NAME[status];
      res["water_level_cm"] = round1(waterCm);
      res["siren_muted"] = sirenMuted;
    } else if (method == "muteSiren") {
      sirenMuted = doc["params"].is<bool>() ? doc["params"].as<bool>() : true;
      res["ok"] = true;
    } else if (method == "testSiren") {
      testSirenUntil = millis() + 3000;  // đèn đỏ + còi 3 giây
      res["ok"] = true;
    } else {
      res["error"] = "unknown method " + method;
    }
    String responseTopic = "v1/devices/me/rpc/response/" + t.substring(t.lastIndexOf('/') + 1);
    publishJson(responseTopic.c_str(), res);
    Serial.printf("RPC %s\n", method.c_str());
  }
}

void connectMqtt() {
  static uint32_t nextTry = 0;
  if (mqtt.connected() || WiFi.status() != WL_CONNECTED || (int32_t)(millis() - nextTry) < 0) return;
  if (!mqtt.connect(DEVICE_ID, TB_TOKEN, nullptr)) {
    Serial.printf("không kết nối được MQTT %s:%d (state=%d), thử lại sau 5 s\n", TB_HOST, TB_PORT, mqtt.state());
    nextTry = millis() + 5000;
    return;
  }
  Serial.printf("đã kết nối ThingsBoard %s:%d\n", TB_HOST, TB_PORT);
  mqtt.subscribe("v1/devices/me/rpc/request/+");
  mqtt.subscribe("v1/devices/me/attributes");
  mqtt.subscribe("v1/devices/me/attributes/response/+");

  JsonDocument info;  // thông tin tĩnh của trạm (client attributes)
  info["device_id"] = DEVICE_ID;
  info["source"] = "wokwi";
  info["station_node"] = STATION_NODE;
  info["district"] = STATION_DISTRICT;
  info["latitude"] = STATION_LAT;
  info["longitude"] = STATION_LON;
  info["mount_height_cm"] = MOUNT_HEIGHT_CM;
  publishJson("v1/devices/me/attributes", info);

  JsonDocument req;  // lấy ngưỡng đang đặt trên ThingsBoard
  req["sharedKeys"] = "alert_cm,warning_cm,critical_cm";
  publishJson("v1/devices/me/attributes/request/1", req);
  reportNow = true;  // gửi số đo ngay, không chờ hết chu kỳ
}

// ---------------- Arduino ----------------

void setup() {
  Serial.begin(115200);
  pinMode(PIN_US_TRIG, OUTPUT);
  pinMode(PIN_US_ECHO, INPUT);
  pinMode(PIN_RAIN_TIP, INPUT_PULLUP);
  pinMode(PIN_FAULT_SENSOR, INPUT_PULLUP);
  pinMode(PIN_LED_GREEN, OUTPUT);
  pinMode(PIN_LED_YELLOW, OUTPUT);
  pinMode(PIN_LED_RED, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  lcd.init();
  lcd.backlight();
  lcd.print("FloodSense HCM");

  WiFi.begin(WIFI_SSID, WIFI_PASS, 6);  // Wokwi-GUEST phát ở kênh 6, chỉ định kênh để vào mạng nhanh hơn
  mqtt.setServer(TB_HOST, TB_PORT);
  mqtt.setCallback(onMessage);
  mqtt.setBufferSize(1024);
  Serial.printf("FloodSense HCM, trạm %s\n", DEVICE_ID);
}

void loop() {
  static uint32_t lastSample = 0;
  pollRainGauge();
  connectMqtt();
  mqtt.loop();
  updateAlarm();

  if (millis() - lastSample >= 1000) {
    lastSample = millis();
    sample();
    bool due = millis() - lastReportMs >= REPORT_SEC[status] * 1000;
    if (mqtt.connected() && (reportNow || status != reportedStatus || due)) {
      sendTelemetry();
      lastReportMs = millis();
      reportedStatus = status;
      reportNow = false;
    }
    updateLcd();
  }
  delay(2);
}

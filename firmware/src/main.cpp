// Firmware trạm quan trắc ngập FloodSense HCM (ESP32, chạy trên phần cứng hoặc Wokwi).
// Đo, lọc, phân loại nằm ở core/ (dùng chung với device-sim). File này lo phần còn lại:
// WiFi + NTP, provisioning, MQTT tới ThingsBoard, RPC, shared attributes, bộ đệm khi mất mạng,
// LCD, watchdog. Đèn, còi, LCD chạy tại chỗ, không phụ thuộc mạng.
#include <Arduino.h>
#include <ArduinoJson.h>
#include <LiquidCrystal_I2C.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_task_wdt.h>
#include <time.h>

#include <algorithm>

#include "config.h"
#include "flood/flood_station.hpp"
#include "hal/esp32_hal.h"

#define LOG(fmt, ...) Serial.printf("[%8.1f] " fmt "\n", millis() / 1000.0, ##__VA_ARGS__)

namespace {

constexpr const char* kFirmware = "floodsense-fw/1.0.0";
constexpr const char* kTelemetryTopic = "v1/devices/me/telemetry";
constexpr const char* kAttributesTopic = "v1/devices/me/attributes";
constexpr const char* kAttrRequestTopic = "v1/devices/me/attributes/request/1";
constexpr const char* kAttrResponsePrefix = "v1/devices/me/attributes/response/";
constexpr const char* kRpcRequestPrefix = "v1/devices/me/rpc/request/";
constexpr const char* kRpcResponsePrefix = "v1/devices/me/rpc/response/";
constexpr const char* kProvisionRequestTopic = "/provision/request";
constexpr const char* kProvisionResponseTopic = "/provision/response";

constexpr uint32_t kSampleMs = 1000;
constexpr uint32_t kProvisionTimeoutMs = 15000;
constexpr uint32_t kMinBackoffMs = 1000;
constexpr uint32_t kMaxBackoffMs = 60000;
constexpr uint32_t kWatchdogSec = 30;
constexpr uint32_t kTestSirenMs = 3000;
constexpr size_t kOfflineCapacity = 300;  // 10 phút ở chu kỳ 2 s (CRITICAL)
constexpr size_t kFlushBatch = 20;        // số gói gửi bù mỗi vòng loop()

flood::StationSettings stationSettings() {
    flood::StationSettings s;
    s.mountHeightCm = MOUNT_HEIGHT_CM;
    return s;
}

ArduinoClock clockSrc;
JsnSr04tSensor distanceSensor(PIN_US_TRIG, PIN_US_ECHO, SOUND_SPEED_M_S);
TippingBucketGauge rainGauge(PIN_RAIN_TIP);
LedBuzzerAlarm alarmOut(PIN_LED_GREEN, PIN_LED_YELLOW, PIN_LED_RED, PIN_BUZZER);
flood::FloodStation station({clockSrc, distanceSensor, rainGauge, alarmOut}, stationSettings());

WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);
LiquidCrystal_I2C lcd(LCD_I2C_ADDR, 16, 2);

// ---- Trạng thái kết nối ----
String accessToken;
uint32_t nextConnectMs = 0;
uint32_t backoffMs = kMinBackoffMs;
bool wifiUp = false;
bool ntpStarted = false;

// ---- Trạng thái trạm ----
bool sirenMuted = false;
bool networkFault = false;  // công tắc giả lập mất mạng
bool sensorFault = false;   // công tắc giả lập hỏng cảm biến
float lastRainRateMmH = 0.0f;
uint32_t rebootAtMs = 0;
bool reportNow = false;  // vừa kết nối (lại): gửi một gói ngay ở lần đo kế tiếp

// ---- Provisioning (trả lời đến qua callback MQTT) ----
bool provisionDone = false;
String provisionToken;
String provisionError;

// ---- Bộ đệm vòng khi mất mạng: gửi bù kèm ts gốc ----
struct BufferedSample {
    uint64_t epochMs;
    flood::Telemetry t;
};
BufferedSample offline[kOfflineCapacity];
size_t offlineHead = 0;  // phần tử cũ nhất
size_t offlineCount = 0;
uint32_t offlineDropped = 0;

float round1(float v) { return roundf(v * 10.0f) / 10.0f; }

bool publishJson(const char* topic, const JsonDocument& doc) {
    char buf[768];
    const size_t n = serializeJson(doc, buf, sizeof buf);
    if (n == 0 || n >= sizeof buf) return false;
    return mqtt.publish(topic, reinterpret_cast<const uint8_t*>(buf), n, false);
}

// ---------------- Kết nối ----------------

// Token cố định suy ra từ DEVICE_ID + secret. Wokwi không giữ flash giữa các lần chạy,
// nên lần khởi động sau trạm vẫn đăng nhập được device đã provision mà không phải tạo lại.
String derivedToken() {
    if (strlen(TB_PROVISION_KEY) == 0) return String(DEVICE_ID);  // giống device-sim khi thiếu key
    uint64_t h = 1469598103934665603ULL;  // FNV-1a 64 bit
    auto mix = [&h](const char* s) {
        for (; *s; ++s) {
            h ^= static_cast<uint8_t>(*s);
            h *= 1099511628211ULL;
        }
    };
    mix(DEVICE_ID);
    mix(":");
    mix(TB_PROVISION_SECRET);
    char buf[24];
    snprintf(buf, sizeof buf, "fw%08lx%08lx", static_cast<unsigned long>(h >> 32),
             static_cast<unsigned long>(h & 0xffffffffUL));
    return String(buf);
}

bool loadAccessToken(String& out) {
    Preferences prefs;
    // Mở đọc-ghi: chế độ chỉ đọc in lỗi "nvs_open failed: NOT_FOUND" ở lần khởi động đầu (chưa có namespace).
    if (!prefs.begin("floodsense", false)) return false;
    out = prefs.isKey("token") ? prefs.getString("token", "") : String();  // getString in lỗi nếu chưa có key
    prefs.end();
    return out.length() > 0;
}

void saveAccessToken(const String& token) {
    Preferences prefs;
    if (!prefs.begin("floodsense", false)) return;
    prefs.putString("token", token);
    prefs.end();
}

// Device provisioning qua MQTT, cùng luồng với device-sim/src/device/tb_device.cpp.
bool provisionDevice(String& out) {
    LOG("provision device %s trên %s:%d", DEVICE_ID, TB_HOST, TB_PORT);
    if (!mqtt.connect(DEVICE_ID "-provision", "provision", nullptr)) {
        LOG("không kết nối được để provision (state=%d)", mqtt.state());
        return false;
    }
    provisionDone = false;
    provisionToken = "";
    provisionError = "";
    mqtt.subscribe(kProvisionResponseTopic);

    JsonDocument req;
    req["deviceName"] = DEVICE_ID;
    req["provisionDeviceKey"] = TB_PROVISION_KEY;
    req["provisionDeviceSecret"] = TB_PROVISION_SECRET;
    req["credentialsType"] = "ACCESS_TOKEN";
    req["token"] = derivedToken();
    publishJson(kProvisionRequestTopic, req);

    const uint32_t started = millis();
    while (!provisionDone && mqtt.connected() && millis() - started < kProvisionTimeoutMs) {
        mqtt.loop();
        alarmOut.update();
        esp_task_wdt_reset();
        delay(10);
    }
    mqtt.disconnect();

    if (provisionToken.length() > 0) {
        out = provisionToken;
        LOG("provision thành công");
        return true;
    }
    LOG("provision thất bại: %s", provisionError.length() ? provisionError.c_str() : "hết thời gian chờ");
    LOG("  nếu device %s đã có trên ThingsBoard với token khác: xoá device đó rồi chạy lại", DEVICE_ID);
    return false;
}

bool connectMqtt(const String& token) {
    if (!mqtt.connect(DEVICE_ID, token.c_str(), nullptr)) return false;
    const bool ok = mqtt.subscribe("v1/devices/me/rpc/request/+", 1) &&
                    mqtt.subscribe(kAttributesTopic, 1) &&
                    mqtt.subscribe("v1/devices/me/attributes/response/+", 1);

    JsonDocument attrs;  // thông tin tĩnh của trạm, giống clientAttributes() của device-sim
    attrs["firmware"] = kFirmware;
    attrs["device_id"] = DEVICE_ID;
    attrs["source"] = "wokwi";
    attrs["device_name"] = STATION_NAME;
    attrs["station_node"] = STATION_NODE;
    attrs["district"] = STATION_DISTRICT;
    attrs["latitude"] = STATION_LAT;
    attrs["longitude"] = STATION_LON;
    attrs["mount_height_cm"] = MOUNT_HEIGHT_CM;
    publishJson(kAttributesTopic, attrs);

    JsonDocument req;  // lấy ngưỡng đang đặt trên ThingsBoard ngay khi kết nối
    req["sharedKeys"] = "alert_cm,warning_cm,critical_cm";
    publishJson(kAttrRequestTopic, req);
    return ok;
}

bool connectWithCredentials() {
    if (accessToken.length() == 0 && !loadAccessToken(accessToken)) accessToken = derivedToken();
    if (connectMqtt(accessToken)) return true;

    const int state = mqtt.state();
    const bool rejected = state == MQTT_CONNECT_BAD_CREDENTIALS || state == MQTT_CONNECT_UNAUTHORIZED;
    if (!rejected) {
        LOG("không kết nối được MQTT %s:%d (state=%d)", TB_HOST, TB_PORT, state);
        return false;
    }
    if (strlen(TB_PROVISION_KEY) == 0) {
        LOG("ThingsBoard từ chối token \"%s\": tạo device %s với access token này,", accessToken.c_str(), DEVICE_ID);
        LOG("  hoặc điền TB_PROVISION_KEY/SECRET trong .env rồi build lại");
        return false;
    }
    String fresh;
    if (!provisionDevice(fresh)) return false;
    accessToken = fresh;
    saveAccessToken(fresh);
    return connectMqtt(accessToken);
}

void maintainConnection() {
    if (networkFault) {
        if (mqtt.connected()) {
            mqtt.disconnect();
            LOG("công tắc giả lập mất mạng: ngắt MQTT, số đo vào bộ đệm");
        }
        return;
    }

    const bool up = WiFi.status() == WL_CONNECTED;
    if (up != wifiUp) {
        wifiUp = up;
        if (up) {
            LOG("WiFi %s, IP %s", WIFI_SSID, WiFi.localIP().toString().c_str());
            if (!ntpStarted) {
                configTime(0, 0, "pool.ntp.org", "time.google.com");  // UTC, ThingsBoard dùng epoch ms
                ntpStarted = true;
            }
            nextConnectMs = millis();
        } else {
            LOG("mất WiFi, đang kết nối lại");
        }
    }
    if (!up || mqtt.connected()) return;
    if (static_cast<int32_t>(millis() - nextConnectMs) < 0) return;

    if (connectWithCredentials()) {
        LOG("đã kết nối ThingsBoard %s:%d", TB_HOST, TB_PORT);
        backoffMs = kMinBackoffMs;
        reportNow = true;  // gửi ngay, không để ThingsBoard và bản đồ chờ tới hết chu kỳ (SAFE: 30 s)
        return;
    }
    LOG("thử lại sau %lu s", static_cast<unsigned long>(backoffMs / 1000));
    nextConnectMs = millis() + backoffMs;
    backoffMs = std::min(backoffMs * 2, kMaxBackoffMs);
}

// ---------------- Dữ liệu ----------------

// epoch = 0: không gắn ts, ThingsBoard dùng giờ server. Gói gửi trực tiếp đi theo cách này vì đồng hồ
// mô phỏng của Wokwi có thể chậm hơn giờ thật. Gói gửi bù thì phải mang ts lúc đo.
bool publishTelemetry(const flood::Telemetry& t, uint64_t epoch) {
    JsonDocument doc;
    JsonObject v;
    if (epoch != 0) {
        doc["ts"] = epoch;
        v = doc["values"].to<JsonObject>();
    } else {
        v = doc.to<JsonObject>();
    }
    // Cùng key với device-sim/src/device/telemetry_json.cpp để backend và rule chain dùng chung.
    v["device_id"] = DEVICE_ID;
    v["source"] = "wokwi";
    v["water_level_cm"] = round1(t.waterLevelCm);
    v["distance_raw_cm"] = round1(t.distanceRawCm);
    v["rainfall_mm"] = round1(t.rainRateMmH);  // cường độ mưa mm/h (giữ tên key cũ)
    v["rain_since_last_mm"] = round1(t.rainfallMm);
    v["sensor_fault"] = t.sensorFault;
    v["status"] = flood::toString(t.status);
    return publishJson(kTelemetryTopic, doc);
}

void bufferOffline(const flood::Telemetry& t, uint64_t epoch) {
    if (epoch == 0) {  // chưa có giờ NTP thì không gắn được ts gốc, gửi bù sẽ sai thời điểm
        if (offlineDropped++ == 0) LOG("chưa có giờ NTP: bỏ số đo không gửi được");
        return;
    }
    if (offlineCount == kOfflineCapacity) {  // đầy: bỏ số đo cũ nhất
        offlineHead = (offlineHead + 1) % kOfflineCapacity;
        --offlineCount;
        ++offlineDropped;
    }
    offline[(offlineHead + offlineCount) % kOfflineCapacity] = {epoch, t};
    ++offlineCount;
}

void flushOfflineBuffer() {
    size_t sent = 0;
    while (offlineCount > 0 && sent < kFlushBatch && mqtt.connected()) {
        const BufferedSample& s = offline[offlineHead];
        if (!publishTelemetry(s.t, s.epochMs)) break;
        offlineHead = (offlineHead + 1) % kOfflineCapacity;
        --offlineCount;
        ++sent;
        mqtt.loop();
    }
    if (sent > 0 && offlineCount == 0) LOG("đã gửi bù xong số đo trong bộ đệm");
}

// ---------------- Điều khiển từ xa ----------------

void applySharedAttributes(JsonVariantConst attrs) {
    auto th = station.settings().thresholds;
    bool changed = false;
    auto take = [&](const char* key, float& field) {
        JsonVariantConst v = attrs[key];
        if (v.is<float>()) {
            field = v.as<float>();
            changed = true;
        }
    };
    take("alert_cm", th.alertCm);
    take("warning_cm", th.warningCm);
    take("critical_cm", th.criticalCm);
    if (!changed) return;
    if (!(th.alertCm > 0 && th.alertCm < th.warningCm && th.warningCm < th.criticalCm)) {
        LOG("bỏ qua ngưỡng không hợp lệ (cần 0 < alert < warning < critical)");
        return;
    }
    station.setThresholds(th);
    LOG("ngưỡng mới: alert %.1f, warning %.1f, critical %.1f cm", th.alertCm, th.warningCm, th.criticalCm);
}

// Cùng tập lệnh với device-sim: getStatus, muteSiren, testSiren, setInterval, reboot.
void handleRpc(const String& requestId, const String& method, JsonVariantConst params) {
    JsonDocument res;
    if (method == "getStatus") {
        const auto t = station.buildTelemetry();
        const auto& s = station.settings();
        res["status"] = flood::toString(t.status);
        res["water_level_cm"] = round1(t.waterLevelCm);
        res["siren_muted"] = sirenMuted;
        res["alert_cm"] = s.thresholds.alertCm;
        res["warning_cm"] = s.thresholds.warningCm;
        res["critical_cm"] = s.thresholds.criticalCm;
        JsonObject iv = res["intervals"].to<JsonObject>();
        iv["safe"] = s.intervals.safeSec;
        iv["alert"] = s.intervals.alertSec;
        iv["warning"] = s.intervals.warningSec;
        iv["critical"] = s.intervals.criticalSec;
        res["buffered"] = offlineCount;
        res["dropped"] = offlineDropped;
        res["uptime_s"] = millis() / 1000;
        res["rssi"] = WiFi.RSSI();
        res["firmware"] = kFirmware;
    } else if (method == "muteSiren") {
        sirenMuted = params.is<bool>() ? params.as<bool>() : true;
        station.setSirenMuted(sirenMuted);
        alarmOut.show(station.status(), !sirenMuted);  // tắt còi ngay, không chờ lần đo kế tiếp
        res["ok"] = true;
        res["siren_muted"] = sirenMuted;
    } else if (method == "testSiren") {
        alarmOut.testSiren(kTestSirenMs);
        res["ok"] = true;
    } else if (method == "setInterval") {
        // params: {"safe": 30, "alert": 10, "warning": 5, "critical": 2}, có thể gửi một phần.
        auto iv = station.settings().intervals;
        bool valid = params.is<JsonObjectConst>();
        auto take = [&](const char* key, uint32_t& field) {
            JsonVariantConst v = params[key];
            if (v.isNull()) return;
            const int sec = v.is<float>() ? v.as<int>() : 0;
            if (sec < 1 || sec > 59) valid = false;  // ThingsBoard coi trạm Inactive sau 60 s im lặng
            else field = static_cast<uint32_t>(sec);
        };
        take("safe", iv.safeSec);
        take("alert", iv.alertSec);
        take("warning", iv.warningSec);
        take("critical", iv.criticalSec);
        if (valid) {
            station.setIntervals(iv);
            res["ok"] = true;
            LOG("chu kỳ gửi mới: %lu/%lu/%lu/%lu s", static_cast<unsigned long>(iv.safeSec),
                static_cast<unsigned long>(iv.alertSec), static_cast<unsigned long>(iv.warningSec),
                static_cast<unsigned long>(iv.criticalSec));
        } else {
            res["error"] = "params phải là {safe, alert, warning, critical}, mỗi giá trị 1-59 s";
        }
    } else if (method == "reboot") {
        rebootAtMs = millis() + 1000;  // trả lời RPC trước rồi mới khởi động lại
        if (rebootAtMs == 0) rebootAtMs = 1;
        res["ok"] = true;
    } else {
        res["error"] = String("unknown method ") + method;
    }
    LOG("RPC %s", method.c_str());
    publishJson((String(kRpcResponsePrefix) + requestId).c_str(), res);
}

void onMqttMessage(char* topic, byte* payload, unsigned int length) {
    // topic và payload nằm trong bộ đệm của PubSubClient, publish sẽ ghi đè lên:
    // chép topic ra String và parse payload ở chế độ copy (con trỏ const).
    const String t(topic);
    JsonDocument doc;
    if (deserializeJson(doc, reinterpret_cast<const char*>(payload), length)) {
        LOG("bỏ gói MQTT không phải JSON trên %s", t.c_str());
        return;
    }
    if (t == kProvisionResponseTopic) {
        if (doc["status"] == "SUCCESS") provisionToken = doc["credentialsValue"] | "";
        else provisionError = doc["errorMsg"] | "bị từ chối";
        provisionDone = true;
    } else if (t.startsWith(kRpcRequestPrefix)) {
        const String requestId = t.substring(strlen(kRpcRequestPrefix));
        const String method = doc["method"] | "";
        handleRpc(requestId, method, doc["params"]);
    } else if (t == kAttributesTopic) {
        applySharedAttributes(doc.as<JsonVariantConst>());  // ThingsBoard đẩy khi đổi shared attribute
    } else if (t.startsWith(kAttrResponsePrefix)) {
        applySharedAttributes(doc["shared"]);  // trả lời yêu cầu lúc mới kết nối
    }
}

// ---------------- Tại chỗ ----------------

const char* shortStatus(flood::FloodStatus s) {
    switch (s) {
        case flood::FloodStatus::Safe: return "SAFE";
        case flood::FloodStatus::Alert: return "ALERT";
        case flood::FloodStatus::Warning: return "WARN";
        case flood::FloodStatus::Critical: return "CRIT";
        case flood::FloodStatus::SensorFault: return "FAULT";
    }
    return "?";
}

void updateLcd(const flood::Telemetry& t) {
    static char shown[2][17] = {"", ""};
    char line[2][17];
    if (t.status == flood::FloodStatus::SensorFault) {
        snprintf(line[0], sizeof line[0], "%-16s", "SENSOR FAULT !");
    } else {
        snprintf(line[0], sizeof line[0], "H=%5.1fcm %-6s", t.waterLevelCm, shortStatus(t.status));
    }
    char net[8];
    if (offlineCount > 0) snprintf(net, sizeof net, "BUF%u", static_cast<unsigned>(std::min<size_t>(offlineCount, 999)));
    else if (mqtt.connected()) snprintf(net, sizeof net, "MQTT");
    else if (networkFault) snprintf(net, sizeof net, "NONET");
    else if (WiFi.status() != WL_CONNECTED) snprintf(net, sizeof net, "NOWIFI");
    else snprintf(net, sizeof net, "NOMQTT");
    const int rain = static_cast<int>(std::min(lastRainRateMmH + 0.5f, 999.0f));
    snprintf(line[1], sizeof line[1], "R=%3dmm/h %-6s", rain, net);

    for (int row = 0; row < 2; ++row) {
        if (strcmp(line[row], shown[row]) == 0) continue;  // chỉ ghi khi đổi, I2C chậm
        lcd.setCursor(0, row);
        lcd.print(line[row]);
        strcpy(shown[row], line[row]);
    }
}

void readFaultSwitches() {
    const bool net = digitalRead(PIN_FAULT_NETWORK) == LOW;
    const bool sensor = digitalRead(PIN_FAULT_SENSOR) == LOW;
    if (net != networkFault) {
        networkFault = net;
        if (!net) {
            LOG("công tắc giả lập: có mạng lại");
            nextConnectMs = millis();
            backoffMs = kMinBackoffMs;
        }
    }
    if (sensor != sensorFault) {
        sensorFault = sensor;
        distanceSensor.setForcedFault(sensor);
        LOG("công tắc giả lập: %s", sensor ? "hỏng cảm biến siêu âm" : "cảm biến hoạt động lại");
    }
}

void sampleAndReport() {
    station.sample();
    if (station.shouldReport() || (reportNow && mqtt.connected())) {
        reportNow = false;
        const auto t = station.buildTelemetry();
        lastRainRateMmH = t.rainRateMmH;
        // Còn số đo chưa gửi bù thì xếp sau chúng để ThingsBoard nhận đúng thứ tự.
        const bool sent = mqtt.connected() && offlineCount == 0 && publishTelemetry(t, 0);
        if (!sent) bufferOffline(t, epochMs());
        station.markReported();
        LOG("%s H=%.1f cm, mưa %.1f mm/h%s", flood::toString(t.status), t.waterLevelCm, t.rainRateMmH,
            sent ? "" : " (vào bộ đệm)");
    }
    updateLcd(station.buildTelemetry());
}

void setupWatchdog() {
#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
    esp_task_wdt_config_t cfg = {};
    cfg.timeout_ms = kWatchdogSec * 1000;
    cfg.trigger_panic = true;
    if (esp_task_wdt_reconfigure(&cfg) != ESP_OK) esp_task_wdt_init(&cfg);
#else
    esp_task_wdt_init(kWatchdogSec, true);  // IDF 4.x: gọi lại khi đã khởi tạo thì chỉ đổi timeout
#endif
    esp_task_wdt_add(nullptr);  // treo loop() quá 30 s thì khởi động lại
}

}  // namespace

void setup() {
    Serial.begin(115200);
    LOG("FloodSense HCM %s, trạm %s", kFirmware, DEVICE_ID);

    pinMode(PIN_FAULT_NETWORK, INPUT_PULLUP);
    pinMode(PIN_FAULT_SENSOR, INPUT_PULLUP);
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    lcd.init();
    lcd.backlight();
    lcd.setCursor(0, 0);
    lcd.print("FloodSense HCM  ");
    lcd.setCursor(0, 1);
    lcd.printf("%-16s", DEVICE_ID);

    distanceSensor.begin();
    rainGauge.begin();
    alarmOut.begin();
    setupWatchdog();
    readFaultSwitches();

    mqtt.setServer(TB_HOST, TB_PORT);
    mqtt.setCallback(onMqttMessage);
    mqtt.setBufferSize(1024);
    mqtt.setSocketTimeout(5);
    mqtt.setKeepAlive(30);

    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(true);
    // Wokwi-GUEST phát ở kênh 6: chỉ định kênh để bỏ bước quét, kết nối nhanh hơn khoảng 4 s.
    const int32_t channel = strcmp(WIFI_SSID, "Wokwi-GUEST") == 0 ? 6 : 0;
    WiFi.begin(WIFI_SSID, WIFI_PASS, channel);  // không chờ: trạm vẫn đo và cảnh báo khi chưa có mạng
}

void loop() {
    static uint32_t lastSampleMs = 0;
    esp_task_wdt_reset();

    readFaultSwitches();
    maintainConnection();
    mqtt.loop();
    alarmOut.update();

    if (millis() - lastSampleMs >= kSampleMs) {
        lastSampleMs = millis();
        sampleAndReport();
    }
    if (mqtt.connected() && offlineCount > 0) flushOfflineBuffer();

    if (rebootAtMs != 0 && static_cast<int32_t>(millis() - rebootAtMs) >= 0) {
        LOG("RPC reboot: khởi động lại");
        mqtt.disconnect();
        delay(100);
        ESP.restart();
    }
    delay(2);
}

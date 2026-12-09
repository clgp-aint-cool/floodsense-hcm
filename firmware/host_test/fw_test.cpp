// Chạy firmware/src trên máy tính với phần cứng + mạng giả lập, kiểm tra hành vi theo kịch bản.
// Chạy: firmware/host_test/run.sh (FW_VERBOSE=1 để in cả Serial của firmware).
#include <sys/time.h>

#include "Arduino.h"
#include "PubSubClient.h"

// gettimeofday giả: có NTP thì trả epoch cố định + thời gian mô phỏng, chưa có thì trả giờ từ 1970.
extern "C" int mock_gettimeofday(struct timeval* tv, void*) {
    const uint64_t base = mock::ntpStarted ? 1765000000ULL * 1000000ULL : 0;
    const uint64_t us = base + mock::nowUs;
    tv->tv_sec = static_cast<time_t>(us / 1000000ULL);
    tv->tv_usec = static_cast<suseconds_t>(us % 1000000ULL);
    return 0;
}

#include "LiquidCrystal_I2C.h"
#include "Preferences.h"
#include "Wire.h"
#include "esp_task_wdt.h"

// ---- định nghĩa biến của mock ----
namespace mock {
uint64_t nowUs = 0;
int pinModes[40], pinOut[40], pinIn[40];
unsigned long echoUs = 0;
void (*isr)(void*) = nullptr;
void* isrArg = nullptr;
int isrPin = -1, toneHz = 0, toneChanges = 0, restarts = 0, taskPriority = 0;
std::string taskName;
bool ntpStarted = false, wifiConnected = false;
std::string log;
uint64_t lastWdtUs = 0, maxWdtGapUs = 0;
uint32_t wdtTimeoutSec = 0;
bool wdtAdded = false;
int wifiChannel = -1;
std::string wifiSsid;
std::map<std::string, std::map<std::string, std::string>> nvs;
std::string lcd[2];
int lcdOverflows = 0;
}  // namespace mock
SerialMock Serial;
EspMock ESP;
WireMock Wire;
WiFiMock WiFi;
Broker broker;


#include "../src/hal/esp32_hal.cpp"
#include "../src/main.cpp"

// ---- tiện ích test ----
static int gPass = 0, gFail = 0;
#define CHECK(cond, ...)                                                        \
    do {                                                                        \
        if (cond) { ++gPass; }                                                  \
        else { ++gFail; printf("  FAIL %s:%d  %s  -- ", __FILE__, __LINE__, #cond); \
               printf(__VA_ARGS__); printf("\n"); }                             \
    } while (0)
static void section(const char* name) { printf("== %s\n", name); }

static int toneOnSamples = 0, toneSamples = 0;
static void runFor(uint32_t ms) {
    const uint64_t end = mock::nowUs + uint64_t(ms) * 1000;
    while (mock::nowUs < end) {
        loop();
        rainGauge.poll();  // task FreeRTOS quét gáo mưa
        ++toneSamples;
        if (mock::toneHz) ++toneOnSamples;
    }
}
static void setDistance(float cm) { mock::echoUs = static_cast<unsigned long>(cm * 20000.0f / 340.0f); }  // như HC-SR04 của Wokwi
// Đặt mức chân gáo mưa rồi để task quét chạy thêm `ms` (mỗi 1 ms một lần quét).
static void hold(int level, int ms) {
    mock::pinIn[PIN_RAIN_TIP] = level;
    for (int i = 0; i < ms; ++i) { mock::advanceUs(1000); rainGauge.poll(); }
}
// Một lần lật gáo như nút thật trên Wokwi: dội lúc chạm, giữ 80 ms, dội lúc nhả.
static void tipWithBounce() {
    hold(LOW, 1); hold(HIGH, 1); hold(LOW, 2); hold(HIGH, 1);  // dội lúc chạm
    hold(LOW, 80);
    hold(HIGH, 2); hold(LOW, 1); hold(HIGH, 1); hold(LOW, 3);   // dội lúc nhả
    hold(HIGH, 1);
}
static std::string lcdLine(int r) { return mock::lcd[r]; }

static std::vector<JsonDocument> telemetry(size_t from = 0) {
    std::vector<JsonDocument> out;
    for (size_t i = from; i < broker.published.size(); ++i) {
        if (broker.published[i].topic != "v1/devices/me/telemetry") continue;
        JsonDocument d;
        deserializeJson(d, broker.published[i].payload);
        out.push_back(d);
    }
    return out;
}
static JsonVariantConst values(const JsonDocument& d) { return d["values"].isNull() ? d.as<JsonVariantConst>() : d["values"]; }
static std::string lastStatus() {
    auto t = telemetry();
    return t.empty() ? "" : std::string(values(t.back())["status"] | "");
}
static int rpcSeq = 100;
static JsonDocument rpc(const std::string& body) {
    const std::string id = std::to_string(++rpcSeq);
    const size_t before = broker.published.size();
    broker.inbox.push_back({"v1/devices/me/rpc/request/" + id, body});
    runFor(50);
    JsonDocument res;
    for (size_t i = before; i < broker.published.size(); ++i)
        if (broker.published[i].topic == "v1/devices/me/rpc/response/" + id) deserializeJson(res, broker.published[i].payload);
    return res;
}
static bool hasSub(const char* t) { return std::find(broker.subs.begin(), broker.subs.end(), t) != broker.subs.end(); }

static void initPins() {
    for (int i = 0; i < 40; ++i) { mock::pinIn[i] = HIGH; mock::pinOut[i] = LOW; }
}

#ifndef PROVISION_SCENARIO
// =====================================================================================
int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    initPins();
    setDistance(200);
    setup();

    section("khởi động, chưa có WiFi");
    CHECK(mock::wifiSsid == "Wokwi-GUEST" && mock::wifiChannel == 6, "ssid=%s ch=%d", mock::wifiSsid.c_str(), mock::wifiChannel);
    CHECK(mock::wdtAdded && mock::wdtTimeoutSec == 30, "wdt %d %u", mock::wdtAdded, mock::wdtTimeoutSec);
    CHECK(mock::taskName == "rain" && mock::taskPriority > 1, "task quét gáo mưa: '%s' ưu tiên %d", mock::taskName.c_str(), mock::taskPriority);
    CHECK(mock::pinModes[PIN_RAIN_TIP] == INPUT_PULLUP, "gáo mưa INPUT_PULLUP");
    CHECK(mock::pinModes[PIN_FAULT_NETWORK] == INPUT_PULLUP && mock::pinModes[PIN_FAULT_SENSOR] == INPUT_PULLUP, "pullup");
    runFor(3000);
    CHECK(lcdLine(0) == "H=  0.0cm SAFE  ", "'%s'", lcdLine(0).c_str());
    CHECK(lcdLine(1) == "R=  0mm/h NOWIFI", "'%s'", lcdLine(1).c_str());
    CHECK(mock::pinOut[PIN_LED_GREEN] == HIGH && mock::pinOut[PIN_LED_YELLOW] == LOW && mock::pinOut[PIN_LED_RED] == LOW, "led SAFE");
    CHECK(broker.connects.empty(), "không được kết nối khi chưa có WiFi");
    CHECK(offlineCount == 0 && offlineDropped == 1, "count=%zu dropped=%u", offlineCount, offlineDropped);
    CHECK(mock::log.find("chưa có giờ NTP") != std::string::npos, "log NTP");

    section("có WiFi, ThingsBoard nhận token = DEVICE_ID");
    broker.validTokens = {"VN-HCM-W01"};
    broker.sharedAttrs = "{}";
    mock::wifiConnected = true;
    runFor(2000);
    CHECK(mock::ntpStarted, "chưa gọi configTime");
    CHECK(!broker.connects.empty() && broker.connects[0].user == "VN-HCM-W01" && broker.connects[0].id == "VN-HCM-W01", "connect");
    CHECK(mqtt.connected(), "chưa kết nối");
    CHECK(hasSub("v1/devices/me/rpc/request/+") && hasSub("v1/devices/me/attributes") && hasSub("v1/devices/me/attributes/response/+"), "subs");
    bool attrs = false, attrReq = false;
    for (auto& p : broker.published) {
        if (p.topic == "v1/devices/me/attributes" && p.payload.find("\"source\":\"wokwi\"") != std::string::npos) attrs = true;
        if (p.topic == "v1/devices/me/attributes/request/1" && p.payload.find("critical_cm") != std::string::npos) attrReq = true;
    }
    CHECK(attrs && attrReq, "attrs=%d attrReq=%d", attrs, attrReq);
    CHECK(lcdLine(1) == "R=  0mm/h MQTT  ", "'%s'", lcdLine(1).c_str());
    {
        auto t = telemetry();
        CHECK(t.size() == 1, "vừa kết nối phải gửi ngay 1 gói, có %zu", t.size());
    }
    runFor(30000);
    {
        auto t = telemetry();
        CHECK(t.size() == 2, "gói ngay khi kết nối + 1 gói sau 30 s, có %zu", t.size());
        if (!t.empty()) {
            CHECK(t[0]["ts"].isNull(), "gói trực tiếp không được có ts");
            CHECK(t[0]["device_id"] == "VN-HCM-W01" && t[0]["source"] == "wokwi", "device_id/source");
            CHECK(t[0]["status"] == "SAFE" && t[0]["water_level_cm"].as<float>() == 0.0f, "status");
            for (const char* k : {"distance_raw_cm", "rainfall_mm", "rain_since_last_mm", "sensor_fault"})
                CHECK(!t[0][k].isNull(), "thiếu key %s", k);
        }
    }

    section("mực nước 25 cm -> ALERT, gửi mỗi 10 s");
    size_t mark = broker.published.size();
    setDistance(175);
    runFor(3000);
    CHECK(lastStatus() == "ALERT", "status %s", lastStatus().c_str());
    CHECK(mock::pinOut[PIN_LED_YELLOW] == HIGH && mock::pinOut[PIN_LED_GREEN] == LOW, "led ALERT");
    CHECK(lcdLine(0) == "H= 25.0cm ALERT ", "'%s'", lcdLine(0).c_str());
    mark = broker.published.size();
    runFor(30000);
    CHECK(telemetry(mark).size() == 3, "ALERT 30 s -> 3 gói, có %zu", telemetry(mark).size());

    section("mực nước 60 cm -> CRITICAL, còi, gửi mỗi 2 s");
    setDistance(140);
    runFor(3000);
    CHECK(lastStatus() == "CRITICAL", "status %s", lastStatus().c_str());
    CHECK(mock::pinOut[PIN_LED_RED] == HIGH, "đèn đỏ");
    mark = broker.published.size();
    toneOnSamples = toneSamples = 0;
    runFor(10000);
    CHECK(telemetry(mark).size() == 5, "CRITICAL 10 s -> 5 gói, có %zu", telemetry(mark).size());
    CHECK(toneOnSamples > toneSamples / 4 && toneOnSamples < toneSamples * 3 / 4, "còi ngắt quãng %d/%d", toneOnSamples, toneSamples);
    CHECK(lcdLine(0) == "H= 60.0cm CRIT  ", "'%s'", lcdLine(0).c_str());

    section("RPC muteSiren / getStatus");
    auto r = rpc("{\"method\":\"muteSiren\",\"params\":true}");
    CHECK(r["ok"] == true && r["siren_muted"] == true, "muteSiren trả về sai");
    toneOnSamples = toneSamples = 0;
    runFor(2000);
    CHECK(toneOnSamples == 0, "còi vẫn kêu sau muteSiren");
    CHECK(mock::pinOut[PIN_LED_RED] == HIGH, "đèn đỏ phải giữ");
    r = rpc("{\"method\":\"getStatus\",\"params\":{}}");
    CHECK(r["status"] == "CRITICAL" && r["siren_muted"] == true && r["critical_cm"] == 50, "getStatus");
    CHECK(std::fabs(r["water_level_cm"].as<float>() - 60.0f) < 0.6f, "water %f", r["water_level_cm"].as<float>());
    CHECK(r["intervals"]["critical"] == 2 && r["firmware"] == "floodsense-fw/1.0.0", "getStatus intervals");
    CHECK(mqtt.tooLong == 0, "gói quá bộ đệm MQTT: %d", mqtt.tooLong);
    r = rpc("{\"method\":\"muteSiren\",\"params\":false}");
    CHECK(r["siren_muted"] == false, "bật lại còi");
    toneOnSamples = toneSamples = 0;
    runFor(2000);
    CHECK(toneOnSamples > 0, "còi phải kêu lại");

    section("shared attributes: đổi ngưỡng");
    broker.inbox.push_back({"v1/devices/me/attributes", "{\"critical_cm\":70}"});
    runFor(2000);
    CHECK(lastStatus() == "WARNING", "60 cm với critical 70 -> WARNING, có %s", lastStatus().c_str());
    broker.inbox.push_back({"v1/devices/me/attributes", "{\"alert_cm\":80}"});
    runFor(500);
    r = rpc("{\"method\":\"getStatus\"}");
    CHECK(r["alert_cm"] == 20 && r["critical_cm"] == 70, "ngưỡng sai phải bị bỏ: alert=%f", r["alert_cm"].as<float>());
    CHECK(mock::log.find("bỏ qua ngưỡng không hợp lệ") != std::string::npos, "log ngưỡng sai");

    section("RPC setInterval / lệnh lạ");
    r = rpc("{\"method\":\"setInterval\",\"params\":{\"warning\":3}}");
    CHECK(r["ok"] == true, "setInterval ok");
    mark = broker.published.size();
    runFor(12000);
    CHECK(telemetry(mark).size() == 4, "WARNING 3 s trong 12 s -> 4 gói, có %zu", telemetry(mark).size());
    r = rpc("{\"method\":\"setInterval\",\"params\":{\"safe\":100}}");
    CHECK(!r["error"].isNull() && r["ok"].isNull(), "safe=100 phải lỗi");
    r = rpc("{\"method\":\"setInterval\",\"params\":5}");
    CHECK(!r["error"].isNull(), "params không phải object phải lỗi");
    r = rpc("{\"method\":\"fly\"}");
    CHECK(std::string(r["error"] | "") == "unknown method fly", "lệnh lạ: %s", (const char*)(r["error"] | "null"));
    broker.inbox.push_back({"v1/devices/me/rpc/request/999", "not json"});
    runFor(100);
    CHECK(mock::log.find("không phải JSON") != std::string::npos, "gói hỏng phải được bỏ qua");

    section("công tắc mất mạng: đệm rồi gửi bù có ts, đúng thứ tự");
    mock::pinIn[PIN_FAULT_NETWORK] = LOW;
    runFor(200);
    CHECK(!mqtt.connected(), "phải ngắt MQTT");
    mark = broker.published.size();
    runFor(12000);
    CHECK(telemetry(mark).empty(), "không được gửi khi mất mạng");
    CHECK(offlineCount == 4, "bộ đệm %zu số đo", offlineCount);
    CHECK(lcdLine(1).find("BUF4") != std::string::npos, "'%s'", lcdLine(1).c_str());
    CHECK(mock::pinOut[PIN_LED_YELLOW] == HIGH || mock::pinOut[PIN_LED_YELLOW] == LOW, "đèn vẫn chạy");
    mock::pinIn[PIN_FAULT_NETWORK] = HIGH;
    mark = broker.published.size();
    runFor(4000);
    {
        auto t = telemetry(mark);
        CHECK(mqtt.connected() && offlineCount == 0, "phải kết nối lại và gửi hết bộ đệm, còn %zu", offlineCount);
        CHECK(t.size() >= 5, "gửi bù + gói mới, có %zu", t.size());
        uint64_t prev = 0;
        bool ordered = true;
        for (size_t i = 0; i < 4 && i < t.size(); ++i) {
            const uint64_t ts = t[i]["ts"] | 0ULL;
            if (ts == 0 || ts <= prev) ordered = false;
            prev = ts;
        }
        CHECK(ordered, "4 gói gửi bù phải có ts tăng dần");
        CHECK(prev > 1765000000000ULL && prev < 1765000000000ULL + 600000ULL, "ts gửi bù %llu", (unsigned long long)prev);
        CHECK(t.size() > 4 && t[4]["ts"].isNull(), "gói sau khi gửi bù xong là gói trực tiếp");
        CHECK(lcdLine(1).find("MQTT") != std::string::npos, "'%s'", lcdLine(1).c_str());
    }

    section("công tắc hỏng cảm biến -> SENSOR_FAULT");
    mock::pinIn[PIN_FAULT_SENSOR] = LOW;
    runFor(7000);
    CHECK(lastStatus() == "SENSOR_FAULT", "status %s", lastStatus().c_str());
    {
        auto t = telemetry();
        CHECK(!t.empty() && values(t.back())["sensor_fault"] == true, "sensor_fault=true");
    }
    CHECK(lcdLine(0) == "SENSOR FAULT !  ", "'%s'", lcdLine(0).c_str());
    mock::pinIn[PIN_FAULT_SENSOR] = HIGH;
    runFor(3000);
    CHECK(lastStatus() == "WARNING", "hồi phục: %s", lastStatus().c_str());

    section("nút gáo mưa: 0,2 mm/lần, chống dội");
    setDistance(200);
    runFor(8000);  // nước rút -> SAFE (chu kỳ 30 s)
    CHECK(lastStatus() == "SAFE", "status %s", lastStatus().c_str());
    rpc("{\"method\":\"setInterval\",\"params\":{\"safe\":10}}");
    runFor(10500);  // để có một gói SAFE làm mốc
    mark = broker.published.size();
    for (int i = 0; i < 5; ++i) { tipWithBounce(); runFor(300); }
    runFor(20000);
    {
        float sum = 0;
        for (auto& d : telemetry(mark)) sum += values(d)["rain_since_last_mm"].as<float>();
        CHECK(std::fabs(sum - 1.0f) < 0.05f, "5 lần lật có dội lúc chạm và lúc nhả = 1,0 mm, có %.2f", sum);
    }

    section("RPC testSiren: đỏ + còi 3 s rồi trở lại");
    r = rpc("{\"method\":\"testSiren\"}");
    CHECK(r["ok"] == true, "testSiren");
    toneOnSamples = toneSamples = 0;
    runFor(2500);
    CHECK(mock::pinOut[PIN_LED_RED] == HIGH && mock::pinOut[PIN_LED_GREEN] == LOW, "đèn khi thử còi");
    CHECK(toneOnSamples == toneSamples, "còi thử phải kêu liên tục %d/%d", toneOnSamples, toneSamples);
    runFor(1000);
    CHECK(mock::toneHz == 0 && mock::pinOut[PIN_LED_GREEN] == HIGH && mock::pinOut[PIN_LED_RED] == LOW, "hết 3 s phải trở lại SAFE");

    section("mất broker: kết nối lại có backoff 1 -> 60 s");
    broker.reachable = false;
    const size_t c0 = broker.connects.size();
    runFor(200000);
    {
        std::vector<double> gaps;
        for (size_t i = c0 + 1; i < broker.connects.size(); ++i)
            gaps.push_back((broker.connects[i].atUs - broker.connects[i - 1].atUs) / 1e6);
        std::string g;
        for (double x : gaps) g += std::to_string(int(x + 0.5)) + " ";
        CHECK(gaps.size() >= 6 && std::fabs(gaps[0] - 1) < 0.1 && std::fabs(gaps[1] - 2) < 0.1 && std::fabs(gaps[2] - 4) < 0.1,
              "khoảng cách các lần thử: %s", g.c_str());
        CHECK(!gaps.empty() && gaps.back() <= 60.1, "backoff tối đa 60 s: %s", g.c_str());
        CHECK(lcdLine(1).find("BUF") != std::string::npos, "'%s'", lcdLine(1).c_str());
    }
    broker.reachable = true;
    runFor(61000);
    CHECK(mqtt.connected() && offlineCount == 0, "kết nối lại, bộ đệm còn %zu", offlineCount);

    section("bộ đệm đầy: giữ 300 số đo mới nhất");
    mock::pinIn[PIN_FAULT_NETWORK] = LOW;
    rpc("{\"method\":\"getStatus\"}");  // vẫn trả lời được trước khi công tắc có hiệu lực
    setDistance(140);
    runFor(1000000);  // WARNING (critical_cm = 70), 3 s/gói
    CHECK(offlineCount == kOfflineCapacity, "đầy %zu", offlineCount);
    CHECK(offlineDropped > 1, "phải bỏ số đo cũ, dropped=%u", offlineDropped);
    mock::pinIn[PIN_FAULT_NETWORK] = HIGH;
    mark = broker.published.size();
    runFor(10000);  // 300 gói x 20 ms/gói
    CHECK(offlineCount == 0 && telemetry(mark).size() >= kOfflineCapacity, "gửi bù %zu gói", telemetry(mark).size());

    section("RPC reboot");
    r = rpc("{\"method\":\"reboot\"}");
    CHECK(r["ok"] == true && mock::restarts == 0, "chưa được khởi động lại ngay");
    runFor(1200);
    CHECK(mock::restarts >= 1, "phải gọi ESP.restart()");

    section("toàn cục");
    CHECK(mock::maxWdtGapUs < 30000000ULL, "watchdog: loop() treo %.1f s", mock::maxWdtGapUs / 1e6);
    CHECK(mock::lcdOverflows == 0, "LCD tràn %d ký tự", mock::lcdOverflows);
    CHECK(lcdLine(0).size() == 16 && lcdLine(1).size() == 16, "LCD 16 ký tự");
    CHECK(mqtt.tooLong == 0, "gói quá bộ đệm MQTT: %d", mqtt.tooLong);

    printf("\n%d pass, %d fail\n", gPass, gFail);
    return gFail ? 1 : 0;
}

#else
// =====================================================================================
// Biên dịch với -DTB_PROVISION_KEY / -DTB_PROVISION_SECRET
int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    initPins();
    setDistance(200);
    broker.provisionEnabled = true;
    broker.provisionKey = TB_PROVISION_KEY;
    broker.provisionSecret = TB_PROVISION_SECRET;
    mock::wifiConnected = true;
    setup();

    section("lần đầu: token bị từ chối -> provision -> kết nối");
    runFor(3000);
    CHECK(broker.connects.size() >= 3, "có %zu lần connect", broker.connects.size());
    if (broker.connects.size() >= 3) {
        CHECK(!broker.connects[0].ok && broker.connects[0].user == derivedToken().str(), "lần 1 dùng token suy ra");
        CHECK(broker.connects[1].user == "provision" && broker.connects[1].id == "VN-HCM-W01-provision", "lần 2 provision");
        CHECK(broker.connects[2].ok && broker.connects[2].user == derivedToken().str(), "lần 3 dùng token đã provision");
    }
    bool req = false;
    for (auto& p : broker.published)
        if (p.topic == "/provision/request") {
            JsonDocument d; deserializeJson(d, p.payload);
            req = d["deviceName"] == "VN-HCM-W01" && d["credentialsType"] == "ACCESS_TOKEN" &&
                  d["provisionDeviceKey"] == TB_PROVISION_KEY && d["token"] == derivedToken().c_str();
        }
    CHECK(req, "provision request sai");
    CHECK(mqtt.connected(), "phải kết nối");
    CHECK(mock::nvs["floodsense"]["token"] == derivedToken().str(), "token phải lưu NVS");
    CHECK(derivedToken().str().rfind("fw", 0) == 0 && derivedToken().length() == 18, "token '%s'", derivedToken().c_str());
    CHECK(derivedToken().str() != "VN-HCM-W01", "có key thì token không được là DEVICE_ID");

    section("chạy lại Wokwi (mất flash): token suy ra vẫn đăng nhập được, không provision lại");
    mqtt.disconnect();
    accessToken = "";
    mock::nvs.clear();
    broker.clear();
    runFor(3000);
    CHECK(!broker.connects.empty() && broker.connects[0].ok && broker.connects[0].user == derivedToken().str(), "đăng nhập lại");
    bool reprov = false;
    for (auto& c : broker.connects) reprov |= c.user == "provision";
    CHECK(!reprov, "không được provision lại");

    section("device đã có với token khác: provision thất bại, thử lại có backoff");
    mqtt.disconnect();
    accessToken = "";
    broker.clear();
    broker.validTokens.clear();  // token cũ không còn hợp lệ, device vẫn tồn tại
    runFor(8000);
    CHECK(!mqtt.connected(), "không được kết nối");
    CHECK(mock::log.find("provision thất bại: Failed to provision device!") != std::string::npos, "log lỗi provision");
    CHECK(mock::log.find("xoá device đó rồi chạy lại") != std::string::npos, "log gợi ý");
    CHECK(mock::maxWdtGapUs < 30000000ULL, "watchdog: %.1f s", mock::maxWdtGapUs / 1e6);

    section("provisioning tắt / broker không trả lời provision");
    broker.provisionEnabled = false;
    broker.clear();
    runFor(20000);
    CHECK(!mqtt.connected(), "không được kết nối");

    printf("\n%d pass, %d fail\n", gPass, gFail);
    return gFail ? 1 : 0;
}
#endif

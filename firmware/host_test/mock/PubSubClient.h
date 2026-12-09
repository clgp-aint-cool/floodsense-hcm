// Mock PubSubClient + broker ThingsBoard. Giữ đúng chi tiết dễ gây lỗi của thư viện thật:
// topic/payload trong callback trỏ vào bộ đệm chung, publish() ghi đè bộ đệm đó.
#pragma once
#include <ArduinoJson.h>

#include <deque>
#include <functional>
#include <set>
#include <utility>

#include "Arduino.h"
#include "WiFi.h"

#define MQTT_CONNECT_FAILED -2
#define MQTT_CONNECTED 0
#define MQTT_CONNECT_BAD_CREDENTIALS 4
#define MQTT_CONNECT_UNAUTHORIZED 5
#define MQTT_MAX_HEADER_SIZE 5

struct Published { std::string user, topic, payload; uint64_t atUs; };
struct ConnectAttempt { std::string id, user; uint64_t atUs; bool ok; };

struct Broker {
    bool reachable = true;
    std::set<std::string> validTokens;
    bool provisionEnabled = false;
    std::string provisionKey, provisionSecret;
    std::set<std::string> devices;  // tên device đã có trên ThingsBoard
    std::string sharedAttrs = "{}";
    std::vector<Published> published;
    std::vector<ConnectAttempt> connects;
    std::vector<std::string> subs;
    std::deque<std::pair<std::string, std::string>> inbox;
    void clear() { published.clear(); connects.clear(); subs.clear(); inbox.clear(); }
};
extern Broker broker;

class PubSubClient {
public:
    using Callback = void (*)(char*, uint8_t*, unsigned int);
    explicit PubSubClient(WiFiClient&) { buf_.assign(256, 0); }
    PubSubClient& setServer(const char* h, uint16_t p) { host = h; port = p; return *this; }
    PubSubClient& setCallback(Callback cb) { cb_ = cb; return *this; }
    bool setBufferSize(uint16_t n) { buf_.assign(n, 0); return true; }
    PubSubClient& setSocketTimeout(uint16_t) { return *this; }
    PubSubClient& setKeepAlive(uint16_t) { return *this; }

    bool connect(const char* id, const char* user, const char*) {
        const std::string u = user ? user : "";
        bool ok = false;
        if (!mock::wifiConnected || !broker.reachable) state_ = MQTT_CONNECT_FAILED;
        else if (u == "provision") { ok = broker.provisionEnabled; state_ = ok ? 0 : MQTT_CONNECT_UNAUTHORIZED; }
        else { ok = broker.validTokens.count(u) > 0; state_ = ok ? 0 : MQTT_CONNECT_UNAUTHORIZED; }
        broker.connects.push_back({id, u, mock::nowUs, ok});
        connected_ = ok;
        user_ = u;
        return ok;
    }
    bool connected() { return connected_ && mock::wifiConnected && broker.reachable; }
    void disconnect() { connected_ = false; }
    int state() { return state_; }

    bool subscribe(const char* t, uint8_t = 0) {
        if (!connected()) return false;
        broker.subs.push_back(t);
        return true;
    }
    bool publish(const char* topic, const uint8_t* payload, unsigned int len, bool) {
        if (!connected()) return false;
        if (buf_.size() < MQTT_MAX_HEADER_SIZE + 2 + strlen(topic) + len) { ++tooLong; return false; }
        // ghi vào bộ đệm chung như thư viện thật
        size_t at = MQTT_MAX_HEADER_SIZE;
        memcpy(&buf_[at], topic, strlen(topic)); at += strlen(topic);
        memcpy(&buf_[at], payload, len);
        const std::string body(reinterpret_cast<const char*>(payload), len);
        broker.published.push_back({user_, topic, body, mock::nowUs});
        mock::advanceUs(20000);  // ghi socket qua mạng tốn thời gian như thật (Wokwi qua tunnel: vài chục ms)
        onPublish(topic, body);
        return true;
    }
    bool loop() {
        if (!connected()) return false;
        while (!broker.inbox.empty() && connected()) {
            auto [t, p] = broker.inbox.front();
            broker.inbox.pop_front();
            // topic (kết thúc '\0') rồi payload, nằm trong buf_ như thư viện thật
            memcpy(&buf_[0], t.c_str(), t.size() + 1);
            memcpy(&buf_[t.size() + 1], p.data(), p.size());
            if (cb_) cb_(reinterpret_cast<char*>(&buf_[0]), &buf_[t.size() + 1], p.size());
        }
        return true;
    }

    std::string host;
    uint16_t port = 0;
    int tooLong = 0;

private:
    void onPublish(const std::string& topic, const std::string& body) {
        if (topic == "/provision/request") {
            JsonDocument req;
            deserializeJson(req, body);
            const std::string name = req["deviceName"] | "";
            const bool keyOk = req["provisionDeviceKey"] == broker.provisionKey.c_str() &&
                               req["provisionDeviceSecret"] == broker.provisionSecret.c_str();
            if (keyOk && !broker.devices.count(name) && req["credentialsType"] == "ACCESS_TOKEN") {
                const std::string token = req["token"] | "";
                broker.devices.insert(name);
                broker.validTokens.insert(token);
                broker.inbox.push_back({"/provision/response",
                    std::string("{\"credentialsType\":\"ACCESS_TOKEN\",\"credentialsValue\":\"") + token + "\",\"status\":\"SUCCESS\"}"});
            } else {
                broker.inbox.push_back({"/provision/response", "{\"errorMsg\":\"Failed to provision device!\",\"status\":\"FAILURE\"}"});
            }
        } else if (topic.rfind("v1/devices/me/attributes/request/", 0) == 0) {
            const std::string id = topic.substr(strlen("v1/devices/me/attributes/request/"));
            broker.inbox.push_back({"v1/devices/me/attributes/response/" + id, "{\"shared\":" + broker.sharedAttrs + "}"});
        }
    }
    Callback cb_ = nullptr;
    std::vector<uint8_t> buf_;
    bool connected_ = false;
    int state_ = MQTT_CONNECT_FAILED;
    std::string user_;
};

#pragma once
#include "Arduino.h"
#define WL_CONNECTED 3
#define WIFI_STA 1
namespace mock { extern int wifiChannel; extern std::string wifiSsid; }
struct IPAddress { String toString() const { return String("10.13.37.2"); } };
struct WiFiMock {
    void mode(int) {}
    void setAutoReconnect(bool) {}
    void begin(const char* ssid, const char*, int32_t ch) { mock::wifiSsid = ssid; mock::wifiChannel = ch; }
    int status() { return mock::wifiConnected ? WL_CONNECTED : 6; }
    IPAddress localIP() { return {}; }
    int RSSI() { return -42; }
};
extern WiFiMock WiFi;
class WiFiClient {};

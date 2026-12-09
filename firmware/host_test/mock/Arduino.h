// Mock Arduino-ESP32 tối thiểu để chạy firmware trên máy tính.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

typedef uint8_t byte;
typedef bool boolean;
#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#define FALLING 2
#define CHANGE 3
#define IRAM_ATTR
struct portMUX_TYPE { int owner; };
#define portMUX_INITIALIZER_UNLOCKED {0}
#define portENTER_CRITICAL(m) (void)(m)
#define portEXIT_CRITICAL(m) (void)(m)
#define portENTER_CRITICAL_ISR(m) (void)(m)
#define portEXIT_CRITICAL_ISR(m) (void)(m)

namespace mock {
extern uint64_t nowUs;
extern int pinModes[40];
extern int pinOut[40];
extern int pinIn[40];
extern unsigned long echoUs;  // 0 = không có xung ECHO
extern void (*isr)(void*);
extern void* isrArg;
extern int isrPin;
extern int toneHz;
extern int toneChanges;
extern int restarts;
extern bool ntpStarted;
extern bool wifiConnected;
extern std::string log;
inline void advanceUs(uint64_t us) { nowUs += us; }
}  // namespace mock

inline uint32_t millis() { return static_cast<uint32_t>(mock::nowUs / 1000); }
inline void delay(uint32_t ms) { mock::advanceUs(uint64_t(ms) * 1000); }
inline void delayMicroseconds(uint32_t us) { mock::advanceUs(us); }
inline void pinMode(uint8_t p, int m) { mock::pinModes[p] = m; }
inline void digitalWrite(uint8_t p, int v) { mock::pinOut[p] = v; }
inline int digitalRead(uint8_t p) { return mock::pinIn[p]; }
inline unsigned long pulseIn(uint8_t, int, unsigned long timeout) {
    if (mock::echoUs == 0 || mock::echoUs > timeout) { mock::advanceUs(timeout); return 0; }
    mock::advanceUs(mock::echoUs);
    return mock::echoUs;
}
inline int digitalPinToInterrupt(int p) { return p; }
inline void attachInterruptArg(int pin, void (*fn)(void*), void* arg, int) { mock::isr = fn; mock::isrArg = arg; mock::isrPin = pin; }
inline void tone(uint8_t, unsigned hz, unsigned long = 0) { if (mock::toneHz != int(hz)) ++mock::toneChanges; mock::toneHz = hz; }
inline void noTone(uint8_t) { if (mock::toneHz != 0) ++mock::toneChanges; mock::toneHz = 0; }
// FreeRTOS: chỉ ghi nhận task được tạo; test gọi poll() trực tiếp.
#define ARDUINO_RUNNING_CORE 1
#define pdMS_TO_TICKS(ms) (ms)
namespace mock { extern std::string taskName; extern int taskPriority; }
inline int xTaskCreatePinnedToCore(void (*)(void*), const char* name, uint32_t, void*, unsigned prio, void*, int) {
    mock::taskName = name; mock::taskPriority = int(prio); return 1;
}
inline void vTaskDelay(uint32_t) {}
inline void configTime(long, int, const char*, const char* = nullptr, const char* = nullptr) { mock::ntpStarted = true; }

class String {
public:
    String() = default;
    String(const char* s) : s_(s ? s : "") {}
    String(const std::string& s) : s_(s) {}
    const char* c_str() const { return s_.c_str(); }
    size_t length() const { return s_.size(); }
    bool startsWith(const char* p) const { return s_.rfind(p, 0) == 0; }
    String substring(size_t from) const { return from >= s_.size() ? String() : String(s_.substr(from)); }
    bool operator==(const char* o) const { return s_ == o; }
    bool operator==(const String& o) const { return s_ == o.s_; }
    friend String operator+(const String& a, const String& b) { return String(a.s_ + b.s_); }
    friend String operator+(const String& a, const char* b) { return String(a.s_ + b); }
    const std::string& str() const { return s_; }
private:
    std::string s_;
};

struct SerialMock {
    void begin(unsigned long) {}
    int printf(const char* fmt, ...) __attribute__((format(printf, 2, 3))) {
        char buf[512];
        va_list ap; va_start(ap, fmt); int n = vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
        mock::log += buf;
        if (getenv("FW_VERBOSE")) fputs(buf, stdout);
        return n;
    }
};
extern SerialMock Serial;

struct EspMock { void restart() { ++mock::restarts; } };
extern EspMock ESP;

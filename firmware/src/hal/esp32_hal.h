#pragma once
// Cài đặt HAL của core/ bằng driver thật trên ESP32 (chạy được cả trên Wokwi).
#include <Arduino.h>

#include "flood/interfaces.hpp"

// Đồng hồ cho FloodStation: thời gian từ lúc khởi động, đơn điệu, không nhảy khi NTP chỉnh giờ,
// nên chu kỳ gửi không bị lệch. Giờ chuẩn (epoch) để gắn `ts` lấy riêng bằng epochMs().
class ArduinoClock : public flood::IClock {
public:
    uint64_t nowMs() const override;
};

// Epoch ms theo NTP, 0 nếu chưa đồng bộ được giờ.
uint64_t epochMs();

// JSN-SR04T (trên Wokwi dùng HC-SR04, cùng giao thức TRIG/ECHO).
class JsnSr04tSensor : public flood::IDistanceSensor {
public:
    JsnSr04tSensor(uint8_t trig, uint8_t echo, float soundSpeedMps);
    void begin();
    std::optional<float> readDistanceCm() override;  // nullopt khi mất xung ECHO
    void setForcedFault(bool fault) { forcedFault_ = fault; }  // công tắc giả lập lỗi trên Wokwi

private:
    uint8_t trig_, echo_;
    float usPerCm_;  // thời gian ECHO cho 1 cm khoảng cách
    bool forcedFault_ = false;
};

// Gáo lật: mỗi lần lật kéo chân xuống GND (trên Wokwi là nút nhấn, phím tắt "r").
// Một task FreeRTOS đọc chân mỗi 5 ms và lọc dội; takeTipCount() lấy số lần lật đã đếm.
class TippingBucketGauge : public flood::IRainGauge {
public:
    explicit TippingBucketGauge(uint8_t pin);
    void begin();
    uint32_t takeTipCount() override;
    float mmPerTip() const override { return 0.2f; }
    void poll();  // gọi định kỳ (task 5 ms); public cho test trên máy
    static void pollTask(void* self);

private:
    uint8_t pin_;
    volatile uint32_t tips_ = 0;
    bool rawLow_ = false, stableLow_ = false;
    uint32_t rawSinceMs_ = 0;
    portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};

// Đèn 3 màu + còi. show() đặt trạng thái; update() gọi liên tục trong loop() để nháy đèn, nhịp còi.
class LedBuzzerAlarm : public flood::IAlarmOutput {
public:
    LedBuzzerAlarm(uint8_t green, uint8_t yellow, uint8_t red, uint8_t buzzer);
    void begin();
    void show(flood::FloodStatus status, bool sirenEnabled) override;
    void update();
    void testSiren(uint32_t durationMs);  // RPC testSiren: đèn đỏ + còi trong durationMs

private:
    uint8_t green_, yellow_, red_, buzzer_;
    flood::FloodStatus status_ = flood::FloodStatus::Safe;
    bool sirenEnabled_ = true;
    uint32_t testUntilMs_ = 0;
    bool toneOn_ = false;
};

#include "esp32_hal.h"

#include <esp_timer.h>
#include <sys/time.h>

namespace {
constexpr uint32_t kEchoTimeoutUs = 30000;  // ~5 m, quá thì coi như mất xung ECHO
constexpr uint32_t kRainPollMs = 5;         // task đọc chân gáo mưa mỗi 5 ms
constexpr uint32_t kRainStableMs = 15;      // chân phải giữ nguyên 15 ms mới tính là đổi trạng thái (lọc dội)
constexpr uint32_t kBlinkMs = 500;          // nháy đèn vàng khi WARNING, SENSOR_FAULT
constexpr uint32_t kSirenBeatMs = 250;      // nhịp còi khi CRITICAL
constexpr unsigned kSirenHz = 2000;
}  // namespace

// ---------------- Đồng hồ ----------------

// esp_timer 64 bit (µs từ lúc khởi động) thay cho millis() 32 bit vốn tràn sau ~49 ngày,
// làm phép trừ trong FloodStation::shouldReport() sai một lần.
uint64_t ArduinoClock::nowMs() const { return static_cast<uint64_t>(esp_timer_get_time()) / 1000ULL; }

uint64_t epochMs() {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    if (tv.tv_sec < 1700000000) return 0;  // chưa có giờ NTP (ESP32 khởi động từ 1970)
    return static_cast<uint64_t>(tv.tv_sec) * 1000ULL + tv.tv_usec / 1000;
}

// ---------------- Cảm biến siêu âm ----------------

// Âm thanh đi rồi về: 1 cm khoảng cách = 2 cm đường đi = 2e4 / v(m/s) µs (340 m/s -> 58,8 µs/cm).
JsnSr04tSensor::JsnSr04tSensor(uint8_t trig, uint8_t echo, float soundSpeedMps)
    : trig_(trig), echo_(echo), usPerCm_(20000.0f / soundSpeedMps) {}

void JsnSr04tSensor::begin() {
    pinMode(trig_, OUTPUT);
    digitalWrite(trig_, LOW);
    pinMode(echo_, INPUT);
}

std::optional<float> JsnSr04tSensor::readDistanceCm() {
    if (forcedFault_) return std::nullopt;
    digitalWrite(trig_, LOW);
    delayMicroseconds(2);
    digitalWrite(trig_, HIGH);  // xung kích 10 µs
    delayMicroseconds(10);
    digitalWrite(trig_, LOW);
    const unsigned long us = pulseIn(echo_, HIGH, kEchoTimeoutUs);
    if (us == 0) return std::nullopt;
    return static_cast<float>(us) / usPerCm_;
}

// ---------------- Gáo lật ----------------

TippingBucketGauge::TippingBucketGauge(uint8_t pin) : pin_(pin) {}

void TippingBucketGauge::begin() {
    pinMode(pin_, INPUT_PULLUP);
    rawLow_ = stableLow_ = digitalRead(pin_) == LOW;
    rawSinceMs_ = millis();
    // Ưu tiên 2 > loop() (1): vẫn đọc đều khi loop() đang chờ mạng hay pulseIn().
    xTaskCreatePinnedToCore(&TippingBucketGauge::pollTask, "rain", 2048, this, 2, nullptr, ARDUINO_RUNNING_CORE);
}

void TippingBucketGauge::pollTask(void* self) {
    for (;;) {
        static_cast<TippingBucketGauge*>(self)->poll();
        vTaskDelay(pdMS_TO_TICKS(kRainPollMs));
    }
}

// Đọc chân định kỳ thay cho ngắt: ngắt + digitalRead() trong lúc tiếp điểm còn dội đọc được mức đã
// đổi lại, nên trên Wokwi lúc bỏ sót lần lật, lúc đếm thêm lần nhả (5 lần bấm ra 0,6 / 1,0 / 1,4 mm).
// Ở đây chỉ đếm khi chân chuyển sang LOW và giữ ổn định >= kRainStableMs.
void TippingBucketGauge::poll() {
    const uint32_t now = millis();
    const bool low = digitalRead(pin_) == LOW;
    if (low != rawLow_) {
        rawLow_ = low;
        rawSinceMs_ = now;
    } else if (low != stableLow_ && now - rawSinceMs_ >= kRainStableMs) {
        stableLow_ = low;
        if (low) {
            portENTER_CRITICAL(&mux_);
            tips_ = tips_ + 1;
            portEXIT_CRITICAL(&mux_);
        }
    }
}

uint32_t TippingBucketGauge::takeTipCount() {
    portENTER_CRITICAL(&mux_);
    const uint32_t n = tips_;
    tips_ = 0;
    portEXIT_CRITICAL(&mux_);
    return n;
}

// ---------------- Đèn + còi ----------------

LedBuzzerAlarm::LedBuzzerAlarm(uint8_t green, uint8_t yellow, uint8_t red, uint8_t buzzer)
    : green_(green), yellow_(yellow), red_(red), buzzer_(buzzer) {}

void LedBuzzerAlarm::begin() {
    for (uint8_t pin : {green_, yellow_, red_, buzzer_}) {
        pinMode(pin, OUTPUT);
        digitalWrite(pin, LOW);
    }
}

void LedBuzzerAlarm::show(flood::FloodStatus status, bool sirenEnabled) {
    status_ = status;
    sirenEnabled_ = sirenEnabled;
}

void LedBuzzerAlarm::testSiren(uint32_t durationMs) {
    testUntilMs_ = millis() + durationMs;
    if (testUntilMs_ == 0) testUntilMs_ = 1;  // 0 = không thử còi
}

void LedBuzzerAlarm::update() {
    using flood::FloodStatus;
    const uint32_t now = millis();
    if (testUntilMs_ != 0 && static_cast<int32_t>(testUntilMs_ - now) <= 0) testUntilMs_ = 0;
    const bool testing = testUntilMs_ != 0;
    const bool blinkOn = (now / kBlinkMs) % 2 == 0;

    // Giống demo/station-demo.html: xanh = SAFE, vàng = ALERT (nháy khi WARNING / lỗi cảm biến),
    // đỏ = CRITICAL. Thử còi: đèn đỏ + còi.
    const bool green = !testing && status_ == FloodStatus::Safe;
    const bool yellow = !testing && (status_ == FloodStatus::Alert ||
                                     ((status_ == FloodStatus::Warning ||
                                       status_ == FloodStatus::SensorFault) && blinkOn));
    const bool red = testing || status_ == FloodStatus::Critical;
    digitalWrite(green_, green ? HIGH : LOW);
    digitalWrite(yellow_, yellow ? HIGH : LOW);
    digitalWrite(red_, red ? HIGH : LOW);

    const bool siren = testing || (status_ == FloodStatus::Critical && sirenEnabled_);
    const bool beat = (now / kSirenBeatMs) % 2 == 0;
    const bool wantTone = siren && (testing || beat);  // thử còi kêu liên tục, CRITICAL kêu ngắt quãng
    if (wantTone != toneOn_) {
        if (wantTone) tone(buzzer_, kSirenHz);
        else noTone(buzzer_);
        toneOn_ = wantTone;
    }
}

#pragma once
#include "Arduino.h"
namespace mock { extern std::string lcd[2]; extern int lcdOverflows; }
class LiquidCrystal_I2C {
public:
    LiquidCrystal_I2C(uint8_t, uint8_t cols, uint8_t rows) : cols_(cols), rows_(rows) {
        for (auto& l : mock::lcd) l.assign(cols, ' ');
    }
    void init() {}
    void backlight() {}
    void setCursor(int c, int r) { c_ = c; r_ = r; }
    size_t print(const char* s) {
        size_t n = strlen(s);
        for (size_t i = 0; i < n; ++i) {
            if (c_ >= cols_ || r_ >= rows_) { ++mock::lcdOverflows; continue; }
            mock::lcd[r_][c_++] = s[i];
        }
        return n;
    }
    int printf(const char* fmt, ...) {
        char buf[64]; va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
        return int(print(buf));
    }
private:
    int cols_, rows_, c_ = 0, r_ = 0;
};

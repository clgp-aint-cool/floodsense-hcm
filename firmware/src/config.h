#pragma once
// Cấu hình trạm. Có thể ghi đè khi build: load_env.py đọc ../.env (WOKWI_TB_HOST, WOKWI_TB_PORT,
// WOKWI_DEVICE_ID, WOKWI_DEVICE_TOKEN, WOKWI_WIFI_SSID, WOKWI_WIFI_PASS) rồi truyền vào bằng -D.

// ---- Mạng ----
#ifndef WIFI_SSID
#define WIFI_SSID "Wokwi-GUEST"  // WiFi ảo của Wokwi, không mật khẩu
#endif
#ifndef WIFI_PASS
#define WIFI_PASS ""
#endif
#ifndef TB_HOST
#define TB_HOST "host.wokwi.internal"  // máy đang chạy docker compose, nhìn từ trong Wokwi
#endif
#ifndef TB_PORT
#define TB_PORT 1883
#endif

// ---- ThingsBoard ----
#ifndef DEVICE_ID
#define DEVICE_ID "VN-HCM-W01"  // tên device, khớp mục "source": "wokwi" trong device-sim/config/stations.json
#endif
#ifndef TB_TOKEN
#define TB_TOKEN "VN-HCM-W01"  // access token; docker compose (tb-init) tự tạo device với token này
#endif

// ---- Thông tin trạm ----
#define STATION_NODE "Trước ĐH Khoa học Tự nhiên"
#define STATION_DISTRICT "Quận 5"
#define STATION_LAT 10.76262
#define STATION_LON 106.68250
#define MOUNT_HEIGHT_CM 200.0f  // cảm biến cách mặt đường khô 200 cm
#define SOUND_SPEED_M_S 340.0f  // HC-SR04 của Wokwi tính theo 340 m/s

// ---- Chân GPIO (khớp diagram.json) ----
#define PIN_US_TRIG 5
#define PIN_US_ECHO 18
#define PIN_RAIN_TIP 19       // nút nhấn = gáo lật đo mưa
#define PIN_FAULT_SENSOR 33   // công tắc giả lập hỏng cảm biến (gạt sang phải = lỗi)
#define PIN_I2C_SDA 21        // LCD1602 I2C
#define PIN_I2C_SCL 22
#define LCD_I2C_ADDR 0x27
#define PIN_LED_GREEN 25
#define PIN_LED_YELLOW 26
#define PIN_LED_RED 27
#define PIN_BUZZER 14

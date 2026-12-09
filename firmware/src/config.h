#pragma once
// Cấu hình trạm. Mỗi giá trị có thể ghi đè khi build: load_env.py đọc ../.env
// (WOKWI_TB_HOST, WOKWI_TB_PORT, WOKWI_WIFI_SSID, WOKWI_WIFI_PASS, WOKWI_DEVICE_ID,
// TB_PROVISION_KEY, TB_PROVISION_SECRET) rồi truyền vào bằng -D. Không ghi bí mật vào file này.

// ---- Mạng ----
#ifndef WIFI_SSID
#define WIFI_SSID "Wokwi-GUEST"  // WiFi ảo của Wokwi, không mật khẩu, kênh 6
#endif
#ifndef WIFI_PASS
#define WIFI_PASS ""
#endif
#ifndef TB_HOST
// Máy đang chạy docker compose, nhìn từ trong Wokwi (cần Private IoT Gateway của Wokwi).
#define TB_HOST "host.wokwi.internal"
#endif
#ifndef TB_PORT
#define TB_PORT 1883
#endif

// ---- ThingsBoard ----
#ifndef DEVICE_ID
#define DEVICE_ID "VN-HCM-W01"  // tên device trên ThingsBoard, khớp mục "source": "wokwi" trong stations.json
#endif
#ifndef TB_PROVISION_KEY
#define TB_PROVISION_KEY ""  // trống: dùng DEVICE_ID làm access token (tạo device thủ công), như device-sim
#endif
#ifndef TB_PROVISION_SECRET
#define TB_PROVISION_SECRET ""
#endif

// ---- Thông tin trạm (gửi làm client attributes, khớp device-sim/config/stations.json) ----
#define STATION_NAME "Trạm Wokwi 01 (ĐH KHTN - Nguyễn Văn Cừ)"
#define STATION_NODE "Trước ĐH Khoa học Tự nhiên"
#define STATION_DISTRICT "Quận 5"
#define STATION_LAT 10.76262
#define STATION_LON 106.68250
// Tốc độ âm thanh để đổi thời gian ECHO ra cm. HC-SR04 của Wokwi tính theo 340 m/s (đo trên Wokwi:
// dùng 343 m/s thì mọi khoảng cách dài thêm ~1,4 %). Ngoài trời TP.HCM ~30 °C nên đặt ~349 m/s
// (v = 331,3 + 0,606 * T), nếu không trạm thật sẽ đọc lệch ~2,6 %.
#ifndef SOUND_SPEED_M_S
#define SOUND_SPEED_M_S 340.0f
#endif
#define MOUNT_HEIGHT_CM 200.0f  // cảm biến cách mặt đường khô 200 cm (khớp "distance" của HC-SR04 trong diagram.json)

// ---- Chân GPIO (khớp diagram.json của Wokwi) ----
#define PIN_US_TRIG 5
#define PIN_US_ECHO 18
#define PIN_RAIN_TIP 19
#define PIN_I2C_SDA 21  // LCD1602 I2C (PCF8574, 0x27)
#define PIN_I2C_SCL 22
#define LCD_I2C_ADDR 0x27
#define PIN_LED_GREEN 25
#define PIN_LED_YELLOW 26
#define PIN_LED_RED 27
#define PIN_BUZZER 14
// Công tắc giả lập lỗi khi demo: mặc định bên trái (không lỗi), gạt sang phải nối GND = bật lỗi. Trạm thật không có hai công tắc này.
#define PIN_FAULT_NETWORK 32  // ngắt MQTT để thử bộ đệm và gửi bù
#define PIN_FAULT_SENSOR 33   // bỏ xung ECHO để thử SENSOR_FAULT

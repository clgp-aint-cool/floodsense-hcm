# Firmware ESP32 — trạm Wokwi `VN-HCM-W01`

Một trạm quan trắc hoàn chỉnh chạy trên ESP32, mô phỏng phần cứng bằng [Wokwi](https://wokwi.com). Logic đo, lọc, phân loại dùng chung thư mục `core/` với `device-sim`, nên trạm này phản ứng giống hệt 50 trạm giả lập.

## Mạch (`diagram.json`)

| Linh kiện Wokwi | Chân ESP32 | Vai trò | Thao tác khi mô phỏng |
|---|---|---|---|
| HC-SR04 + cầu chia áp 1 kΩ / 2 kΩ | TRIG D5, ECHO D18 | Đo khoảng cách tới mặt nước (thay JSN-SR04T, cùng giao thức). ECHO 5 V qua cầu chia còn 3,3 V cho ESP32 | Bấm vào cảm biến, kéo thanh *distance*. Mực nước = 200 − distance (cm) |
| Nút nhấn xanh | D19 (INPUT_PULLUP: điện trở kéo lên trong ESP32) | Gáo lật đo mưa, mỗi lần nhấn = 0,2 mm. Một task FreeRTOS đọc chân mỗi 5 ms, chỉ đếm khi chân giữ LOW ổn định 15 ms, nên bỏ được dội lúc chạm và lúc nhả. (Bản đếm bằng ngắt + `digitalRead()` trên Wokwi lúc thiếu lúc thừa: 5 lần bấm ra 0,6 / 1,0 / 1,4 mm.) | Bấm chuột hoặc phím **r** |
| LCD 1602 I2C (0x27) | SDA D21, SCL D22 | Dòng 1: mực nước + mức. Dòng 2: mưa mm/h + trạng thái mạng (`MQTT`, `BUFn`, `NOWIFI`, `NONET`) | — |
| LED xanh / vàng / đỏ | D25 / D26 / D27 | SAFE / ALERT (nháy khi WARNING, SENSOR_FAULT) / CRITICAL | — |
| Buzzer | D14 | Còi ngắt quãng khi CRITICAL (tắt được bằng RPC `muteSiren`) | — |
| Công tắc trượt trái | D32 | **Giả lập mất mạng**: ngắt MQTT, số đo vào bộ đệm, có mạng lại thì gửi bù kèm `ts` gốc | Gạt sang phải (chân 3 nối GND); mặc định ở bên trái = không lỗi |
| Công tắc trượt phải | D33 | **Giả lập hỏng cảm biến**: bỏ xung ECHO, sau 5 lần → `SENSOR_FAULT` | Gạt sang phải (chân 3 nối GND); mặc định ở bên trái = không lỗi |

Hai công tắc chỉ có trên Wokwi để demo, trạm thật không có. Khi một công tắc đang bật, Serial Monitor in `công tắc giả lập: ...`.

Khác với bảng nối chân trong báo cáo: còi nối thẳng vào D14 vì Wokwi không có transistor lưỡng cực. Trạm thật cần transistor NPN (hoặc MOSFET) để lái còi 5 V. Phần nguồn (pin 18650, TP4056, mạch boost 5 V, cầu chì) không có trên Wokwi.

Tốc độ âm thanh dùng để đổi thời gian ECHO ra cm là `SOUND_SPEED_M_S` trong `src/config.h`, mặc định 340 m/s cho khớp HC-SR04 của Wokwi (đo trên Wokwi ở 50, 100, 140, 150, 175 cm: lệch < 1 cm). Ngoài trời TP.HCM ~30 °C nên đặt khoảng 349 m/s.

Ngưỡng mặc định (giống `core/`): ALERT 20 cm, WARNING 35 cm, CRITICAL 50 cm, hạ mức có trễ 2 cm. Đổi được từ ThingsBoard qua shared attributes `alert_cm`, `warning_cm`, `critical_cm`.

| Kéo distance tới | Mực nước | Trạng thái | Chu kỳ gửi |
|---|---|---|---|
| 200 cm | 0 cm | SAFE | 30 s |
| 175 cm | 25 cm | ALERT | 10 s |
| 160 cm | 40 cm | WARNING | 5 s |
| 140 cm | 60 cm | CRITICAL | 2 s, còi kêu |

## Build và chạy

Cần [PlatformIO Core](https://platformio.org/install/cli) và extension **Wokwi Simulator** cho VS Code.

```bash
cd firmware
pio run
```

Trong VS Code mở thư mục `firmware/`, nhấn F1 → **Wokwi: Start Simulator**. Wokwi đọc `wokwi.toml` để lấy `.pio/build/esp32dev/firmware.bin`.

Không có mạng, trạm vẫn đo, hiện LCD, bật đèn và còi tại chỗ.

## Kết nối ThingsBoard trên máy

1. Chạy hạ tầng: `cp .env.example .env && docker compose up -d` (ở thư mục gốc).
2. Firmware kết nối `host.wokwi.internal:1883`. Tên này là máy của bạn nhìn từ trong Wokwi và chỉ dùng được qua **Private IoT Gateway** (theo [tài liệu Wokwi](https://docs.wokwi.com/guides/esp32-wifi), gateway này dành cho tài khoản trả phí; bản VS Code có kèm sẵn một bản gateway). Khi ESP32 vào WiFi, gateway in `Client connected`.
   - Không có Private Gateway: ESP32 chỉ ra được Internet. Khi đó đặt `WOKWI_TB_HOST` trong `.env` thành một địa chỉ public trỏ về cổng 1883 của máy (ví dụ một TCP tunnel), rồi `pio run` lại.
3. Cấp quyền cho trạm, chọn một trong hai cách:
   - **Provisioning (khuyên dùng):** điền `TB_PROVISION_KEY` và `TB_PROVISION_SECRET` của device profile vào `.env`, rồi `pio run`. Lần đầu trạm tự tạo device `VN-HCM-W01` với access token suy ra từ secret. Wokwi không giữ flash giữa các lần chạy, nhưng token này cố định nên lần sau vẫn đăng nhập được.
   - **Tạo tay:** để trống provisioning key, tạo device `VN-HCM-W01` trên ThingsBoard với access token `VN-HCM-W01`.
4. Bản đồ (http://localhost:3000) hiện trạm `Trạm Wokwi 01 (ĐH KHTN - Nguyễn Văn Cừ)` ở Quận 5. Trạm được khai báo trong `device-sim/config/stations.json` với `"source": "wokwi"`: backend đọc, còn device-sim bỏ qua.

`load_env.py` đọc `../.env` lúc build. Các biến dùng được: `WOKWI_TB_HOST`, `WOKWI_TB_PORT`, `WOKWI_DEVICE_ID`, `WOKWI_WIFI_SSID`, `WOKWI_WIFI_PASS`, `TB_PROVISION_KEY`, `TB_PROVISION_SECRET`. Mặc định nằm trong `src/config.h`.

## Dữ liệu gửi lên

Topic `v1/devices/me/telemetry`, cùng key với `device-sim`:

```json
{"device_id": "VN-HCM-W01", "source": "wokwi", "water_level_cm": 42.5, "distance_raw_cm": 157.5,
 "rainfall_mm": 12.0, "rain_since_last_mm": 0.2, "sensor_fault": false, "status": "WARNING"}
```

- Gói gửi trực tiếp **không** kèm `ts`, ThingsBoard dùng giờ server. Đồng hồ mô phỏng của Wokwi có thể chạy chậm hơn giờ thật, nên dùng giờ server thì backend không báo nhầm OFFLINE.
- Gói gửi bù sau khi mất mạng có dạng `{"ts": <epoch ms lúc đo>, "values": {...}}`, giờ lấy từ NTP. Bộ đệm giữ 300 số đo (10 phút ở chu kỳ 2 s), đầy thì bỏ số đo cũ nhất. Chưa có giờ NTP thì không đệm được.
- Lúc kết nối, trạm gửi client attributes (firmware, vị trí, `mount_height_cm`) và hỏi lại ngưỡng đang đặt trên ThingsBoard.

## Lệnh RPC

Gửi từ ThingsBoard (widget RPC hoặc REST `POST /api/rpc/twoway/{deviceId}`):

| method | params | Tác dụng |
|---|---|---|
| `getStatus` | — | Trạng thái, mực nước, ngưỡng, chu kỳ, số đo trong bộ đệm, RSSI |
| `muteSiren` | `true` / `false` (mặc định `true`) | Tắt hoặc bật lại còi; đèn đỏ vẫn sáng |
| `testSiren` | — | Đèn đỏ + còi 3 giây |
| `setInterval` | `{"safe": 30, "alert": 10, "warning": 5, "critical": 2}` (gửi một phần cũng được) | Đổi chu kỳ gửi, mỗi giá trị 1–59 s |
| `reboot` | — | Trả lời rồi khởi động lại sau 1 s |

## Đã chạy thử trên Wokwi với ThingsBoard thật

Chạy bằng `wokwi-cli` (mô phỏng trên cloud của Wokwi), ThingsBoard trong `docker compose`, nối qua một TCP tunnel tới cổng 1883. Đã xác nhận: provisioning lần đầu và đăng nhập lại bằng token suy ra (không provision lại); telemetry SAFE / CRITICAL / WARNING / SENSOR_FAULT lên ThingsBoard và backend; client attributes; RPC `getStatus`, `setInterval`, `testSiren`, `muteSiren`, `reboot`, lệnh lạ; đổi `critical_cm` qua shared attribute; rule chain tạo alarm `Critical Flood`; gáo mưa 5 lần = 1,0 mm (bấm giữ 40 ms và 80 ms); chu kỳ gửi đúng 10 s / 2 s theo đồng hồ mô phỏng; khoảng cách qua cầu chia áp lệch 0,3 cm; công tắc mất mạng chặn MQTT nhưng trạm vẫn phân loại tại chỗ.

Chưa thử được trên Wokwi CLI: gạt công tắc mất mạng *giữa chừng* để xem gửi bù (kịch bản tự động của Wokwi không điều khiển được công tắc trượt và HC-SR04 khi đang chạy). Phần này chỉ có test trên máy. Mô phỏng trên cloud chạy khoảng 0,6–0,9 lần giờ thật, nên chu kỳ SAFE 30 s có thể thành ~50 s theo giờ ThingsBoard, vẫn dưới ngưỡng inactivity 60 s.

## Kiểm tra trên máy (không cần Wokwi)

`host_test/` chạy chính `src/` và `core/` trên máy tính với phần cứng, WiFi, MQTT và ThingsBoard giả lập (`host_test/mock/`). ArduinoJson là thư viện thật. Mock MQTT giữ đúng cách PubSubClient dùng chung bộ đệm giữa callback và `publish()`.

```bash
cd firmware
pio run               # lần đầu, để có ArduinoJson trong .pio/libdeps
host_test/run.sh      # FW_VERBOSE=1 host_test/run.sh để in cả Serial của firmware
```

Có hai kịch bản. Kịch bản chính (không có provisioning key) gồm 87 kiểm tra: mức ngập và chu kỳ gửi (publish giả lập tốn 20 ms như qua mạng), đèn, còi, LCD, RPC, đổi ngưỡng, công tắc mất mạng (đệm, gửi bù đúng thứ tự, bộ đệm đầy), công tắc hỏng cảm biến, gáo mưa và chống dội, backoff khi mất broker, watchdog. Kịch bản provisioning gồm 16 kiểm tra: provision lần đầu, chạy lại khi mất flash, device đã tồn tại với token khác, provisioning bị tắt. Mock không thay được Wokwi: hành vi của linh kiện Wokwi và đường mạng `host.wokwi.internal` vẫn phải thử trên Wokwi.

## Xử lý sự cố

| Serial Monitor in | Nguyên nhân |
|---|---|
| `không kết nối được MQTT host.wokwi.internal:1883 (state=-2)` | Không tới được broker: chưa bật Private Gateway, hoặc ThingsBoard chưa chạy |
| `ThingsBoard từ chối token "VN-HCM-W01"` | Chưa có device với token này, và cũng chưa điền provisioning key |
| `provision thất bại` | Sai key/secret, profile chưa bật provisioning, hoặc device `VN-HCM-W01` đã tồn tại với token khác (xoá device rồi chạy lại) |
| `chưa có giờ NTP: bỏ số đo không gửi được` | Mất mạng ngay từ đầu, chưa lấy được giờ để gắn `ts` khi gửi bù |

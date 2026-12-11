# Firmware ESP32 — trạm Wokwi `VN-HCM-W01`

Trạm quan trắc chạy trên ESP32, phần cứng mô phỏng bằng [Wokwi](https://wokwi.com). Toàn bộ firmware nằm trong một file [`src/main.cpp`](src/main.cpp) (~290 dòng); cấu hình và chân GPIO ở [`src/config.h`](src/config.h).

Mỗi giây trạm:
1. đo khoảng cách bằng HC-SR04, lọc trung vị 5 lần đo gần nhất;
2. tính mực nước `H = 200 − khoảng cách` (cm);
3. phân loại SAFE / ALERT / WARNING / CRITICAL theo ngưỡng 20 / 35 / 50 cm (hạ mức có trễ 2 cm); 5 lần đo hỏng liên tiếp → SENSOR_FAULT;
4. bật đèn, còi, LCD tại chỗ (không cần mạng);
5. gửi telemetry lên ThingsBoard theo chu kỳ của mức ngập: SAFE 30 s, ALERT 10 s, WARNING 5 s, CRITICAL 2 s; đổi mức thì gửi ngay.

## Mạch (`diagram.json`)

| Linh kiện Wokwi | Chân ESP32 | Vai trò | Thao tác khi mô phỏng |
|---|---|---|---|
| HC-SR04 + cầu chia áp 1 kΩ / 2 kΩ | TRIG D5, ECHO D18 | Đo khoảng cách tới mặt nước. ECHO 5 V qua cầu chia còn 3,3 V | Bấm vào cảm biến, kéo thanh *distance* |
| Nút nhấn xanh | D19 | Gáo lật đo mưa, mỗi lần nhấn = 0,2 mm | Bấm chuột hoặc phím **r** |
| LCD 1602 I2C (0x27) | SDA D21, SCL D22 | Dòng 1: mực nước + mức. Dòng 2: mưa mm/h + trạng thái mạng (`MQTT`, `NOMQTT`, `NOWIFI`) | — |
| LED xanh / vàng / đỏ | D25 / D26 / D27 | SAFE / ALERT (nháy khi WARNING, SENSOR_FAULT) / CRITICAL | — |
| Buzzer | D14 | Còi ngắt quãng khi CRITICAL (tắt bằng RPC `muteSiren`) | — |
| Công tắc trượt | D33 | Giả lập hỏng cảm biến: bỏ lần đo, sau 5 lần → SENSOR_FAULT | Gạt sang phải |

| Kéo distance tới | Mực nước | Trạng thái | Chu kỳ gửi |
|---|---|---|---|
| 200 cm | 0 cm | SAFE | 30 s |
| 175 cm | 25 cm | ALERT | 10 s |
| 160 cm | 40 cm | WARNING | 5 s |
| 140 cm | 60 cm | CRITICAL | 2 s, còi kêu |

## Build và chạy

Cách dễ nhất, không cần cài PlatformIO (ở thư mục gốc repo):

```bash
docker compose up -d                                # ThingsBoard + tạo sẵn device VN-HCM-W01
docker compose --profile wokwi run --rm firmware    # build ra firmware/.pio/build/esp32dev/firmware.bin
```

Hoặc có PlatformIO trên máy: `cd firmware && pio run`.

Sau đó mở thư mục `firmware/` trong VS Code (extension **Wokwi Simulator**), nhấn F1 → **Wokwi: Start Simulator**.

## Kết nối ThingsBoard

- Firmware nối `host.wokwi.internal:1883` = máy đang chạy docker compose, qua Private IoT Gateway có sẵn trong extension Wokwi cho VS Code.
- Đăng nhập MQTT bằng access token `VN-HCM-W01`. Service `tb-init` của docker compose tự tạo device `VN-HCM-W01` với token này, không cần tạo tay.
- Đổi host, cổng, tên device, token bằng `.env` (đọc lúc build qua `load_env.py`): `WOKWI_TB_HOST`, `WOKWI_TB_PORT`, `WOKWI_DEVICE_ID`, `WOKWI_DEVICE_TOKEN`, `WOKWI_WIFI_SSID`, `WOKWI_WIFI_PASS`.
- Chạy không cần VS Code (cloud Wokwi + tunnel): xem README ở thư mục gốc, mục `--profile wokwi-cloud`.

Bản đồ (http://localhost:3000) hiện trạm `Trạm Wokwi 01 (ĐH KHTN - Nguyễn Văn Cừ)` ở Quận 5 (khai báo trong `device-sim/config/stations.json` với `"source": "wokwi"`).

## Dữ liệu gửi lên

Topic `v1/devices/me/telemetry`, cùng key với `device-sim` để backend và rule chain dùng chung:

```json
{"device_id": "VN-HCM-W01", "source": "wokwi", "water_level_cm": 42.5, "distance_raw_cm": 157.5,
 "rainfall_mm": 12.0, "rain_since_last_mm": 0.2, "sensor_fault": false, "status": "WARNING"}
```

Lúc kết nối, trạm gửi client attributes (vị trí, `mount_height_cm`) và hỏi lại ngưỡng đang đặt trên ThingsBoard.

## Điều khiển từ ThingsBoard

- **Đổi ngưỡng:** shared attributes `alert_cm`, `warning_cm`, `critical_cm` (cần `0 < alert < warning < critical`).
- **RPC** (widget RPC hoặc `POST /api/rpc/twoway/{deviceId}`):

| method | params | Tác dụng |
|---|---|---|
| `getStatus` | — | Trạng thái, mực nước, còi có đang tắt không |
| `muteSiren` | `true` / `false` (mặc định `true`) | Tắt hoặc bật lại còi; đèn đỏ vẫn sáng |
| `testSiren` | — | Đèn đỏ + còi 3 giây để kiểm tra |

## Xử lý sự cố

| Serial Monitor in | Nguyên nhân |
|---|---|
| `không kết nối được MQTT host.wokwi.internal:1883 (state=-2)` | Không tới được broker: ThingsBoard chưa chạy, hoặc không có Private Gateway (chạy Wokwi ngoài VS Code) |
| `... (state=4)` hoặc `(state=5)` | Sai token: chưa có device `VN-HCM-W01` (chạy lại `docker compose up -d tb-init`) hoặc `WOKWI_DEVICE_TOKEN` khác lúc build |

# Kế hoạch triển khai & danh sách function

Bổ sung cho [FINAL_PROJECT_DIRECTION.md](FINAL_PROJECT_DIRECTION.md). Đối chiếu với code ngày **13/11/2026**.

Phạm vi: **chỉ mô phỏng**, gồm 1 trạm ESP32 chạy trên Wokwi và 50 trạm giả lập bằng `device-sim`. Không lắp trạm thật; bảng linh kiện và bản vẽ trong báo cáo là dự toán khi triển khai thật.

Trạng thái từng phần:

- ✅ **Xong**: đã build/chạy và có test pass.
- 🟡 **Có code**: đã build, nhưng chưa kiểm chứng với ThingsBoard thật trong lần đối chiếu này.
- 🔲 **Stub**: mới có chữ ký hàm và `TODO`, chưa có thân hàm.

## 1. Kiến trúc thư mục

```
floodsense-hcm/
├── docker-compose.yml        ThingsBoard 3.9.1 (tb-postgres, queue in-memory) + backend + frontend
├── .env.example              Tài khoản tenant, provisioning key, webhook Discord
├── core/                     Lõi logic C++17, không phụ thuộc thư viện ngoài
├── device-sim/               Giả lập 50 trạm trên PC (CMake, Paho MQTT C++, nlohmann/json)
├── firmware/                 ESP32 (PlatformIO, Arduino) + mạch Wokwi, dùng lại core/
├── backend/                  FastAPI: đọc ThingsBoard qua REST, đẩy WebSocket cho web
├── frontend/                 React 19 + Vite + Leaflet: bản đồ trạm realtime
├── rule-chains/              Rule chain alarm + Discord, script test webhook
├── tools/make_scenario.py    Sinh kịch bản mưa/triều từ Open-Meteo
├── demo/station-demo.html    Mô phỏng tương tác 1 trạm (dùng khi thuyết trình)
└── docs/data-flow.html       Sơ đồ luồng dữ liệu, MQTT, queue, Kafka
```

Luồng dữ liệu:

```
Cảm biến (Wokwi / giả lập) → core::FloodStation → MQTT QoS 1 → ThingsBoard
   ├─ Rule chain: lọc ≥ 50 cm → tạo alarm → Discord webhook
   └─ REST (backend hỏi mỗi 1 s) → FastAPI → WebSocket /ws/live (mỗi 1 s) → bản đồ React
Lệnh ngược chiều: ThingsBoard RPC / shared attributes → MQTT → trạm
```

## 2. `core/` — dùng chung cho firmware và device-sim

| File                   | Function / lớp                                                                                                                              | Vai trò                                                                                                                          | Trạng thái |
| ---------------------- | ------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------- | ---------- |
| `types.hpp`            | `FloodStatus` (SAFE, ALERT, WARNING, CRITICAL, SENSOR_FAULT), `Thresholds`, `ReportIntervals`, `StationSettings`, `Telemetry`, `toString()` | Kiểu dữ liệu chung                                                                                                               | ✅         |
| `interfaces.hpp`       | `IClock`, `IDistanceSensor`, `IRainGauge`, `IAlarmOutput`                                                                                   | Lớp trừu tượng phần cứng (HAL)                                                                                                   | ✅         |
| `median_filter.hpp`    | `MedianFilter<N>::push()`                                                                                                                   | Lọc nhiễu siêu âm                                                                                                                | ✅         |
| `classifier.cpp`       | `classify(level, thresholds, previous)`                                                                                                     | Ngưỡng 20/35/50 cm, hysteresis 2 cm khi hạ mức                                                                                   | ✅         |
|                        | `reportIntervalSec(status, intervals)`                                                                                                      | Chu kỳ gửi thích nghi: SAFE 30 s, ALERT 10 s, WARNING 5 s, CRITICAL và SENSOR_FAULT 2 s                                          | ✅         |
| `flood_station.cpp`    | `FloodStation::sample()`                                                                                                                    | Đọc siêu âm, lọc, phân loại, điều khiển đèn/còi. 5 lần timeout liên tiếp → `sensor_fault`; lúc lỗi giữ mực nước đo được lần cuối | ✅         |
|                        | `shouldReport()` / `buildTelemetry()` / `markReported()`                                                                                    | Gửi khi lần đầu, khi đổi trạng thái, hoặc hết chu kỳ; tính cường độ mưa                                                          | ✅         |
|                        | `setThresholds()`, `setIntervals()`, `setSirenMuted()`                                                                                      | Cấu hình từ xa                                                                                                                   | ✅         |
| `tests/core_tests.cpp` | 3 test: hysteresis, lọc trung vị, luồng của trạm                                                                                            | Unit test                                                                                                                        | ✅ pass    |

## 3. `device-sim/` — giả lập trên PC

| File                     | Function / lớp                                                                                                | Vai trò                                                                                                                          | Trạng thái |
| ------------------------ | ------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------- | ---------- |
| `sim/station_config`     | `loadStations(path)`                                                                                          | Đọc `config/stations.json` (50 trạm, tham số thủy văn). Backend cũng đọc file này để lấy toạ độ                                  | ✅         |
| `sim/scenario`           | `Scenario::fromCsv()`, `constant()`, `at(minute)`                                                             | Đọc kịch bản `minute,rain_mm_h,tide_m`, nội suy                                                                                  | ✅         |
| `sim/hydro_model`        | `HydroModel::step(rain, tide, dtHours)`                                                                       | Mô hình bể chứa: `dH/dt = kRain·R + kTide·max(0,T−T0) − kDrain·H`                                                                | ✅         |
| `sim/sim_hardware`       | `SimDistanceSensor`                                                                                           | JSN-SR04T: nhiễu ±0.5 cm, vùng mù 25 cm, timeout 1%                                                                              | ✅         |
|                          | `SimRainGauge` (0.2 mm/lần lật), `SilentAlarm`, `RealClock`                                                   | Các cảm biến còn lại                                                                                                             | ✅         |
| `sim/fault_plan`         | `parseFault("ID:sensor\|network:start[:dur]")`, `Fault::activeAt()`                                           | Tiêm lỗi                                                                                                                         | ✅         |
| `mqtt/transport.hpp`     | `ITransport` (connect, publish, subscribe, setMessageHandler)                                                 | Tách khỏi thư viện MQTT                                                                                                          | ✅         |
| `mqtt/paho_transport`    | `makePahoTransport()`                                                                                         | Paho async_client, QoS 1 có chờ PUBACK. CMake tự tải Paho nếu máy chưa có                                                        | 🟡         |
| `mqtt/dry_run_transport` | `makeDryRunTransport()`                                                                                       | In payload ra màn hình, không cần ThingsBoard                                                                                    | ✅         |
| `device/telemetry_json`  | `telemetryPayload()`, `clientAttributes()`                                                                    | Payload gồm `water_level_cm`, `distance_raw_cm`, `rainfall_mm`, `rain_since_last_mm`, `sensor_fault`, `status` và thông tin trạm | ✅         |
| `device/tb_device`       | `obtainAccessToken()`, `provision()`                                                                          | Lưu token trong `.sim-state/`, provision qua MQTT                                                                                | 🟡         |
|                          | `connectAndSubscribe()`, `onMessage()`                                                                        | Subscribe RPC và shared attributes                                                                                               | 🟡         |
|                          | `handleRpc()`: `getStatus`, `muteSiren`, `testSiren`                                                          | Lệnh điều khiển                                                                                                                  | 🟡         |
|                          | RPC `setInterval`, `reboot`                                                                                   | `TODO` tại `tb_device.cpp:195`                                                                                                   | 🔲         |
|                          | `applySharedAttributes()`: `alert_cm`, `warning_cm`, `critical_cm`                                            | Đổi ngưỡng từ xa                                                                                                                 | 🟡         |
|                          | `advanceTick()`, `pollTelemetry()`, `run()`                                                                   | Vòng lặp, kết nối lại có backoff 1 → 60 s, mất mạng do tiêm lỗi                                                                  | ✅         |
|                          | Đệm dữ liệu khi mất mạng và gửi bù                                                                            | Hiện mất mạng thì số đo bị bỏ                                                                                                    | 🔲         |
| `main.cpp`               | Tham số CLI: `--config --scenario --count --only --host --port --speed --fault --state-dir --dry-run --quiet` (`--quiet` = dry-run không in payload, không gửi MQTT) | Chạy mỗi trạm trên một thread                                                                                                    | ✅         |
| `tests/sim_tests.cpp`    | Điểm cân bằng thủy văn, nội suy kịch bản, cấu hình, parse lỗi, trạm lên CRITICAL khi bão                      | Unit test                                                                                                                        | ✅ pass    |
| `scenarios/*.csv`        | `heavy_rain`, `normal`, `rain_plus_tide`                                                                      | Số liệu **tự tạo**, cần thay bằng số liệu thật                                                                                   | ✅         |

Biến môi trường: `TB_PROVISION_KEY`, `TB_PROVISION_SECRET`, `TB_MQTT_HOST`.

**Lưu ý khi chạy:** thiếu `TB_PROVISION_KEY/SECRET` thì `provision()` dùng `device_id` làm access token **và lưu vào `.sim-state/`**. Lần sau dù đã có provisioning key, trạm vẫn dùng token cũ. Khi chuyển sang provisioning, xoá `device-sim/.sim-state/` trước.

Build và test (đã chạy pass trên macOS với CMake và AppleClang):

```bash
cmake -S core -B build/core && cmake --build build/core -j && ./build/core/flood_core_tests
```

```bash
cmake -S device-sim -B build/sim && cmake --build build/sim -j
```

Test và dry-run phải chạy trong thư mục `device-sim/` (đọc `config/`, `scenarios/` theo đường dẫn tương đối):

```bash
cd device-sim && ../build/sim/flood_sim_tests && ../build/sim/flood-sim --dry-run --count 3 --speed 600
```

Chạy với ThingsBoard thật (cần provisioning key trong `.env`):

```bash
cd device-sim && ../build/sim/flood-sim --count 50 --speed 60 --fault VN-HCM-003:sensor:30:10
```

Chỉ cần `--dry-run` mà không muốn tải Paho thì thêm `-DFLOOD_SIM_WITH_MQTT=OFF` khi chạy `cmake`.

## 4. `firmware/` — ESP32 trên Wokwi (trạm `VN-HCM-W01`)

Build bằng PlatformIO (`pio run`) đã pass. `firmware/host_test/run.sh` chạy `src/` + `core/` trên máy với phần cứng và mạng giả lập: 103 kiểm tra pass (87 kịch bản chính, 16 provisioning). Ngày 07/12/2026 đã chạy trên Wokwi (`wokwi-cli`, mô phỏng trên cloud) nối ThingsBoard trong docker compose qua TCP tunnel: các mục ✅ dưới đây đã kiểm chứng ở đó. Riêng gửi bù khi mất mạng giữa chừng chỉ có test trên máy (kịch bản Wokwi không gạt được công tắc khi đang chạy). Hướng dẫn chạy: [firmware/README.md](../firmware/README.md).

| Nhóm                    | Function                                                                 | Ghi chú cài đặt                                                                                                                  | Trạng thái |
| ----------------------- | ------------------------------------------------------------------------ | -------------------------------------------------------------------------------------------------------------------------------- | ---------- |
| HAL (`hal/esp32_hal.*`) | `ArduinoClock::nowMs`, `epochMs()`                                       | `nowMs` = `millis()` cho chu kỳ gửi; `epochMs()` lấy giờ NTP để gắn `ts` khi gửi bù                                              | ✅         |
|                         | `JsnSr04tSensor::readDistanceCm`                                         | `pulseIn(echo, HIGH, 30000)`, đổi ra cm theo `SOUND_SPEED_M_S` (340 m/s như HC-SR04 của Wokwi, lệch 0,3 cm); ECHO qua cầu chia áp 1k/2k; công tắc D33 giả lập mất xung ECHO                                                 | ✅         |
|                         | `TippingBucketGauge::begin/takeTipCount`                                 | Task FreeRTOS đọc chân mỗi 5 ms, đếm khi giữ LOW ổn định 15 ms (đếm bằng ngắt trên Wokwi lúc thiếu lúc thừa)                                                      | ✅         |
|                         | `LedBuzzerAlarm::show/update/testSiren`                                  | Đèn giống `demo/station-demo.html`; còi ngắt quãng khi CRITICAL, `testSiren` 3 s                                                 | ✅         |
| Kết nối                 | `loadAccessToken` (NVS), `provisionDevice`, `connectMqtt`                | Token suy ra từ `DEVICE_ID` + secret nên Wokwi chạy lại vẫn đăng nhập được; thiếu key thì dùng `DEVICE_ID` làm token như device-sim | ✅         |
|                         | `maintainConnection`                                                     | WiFi tự kết nối lại; MQTT kết nối lại có backoff 1 → 60 s; NTP sau khi có WiFi                                                   | ✅         |
| Dữ liệu                 | `publishTelemetry`                                                       | Cùng key với `telemetry_json.cpp`, `source: "wokwi"`; gói trực tiếp không kèm `ts` (đồng hồ Wokwi có thể chậm)                   | ✅         |
|                         | `bufferOffline`, `flushOfflineBuffer`                                    | Ring buffer 300 số đo, gửi bù kèm `ts` gốc theo đúng thứ tự; công tắc D32 giả lập mất mạng (gửi bù mới kiểm chứng bằng test trên máy) | 🟡         |
| Điều khiển              | `onMqttMessage`, `handleRpc`, `applySharedAttributes`                    | RPC `getStatus`, `muteSiren`, `testSiren`, `setInterval`, `reboot`; ngưỡng `alert_cm/warning_cm/critical_cm`, hỏi lại khi kết nối | ✅         |
| Tại chỗ                 | `updateLcd`                                                              | Dòng 1 `H= 42.5cm WARN`, dòng 2 `R= 12mm/h MQTT` (hoặc `BUFn`, `NOWIFI`, `NONET`)                                                 | ✅         |
| Vòng lặp                | `setup()`, `loop()`                                                      | Đo 1 lần/giây, không chờ mạng lúc khởi động; watchdog 30 s                                                                       | ✅         |
| Cấu hình                | `config.h`, `load_env.py`                                                | `load_env.py` đọc `../.env` (`WOKWI_TB_HOST`, `TB_PROVISION_KEY/SECRET`...) và truyền bằng `-D`                                  | ✅         |
| Wokwi                   | `diagram.json`, `wokwi.toml`, `platformio.ini`                           | ESP32 DevKit, HC-SR04, nút gáo mưa (phím `r`), LCD 1602, 3 LED, buzzer, 2 công tắc giả lập lỗi                                   | ✅         |
| Bản đồ                  | Mục `VN-HCM-W01` trong `stations.json` với `"source": "wokwi"`           | Backend hiện trạm này; `loadStations()` của device-sim bỏ qua nên vẫn giả lập đúng 50 trạm                                       | ✅         |

Lưu ý: firmware tới ThingsBoard trên máy qua `host.wokwi.internal`, tên này cần **Private IoT Gateway** của Wokwi. PubSubClient chỉ publish được QoS 0 (subscribe QoS 1), khác device-sim dùng QoS 1.

## 5. ThingsBoard

| Việc                                                                                                                                                                     | Trạng thái                                 |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------------------ | ------------------------------------------ |
| `docker-compose.yml`: `thingsboard/tb-postgres:3.9.1`, cổng 8080 (UI/REST) và 1883 (MQTT), `TB_QUEUE_TYPE: in-memory`                                                    | ✅                                         |
| Device profile `flood-sense`: bật provisioning, key/secret đã điền vào `.env`; trạm tự được tạo khi chạy `flood-sim`                                                                                         | ✅ |
| Rule chain `rule-chains/tb_flood_discord_alarm_rule_chain.json`: Check Post Telemetry → lọc JS `water_level_cm >= 50` → Create Alarm → định dạng embed → Discord webhook. Nối từ Root Rule Chain: **Save Timeseries –Success→** node Rule chain. Đã chạy thử 13/11: alarm tạo ra, kênh `#canh-bao-ngap` nhận tin | ✅ |
| Rule chain: thêm node **clear alarm** khi nước xuống dưới ngưỡng. Hiện alarm còn ACTIVE thì không gửi Discord lần nữa, phải clear tay                                    | 🔲                                         |
| Rule chain: ngưỡng 50 cm đang **viết cứng** trong JS; nên đọc `critical_cm` của thiết bị hoặc dùng trường `status` trạm gửi                                              | 🔲                                         |
| `rule-chains/test_flood_discord_alert.py`: gửi thử embed lên webhook, đọc `DISCORD_WEBHOOK_URL`                                                                          | ✅                                         |
| Rule phát hiện thiết bị mất kết nối (inactivity timeout)                                                                                                                 | 🔲                                         |

## 6. `backend/` — FastAPI

| File                                                                                                   | Function / endpoint                                                                                                                                     | Vai trò                                                                                                                                                                                                                 | Trạng thái |
| ------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------- |
| `config.py`                                                                                            | `Settings`                                                                                                                                              | `THINGSBOARD_URL`, tài khoản tenant, `STATIONS_FILE` (mặc định đọc `device-sim/config/stations.json`; Docker mount vào `/app/stations.json`)                                                                            | ✅         |
| `services/thingsboard_service.py`                                                                      | `_get_auth_token()`                                                                                                                                     | Đăng nhập `/api/auth/login`, giữ JWT 300 s, gặp 401 thì đăng nhập lại                                                                                                                                                   | ✅         |
|                                                                                                        | `_read_all()`                                                                                                                                           | Lấy hết thiết bị (phân trang), đọc giá trị mới nhất của `device_id, water_level_cm, rainfall_mm, sensor_fault, status`, tối đa 8 request song song                                                                      | ✅         |
|                                                                                                        | `get_snapshot()`                                                                                                                                        | Ghép số đo với trạm trong `stations.json`, cache 1 s dùng chung cho REST và WebSocket                                                                                                                                   | ✅         |
|                                                                                                        | `_station_status()`                                                                                                                                     | `sensor_fault = true` → `SENSOR_FAULT` (ẩn mực nước cũ); không thì dùng `status` trạm tự phân loại; thiết bị chưa gửi `status` thì tự phân loại 20/35/50. Chỉ tin `status`/`sensor_fault` cùng gói với `water_level_cm` | ✅         |
|                                                                                                        | Quá 120 s không có số đo → `OFFLINE`                                                                                                                    | `OFFLINE_AFTER_MS`                                                                                                                                                                                                      | ✅         |
|                                                                                                        | `get_city_summary()`                                                                                                                                    | Đếm trạm theo mức, `sensor_fault_count`, mực nước (chỉ trạm có số đo) và mưa trung bình                                                                                                                                 | ✅         |
| `main.py`                                                                                              | `GET /healthz`, `GET /api/v1/dashboard`, `GET /api/v1/devices`                                                                                          | REST                                                                                                                                                                                                                    | ✅         |
|                                                                                                        | `WS /ws/live`                                                                                                                                           | Mỗi 1 s gửi toàn bộ `DashboardData`                                                                                                                                                                                     | ✅         |
| `tests/test_live_data.py`                                                                              | 10 test: phân trang, cache dùng chung, mất kết nối, số đo cũ, map trạm, JWT hết hạn, lỗi một phần, sensor_fault, status theo ngưỡng trạm, status gói cũ | Unit test                                                                                                                                                                                                               | ✅ pass    |
| API proxy RPC (`POST /api/v1/devices/{id}/rpc`) và đổi ngưỡng (`POST .../attributes`)                  |                                                                                                                                                         |                                                                                                                                                                                                                         | 🔲         |
| API lịch sử telemetry và lịch sử alarm                                                                 |                                                                                                                                                         |                                                                                                                                                                                                                         | 🔲         |
| Dùng WebSocket subscription của ThingsBoard thay cho hỏi REST mỗi giây (cần khi số trạm lên hàng trăm) |                                                                                                                                                         |                                                                                                                                                                                                                         | 🔲         |

Chạy test:

```bash
cd backend && python3 -m venv .venv && .venv/bin/pip install -r requirements.txt && .venv/bin/python -m unittest discover -s tests -v
```

## 7. `frontend/` — React + Leaflet

| File                                                                                      | Vai trò                                                                                                                                        | Trạng thái |
| ----------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------- | ---------- |
| `App.jsx`                                                                                 | Gọi `GET /api/v1/dashboard` để hiện ngay, rồi mở `WS /ws/live`; mất kết nối thì thử lại sau 4 s; quá 20 s không có gói thì coi như mất kết nối | ✅         |
| `components/FloodMap.jsx`                                                                 | Bản đồ khoá trong TP.HCM, marker màu theo trạng thái, popup chi tiết trạm                                                                      | ✅         |
| `components/Sidebar.jsx`                                                                  | Chỉ số tổng hợp, danh sách trạm, lọc "Đang ngập" (ALERT/WARNING/CRITICAL), chú thích                                                           | ✅         |
| `components/TopBar.jsx`                                                                   | Đồng hồ, mực nước và mưa trung bình                                                                                                            | ✅         |
| `severity.js`                                                                             | Màu và nhãn dùng chung: SAFE, ALERT, WARNING, CRITICAL, SENSOR_FAULT (tím), OFFLINE (xám)                                                      | ✅         |
| Trang chi tiết trạm (biểu đồ lịch sử), lịch sử cảnh báo, trang quản trị (RPC, đổi ngưỡng) | Cần API lịch sử và proxy RPC ở backend                                                                                                         | 🔲         |

Build cần **Node ≥ 20** (Vite 8); Node 12 sẽ lỗi:

```bash
cd frontend && npm ci && npm run build
```

## 8. Công cụ và tài liệu

| Việc                                                                                                                                                             | Trạng thái |
| ---------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------- |
| `tools/make_scenario.py`: `fetch_hourly_rain`, `write_csv` (đang `raise NotImplementedError`); hằng số thủy triều còn `TODO`                                     | 🔲         |
| `demo/station-demo.html`: mô phỏng 1 trạm theo đúng ngưỡng, chu kỳ, hysteresis, RPC, rule chain. Phần gửi bù khi mất mạng mô tả hành vi **dự kiến** của firmware | ✅         |
| `docs/data-flow.html`: luồng dữ liệu, MQTT và HTTP, queue và rule engine, in-memory và Kafka                                                                     | ✅         |

## 9. Thứ tự làm đề xuất

1. `cp .env.example .env`, `docker compose up -d`, đăng nhập ThingsBoard, tạo device profile `flood-station` và provisioning key.
2. Chạy `flood-sim` với ThingsBoard thật: 1 trạm, rồi 50 trạm. Kiểm tra provisioning, RPC `getStatus/muteSiren/testSiren` và đổi `critical_cm` từ ThingsBoard (các mục 🟡 ở phần 3).
3. Kiểm tra backend/frontend hiển thị đúng 50 trạm. Tiêm lỗi `--fault ID:sensor:...` để thấy SENSOR_FAULT và `--fault ID:network:...` để thấy OFFLINE.
4. Rule chain: thêm node clear alarm và bỏ ngưỡng viết cứng (import và webhook đã xong).
5. Firmware trên Wokwi: thử gửi bù bằng cách gạt công tắc mất mạng giữa chừng trong VS Code (Wokwi CLI không gạt được công tắc khi đang chạy).
6. device-sim: RPC `setInterval`, `reboot`, đệm khi mất mạng (cùng thiết kế với firmware).
7. Backend: proxy RPC/attributes, API lịch sử. Frontend: trang chi tiết trạm, lịch sử cảnh báo, trang quản trị.
8. `tools/make_scenario.py` lấy mưa thật từ Open-Meteo, thay các kịch bản tự tạo; chuẩn bị kịch bản demo và `demo/station-demo.html` cho buổi vấn đáp.

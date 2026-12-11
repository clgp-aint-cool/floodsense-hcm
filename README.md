# FloodSense HCM — Trạm quan trắc & cảnh báo ngập đô thị TP.HCM

Đồ án cuối kỳ môn **Vật Lí cho Công Nghệ Thông Tin**.

FloodSense HCM là hệ thống IoT theo dõi ngập theo thời gian thực. Mỗi trạm đo mực nước (cảm biến siêu âm) và lượng mưa (gáo lật), tự phân loại mức ngập rồi gửi dữ liệu qua MQTT lên **ThingsBoard**. ThingsBoard lưu dữ liệu và chạy rule chain cảnh báo (Discord, còi/đèn tại trạm). Một web bản đồ hiển thị tình trạng toàn thành phố.

Hệ thống gồm **1 trạm ESP32** (`VN-HCM-W01`, firmware thật, phần cứng mô phỏng trên Wokwi) và **50 trạm giả lập** viết bằng Python để thử ở quy mô thành phố. Đồ án chỉ mô phỏng, không lắp trạm thật.

| Thành viên | MSSV |
|---|---|
| Hà Gia Linh | 22127231 |
| Cao Lê Gia Phú | 23127535 |
| Khưu Ngọc Ý Vy | 23127145 |

## Kiến trúc

```
ESP32 trên Wokwi ───────────┐
                             ├─ MQTT ─► ThingsBoard ─► Rule chain ─► Discord, lệnh còi/đèn
device-sim (50 trạm Python) ┘              │
                                            ▼ REST
                                    backend (FastAPI) ─► frontend (bản đồ React)
```

## Các thành phần

| Thư mục | Nội dung |
|---|---|
| `firmware/` | Firmware ESP32 gọn một file `src/main.cpp` (PlatformIO, Arduino): đo siêu âm, gáo mưa, LCD, đèn/còi, gửi MQTT, đổi ngưỡng và RPC từ ThingsBoard. Có `diagram.json` và `wokwi.toml` để chạy trên Wokwi. Hướng dẫn: [firmware/README.md](firmware/README.md). |
| `device-sim/` | Giả lập nhiều trạm, một file Python `flood_sim.py` (thư viện `paho-mqtt`): mô hình mưa và triều, lọc trung vị, phân mức ngập, kịch bản CSV, tạo lỗi có chủ đích (mất mạng, hỏng cảm biến). Danh sách trạm nằm trong `config/stations.json` (50 trạm giả lập; mục có `"source": "wokwi"` là trạm ESP32, device-sim bỏ qua). |
| `rule-chains/` | Rule chain ThingsBoard (JSON để import) cảnh báo ngập và mất kết nối qua Discord, kèm script Python để thử webhook. |
| `backend/` | API FastAPI đọc số đo mới nhất của các trạm từ ThingsBoard, đánh dấu trạm mất kết nối quá 2 phút; có REST và WebSocket `/ws/live`. Danh sách trạm lấy chung từ `device-sim/config/stations.json`. |
| `frontend/` | Web bản đồ React + Vite + Leaflet: vị trí và mức ngập từng trạm, danh sách trạm xếp theo mực nước. |
| `tools/` | `make_scenario.py`: sinh kịch bản mưa/triều từ dữ liệu thật cho device-sim. |
| `docs/` | Định hướng và kế hoạch thực hiện. |
| `report/` | Báo cáo LaTeX (XeLaTeX) và bản PDF. |
| `demo/` | Trang HTML mô phỏng hoạt động của một trạm. |
| `22127231_23127145_23127535/` | Bài nộp: slide thuyết trình (HTML) và báo cáo PDF. |

## Khởi chạy

### 1. Chạy all-in-one bằng Docker Compose

Yêu cầu: Docker và Docker Compose. Không cần cài Python, PlatformIO hay Node trên máy.

```bash
cp .env.example .env
docker compose up -d --build
```

Lệnh này bật ThingsBoard, backend, web và **50 trạm giả lập**. Service `tb-init` chạy một lần sau khi ThingsBoard sẵn sàng (lần đầu 1–3 phút) để:
- tạo device `VN-HCM-W01` cho trạm Wokwi với access token `WOKWI_DEVICE_TOKEN` (mặc định `VN-HCM-W01`);
- tạo device profile `flood-station` bật provisioning theo `TB_PROVISION_KEY`/`TB_PROVISION_SECRET`. Nếu đã có profile dùng key này thì giữ nguyên;
- import rule chain cảnh báo Discord (webhook lấy từ `DISCORD_WEBHOOK_URL`) và nối vào Root Rule Chain sau node *Save Timeseries*.

Khi `tb-init` xong, `device-sim` mới bắt đầu provision và gửi dữ liệu. Token của các trạm lưu trong `device-sim/.sim-state/`.

| Dịch vụ | Địa chỉ |
|---|---|
| ThingsBoard | http://localhost:8080 (`tenant@thingsboard.org` / `tenant`) |
| MQTT | `localhost:1883` |
| Backend | http://localhost:8000 |
| Web bản đồ | http://localhost:3000 |

Tùy chỉnh trong `.env`: `SIM_SCENARIO` (`heavy_rain.csv`, `normal.csv`, `rain_plus_tide.csv`), `SIM_SPEED` (mặc định 60), `SIM_COUNT` (mặc định 50).

Xem log: `docker compose logs -f tb-init device-sim`. Reset toàn bộ dữ liệu: `docker compose down -v && rm -rf device-sim/.sim-state`.

**Trạm ESP32 trên Wokwi (`VN-HCM-W01`)**, chọn một trong hai cách:

- **Wokwi trong VS Code (khuyên dùng):** build firmware bằng container, rồi mở `firmware/` trong VS Code và chọn *Wokwi: Start Simulator*. Firmware nối `host.wokwi.internal:1883`, tức ThingsBoard ở trên, qua Private IoT Gateway có sẵn trong extension.
  ```bash
  docker compose --profile wokwi run --rm firmware
  ```
- **Chạy không cần VS Code (cloud Wokwi):** mô phỏng chạy trên server của Wokwi nên cần mở tunnel public tới cổng MQTT. Đặt trong `.env`: `WOKWI_CLI_TOKEN` (lấy ở https://wokwi.com/dashboard/ci), `WOKWI_TUNNEL_PORT=41883`, `WOKWI_TB_HOST=bore.pub`, `WOKWI_TB_PORT=41883`, rồi chạy:
  ```bash
  docker compose --profile wokwi-cloud up -d --build
  ```
  Cách này mở cổng MQTT ra Internet qua `bore.pub` trong lúc chạy. Thiết bị lạ vẫn phải có provisioning key hoặc access token mới gửi được dữ liệu. Tắt bằng `docker compose --profile wokwi-cloud stop wokwi wokwi-tunnel`.

### 2. Giả lập trạm (device-sim) chạy trên máy, không qua Docker

Yêu cầu: Python ≥ 3.10.

```bash
pip install -r device-sim/requirements.txt
python device-sim/flood_sim.py --scenario device-sim/scenarios/heavy_rain.csv --count 50
```

`flood_sim.py` tự đọc `TB_PROVISION_KEY`/`TB_PROVISION_SECRET` từ `.env` ở thư mục gốc. Lần chạy đầu mỗi trạm tự provision và lưu access token vào `device-sim/.sim-state/`. Nếu reset ThingsBoard (xoá volume) thì xoá thư mục này để provision lại.

Một số tùy chọn (xem đủ bằng `--help`):
- `--dry-run`: không kết nối MQTT, chỉ in dữ liệu ra màn hình.
- `--speed 60`: tua nhanh kịch bản (1 giờ chạy trong 1 phút).
- `--fault VN-HCM-001:network:10:5`: tạo lỗi mất mạng ở phút 10, kéo dài 5 phút.

Chạy test: `python -m unittest discover device-sim`.

### 3. Firmware ESP32 trên Wokwi

Yêu cầu: PlatformIO và extension Wokwi cho VS Code.

```bash
cd firmware
pio run                 # build, đọc host ThingsBoard và access token từ ../.env
```

Mở thư mục `firmware/` trong VS Code, chọn *Wokwi: Start Simulator*. Kéo thanh khoảng cách của HC-SR04 để đổi mực nước, nhấn phím **r** để giả lập mưa, gạt công tắc để giả lập hỏng cảm biến. Firmware kết nối ThingsBoard trên máy qua `host.wokwi.internal`, cần Private IoT Gateway của Wokwi. Chi tiết mạch, RPC và xử lý sự cố: [firmware/README.md](firmware/README.md).

### 4. Chạy riêng backend / frontend khi phát triển

```bash
# backend
cd backend && pip install -r requirements.txt
uvicorn app.main:app --reload --port 8000

# frontend
cd frontend && npm install && npm run dev
```

## Giấy phép

Xem [LICENSE](LICENSE).

# FloodSense HCM — Trạm quan trắc & cảnh báo ngập đô thị TP.HCM

Đồ án cuối kỳ môn **Vật Lí cho Công Nghệ Thông Tin**.

FloodSense HCM là hệ thống IoT theo dõi ngập theo thời gian thực. Mỗi trạm đo mực nước (cảm biến siêu âm) và lượng mưa (gáo lật), tự phân loại mức ngập rồi gửi dữ liệu qua MQTT lên **ThingsBoard**. ThingsBoard lưu dữ liệu và chạy rule chain cảnh báo (Discord, còi/đèn tại trạm). Một web bản đồ hiển thị tình trạng toàn thành phố.

Hệ thống gồm **1 trạm ESP32** (`VN-HCM-W01`, firmware thật, phần cứng mô phỏng trên Wokwi) và **50 trạm giả lập** viết bằng C++ để thử ở quy mô thành phố. Đồ án chỉ mô phỏng, không lắp trạm thật.

| Thành viên | MSSV |
|---|---|
| Hà Gia Linh | 22127231 |
| Cao Lê Gia Phú | 23127535 |
| Khưu Ngọc Ý Vy | 23127145 |

## Kiến trúc

```
ESP32 trên Wokwi ─────────┐
                           ├─ MQTT ─► ThingsBoard ─► Rule chain ─► Discord, lệnh còi/đèn
device-sim (50 trạm C++) ──┘              │
                                          ▼ REST
                                  backend (FastAPI) ─► frontend (bản đồ React)
```

## Các thành phần

| Thư mục | Nội dung |
|---|---|
| `core/` | Lõi xử lý C++17 dùng chung cho firmware và giả lập: lọc nhiễu, phân loại mức ngập, máy trạng thái của trạm. Không phụ thuộc Arduino hay MQTT. |
| `firmware/` | Firmware ESP32 (PlatformIO, Arduino): đọc cảm biến, LCD, còi/đèn, provisioning, MQTT, RPC, bộ đệm gửi bù khi mất mạng. Có `diagram.json` và `wokwi.toml` để chạy trên Wokwi. Hướng dẫn: [firmware/README.md](firmware/README.md). |
| `device-sim/` | Giả lập nhiều trạm bằng C++: mô hình mưa và triều, kịch bản CSV, tạo lỗi có chủ đích (mất mạng, hỏng cảm biến). Danh sách trạm nằm trong `config/stations.json` (50 trạm giả lập; mục có `"source": "wokwi"` là trạm ESP32, device-sim bỏ qua). |
| `rule-chains/` | Rule chain ThingsBoard (JSON để import) cảnh báo ngập và mất kết nối qua Discord, kèm script Python để thử webhook. |
| `backend/` | API FastAPI đọc số đo mới nhất của các trạm từ ThingsBoard, đánh dấu trạm mất kết nối quá 2 phút; có REST và WebSocket `/ws/live`. Danh sách trạm lấy chung từ `device-sim/config/stations.json`. |
| `frontend/` | Web bản đồ React + Vite + Leaflet: vị trí và mức ngập từng trạm, danh sách trạm xếp theo mực nước. |
| `tools/` | `make_scenario.py`: sinh kịch bản mưa/triều từ dữ liệu thật cho device-sim. |
| `docs/` | Định hướng và kế hoạch thực hiện. |
| `report/` | Báo cáo LaTeX (XeLaTeX) và bản PDF. |
| `demo/` | Trang HTML mô phỏng hoạt động của một trạm. |
| `22127231_23127145_23127535/` | Bài nộp: slide thuyết trình (HTML) và báo cáo PDF. |

## Khởi chạy

### 1. Hạ tầng (ThingsBoard + backend + frontend)

Yêu cầu: Docker và Docker Compose.

```bash
cp .env.example .env
docker compose up -d
```

| Dịch vụ | Địa chỉ |
|---|---|
| ThingsBoard | http://localhost:8080 (`tenant@thingsboard.org` / `tenant`), lần đầu mất 1–3 phút để khởi tạo |
| MQTT | `localhost:1883` |
| Backend | http://localhost:8000 |
| Web bản đồ | http://localhost:3000 |

Sau đó trong ThingsBoard:
1. Tạo Device Profile `flood-station`, bật provisioning, chép key/secret vào `.env`.
2. Import `rule-chains/tb_flood_discord_alarm_rule_chain.json` và điền webhook Discord.

### 2. Giả lập trạm (device-sim)

Yêu cầu: CMake ≥ 3.16 và trình biên dịch C++17. Thư viện JSON và Paho MQTT được tải tự động khi build.

```bash
cmake -S device-sim -B build
cmake --build build -j
cd device-sim && ../build/flood-sim --scenario scenarios/heavy_rain.csv --count 50
```

`flood-sim` tự đọc `TB_PROVISION_KEY`/`TB_PROVISION_SECRET` từ `.env` ở thư mục gốc. Lần chạy đầu mỗi trạm tự provision và lưu access token vào `device-sim/.sim-state/`. Nếu reset ThingsBoard (xoá volume) thì xoá thư mục này để provision lại.

Một số tùy chọn (xem đủ bằng `--help`):
- `--dry-run`: không kết nối MQTT, chỉ in dữ liệu ra màn hình.
- `--speed 60`: tua nhanh kịch bản (1 giờ chạy trong 1 phút).
- `--fault VN-HCM-001:network:10:5`: tạo lỗi mất mạng ở phút 10, kéo dài 5 phút.

Chạy test: `ctest --test-dir build`.

### 3. Firmware ESP32 trên Wokwi

Yêu cầu: PlatformIO và extension Wokwi cho VS Code.

```bash
cd firmware
pio run                 # build, đọc host ThingsBoard và provisioning key từ ../.env
```

Mở thư mục `firmware/` trong VS Code, chọn *Wokwi: Start Simulator*. Kéo thanh khoảng cách của HC-SR04 để đổi mực nước, nhấn phím **r** để giả lập mưa, gạt hai công tắc để giả lập mất mạng / hỏng cảm biến. Firmware kết nối ThingsBoard trên máy qua `host.wokwi.internal`, cần Private IoT Gateway của Wokwi. Chi tiết mạch, RPC và xử lý sự cố: [firmware/README.md](firmware/README.md).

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

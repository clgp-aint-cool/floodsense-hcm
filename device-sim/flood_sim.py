#!/usr/bin/env python3
"""flood-sim: giả lập N trạm quan trắc ngập gửi telemetry MQTT lên ThingsBoard.

Mỗi trạm chạy một luồng riêng:
  kịch bản mưa/triều (CSV) -> mô hình bể chứa -> cảm biến siêu âm có nhiễu -> lọc trung vị 5
  -> phân mức SAFE/ALERT/WARNING/CRITICAL (có trễ 2 cm) -> gửi theo chu kỳ của mức đó.
Cùng tập lệnh với firmware ESP32: RPC getStatus/muteSiren/testSiren, shared attributes
alert_cm/warning_cm/critical_cm. Trạm có "source" khác "simulator" (vd. "wokwi") bị bỏ qua.

  python flood_sim.py --scenario scenarios/heavy_rain.csv --speed 60 --count 50
  python flood_sim.py --dry-run --count 2 --speed 600     # không cần ThingsBoard
"""
import argparse, bisect, json, os, random, secrets, signal, statistics, sys, threading, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
LEVELS = ["SAFE", "ALERT", "WARNING", "CRITICAL"]
REPORT_SEC = {"SAFE": 30, "ALERT": 10, "WARNING": 5, "CRITICAL": 2, "SENSOR_FAULT": 2}
HYSTERESIS_CM, MAX_READ_ERRORS, TIMEOUT_RATE = 2.0, 5, 0.01
BLIND_ZONE_CM, MAX_RANGE_CM = 25.0, 450.0
stop = threading.Event()
print_lock = threading.Lock()


def log(dev, msg):
    with print_lock:
        print(f"[{dev}] {msg}", flush=True)


def load_dotenv():
    """Nạp .env ở thư mục hiện tại hoặc thư mục gốc repo; biến đã export được ưu tiên."""
    for path in (Path(".env"), HERE.parent / ".env"):
        if path.is_file():
            for line in path.read_text().splitlines():
                key, eq, val = line.strip().removeprefix("export ").partition("=")
                if eq and key and not key.startswith("#") and val:
                    os.environ.setdefault(key, val.strip("'\""))
            return


class Scenario:
    """Kịch bản CSV minute,rain_mm_h,tide_m; nội suy tuyến tính giữa các mốc, chạy vòng lặp."""

    def __init__(self, path):
        rows = []
        for line in Path(path).read_text().splitlines():
            if line and not line.startswith(("#", "minute")):
                rows.append(tuple(float(x) for x in line.split(",")[:3]))
        if not rows:
            raise SystemExit(f"Kịch bản rỗng: {path}")
        self.rows = sorted(rows)
        self.minutes = [r[0] for r in self.rows]
        self.duration = self.rows[-1][0]

    def at(self, minute):
        i = bisect.bisect_right(self.minutes, minute)
        if i == 0:
            return self.rows[0][1:]
        if i == len(self.rows):
            return self.rows[-1][1:]
        (m0, r0, t0), (m1, r1, t1) = self.rows[i - 1], self.rows[i]
        k = (minute - m0) / (m1 - m0)
        return r0 + k * (r1 - r0), t0 + k * (t1 - t0)


def classify(cm, th, prev):
    raw = lambda v: 3 if v >= th["critical_cm"] else 2 if v >= th["warning_cm"] else 1 if v >= th["alert_cm"] else 0
    p = LEVELS.index(prev) if prev in LEVELS else 0
    lv = raw(cm)
    return LEVELS[lv if lv >= p else raw(cm + HYSTERESIS_CM)]  # chỉ hạ mức khi nước rút thêm 2 cm


class Station:
    def __init__(self, cfg, args, scenario):
        self.cfg, self.args, self.scenario = cfg, args, scenario
        self.id = cfg["device_id"]
        h = cfg.get("hydro", {})
        self.k_rain, self.k_drain = h.get("k_rain", 0.5), h.get("k_drain", 1.0)
        self.k_tide, self.tide_t0 = h.get("k_tide", 15.0), h.get("tide_threshold_m", 1.3)
        self.level = h.get("initial_level_cm", 0.0)      # mực nước "thật" của mô hình
        self.mount = cfg.get("sensor", {}).get("mount_height_cm", 200.0)
        self.rng = random.Random(self.id)
        self.th = {"alert_cm": 20.0, "warning_cm": 35.0, "critical_cm": 50.0}
        self.faults = [f for f in args.fault if f[0] == self.id]
        self.minute, self.window, self.errors = 0.0, [], 0
        self.measured, self.raw, self.rain = 0.0, 0.0, 0.0
        self.status, self.reported, self.last_report = "SAFE", None, 0.0
        self.muted, self.net_cut, self.lock = False, False, threading.Lock()
        self.client = None

    # ---------- mô phỏng ----------
    def fault(self, kind):
        return any(k == kind and start <= self.minute < start + dur for _, k, start, dur in self.faults)

    def step(self, dt_sec):
        dt_min = dt_sec * self.args.speed / 60
        self.minute = (self.minute + dt_min) % max(self.scenario.duration, 1e-9)
        self.rain, tide = self.scenario.at(self.minute)
        hours = dt_min / 60
        while hours > 0:  # Euler, bước con ≤ 30 s để ổn định khi tua nhanh
            h = min(hours, 1 / 120)
            inflow = self.k_rain * self.rain + self.k_tide * max(0.0, tide - self.tide_t0)
            self.level = max(0.0, self.level + (inflow - self.k_drain * self.level) * h)
            hours -= h

        distance = self.mount - self.level
        ok = not self.fault("sensor") and self.rng.random() >= TIMEOUT_RATE and BLIND_ZONE_CM <= distance <= MAX_RANGE_CM
        if ok:
            self.errors, self.raw = 0, round(distance + self.rng.gauss(0, 0.5), 1)
            self.window = (self.window + [self.raw])[-5:]
            self.measured = max(0.0, self.mount - statistics.median(self.window))
        else:
            self.errors += 1
        if self.errors >= MAX_READ_ERRORS:
            self.status = "SENSOR_FAULT"
        else:
            self.status = classify(self.measured, self.th, self.status)

    def due(self, now):
        return self.reported is None or self.status != self.reported or now - self.last_report >= REPORT_SEC[self.status]

    def telemetry(self, now):
        elapsed_h = (now - self.last_report) / 3600 if self.reported else 0
        c = self.cfg
        road = c.get("parent_type", "ROAD") == "ROAD"
        return {"ts": int(now * 1000), "values": {
            "device_id": self.id, "source": "simulator", "device_name": c.get("device_name", self.id),
            "parent_id": c.get("parent_id", ""), "parent_name": c.get("parent_name", ""),
            "parent_type": c.get("parent_type", "ROAD"),
            "road_id": c.get("parent_id") if road else None, "road_name": c.get("parent_name") if road else None,
            "station_node": c.get("station_node", ""), "segment_idx": c.get("segment_idx", 0),
            "district": c.get("district", ""), "latitude": c["latitude"], "longitude": c["longitude"],
            "water_level_cm": round(self.measured, 1), "distance_raw_cm": self.raw,
            "rainfall_mm": round(self.rain, 1),                      # cường độ mưa mm/h
            "rain_since_last_mm": round(self.rain * elapsed_h, 1),
            "sensor_fault": self.status == "SENSOR_FAULT", "status": self.status}}

    # ---------- ThingsBoard ----------
    def token(self):
        """Access token: đọc từ state-dir, chưa có thì xin qua device provisioning MQTT."""
        key, secret = os.environ.get("TB_PROVISION_KEY"), os.environ.get("TB_PROVISION_SECRET")
        if not key:
            log(self.id, "thiếu TB_PROVISION_KEY — dùng device_id làm access token")
            return self.id
        path = Path(self.args.state_dir) / f"{self.id}.token"
        if path.is_file() and path.read_text().strip():
            return path.read_text().strip()
        import paho.mqtt.client as mqtt
        got, done = {}, threading.Event()
        c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"{self.id}-provision")
        c.username_pw_set("provision")
        c.on_connect = lambda cl, *_: cl.subscribe("/provision/response", 1)
        c.on_subscribe = lambda cl, *_: cl.publish("/provision/request", json.dumps({
            "deviceName": self.id, "provisionDeviceKey": key, "provisionDeviceSecret": secret,
            "credentialsType": "ACCESS_TOKEN", "token": secrets.token_hex(10)}), 1)
        c.on_message = lambda cl, u, m: (got.update(json.loads(m.payload)), done.set())
        c.connect(self.args.host, self.args.port)
        c.loop_start()
        done.wait(15)
        c.loop_stop()
        c.disconnect()
        if got.get("status") != "SUCCESS":
            log(self.id, f"provision thất bại: {got or 'hết thời gian chờ'}")
            return None
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(got["credentialsValue"] + "\n")
        return got["credentialsValue"]

    def on_connect(self, client, _u, _f, rc, _p=None):
        if rc != 0:
            return log(self.id, f"MQTT từ chối kết nối: {rc}")
        log(self.id, f"đã kết nối MQTT {self.args.host}:{self.args.port}")
        client.subscribe([("v1/devices/me/rpc/request/+", 1), ("v1/devices/me/attributes", 1)])
        c = self.cfg
        client.publish("v1/devices/me/attributes", json.dumps({
            "firmware": "flood-sim-py/1.0", "mount_height_cm": self.mount, "latitude": c["latitude"],
            "longitude": c["longitude"], "district": c.get("district", ""), "station_node": c.get("station_node", "")}), 1)

    def on_message(self, client, _u, msg):
        body = json.loads(msg.payload or b"{}")
        with self.lock:
            if msg.topic.startswith("v1/devices/me/rpc/request/"):
                method, params = body.get("method"), body.get("params")
                if method == "getStatus":
                    resp = {"status": self.status, "water_level_cm": round(self.measured, 1), "scenario_minute": round(self.minute, 1)}
                elif method == "muteSiren":
                    self.muted = params if isinstance(params, bool) else True
                    resp = {"ok": True}
                elif method == "testSiren":
                    log(self.id, "RPC testSiren: bật còi thử 3 giây")
                    resp = {"ok": True}
                else:
                    resp = {"error": f"unknown method {method}"}
                client.publish(msg.topic.replace("request", "response"), json.dumps(resp), 1)
            else:
                new = {**self.th, **{k: float(v) for k, v in body.get("shared", body).items() if k in self.th}}
                if new != self.th and 0 < new["alert_cm"] < new["warning_cm"] < new["critical_cm"]:
                    self.th = new
                    log(self.id, f"ngưỡng mới: {new}")

    def run(self):
        if not self.args.dry_run:
            import paho.mqtt.client as mqtt
            tok = None
            while not stop.is_set() and not (tok := self.token()):
                stop.wait(5)
            self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=self.id)
            self.client.username_pw_set(tok)
            self.client.on_connect, self.client.on_message = self.on_connect, self.on_message
            self.client.reconnect_delay_set(1, 60)
            self.client.connect_async(self.args.host, self.args.port)
            self.client.loop_start()

        while not stop.is_set():
            started = time.time()
            with self.lock:
                before = self.status
                self.step(1.0)
                if self.status != before:
                    log(self.id, f"{before} -> {self.status} ({self.measured:.1f} cm)")
                net_down = self.fault("network")
                if self.client and net_down != self.net_cut:  # tiêm lỗi mất mạng / hết lỗi thì nối lại
                    self.net_cut = net_down
                    log(self.id, "tiêm lỗi: mất mạng" if net_down else "hết lỗi mạng, kết nối lại")
                    try:
                        self.client.disconnect() if net_down else self.client.reconnect()
                    except OSError as e:
                        log(self.id, f"kết nối lại thất bại: {e}")
                if self.due(started) and (self.args.dry_run or (self.client and self.client.is_connected())):
                    payload = self.telemetry(started)
                    if self.args.dry_run:
                        if not self.args.quiet:
                            log(self.id, json.dumps(payload["values"], ensure_ascii=False))
                    else:
                        self.client.publish("v1/devices/me/telemetry", json.dumps(payload), 1)
                    self.reported, self.last_report = self.status, started
            stop.wait(max(0.0, 1.0 - (time.time() - started)))
        if self.client:
            self.client.loop_stop()
            self.client.disconnect()


def parse_fault(spec):
    """DEVICE:sensor|network:START_MIN[:DURATION_MIN] (phút theo kịch bản)."""
    p = spec.split(":")
    if len(p) < 3 or p[1] not in ("sensor", "network"):
        raise argparse.ArgumentTypeError(f"sai cú pháp --fault: {spec}")
    return p[0], p[1], float(p[2]), float(p[3]) if len(p) > 3 else float("inf")


def main():
    load_dotenv()
    ap = argparse.ArgumentParser(description="Giả lập trạm quan trắc ngập gửi MQTT lên ThingsBoard")
    ap.add_argument("--config", default=HERE / "config/stations.json")
    ap.add_argument("--scenario", default=HERE / "scenarios/heavy_rain.csv")
    ap.add_argument("--count", type=int, default=0, help="số trạm chạy (mặc định tất cả)")
    ap.add_argument("--only", default="", help="ID[,ID...] chỉ chạy các trạm này")
    ap.add_argument("--host", default=os.environ.get("TB_MQTT_HOST", "localhost"))
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--speed", type=float, default=60, help="tua nhanh kịch bản, 60 = 1 giờ/1 phút")
    ap.add_argument("--fault", type=parse_fault, action="append", default=[])
    ap.add_argument("--state-dir", default=HERE / ".sim-state", help="nơi lưu access token")
    ap.add_argument("--dry-run", action="store_true", help="không kết nối MQTT, in payload")
    ap.add_argument("--quiet", action="store_true", help="dry-run nhưng không in payload")
    args = ap.parse_args()
    args.dry_run |= args.quiet

    stations = [s for s in json.loads(Path(args.config).read_text()) if s.get("source", "simulator") == "simulator"]
    if args.only:
        stations = [s for s in stations if s["device_id"] in args.only.split(",")]
    if args.count:
        stations = stations[: args.count]
    scenario = Scenario(args.scenario)
    print(f"flood-sim: {len(stations)} trạm, kịch bản {Path(args.scenario).name} ({scenario.duration:g} phút, x{args.speed:g}), "
          + ("dry-run" if args.dry_run else f"MQTT {args.host}:{args.port}"), flush=True)

    for sig in (signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, lambda *_: stop.set())
    threads = [threading.Thread(target=Station(s, args, scenario).run, daemon=True) for s in stations]
    for t in threads:
        t.start()
    while any(t.is_alive() for t in threads):
        for t in threads:
            t.join(0.5)
    print("flood-sim: đã dừng")


if __name__ == "__main__":
    sys.exit(main())

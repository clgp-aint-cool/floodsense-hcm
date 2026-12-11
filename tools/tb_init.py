"""Cấu hình ThingsBoard lần đầu cho FloodSense HCM (chạy được nhiều lần, không tạo trùng).

1. Chờ ThingsBoard sẵn sàng rồi đăng nhập bằng tài khoản tenant.
2. Tạo/cập nhật Device Profile "flood-station" bật provisioning (key/secret lấy từ biến môi trường),
   để device-sim và firmware ESP32 tự tạo device.
3. Tạo device trạm Wokwi (WOKWI_DEVICE_ID) với access token WOKWI_DEVICE_TOKEN cho firmware ESP32.
4. Import rule chain cảnh báo Discord (rule-chains/*.json) nếu chưa có, điền webhook từ DISCORD_WEBHOOK_URL.
5. Nối root rule chain: Save Timeseries --Success--> rule chain cảnh báo.

Chỉ dùng thư viện chuẩn của Python. docker compose chạy script này trong service `tb-init`.
Chạy tay: TB_URL=http://localhost:8080 python3 tools/tb_init.py
"""
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

TB_URL = os.environ.get("TB_URL", "http://thingsboard:9090").rstrip("/")
USER = os.environ.get("TB_TENANT_USER") or "tenant@thingsboard.org"
PASSWORD = os.environ.get("TB_TENANT_PASSWORD") or "tenant"
PROFILE_NAME = os.environ.get("TB_PROFILE_NAME", "flood-station")
PROVISION_KEY = os.environ.get("TB_PROVISION_KEY", "")
PROVISION_SECRET = os.environ.get("TB_PROVISION_SECRET", "")
WEBHOOK = os.environ.get("DISCORD_WEBHOOK_URL", "")
RULE_CHAIN_FILE = os.environ.get("RULE_CHAIN_FILE", "/rule-chains/tb_flood_discord_alarm_rule_chain.json")
WOKWI_DEVICE_ID = os.environ.get("WOKWI_DEVICE_ID") or "VN-HCM-W01"
WOKWI_DEVICE_TOKEN = os.environ.get("WOKWI_DEVICE_TOKEN") or WOKWI_DEVICE_ID
WAIT_SEC = int(os.environ.get("TB_WAIT_SEC", "600"))

TS_NODE = "org.thingsboard.rule.engine.telemetry.TbMsgTimeseriesNode"
INPUT_NODE = "org.thingsboard.rule.engine.flow.TbRuleChainInputNode"
REST_NODE = "org.thingsboard.rule.engine.rest.TbRestApiCallNode"

token = None


def log(msg):
    print(f"[tb-init] {msg}", flush=True)


def call(method, path, body=None):
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(TB_URL + path, data=data, method=method)
    req.add_header("Content-Type", "application/json")
    if token:
        req.add_header("X-Authorization", f"Bearer {token}")
    try:
        with urllib.request.urlopen(req, timeout=15) as resp:
            raw = resp.read()
            return json.loads(raw) if raw else None
    except urllib.error.HTTPError as e:
        if path != "/api/auth/login":
            detail = e.read().decode(errors="replace")[:300]
            sys.exit(f"[tb-init] {method} {path} -> HTTP {e.code}: {detail}")
        raise


def login():
    global token
    deadline = time.time() + WAIT_SEC
    while True:
        try:
            token = call("POST", "/api/auth/login", {"username": USER, "password": PASSWORD})["token"]
            log(f"đăng nhập {TB_URL} thành công")
            return
        except urllib.error.HTTPError as e:
            if e.code in (401, 403):
                sys.exit(f"[tb-init] ThingsBoard từ chối tài khoản {USER}. Kiểm tra TB_TENANT_USER/PASSWORD.")
            err = f"HTTP {e.code}"
        except (urllib.error.URLError, OSError) as e:
            err = type(e).__name__
        if time.time() > deadline:
            sys.exit(f"[tb-init] ThingsBoard chưa sẵn sàng sau {WAIT_SEC} s ({err})")
        log(f"chờ ThingsBoard khởi động ({err})...")
        time.sleep(10)


def find(path, name):
    q = urllib.parse.quote(name)
    for item in call("GET", f"{path}?pageSize=100&page=0&textSearch={q}")["data"]:
        if item["name"] == name:
            return item
    return None


def ensure_profile():
    if not PROVISION_KEY or not PROVISION_SECRET:
        sys.exit("[tb-init] thiếu TB_PROVISION_KEY / TB_PROVISION_SECRET")
    # Provisioning key là duy nhất trong tenant: nếu đã có profile (kể cả tên khác) dùng key này thì dùng lại nó.
    profiles = call("GET", "/api/deviceProfiles?pageSize=100&page=0")["data"]
    info = (next((p for p in profiles if p.get("provisionDeviceKey") == PROVISION_KEY), None)
            or next((p for p in profiles if p["name"] == PROFILE_NAME), None))
    if info:
        profile = info
    else:
        profile = {"name": PROFILE_NAME, "type": "DEFAULT", "transportType": "DEFAULT",
                   "description": "Trạm quan trắc ngập FloodSense HCM",
                   "profileData": {"configuration": {"type": "DEFAULT"},
                                   "transportConfiguration": {"type": "DEFAULT"}}}
    current = (profile.get("profileData") or {}).get("provisionConfiguration") or {}
    if (info and profile.get("provisionType") == "ALLOW_CREATE_NEW_DEVICES"
            and profile.get("provisionDeviceKey") == PROVISION_KEY
            and current.get("provisionDeviceSecret") == PROVISION_SECRET):
        log(f'device profile "{profile["name"]}" đã bật provisioning với key này, giữ nguyên')
        return profile["id"]
    profile["provisionType"] = "ALLOW_CREATE_NEW_DEVICES"
    profile["provisionDeviceKey"] = PROVISION_KEY
    profile["profileData"]["provisionConfiguration"] = {
        "type": "ALLOW_CREATE_NEW_DEVICES", "provisionDeviceSecret": PROVISION_SECRET}
    saved = call("POST", "/api/deviceProfile", profile)
    log(f'{"cập nhật" if info else "tạo"} device profile "{profile["name"]}" (bật provisioning)')
    return saved["id"]


def ensure_wokwi_device(profile_id):
    """Trạm ESP32 trên Wokwi không tự provision: tạo sẵn device với access token cố định."""
    q = urllib.parse.quote(WOKWI_DEVICE_ID)
    try:
        device = call("GET", f"/api/tenant/devices?deviceName={q}")
    except SystemExit:  # ThingsBoard trả 404 khi chưa có device
        device = None
    if not device:
        device = call("POST", f"/api/device?accessToken={urllib.parse.quote(WOKWI_DEVICE_TOKEN)}",
                      {"name": WOKWI_DEVICE_ID, "label": "Trạm Wokwi (ESP32)", "deviceProfileId": profile_id})
        log(f"tạo device {WOKWI_DEVICE_ID} cho trạm Wokwi")
        return
    creds = call("GET", f"/api/device/{device['id']['id']}/credentials")
    if creds.get("credentialsType") == "ACCESS_TOKEN" and creds.get("credentialsId") == WOKWI_DEVICE_TOKEN:
        log(f"device {WOKWI_DEVICE_ID} đã có, giữ nguyên")
        return
    creds.update({"credentialsType": "ACCESS_TOKEN", "credentialsId": WOKWI_DEVICE_TOKEN, "credentialsValue": None})
    call("POST", "/api/device/credentials", creds)
    log(f"đặt lại access token của {WOKWI_DEVICE_ID} theo WOKWI_DEVICE_TOKEN")


def ensure_alert_chain():
    with open(RULE_CHAIN_FILE, encoding="utf-8") as f:
        exported = json.load(f)
    name = exported["ruleChain"]["name"]
    existing = find("/api/ruleChains", name)
    if existing:
        chain_id = existing["id"]["id"]
        log(f'rule chain "{name}" đã có, giữ nguyên')
        if WEBHOOK:
            meta = call("GET", f"/api/ruleChain/{chain_id}/metadata")
            changed = False
            for node in meta["nodes"]:
                if node["type"] == REST_NODE and node["configuration"].get("restEndpointUrlPattern") != WEBHOOK:
                    node["configuration"]["restEndpointUrlPattern"] = WEBHOOK
                    changed = True
            if changed:
                call("POST", "/api/ruleChain/metadata", meta)
                log("cập nhật webhook Discord theo DISCORD_WEBHOOK_URL")
        return chain_id

    chain = call("POST", "/api/ruleChain", {"name": name, "type": "CORE", "debugMode": False,
                                            "additionalInfo": exported["ruleChain"].get("additionalInfo")})
    chain_id = chain["id"]["id"]
    meta = exported["metadata"]
    for node in meta["nodes"]:
        node.pop("id", None)
        node.pop("ruleChainId", None)
        if node["type"] == REST_NODE and WEBHOOK:
            node["configuration"]["restEndpointUrlPattern"] = WEBHOOK
    meta["ruleChainId"] = {"entityType": "RULE_CHAIN", "id": chain_id}
    call("POST", "/api/ruleChain/metadata", meta)
    log(f'import rule chain "{name}"' + ("" if WEBHOOK else " (DISCORD_WEBHOOK_URL trống: giữ webhook trong file JSON)"))
    return chain_id


def link_root(chain_id):
    roots = [c for c in call("GET", "/api/ruleChains?pageSize=100&page=0")["data"] if c.get("root")]
    if not roots:
        sys.exit("[tb-init] không tìm thấy root rule chain")
    root_id = roots[0]["id"]["id"]
    meta = call("GET", f"/api/ruleChain/{root_id}/metadata")
    nodes = meta["nodes"]
    for node in nodes:
        if node["type"] == INPUT_NODE and node["configuration"].get("ruleChainId") == chain_id:
            log("root rule chain đã nối sang rule chain cảnh báo")
            return
    ts_idx = next((i for i, n in enumerate(nodes) if n["type"] == TS_NODE), None)
    if ts_idx is None:
        sys.exit("[tb-init] root rule chain không có node Save Timeseries")
    ts_layout = nodes[ts_idx].get("additionalInfo") or {}
    nodes.append({
        "type": INPUT_NODE, "name": "HCM Flood Discord Alert", "debugMode": False,
        "configuration": {"ruleChainId": chain_id, "forwardMsgToDefaultRuleChain": False},
        "additionalInfo": {"layoutX": ts_layout.get("layoutX", 800) + 300,
                           "layoutY": ts_layout.get("layoutY", 150)},
    })
    meta.setdefault("connections", []).append(
        {"fromIndex": ts_idx, "toIndex": len(nodes) - 1, "type": "Success"})
    call("POST", "/api/ruleChain/metadata", meta)
    log("nối root rule chain: Save Timeseries -> HCM Flood Discord Alert")


def main():
    login()
    ensure_wokwi_device(ensure_profile())
    link_root(ensure_alert_chain())
    log("xong")


if __name__ == "__main__":
    main()

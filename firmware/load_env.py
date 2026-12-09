# PlatformIO pre-script: đọc ../.env (và biến môi trường) rồi truyền cấu hình trạm vào firmware
# bằng -D, để không phải ghi host, provisioning key/secret vào mã nguồn. Xem src/config.h.
import os

Import("env")  # noqa: F821 (do PlatformIO cung cấp)

# biến trong .env -> macro trong config.h
STRING_KEYS = {
    "WOKWI_TB_HOST": "TB_HOST",
    "WOKWI_WIFI_SSID": "WIFI_SSID",
    "WOKWI_WIFI_PASS": "WIFI_PASS",
    "WOKWI_DEVICE_ID": "DEVICE_ID",
    "TB_PROVISION_KEY": "TB_PROVISION_KEY",
    "TB_PROVISION_SECRET": "TB_PROVISION_SECRET",
}
INT_KEYS = {"WOKWI_TB_PORT": "TB_PORT"}


def read_dotenv(path):
    values = {}
    if not os.path.isfile(path):
        return values
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            key, value = line.split("=", 1)
            value = value.strip()
            if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
                value = value[1:-1]
            values[key.strip()] = value
    return values


project_dir = env.subst("$PROJECT_DIR")  # noqa: F821
config = read_dotenv(os.path.join(project_dir, "..", ".env"))
config.update({k: v for k, v in os.environ.items() if k in STRING_KEYS or k in INT_KEYS})

defines = []
for key, macro in STRING_KEYS.items():
    if config.get(key):
        defines.append((macro, env.StringifyMacro(config[key])))  # noqa: F821
for key, macro in INT_KEYS.items():
    value = config.get(key, "")
    if value:
        if not value.isdigit():
            raise SystemExit(f"{key}={value!r} phải là số cổng")
        defines.append((macro, value))

env.Append(CPPDEFINES=defines)  # noqa: F821
shown = ", ".join(m for m, _ in defines if m != "TB_PROVISION_SECRET") or "không có"
print(f"[load_env] cấu hình từ .env: {shown}")

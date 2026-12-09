#!/bin/bash
# Chạy firmware/src trên máy tính với phần cứng, WiFi, MQTT và ThingsBoard giả lập (thư mục mock/).
# Hai cấu hình: không có provisioning key (token = DEVICE_ID) và có provisioning key.
# Cần: trình biên dịch C++17 (clang/gcc) và đã chạy `pio run` một lần để có ArduinoJson trong .pio/libdeps.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
FW=$(cd "$HERE/.." && pwd)
CORE=$(cd "$FW/../core" && pwd)
JSON="$FW/.pio/libdeps/esp32dev/ArduinoJson/src"
OUT="$FW/.pio/host_test"
if [ ! -f "$JSON/ArduinoJson.h" ]; then
  echo "Chưa có ArduinoJson: chạy 'pio run' trong firmware/ trước." >&2
  exit 2
fi
mkdir -p "$OUT"
FLAGS=(-std=c++17 -g -O1 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function
  -fsanitize=undefined -fno-sanitize-recover=undefined
  -Dgettimeofday=mock_gettimeofday -DARDUINOJSON_USE_LONG_LONG=1
  -I"$HERE/mock" -I"$CORE/include" -I"$JSON")
CXX=${CXX:-c++}
"$CXX" "${FLAGS[@]}" "$HERE/fw_test.cpp" "$CORE"/src/*.cpp -o "$OUT/fw_test"
"$CXX" "${FLAGS[@]}" -DPROVISION_SCENARIO -DTB_PROVISION_KEY='"key-123"' -DTB_PROVISION_SECRET='"secret-456"' \
  "$HERE/fw_test.cpp" "$CORE"/src/*.cpp -o "$OUT/fw_test_prov"
echo "--- kịch bản chính"; "$OUT/fw_test" || r1=$?
echo "--- kịch bản provisioning"; "$OUT/fw_test_prov" || r2=$?
exit $(( ${r1:-0} + ${r2:-0} ))

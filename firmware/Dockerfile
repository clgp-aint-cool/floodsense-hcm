# Build firmware ESP32 bằng PlatformIO trong container, không cần cài PlatformIO trên máy.
# docker compose gắn ./firmware và ./core vào /work, nên firmware.bin nằm lại trong
# firmware/.pio/build/esp32dev/ cho Wokwi (VS Code hoặc wokwi-cli) dùng.
FROM python:3.12-slim
RUN apt-get update && apt-get install -y --no-install-recommends git \
    && rm -rf /var/lib/apt/lists/* \
    && pip install --no-cache-dir "platformio==6.1.*"
WORKDIR /work/firmware
CMD ["pio", "run"]

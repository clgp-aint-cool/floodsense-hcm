# Chạy trạm ESP32 trên cloud của Wokwi bằng wokwi-cli (không cần VS Code).
# Cần WOKWI_CLI_TOKEN (https://wokwi.com/dashboard/ci). Firmware phải được build với
# WOKWI_TB_HOST/WOKWI_TB_PORT trỏ tới tunnel public, vì mô phỏng chạy trên cloud.
FROM debian:bookworm-slim
ARG WOKWI_CLI_VERSION=v0.29.1
ARG TARGETARCH
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates curl \
    && rm -rf /var/lib/apt/lists/* \
    && case "$TARGETARCH" in arm64) arch=arm64 ;; *) arch=x64 ;; esac \
    && curl -fsSL -o /usr/local/bin/wokwi-cli \
        "https://github.com/wokwi/wokwi-cli/releases/download/${WOKWI_CLI_VERSION}/wokwi-cli-linuxstatic-${arch}" \
    && chmod +x /usr/local/bin/wokwi-cli
WORKDIR /work/firmware
# --timeout 0: chạy đến khi dừng container.
CMD ["wokwi-cli", ".", "--timeout", "0"]

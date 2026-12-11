# device-sim: trạm giả lập (Python) gửi MQTT lên ThingsBoard.  docker build device-sim
FROM python:3.12-alpine
RUN pip install --no-cache-dir "paho-mqtt>=2,<3"
WORKDIR /app
COPY flood_sim.py ./
COPY config/ config/
COPY scenarios/ scenarios/
# Token của từng trạm lưu ở /state (gắn volume để không phải provision lại mỗi lần chạy).
VOLUME /state
ENTRYPOINT ["python", "-u", "flood_sim.py", "--state-dir", "/state"]

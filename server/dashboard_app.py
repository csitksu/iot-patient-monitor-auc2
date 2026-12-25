"""Lightweight real-time Web Dashboard for Remote Patient Monitoring (Flask + MQTT).

Displays live HR (ECG/PPG), SpO2, Wi-Fi RSSI, SOS emergency banner,
and recent telemetry history table.
"""
import json
import os
import threading
from collections import deque
from datetime import datetime
from flask import Flask, jsonify, Response
import paho.mqtt.client as mqtt

MQTT_BROKER = os.getenv("MQTT_BROKER", "broker.hivemq.com")
MQTT_PORT = int(os.getenv("MQTT_PORT", "1883"))
TOPIC_PREFIX = os.getenv("TOPIC_PREFIX", "rpm")

app = Flask(__name__)
lock = threading.Lock()
latest_vital = {"patient_id": "P01", "hr_ecg": 0, "hr_ppg": 0, "spo2": 0, "alert": "WAITING", "rssi": 0, "updated": "-"}
history = deque(maxlen=60)
sos_events = deque(maxlen=20)

HTML_PAGE = """<!DOCTYPE html>
<html lang="th"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>IoT Remote Patient Monitor</title>
<style>
  body { font-family: system-ui, sans-serif; margin: 20px; background: #f4f7fa; color: #1b2838; }
  h1 { color: #1b365d; margin-bottom: 6px; }
  .sub { color: #5c6f84; font-size: 13px; margin-bottom: 18px; }
  .banner { display: none; background: #c83226; color: #fff; padding: 14px; border-radius: 8px; font-weight: bold; margin-bottom: 16px; }
  .cards { display: grid; grid-template-columns: repeat(auto-fit, minmax(180px, 1fr)); gap: 14px; margin-bottom: 20px; }
  .card { background: #fff; border-radius: 10px; padding: 16px; box-shadow: 0 2px 6px rgba(0,0,0,0.06); border-top: 4px solid #2a7b88; }
  .val { font-size: 32px; font-weight: bold; margin: 6px 0; color: #1b365d; }
  .lbl { font-size: 13px; color: #5c6f84; }
  table { width: 100%; border-collapse: collapse; background: #fff; border-radius: 8px; overflow: hidden; font-size: 13px; }
  th { background: #1b365d; color: #fff; padding: 8px; text-align: left; }
  td { padding: 7px 8px; border-bottom: 1px solid #e2e8f0; }
  .warn { color: #c83226; font-weight: bold; }
</style></head><body>
<h1>ระบบติดตามสัญญาณชีพผู้ป่วยระยะไกล (IoT Monitor)</h1>
<div class="sub">Arduino UNO R4 WiFi • DuinoPeak ECG • MAX30102 • MQTT Live Dashboard (Prototype — Not for clinical diagnosis)</div>
<div id="sosBanner" class="banner">⚠ แจ้งเตือนฉุกเฉิน SOS / สัญญาณชีพผิดปกติ!</div>
<div class="cards">
  <div class="card"><div class="lbl">Heart Rate (ECG)</div><div class="val" id="hrEcg">--</div><div class="lbl">BPM</div></div>
  <div class="card"><div class="lbl">Heart Rate (PPG)</div><div class="val" id="hrPpg">--</div><div class="lbl">BPM</div></div>
  <div class="card"><div class="lbl">SpO₂</div><div class="val" id="spo2">--</div><div class="lbl">%</div></div>
  <div class="card"><div class="lbl">Status / RSSI</div><div class="val" style="font-size:20px" id="alert">--</div><div class="lbl" id="meta">Waiting...</div></div>
</div>
<h3>ประวัติล่าสุด (Last 15 Readings)</h3>
<table><thead><tr><th>เวลา</th><th>HR (ECG)</th><th>HR (PPG)</th><th>SpO₂ (%)</th><th>RSSI</th><th>สถานะ</th></tr></thead>
<tbody id="rows"></tbody></table>
<script>
async function refresh(){
  const res = await fetch('/api/state');
  const d = await res.json();
  document.getElementById('hrEcg').textContent = d.latest.hr_ecg;
  document.getElementById('hrPpg').textContent = d.latest.hr_ppg;
  document.getElementById('spo2').textContent = d.latest.spo2;
  document.getElementById('alert').textContent = d.latest.alert;
  document.getElementById('meta').textContent = `RSSI: ${d.latest.rssi} dBm | ${d.latest.updated}`;
  const b = document.getElementById('sosBanner');
  b.style.display = (d.latest.alert && d.latest.alert !== 'NORMAL' && d.latest.alert !== 'WAITING') ? 'block' : 'none';
  if(b.style.display === 'block') b.textContent = `⚠ ALERT: ${d.latest.alert} (Patient ${d.latest.patient_id})`;
  document.getElementById('rows').innerHTML = d.history.slice(0,15).map(r =>
    `<tr><td>${r.updated}</td><td>${r.hr_ecg}</td><td>${r.hr_ppg}</td><td>${r.spo2}</td><td>${r.rssi}</td><td class="${r.alert!=='NORMAL'?'warn':''}">${r.alert}</td></tr>`
  ).join('');
}
setInterval(refresh, 1500); refresh();
</script></body></html>"""


def start_mqtt():
    def on_connect(client, userdata, flags, rc, properties=None):
        client.subscribe(f"{TOPIC_PREFIX}/+/vitals", qos=1)
        client.subscribe(f"{TOPIC_PREFIX}/+/sos", qos=1)

    def on_message(client, userdata, msg):
        try:
            payload = json.loads(msg.payload.decode("utf-8"))
        except Exception:
            return
        ts = datetime.now().strftime("%H:%M:%S")
        with lock:
            if msg.topic.endswith("/sos"):
                payload["updated"] = ts
                payload["alert"] = "SOS_EMERGENCY"
                sos_events.appendleft(payload)
                latest_vital.update({
                    "patient_id": payload.get("patient_id", "P01"),
                    "alert": "SOS_EMERGENCY",
                    "hr_ecg": payload.get("hr_ecg", latest_vital["hr_ecg"]),
                    "spo2": payload.get("spo2", latest_vital["spo2"]),
                    "rssi": payload.get("rssi", 0),
                    "updated": ts,
                })
            else:
                payload["updated"] = ts
                latest_vital.update(payload)
                history.appendleft(dict(latest_vital))

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.on_connect = on_connect
    client.on_message = on_message
    try:
        client.connect(MQTT_BROKER, MQTT_PORT, keepalive=60)
        client.loop_start()
    except Exception as exc:
        print(f"[WARN] MQTT connect failed ({exc}). Dashboard running without broker.")


@app.route("/")
def index():
    return Response(HTML_PAGE, mimetype="text/html")


@app.route("/api/state")
def api_state():
    with lock:
        return jsonify({
            "latest": latest_vital,
            "history": list(history),
            "sos_events": list(sos_events),
        })


if __name__ == "__main__":
    start_mqtt()
    app.run(host="0.0.0.0", port=5000, debug=False)

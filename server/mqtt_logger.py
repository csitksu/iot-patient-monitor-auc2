"""MQTT telemetry & SOS logger for the Remote Patient Monitoring prototype.

Subscribes to rpm/+/vitals and rpm/+/sos, logs every JSON event to CSV,
and prints console warnings on abnormal vital signs or SOS button presses.
"""
import argparse
import csv
import json
import os
from datetime import datetime
import paho.mqtt.client as mqtt


def parse_args():
    p = argparse.ArgumentParser(description="MQTT Vital Signs & SOS Logger")
    p.add_argument("--broker", default="broker.hivemq.com", help="MQTT broker hostname")
    p.add_argument("--port", type=int, default=1883, help="MQTT port (1883 or 8883)")
    p.add_argument("--topic-prefix", default="rpm", help="Topic prefix (default: rpm)")
    p.add_argument("--outdir", default="logs", help="Output CSV directory")
    return p.parse_args()


def append_csv(path, fieldnames, row):
    exists = os.path.exists(path)
    with open(path, "a", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=fieldnames)
        if not exists:
            w.writeheader()
        w.writerow(row)


def main():
    args = parse_args()
    os.makedirs(args.outdir, exist_ok=True)
    vitals_csv = os.path.join(args.outdir, "vitals_log.csv")
    sos_csv = os.path.join(args.outdir, "sos_log.csv")

    vitals_cols = [
        "received_at", "patient_id", "seq", "uptime_ms",
        "hr_ecg", "hr_ppg", "spo2", "finger", "sos", "alert", "rssi", "sim"
    ]
    sos_cols = ["received_at", "patient_id", "event", "seq", "uptime_ms", "hr_ecg", "spo2", "rssi"]

    def on_connect(client, userdata, flags, reason_code, properties=None):
        print(f"[MQTT] Connected to {args.broker}:{args.port} (rc={reason_code})")
        client.subscribe(f"{args.topic_prefix}/+/vitals", qos=1)
        client.subscribe(f"{args.topic_prefix}/+/sos", qos=1)

    def on_message(client, userdata, msg):
        ts = datetime.now().isoformat(timespec="milliseconds")
        try:
            data = json.loads(msg.payload.decode("utf-8"))
        except Exception as exc:
            print(f"[WARN] Non-JSON payload on {msg.topic}: {exc}")
            return

        if msg.topic.endswith("/sos"):
            row = {k: data.get(k, "") for k in sos_cols}
            row["received_at"] = ts
            append_csv(sos_csv, sos_cols, row)
            print(f"\n[!!! SOS ALERT !!!] {ts} | Patient={row['patient_id']} | "
                  f"HR={row['hr_ecg']} | SpO2={row['spo2']} | RSSI={row['rssi']} dBm\n")
        elif msg.topic.endswith("/vitals"):
            row = {k: data.get(k, "") for k in vitals_cols}
            row["received_at"] = ts
            append_csv(vitals_csv, vitals_cols, row)
            flag = f" [{row['alert']}]" if row.get("alert") not in ("", "NORMAL") else ""
            print(f"[{ts}] {row['patient_id']} seq={row['seq']} | "
                  f"HR(E)={row['hr_ecg']} HR(P)={row['hr_ppg']} | SpO2={row['spo2']}% | "
                  f"RSSI={row['rssi']}{flag}")

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.on_connect = on_connect
    client.on_message = on_message
    client.connect(args.broker, args.port, keepalive=60)
    print(f"[INFO] Logging to {args.outdir}/ ... Press Ctrl+C to stop.")
    try:
        client.loop_forever()
    except KeyboardInterrupt:
        print("\n[INFO] Stopped cleanly.")
        client.disconnect()


if __name__ == "__main__":
    main()

# IoT Remote Patient Vital Signs Monitoring Prototype (AUC2)

ระบบต้นแบบไอโอทีต้นทุนต่ำสำหรับการติดตามสัญญาณชีพผู้ป่วยระยะไกลแบบเวลาจริงพร้อมระบบแจ้งเตือนฉุกเฉิน  
**Development of a Low-Cost Real-Time IoT Prototype for Remote Patient Vital Signs Monitoring with Emergency Alerting**

![System Architecture](figures/fig2_architecture.png)

> **Disclaimer / ข้อควรระวังสำคัญ:** โครงงานนี้เป็นระบบต้นแบบเพื่อการศึกษาและวิจัย **ไม่ใช่เครื่องมือแพทย์ที่ผ่านการรับรอง (Non-Medical Grade / Not IEC 60601-1 certified)** ห้ามนำไปใช้เพื่อการวินิจฉัยหรือรักษาผู้ป่วยจริง และห้ามเสียบไฟเลี้ยง USB จากคอมพิวเตอร์หรือปลั๊กไฟบ้านขณะที่ติดแผ่นอิเล็กโทรด ECG บนร่างกายมนุษย์ (ต้องใช้แบตเตอรี่สำรองพกพาเท่านั้น)

## Repository Structure

```text
iot-patient-monitor-auc2/
├── firmware/
│   ├── patient_monitor_uno_r4/      # V1: first firmware (kept unchanged; samples ECG at 10.7 Hz, see below)
│   ├── patient_monitor_uno_r4_v2/   # V2: timer-driven firmware used in the paper (NOT yet run on a board)
│   └── ablation_v1t/                # V1 algorithms with V2 sampling (for Table 4 only)
├── sil/                             # software-in-the-loop test: harness, build.sh, run_sil.py, results/
├── server/                          # MQTT logger and Flask dashboard
├── figures/                         # Figures 1-4 of the paper (600 DPI)
├── docs/                            # wiring and bill of materials
└── legacy/                          # earlier error-model script; NOT used in the paper
```

> `legacy/simulation_v1_error_model` adds random errors of a chosen size to the reference values. It does not run
> any firmware algorithm, so its numbers (MAE 1.16 BPM, PDR 99.0 %, ...) are inputs, not measurements. Do not cite them.

## Quick Start

### 1. Upload Firmware (Arduino IDE 2.x)
1. Install board package: **Arduino UNO R4 Boards** (`Arduino UNO R4 WiFi`).
2. Install libraries via Library Manager:
   - `LiquidCrystal I2C` (Frank de Brabander)
   - `SparkFun MAX3010x Pulse and Proximity Sensor Library`
   - `PubSubClient` (Nick O'Leary)
   - `ArduinoJson` (v7+, Benoit Blanchon)
3. Copy `firmware/patient_monitor_uno_r4_v2/config.example.h` to `config.h` and configure your 2.4 GHz Wi-Fi and MQTT broker credentials.
   - Tip: Set `#define SIMULATION_MODE true` to test the LCD, Wi-Fi, MQTT, Dashboard, and SOS button before attaching electrodes.
4. Select **Arduino UNO R4 WiFi** and upload `patient_monitor_uno_r4_v2.ino`.

### 2. Run MQTT Logger & Web Dashboard (Python)
```bash
pip install -r requirements.txt

# Terminal 1: Log vitals & SOS alerts to CSV
python server/mqtt_logger.py --broker broker.hivemq.com --port 1883

# Terminal 2: Launch live web dashboard at http://localhost:5000
python server/dashboard_app.py
```

### 3. Reproduce the paper's results (Linux, macOS or WSL)
```bash
bash sil/build.sh          # downloads three libraries at fixed commits and compiles V1, V1T and V2
python sil/run_sil.py      # prints the sampling rates and Tables 4-5
```

## MQTT Topics & JSON Format
- **Vitals Telemetry** (`rpm/p01/vitals`, every 2 s):
  `{"patient_id":"P01","seq":12,"hr_ecg":74.2,"hr_ppg":73.8,"spo2":98.1,"finger":true,"sos":false,"alert":"NORMAL","rssi":-65}`
- **SOS Emergency** (`rpm/p01/sos`, 3 messages, queued while offline on button press):
  `{"patient_id":"P01","event":"SOS_PRESSED","seq":13,"hr_ecg":74.2,"spo2":98.1,"rssi":-65}`

## Key Simulated Results (held-out synthetic records)
| | V1 | V2 |
|---|---|---|
| Achieved ECG sampling rate (set to 250 Hz) | 10.7 Hz | 250.0 Hz |
| ECG heart-rate MAE | 21.38 BPM | 0.67 BPM |
| SpO2 MAE (signal processing only, no sensor calibration) | 1.28 | 0.24 points |
| SOS presses sent, network outage | 0 / 300 | 300 / 300 after the link returned |

MQTT messages are published at **QoS 0** (PubSubClient); SOS is sent three times.

## Hardware Safety & License
See [`docs/wiring_diagram.md`](docs/wiring_diagram.md) for wiring details and isolation rules. Released under the [MIT License](LICENSE).

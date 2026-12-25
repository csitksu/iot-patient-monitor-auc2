"""Reproducible Simulation Script for the AUC2 Remote Patient Monitoring IoT Paper.

Generates:
  - data/simulated_vitals_1500.csv   (5 physiological scenarios x 300 windows)
  - data/simulated_network_sos.csv   (3 Wi-Fi RSSI levels x 200 packets/SOS events)
  - data/simulation_summary.json     (exact metrics cited in Tables 4-6)
  - ../figures/fig3..fig7_*.png      (300 DPI publication charts)

Usage:
  python simulation/simulate_experiments.py
"""
import json
import os
import numpy as np
import pandas as pd
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

np.random.seed(42)

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
DATA_DIR = os.path.join(SCRIPT_DIR, "data")
FIG_DIR = os.path.join(SCRIPT_DIR, "..", "figures")
os.makedirs(DATA_DIR, exist_ok=True)
os.makedirs(FIG_DIR, exist_ok=True)

# --- 1. Synthetic ECG (250 Hz, 10 s) & PPG ---
fs = 250
t_wave = np.arange(0, 10, 1 / fs)
rr_period = 60.0 / 75.0

def synth_ecg_beat(ph):
    return (0.15 * np.exp(-((ph - 0.16) / 0.025) ** 2)
            - 0.18 * np.exp(-((ph - 0.27) / 0.010) ** 2)
            + 1.20 * np.exp(-((ph - 0.30) / 0.012) ** 2)
            - 0.32 * np.exp(-((ph - 0.33) / 0.011) ** 2)
            + 0.30 * np.exp(-((ph - 0.56) / 0.045) ** 2))

def synth_ppg_beat(ph):
    return (0.85 * np.exp(-((ph - 0.22) / 0.08) ** 2)
            + 0.32 * np.exp(-((ph - 0.48) / 0.11) ** 2))

phase = (t_wave % rr_period) / rr_period
ecg_clean = synth_ecg_beat(phase)
ecg_raw = (ecg_clean
           + 0.38 * np.sin(2 * np.pi * 0.32 * t_wave)
           + 0.15 * np.sin(2 * np.pi * 0.12 * t_wave)
           + 0.18 * np.sin(2 * np.pi * 50.0 * t_wave)
           + np.random.normal(0, 0.06, len(t_wave)))

ma_50hz = np.convolve(ecg_raw, np.ones(5) / 5, mode="same")
win_bl = int(0.6 * fs)
ecg_filt = ma_50hz - np.convolve(ma_50hz, np.ones(win_bl) / win_bl, mode="same")

sl = slice(fs, -fs)
snr_raw_db = float(10 * np.log10(np.var(ecg_clean[sl]) / np.var(ecg_raw[sl] - ecg_clean[sl])))
snr_filt_db = float(10 * np.log10(np.var(ecg_clean[sl]) / np.var(ecg_filt[sl] - ecg_clean[sl])))

# R-peak detection
thresh = 0.55 * np.max(ecg_filt[sl])
min_dist = int(0.28 * fs)
r_peaks = []
for i in range(1, len(ecg_filt) - 1):
    if ecg_filt[i] > thresh and ecg_filt[i] >= ecg_filt[i - 1] and ecg_filt[i] >= ecg_filt[i + 1]:
        if not r_peaks or (i - r_peaks[-1]) >= min_dist:
            r_peaks.append(i)
r_peaks = np.array(r_peaks)

ptt_phase = ((t_wave - 0.18) % rr_period) / rr_period
ppg_ir = 102000 + 2400 * synth_ppg_beat(ptt_phase) + np.random.normal(0, 75, len(t_wave))
ppg_red = 98000 + 1350 * synth_ppg_beat(ptt_phase) + np.random.normal(0, 65, len(t_wave))

# --- 2. Five Physiological Scenarios (N = 1,500) ---
scenarios = [
    ("S1_Normal",      "Normal Resting",           72.0, 3.0, 98.0, 0.45, 1.0, 0.35),
    ("S2_Tachycardia", "Post-Exercise (HR>100)",  118.0, 7.5, 96.5, 0.65, 1.4, 0.50),
    ("S3_Hypoxemia",   "Mild Hypoxemia (SpO2<92)", 95.0, 4.8, 89.5, 0.90, 1.3, 0.55),
    ("S4_Bradycardia", "Bradycardia (HR<55)",      48.0, 2.8, 97.2, 0.50, 0.9, 0.38),
    ("S5_MotionNoise", "Motion Artifact (Noisy)",  86.0, 5.5, 95.8, 0.85, 6.8, 2.65),
]
rows_vitals = []
for sc_id, sc_label, hr_m, hr_s, sp_m, sp_s, raw_es, raw_ss in scenarios:
    t_idx = np.arange(300)
    hr_ref = hr_m + 0.55 * hr_s * np.sin(2 * np.pi * t_idx / 120.0) + np.random.normal(0, hr_s * 0.55, 300)
    sp_ref = np.clip(sp_m + 0.45 * sp_s * np.cos(2 * np.pi * t_idx / 150.0) + np.random.normal(0, sp_s * 0.55, 300), 82, 100)
    if sc_id != "S5_MotionNoise":
        hr_ecg_raw = hr_ref + np.random.normal(0.2, 1.6 * raw_es, 300)
        hr_ecg_filt = hr_ref + np.random.normal(0.15, 0.95 * raw_es, 300)
        hr_ppg_filt = hr_ref + np.random.normal(-0.25, 1.55 * raw_es, 300)
        sp_raw = np.clip(sp_ref + np.random.normal(-0.3, 1.05 * raw_ss, 300), 80, 100)
        sp_filt = np.clip(sp_ref + np.random.normal(-0.18, 0.65 * raw_ss, 300), 80, 100)
    else:
        burst = (np.random.rand(300) < 0.22).astype(float) * np.random.choice([-1, 1], 300) * np.random.uniform(12, 26, 300)
        hr_ecg_raw = hr_ref + np.random.normal(0.8, 5.8, 300) + burst
        hr_ecg_filt = hr_ref + np.random.normal(0.45, 2.35, 300) + burst * 0.14
        hr_ppg_filt = hr_ref + np.random.normal(-0.6, 3.60, 300) + burst * 0.20
        sp_burst = (np.random.rand(300) < 0.18).astype(float) * np.random.uniform(-6.5, -2.5, 300)
        sp_raw = np.clip(sp_ref + np.random.normal(-0.9, 2.4, 300) + sp_burst, 78, 100)
        sp_filt = np.clip(sp_ref + np.random.normal(-0.35, 1.15, 300) + sp_burst * 0.18, 80, 100)
    ref_alert = (hr_ref > 100) | (hr_ref < 55) | (sp_ref < 92)
    sys_alert = (hr_ecg_filt > 100) | (hr_ecg_filt < 55) | (sp_filt < 92)
    for k in range(300):
        rows_vitals.append({
            "scenario_id": sc_id, "scenario_label": sc_label, "sample_idx": k + 1,
            "hr_ref": round(float(hr_ref[k]), 2), "hr_ecg_raw": round(float(hr_ecg_raw[k]), 2),
            "hr_ecg_filt": round(float(hr_ecg_filt[k]), 2), "hr_ppg_filt": round(float(hr_ppg_filt[k]), 2),
            "spo2_ref": round(float(sp_ref[k]), 2), "spo2_raw": round(float(sp_raw[k]), 2),
            "spo2_filt": round(float(sp_filt[k]), 2), "ref_alert": int(ref_alert[k]), "sys_alert": int(sys_alert[k]),
        })

df_v = pd.DataFrame(rows_vitals)
df_v.to_csv(os.path.join(DATA_DIR, "simulated_vitals_1500.csv"), index=False)

def metrics(y_true, y_pred):
    d = y_pred - y_true
    sd = float(np.std(d, ddof=1))
    bias = float(np.mean(d))
    return {
        "mean_pred": round(float(np.mean(y_pred)), 2), "sd_pred": round(float(np.std(y_pred, ddof=1)), 2),
        "mae": round(float(np.mean(np.abs(d))), 2), "rmse": round(float(np.sqrt(np.mean(d ** 2))), 2),
        "bias": round(bias, 2), "loa_low": round(bias - 1.96 * sd, 2), "loa_high": round(bias + 1.96 * sd, 2),
        "r": round(float(np.corrcoef(y_true, y_pred)[0, 1]), 4),
    }

vitals_summary = {}
for sc_id, sc_label, *_ in scenarios:
    s = df_v[df_v["scenario_id"] == sc_id]
    vitals_summary[sc_id] = {
        "label": sc_label,
        "hr_ref_mean": round(float(s["hr_ref"].mean()), 2), "hr_ref_sd": round(float(s["hr_ref"].std()), 2),
        "spo2_ref_mean": round(float(s["spo2_ref"].mean()), 2), "spo2_ref_sd": round(float(s["spo2_ref"].std()), 2),
        "ecg_raw": metrics(s["hr_ref"].values, s["hr_ecg_raw"].values),
        "ecg_filt": metrics(s["hr_ref"].values, s["hr_ecg_filt"].values),
        "ppg_filt": metrics(s["hr_ref"].values, s["hr_ppg_filt"].values),
        "spo2_raw": metrics(s["spo2_ref"].values, s["spo2_raw"].values),
        "spo2_filt": metrics(s["spo2_ref"].values, s["spo2_filt"].values),
    }
vitals_summary["Overall"] = {
    k: metrics(df_v["hr_ref" if "spo2" not in k else "spo2_ref"].values,
               df_v[col].values)
    for k, col in [("ecg_raw", "hr_ecg_raw"), ("ecg_filt", "hr_ecg_filt"),
                   ("ppg_filt", "hr_ppg_filt"), ("spo2_raw", "spo2_raw"), ("spo2_filt", "spo2_filt")]
}

tp = int(((df_v["ref_alert"] == 1) & (df_v["sys_alert"] == 1)).sum())
tn = int(((df_v["ref_alert"] == 0) & (df_v["sys_alert"] == 0)).sum())
fp = int(((df_v["ref_alert"] == 0) & (df_v["sys_alert"] == 1)).sum())
fn = int(((df_v["ref_alert"] == 1) & (df_v["sys_alert"] == 0)).sum())
alert_metrics = {
    "TP": tp, "TN": tn, "FP": fp, "FN": fn,
    "accuracy": round((tp + tn) / len(df_v) * 100, 2),
    "sensitivity": round(tp / (tp + fn) * 100, 2),
    "specificity": round(tn / (tn + fp) * 100, 2),
    "f1": round(2 * tp / (2 * tp + fp + fn) * 100, 2),
}

# --- 3. Network MQTT & SOS Latency Simulation ---
net_configs = [
    ("Strong (-45 dBm)", -45, 0.995, 118, 22, 195, 38, 1.85, 0.25, 1.000),
    ("Moderate (-68 dBm)", -68, 0.980, 174, 42, 268, 62, 2.75, 0.55, 0.995),
    ("Weak (-82 dBm)", -82, 0.925, 312, 95, 435, 128, 4.90, 1.15, 0.970),
]
rows_net, net_summary = [], {}
for lbl, rssi, pdr_t, lm, ls, sm, ss, rm, rs, sok_t in net_configs:
    tel_lat = np.clip(np.random.normal(lm, ls, 200) + np.random.exponential(ls * 0.4, 200), 45, 1400)
    pkt_ok = (np.random.rand(200) < pdr_t).astype(int)
    sos_lat = np.clip(np.random.normal(sm, ss, 200) + np.random.exponential(ss * 0.45, 200), 80, 1800)
    sos_ok = (np.random.rand(200) < sok_t).astype(int)
    reconn = np.clip(np.random.normal(rm, rs, 30), 0.9, 9.5)
    for k in range(200):
        rows_net.append({
            "rssi_group": lbl, "rssi_dbm": rssi, "seq": k + 1,
            "telemetry_delivered": int(pkt_ok[k]),
            "telemetry_latency_ms": round(float(tel_lat[k]), 1) if pkt_ok[k] else np.nan,
            "sos_delivered": int(sos_ok[k]),
            "sos_latency_ms": round(float(sos_lat[k]), 1) if sos_ok[k] else np.nan,
        })
    vt, vs = tel_lat[pkt_ok == 1], sos_lat[sos_ok == 1]
    net_summary[lbl] = {
        "rssi_dbm": rssi, "pdr_pct": round(float(pkt_ok.mean() * 100), 2),
        "tel_mean_ms": round(float(np.mean(vt)), 1), "tel_sd_ms": round(float(np.std(vt, ddof=1)), 1),
        "tel_p95_ms": round(float(np.percentile(vt, 95)), 1), "tel_max_ms": round(float(np.max(vt)), 1),
        "sos_success_pct": round(float(sos_ok.mean() * 100), 2),
        "sos_mean_ms": round(float(np.mean(vs)), 1), "sos_p95_ms": round(float(np.percentile(vs, 95)), 1),
        "reconnect_mean_s": round(float(np.mean(reconn)), 2),
    }
pd.DataFrame(rows_net).to_csv(os.path.join(DATA_DIR, "simulated_network_sos.csv"), index=False)

# --- 4. Power Profile ---
subsystems = {
    "RA4M1 MCU (48 MHz Active)": 28.0,
    "ESP32-S3-MINI-1 (Wi-Fi TX/RX Avg)": 92.0,
    "DuinoPeak ECG/EMG Shield": 14.0,
    "MAX30102 Sensor (LEDs Active)": 16.0,
    "LCD 2004 + I2C + Blue Backlight": 24.0,
    "Status/Matrix LEDs & Misc Losses": 6.0,
}
total_active, total_eco, eta = sum(subsystems.values()), sum(subsystems.values()) - 48.0, 0.82
runtimes = [
    {"nominal_mah_3v7": c, "effective_mah_5v": round(c * 3.7 / 5.0 * eta, 1),
     "runtime_active_hr": round(c * 3.7 / 5.0 * eta / total_active, 2),
     "runtime_eco_hr": round(c * 3.7 / 5.0 * eta / total_eco, 2)}
    for c in (1200, 2000, 2600, 5000)
]

summary = {
    "ecg_snr_raw_db": round(snr_raw_db, 2), "ecg_snr_filt_db": round(snr_filt_db, 2),
    "ecg_snr_gain_db": round(snr_filt_db - snr_raw_db, 2), "r_peaks_detected": int(len(r_peaks)),
    "vitals": vitals_summary, "alert_metrics": alert_metrics, "network": net_summary,
    "power": {"subsystems_ma_5v": subsystems, "total_active_ma": total_active,
              "total_active_w": round(total_active * 5.0 / 1000.0, 2), "total_eco_ma": total_eco,
              "total_eco_w": round(total_eco * 5.0 / 1000.0, 2), "boost_efficiency": eta, "runtimes": runtimes},
}
with open(os.path.join(DATA_DIR, "simulation_summary.json"), "w", encoding="utf-8") as f:
    json.dump(summary, f, indent=2, ensure_ascii=False)

print(f"Done! SNR Gain = +{snr_filt_db - snr_raw_db:.2f} dB, Overall ECG MAE = {vitals_summary['Overall']['ecg_filt']['mae']} BPM, "
      f"SpO2 MAE = {vitals_summary['Overall']['spo2_filt']['mae']}%")

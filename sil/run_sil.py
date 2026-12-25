"""Software-in-the-loop evaluation behind Tables 4-5 of the AUCC2027 paper.

Every reading is computed by the firmware source itself (V1, V1T, V2) from synthetic
ECG/PPG waveforms on a virtual clock. No result is drawn from an assumed error model.
Usage:  bash sil/build.sh && python sil/run_sil.py
"""
import json, os, subprocess, tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import numpy as np
import pandas as pd

HERE = Path(__file__).resolve().parent
OUT = HERE / "results"; OUT.mkdir(exist_ok=True)
TMP = Path(tempfile.mkdtemp())
# scenario: HR mean, HR variation, SpO2 mean, SpO2 variation
SC = {"S1": (72., 3., 98., .45), "S2": (118., 7.5, 96.5, .65), "S3": (95., 4.8, 89.5, .9),
      "S4": (48., 2.8, 97.2, .5), "S5": (86., 5.5, 95.8, .85)}


def record(sc, seed, T=620.):
    """Synthetic ECG (1 kHz, 14-bit counts) and red/IR PPG (100 Hz) with known beat times."""
    rng = np.random.default_rng([seed, int(sc[1])])
    hm, hs, sm, ss = SC[sc]
    beats = [0.5]
    while beats[-1] < T + 3:
        t = beats[-1]
        beats.append(t + 60 / max(35, hm + .55 * hs * np.sin(2 * np.pi * t / 240) + rng.normal(0, .55 * hs)))
    beats = np.array(beats)
    t = np.arange(0, T + 2, 1e-3); e = np.zeros_like(t)
    for amp, mu, sd in [(.15, -.14, .022), (-.18, -.026, .009), (1.2, 0, .010), (-.32, .026, .010), (.30, .24, .040)]:
        for b in beats:
            i0 = max(int((b + mu - 5 * sd) * 1000), 0); i1 = min(int((b + mu + 5 * sd) * 1000) + 1, len(t))
            if i1 > i0: e[i0:i1] += amp * np.exp(-((t[i0:i1] - b - mu) / sd) ** 2)
    f50 = 50 + rng.normal(0, .05)
    n = (.38 * np.sin(2 * np.pi * .32 * t + rng.uniform(0, 6.28)) + .15 * np.sin(2 * np.pi * .12 * t + rng.uniform(0, 6.28))
         + .18 * np.sin(2 * np.pi * f50 * t + rng.uniform(0, 6.28)) + rng.normal(0, .06, len(t)))
    tp = np.arange(0, T + 2, .01); sp = sm + .45 * ss * np.cos(2 * np.pi * tp / 300); p = np.zeros_like(tp)
    for k in range(len(beats) - 1):
        b = beats[k] + .18; rr = beats[k + 1] - beats[k]
        for a, mu, sd in [(.85, .22 * rr, .08 * rr), (.32, .48 * rr, .11 * rr)]:
            i0 = max(int((b + mu - 5 * sd) * 100), 0); i1 = min(int((b + mu + 5 * sd) * 100) + 1, len(tp))
            if i1 > i0: p[i0:i1] += a * np.exp(-((tp[i0:i1] - b - mu) / sd) ** 2)
    R = (110 - sp) / 25; pi = .0235
    ir = 102000 * (1 - pi * p); red = 98000 * (1 - pi * R * p)
    if sc == "S5":                                   # motion in 22 % of 2-s segments
        for k in range(int(T / 2)):
            if rng.random() < .22:
                a = slice(k * 2000, (k + 1) * 2000); w = np.hanning(2000); f = rng.uniform(1, 4)
                n[a] += w * (rng.uniform(.5, 1.5) * np.sin(2 * np.pi * f * t[a] + rng.uniform(0, 6.28)) + rng.normal(0, .25, 2000))
                b = slice(k * 200, (k + 1) * 200)
                m = np.hanning(200) * rng.uniform(.005, .02) * np.sin(2 * np.pi * f * tp[b] + rng.uniform(0, 6.28))
                ir[b] *= 1 + m; red[b] *= 1 + m * rng.uniform(.8, 1.2)
    ir = ir + rng.normal(0, 75, len(tp)); red = red + rng.normal(0, 65, len(tp))
    return dict(beats=beats, ecg=(8192 + 1300 * (e + n)).astype("f4"), ir=ir.astype("u4"), red=red.astype("u4"), sp=sp)


def run(fw, rec, T, extra=(), tag="x"):
    b = str(TMP / tag)
    for k in ("ecg", "ir", "red"): rec[k].tofile(f"{b}.{k}")
    subprocess.run([str(HERE / "build" / fw), b, b + ".out", str(T), *map(str, extra)], check=True)
    P, S = [], None
    for line in open(b + ".out"):
        q = line.rstrip("\n").split("\t")
        if q[0] == "P": P.append((float(q[1]), q[2], json.loads(q[3])))
        else: S = list(map(float, q[1:]))
    for k in ("ecg", "ir", "red", "out"): os.remove(f"{b}.{k}")
    return P, S


def ref_hr(b, t):
    k = np.searchsorted(b, t) - 1
    return 60 / np.mean(np.diff(b[k - 6:k + 1])) if k >= 6 else np.nan


def one(a, T=620.):
    fw, sc, seed = a; r = record(sc, seed, T); P, S = run(fw, r, T, tag=f"{fw}{sc}{seed}")
    rows = [(fw, sc, seed, t, ref_hr(r["beats"], t), d["hr_ecg"], d["hr_ppg"], r["sp"][int(t * 100)], d["spo2"], d["alert"])
            for t, tp, d in P if tp.endswith("vitals") and t > 20]
    return rows, S


def main():
    jobs = [(fw, sc, s) for fw in ("V1", "V1T", "V2") for sc in SC for s in range(100, 110)]
    with ThreadPoolExecutor(os.cpu_count()) as ex: res = list(ex.map(one, jobs))
    d = pd.DataFrame([x for r, _ in res for x in r], columns="fw sc seed t hr_ref hr_ecg hr_ppg sp_ref spo2 alert".split())
    rate = pd.Series({j: s[0] for j, (_, s) in zip(jobs, res)}).groupby(level=0).mean()
    print("achieved ECG sampling rate (Hz)\n", rate.round(1).to_string())
    out = []
    for (fw, sc), g in list(d.groupby(["fw", "sc"])) + [((f, "All"), g) for f, g in d.groupby("fw")]:
        row = dict(fw=fw, sc=sc, windows=len(g))
        for c, rf in [("hr_ecg", "hr_ref"), ("hr_ppg", "hr_ref"), ("spo2", "sp_ref")]:
            v = g[c] > 0; e = (g[c] - g[rf])[v]
            row.update({c + "_avail%": v.mean() * 100, c + "_mae": e.abs().mean(), c + "_rmse": (e ** 2).mean() ** .5, c + "_bias": e.mean()})
        out.append(row)
    t4 = pd.DataFrame(out).round(2).sort_values(["fw", "sc"]); t4.to_csv(OUT / "table4_accuracy.csv", index=False); print(t4.to_string(index=False))

    base = record("S1", 500, 140.); rng = np.random.default_rng(7); trials = []
    for D in (0, 10, 30, 60):
        for i in range(100):
            o0 = 40 + rng.uniform(0, 5)
            if D == 0: pr = o0 + rng.uniform(0, 10); oa = ob = -1; T = pr + 10
            else: oa, ob = o0, o0 + D; pr = oa + rng.uniform(0., D - .7); T = ob + 30
            trials.append((D, i, oa, ob, pr, pr + rng.uniform(.15, .6), T))

    def sos(a):
        fw, (D, i, oa, ob, p0, p1, T) = a
        r = dict(ecg=base["ecg"][:int((T + 1) * 1000)], ir=base["ir"][:int((T + 1) * 100)], red=base["red"][:int((T + 1) * 100)])
        P, S = run(fw, r, T, (oa, ob, p0, p1), tag=f"sos{fw}{D}_{i}")
        s = [t for t, tp, _ in P if tp.endswith("sos")]
        return dict(fw=fw, outage_s=D, sent=len(s) > 0, delay_s=(s[0] - (ob if D else p0)) if s else np.nan)
    with ThreadPoolExecutor(os.cpu_count()) as ex: z = pd.DataFrame(list(ex.map(sos, [(f, t) for f in ("V1", "V2") for t in trials])))
    t5 = z.groupby(["fw", "outage_s"]).agg(sent=("sent", "sum"), n=("sent", "size"), median_delay_s=("delay_s", "median"), max_delay_s=("delay_s", "max")).round(2)
    t5.to_csv(OUT / "table5_sos.csv"); print(t5)


if __name__ == "__main__":
    main()

/*
 * Remote Patient Vital Signs Monitoring IoT Prototype
 * Board    : Arduino UNO R4 WiFi (Renesas RA4M1 + ESP32-S3-MINI-1)
 * Sensors  : DuinoPeak 3-Lead ECG/EMG Shield (A0, 14-bit ADC)
 *            MAX30102 Optical HR/SpO2 Sensor (I2C, 0x57)
 * Display  : LCD 2004 (20x4) + HW-061 PCF8574T I2C Backpack (0x27)
 * Input    : Red Panel-Mount SOS Push Button (D2 -> GND, INPUT_PULLUP)
 * Power    : 5V Mini Power Bank via USB-A -> 5V/USB-C (BATTERY ISOLATED!)
 *
 * SAFETY WARNING:
 *   This is an educational/research prototype, NOT a certified medical device
 *   (IEC 60601-1). When ECG electrodes are connected to a human body, NEVER
 *   power via a mains-connected PC USB port or wall charger. Use an isolated
 *   5V portable battery bank only.
 *
 * Required Arduino IDE Libraries:
 *   - Arduino UNO R4 Boards (includes Wire & WiFiS3)
 *   - LiquidCrystal I2C (by Frank de Brabander)
 *   - SparkFun MAX3010x Pulse and Proximity Sensor Library
 *   - PubSubClient (by Nick O'Leary)
 *   - ArduinoJson v7 (by Benoit Blanchon)
 *
 * Version 2 (timer-driven):
 *   - ECG (A0) and the SOS button are sampled in a 250 Hz hardware-timer ISR,
 *     so blocking library calls (LCD, Wi-Fi, sensor) no longer stop sampling.
 *   - MAX30102 is read from its FIFO (check/available/nextSample) at 100 sps
 *     instead of getIR()/getRed(), each of which waits for a new sample.
 *   - The LCD is refreshed one changed character per loop pass.
 *   - WiFi.setTimeout(0) keeps WiFi.begin() from waiting up to 10 s.
 *   - ECG and PPG share one beat detector: 50 Hz-nulling smoother minus a
 *     zero-lag baseline, adaptive threshold, trimmed mean of the last 6 intervals.
 *   - SpO2 uses the RMS of the band-passed signal as AC (not max-min) and the
 *     median of the last 5 three-second windows.
 *   - An HR alarm needs ECG and PPG to agree within 10 BPM; else CHECK_SENSOR.
 *   - The LCD shows "SOS QUEUED" until the alert has actually been published.
 *   STATUS: checked in the software-in-the-loop harness only.
 *           NOT YET VERIFIED ON THE PHYSICAL BOARD.
 *
 * Note on MQTT QoS:
 *   PubSubClient publishes at QoS 0 natively; this firmware adds sequential
 *   message IDs (seq) plus 3x SOS burst retransmission for reliability. For
 *   broker-acknowledged QoS 1 PUBACK on UNO R4 WiFi, swap in ArduinoMqttClient.
 */

#include <Wire.h>
#include <WiFiS3.h>
#include <LiquidCrystal_I2C.h>
#include "MAX30105.h"
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <math.h>
#include "FspTimer.h"
#include "config.h"

// ---------------- Hardware Objects ----------------
LiquidCrystal_I2C lcd(LCD_I2C_ADDR, 20, 4);
MAX30105 particleSensor;
WiFiClient wifiClient;
PubSubClient mqtt(wifiClient);

// ---------------- Timing Constants ----------------
const float ECG_FS_HZ = 250.0f;                      // exact null at 50 Hz with 5-pt MA
const unsigned long ECG_SAMPLE_PERIOD_MS = 4UL;
const unsigned long PPG_SAMPLE_PERIOD_MS = 10UL;     // 100 sps
const float HR_AGREE_BPM = 10.0f;                     // ECG and PPG must agree before an HR alarm
const uint8_t DEBOUNCE_SAMPLES = 13;                 // 13 x 4 ms = 52 ms
const unsigned long LCD_UPDATE_INTERVAL_MS = 500UL;
const unsigned long MQTT_PUBLISH_INTERVAL_MS = 2000UL;
const unsigned long MQTT_RETRY_INTERVAL_MS = 5000UL;
const unsigned long SOS_DISPLAY_HOLD_MS = 8000UL;

// ---------------- State Variables ----------------
unsigned long lastLcdMillis = 0;
unsigned long lastPubMillis = 0;
unsigned long lastMqttRetryMillis = 0;
unsigned long sosActiveUntilMillis = 0;
unsigned long seqCounter = 0;

bool max30102Ready = false;
bool sosPending = false;
uint8_t sosBurstRemaining = 0;

// ---------------- ISR-Shared State ----------------
FspTimer ecgTimer;
const uint16_t ECG_RING = 1024;                      // 4.1 s of samples, power of two
volatile uint16_t ecgRing[ECG_RING];
volatile uint16_t ecgHead = 0;
uint16_t ecgTail = 0;
volatile bool sosLatched = false;
volatile uint8_t btnLowCount = 0;

void onEcgTimer(timer_callback_args_t *) {
  ecgRing[ecgHead & (ECG_RING - 1)] = (uint16_t)analogRead(PIN_ECG_ANALOG);
  ecgHead = ecgHead + 1;
  if (digitalRead(PIN_SOS_BUTTON) == LOW) {
    if (btnLowCount < 255) btnLowCount = btnLowCount + 1;
    if (btnLowCount == DEBOUNCE_SAMPLES) sosLatched = true;   // one event per press
  } else {
    btnLowCount = 0;
  }
}

bool startEcgTimer() {
  uint8_t type;
  int8_t ch = FspTimer::get_available_timer(type);
  if (ch < 0) {
    FspTimer::force_use_of_pwm_reserved_timer();
    ch = FspTimer::get_available_timer(type, true);
  }
  if (ch < 0) return false;
  if (!ecgTimer.begin(TIMER_MODE_PERIODIC, type, ch, ECG_FS_HZ, 0.0f, onEcgTimer)) return false;
  return ecgTimer.setup_overflow_irq() && ecgTimer.open() && ecgTimer.start();
}

// ---------------- Shared Beat Detector (ECG and PPG) ----------------
// y[n] = (1/L) sum x over the centre L samples - (1/M) sum x over all M samples, Eq. (1)
template <uint8_t L, uint8_t M>
struct BandFilter {
  float buf[M];
  uint8_t idx = 0, filled = 0;
  float y = 0.0f, mean = 0.0f;
  bool push(float x) {                                // true once the window is full
    buf[idx] = x;
    idx = (idx + 1) % M;
    if (filled < M) filled++;
    float all = 0.0f, mid = 0.0f;
    for (uint8_t i = 0; i < M; i++) all += buf[i];
    for (uint8_t i = (M - L) / 2; i < (M + L) / 2; i++) mid += buf[(idx + i) % M];
    mean = all / M;
    y = mid / L - mean;
    return filled == M;
  }
};

struct BeatDetector {
  float level = 0.0f;                                 // running peak level
  float cand = 0.0f;
  unsigned long candMs = 0, lastMs = 0;
  bool tracking = false;
  float rr[6];
  uint8_t n = 0, k = 0;
  float floorLevel;
  unsigned long trackMs, refractoryMs;
  BeatDetector(float f, unsigned long t, unsigned long r) : floorLevel(f), trackMs(t), refractoryMs(r) {}

  // Returns the heart rate in BPM, 0 while fewer than 6 valid intervals exist
  float push(float y, unsigned long nowMs) {
    if (nowMs - lastMs > 3000UL) {                    // signal lost: forget old beats
      n = 0;
      level *= 0.995f;
    }
    float thr = max(floorLevel, 0.50f * level);
    if (!tracking && y > thr && nowMs - lastMs > refractoryMs) {
      tracking = true;
      cand = y;
      candMs = nowMs;
    }
    if (tracking) {
      if (y > cand) { cand = y; candMs = nowMs; }
      if (nowMs - candMs >= trackMs) {
        tracking = false;
        level += (cand > level ? 0.5f : 0.125f) * (min(cand, max(2.0f * level, 4.0f * floorLevel)) - level);
        unsigned long d = candMs - lastMs;
        lastMs = candMs;
        if (d >= 300UL && d <= 1800UL) {
          rr[k] = (float)d;
          k = (k + 1) % 6;
          if (n < 6) n++;
        }
      }
    }
    return rate();
  }

  // Trimmed mean of the last 6 intervals (largest and smallest dropped), Eq. (2)
  float rate() {
    if (n < 6) return 0.0f;
    float lo = rr[0], hi = rr[0], sum = 0.0f;
    for (uint8_t i = 0; i < 6; i++) {
      lo = min(lo, rr[i]);
      hi = max(hi, rr[i]);
      sum += rr[i];
    }
    return 60000.0f / ((sum - lo - hi) / 4.0f);
  }
};

BandFilter<5, 55> ecgBand;                            // 20 ms / 220 ms at 250 Hz
BeatDetector ecgBeat(150.0f, 80UL, 280UL);
float hrEcg = 0.0f;

// ---------------- PPG / SpO2 RMS AC/DC Estimator ----------------
// Implements Eq. (3) & Eq. (4): R = (AC_red/DC_red)/(AC_ir/DC_ir), SpO2 = 110 - 25*R
const int PPG_WIN = 300;                             // 3 s at 100 sps
BandFilter<5, 101> irBand, redBand;                   // 50 ms / 1.01 s at 100 sps
BeatDetector ppgBeat(60.0f, 120UL, 300UL);
double irSq = 0.0, redSq = 0.0, irSum = 0.0, redSum = 0.0;
int ppgCount = 0;
float spo2Hist[5];
uint8_t spo2N = 0, spo2K = 0;
float hrPpg = 0.0f;
float spo2Pct = 0.0f;
bool fingerDetected = false;

// ---------------- Setup ----------------
void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println(F("\n[RPM-IoT] Booting Patient Monitor Prototype..."));

  pinMode(PIN_SOS_BUTTON, INPUT_PULLUP);
  analogReadResolution(14);  // Renesas RA4M1 14-bit ADC (0..16383)

  Wire.begin();
  Wire.setClock(100000);  // Safe 100 kHz for shared MAX30102 + PCF8574T bus

  // Initialize Local Offline-Resilient LCD 2004
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0); lcd.print("IoT Patient Monitor ");
  lcd.setCursor(0, 1); lcd.print("Init sensors...     ");
  lcd.setCursor(0, 2); lcd.print(SIMULATION_MODE ? "Mode: SIMULATION    " : "Mode: HARDWARE LIVE ");
  lcd.setCursor(0, 3); lcd.print("ID: "); lcd.print(PATIENT_ID);

  // Initialize MAX30102 (skip failure halt so offline ECG/LCD continues)
  if (!SIMULATION_MODE) {
    if (particleSensor.begin(Wire, I2C_SPEED_STANDARD)) {
      particleSensor.setup(60, 1, 2, 100, 411, 4096);  // Red+IR, 100 sps, no averaging
      particleSensor.setPulseAmplitudeRed(0x24);
      particleSensor.setPulseAmplitudeIR(0x24);
      particleSensor.setPulseAmplitudeGreen(0);
      max30102Ready = true;
      Serial.println(F("[MAX30102] OK (0x57)"));
    } else {
      Serial.println(F("[MAX30102] NOT FOUND - continuing with ECG/LCD only."));
    }
  } else {
    max30102Ready = true;
    Serial.println(F("[SIM] Synthetic sensor mode enabled."));
  }

  // Configure Wi-Fi & MQTT (Non-blocking start)
  mqtt.setServer(MQTT_HOST, MQTT_PORT);
  mqtt.setBufferSize(512);
  mqtt.setSocketTimeout(2);
  WiFi.setTimeout(0);  // issue the join request and return; status is polled in loop()
  if (!startEcgTimer()) Serial.println(F("[ECG] TIMER FAILED"));
  connectWiFiNonBlocking();

  lastLcdMillis = millis();
  lastPubMillis = millis();
}

// ---------------- ECG 250 Hz Sampling & Filtering ----------------
void processEcgSample(uint16_t sample, unsigned long nowMs) {
  float rawVal = 0.0f;
  if (SIMULATION_MODE) {
    // Generate synthetic ~75 BPM ECG-like pulse for bench testing
    float phase = fmod((float)nowMs / 800.0f, 1.0f);
    rawVal = 8192.0f + 120.0f * sinf(2.0f * PI * 0.32f * nowMs / 1000.0f);
    if (phase > 0.28f && phase < 0.32f) rawVal += 1600.0f;
  } else {
    rawVal = (float)sample;
  }

  if (ecgBand.push(rawVal)) hrEcg = ecgBeat.push(ecgBand.y, nowMs);
}

// Drain every sample the ISR has stored; time is counted in samples, not in loop passes
unsigned long ecgSampleClockMs = 0;
void drainEcgRing() {
  uint16_t pending = (uint16_t)(ecgHead - ecgTail);
  if (pending > ECG_RING) {                          // overrun: skip lost samples, keep time
    ecgSampleClockMs += (unsigned long)(pending - ECG_RING) * ECG_SAMPLE_PERIOD_MS;
    ecgTail = ecgHead - ECG_RING;
  }
  while (ecgTail != ecgHead) {
    uint16_t v = ecgRing[ecgTail & (ECG_RING - 1)];
    ecgTail++;
    ecgSampleClockMs += ECG_SAMPLE_PERIOD_MS;
    processEcgSample(v, ecgSampleClockMs);
  }
}

// ---------------- MAX30102 PPG Polling & SpO2 Estimator ----------------
void processPpg(unsigned long nowMs) {
  if (SIMULATION_MODE) {
    fingerDetected = true;
    hrPpg = 74.5f + 2.0f * sinf(nowMs / 5000.0f);
    spo2Pct = 97.8f + 0.4f * cosf(nowMs / 7000.0f);
    return;
  }
  if (!max30102Ready) return;

  static unsigned long ppgClockMs = 0;
  particleSensor.check();                            // burst-read the FIFO, never waits
  while (particleSensor.available()) {
    long irValue = particleSensor.getFIFOIR();
    long redValue = particleSensor.getFIFORed();
    particleSensor.nextSample();
    ppgClockMs += PPG_SAMPLE_PERIOD_MS;
    processPpgSample(irValue, redValue, ppgClockMs);
  }
}

void processPpgSample(long irValue, long redValue, unsigned long nowMs) {

  if (irValue < 50000L) {
    fingerDetected = false;
    return;
  }
  fingerDetected = true;

  bool ready = irBand.push((float)irValue);
  redBand.push((float)redValue);
  if (!ready) return;
  hrPpg = ppgBeat.push(-irBand.y, nowMs);             // absorption peaks are minima of IR

  // Ratio of ratios with AC = RMS of the band-passed signal (Eq. 3-4)
  irSq += (double)irBand.y * irBand.y;
  redSq += (double)redBand.y * redBand.y;
  irSum += irBand.mean;
  redSum += redBand.mean;
  if (++ppgCount < PPG_WIN) return;

  double acIr = sqrt(irSq / ppgCount), acRed = sqrt(redSq / ppgCount);
  double dcIr = irSum / ppgCount, dcRed = redSum / ppgCount;
  irSq = redSq = irSum = redSum = 0.0;
  ppgCount = 0;
  if (acIr < 20.0) return;
  double R = (acRed / dcRed) / (acIr / dcIr);         // Eq. (3)
  spo2Hist[spo2K] = constrain((float)(110.0 - 25.0 * R), 70.0f, 100.0f);  // Eq. (4)
  spo2K = (spo2K + 1) % 5;
  if (spo2N < 5) spo2N++;
  float v[5];
  for (uint8_t i = 0; i < spo2N; i++) {               // insertion sort for the median
    float x = spo2Hist[i];
    int8_t j = i - 1;
    while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; j--; }
    v[j + 1] = x;
  }
  spo2Pct = v[spo2N / 2];
}

// ---------------- SOS Button Event (debounced and latched in the ISR) ----------------
void checkSosButton(unsigned long nowMs) {
  if (!sosLatched) return;
  sosLatched = false;
  sosPending = true;
  sosBurstRemaining = 3;  // 3x retransmit burst for reliability
  sosActiveUntilMillis = nowMs + SOS_DISPLAY_HOLD_MS;
  Serial.println(F("[SOS] EMERGENCY BUTTON PRESSED!"));
}

// ---------------- Wi-Fi & MQTT Helpers (Non-Blocking) ----------------
void connectWiFiNonBlocking() {
  if (WiFi.status() == WL_CONNECTED) return;
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.println(F("[WiFi] Connecting..."));
}

void maintainMqtt(unsigned long nowMs) {
  if (WiFi.status() != WL_CONNECTED) {
    if (nowMs - lastMqttRetryMillis >= MQTT_RETRY_INTERVAL_MS) {
      lastMqttRetryMillis = nowMs;
      connectWiFiNonBlocking();
    }
    return;
  }
  if (mqtt.connected()) {
    mqtt.loop();
    return;
  }
  if (nowMs - lastMqttRetryMillis >= MQTT_RETRY_INTERVAL_MS) {
    lastMqttRetryMillis = nowMs;
    bool ok = (strlen(MQTT_USER) > 0)
              ? mqtt.connect(MQTT_CLIENT_ID, MQTT_USER, MQTT_PASSWORD)
              : mqtt.connect(MQTT_CLIENT_ID);
    if (ok) {
      Serial.println(F("[MQTT] Connected."));
      mqtt.publish(TOPIC_STATUS, "{\"device\":\"online\"}", true);
    } else {
      Serial.print(F("[MQTT] Retry failed, rc="));
      Serial.println(mqtt.state());
    }
  }
}

// ---------------- Alert Logic ----------------
String evaluateAlert(float hr, float spo2, bool sosHold) {
  if (sosHold) return "SOS_EMERGENCY";
  if (spo2 > 10.0f && spo2 < THRESH_SPO2_LOW) return "LOW_SPO2";
  if (hrEcg > 0.0f && hrPpg > 0.0f && fabsf(hrEcg - hrPpg) > HR_AGREE_BPM) return "CHECK_SENSOR";
  if (hr > THRESH_HR_HIGH) return "HIGH_HR";
  if (hr > 20.0f && hr < THRESH_HR_LOW) return "LOW_HR";
  return "NORMAL";
}

void publishVitals(unsigned long nowMs) {
  seqCounter++;
  bool sosHold = (nowMs < sosActiveUntilMillis);
  float activeHr = (hrEcg >= 30.0f) ? hrEcg : hrPpg;
  String alertState = evaluateAlert(activeHr, spo2Pct, sosHold);

  JsonDocument doc;
  doc["patient_id"] = PATIENT_ID;
  doc["seq"] = seqCounter;
  doc["uptime_ms"] = nowMs;
  doc["hr_ecg"] = round(hrEcg * 10.0f) / 10.0f;
  doc["hr_ppg"] = round(hrPpg * 10.0f) / 10.0f;
  doc["spo2"] = fingerDetected ? round(spo2Pct * 10.0f) / 10.0f : 0.0f;
  doc["finger"] = fingerDetected;
  doc["sos"] = sosHold;
  doc["alert"] = alertState;
  doc["rssi"] = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
  doc["sim"] = SIMULATION_MODE;

  char payload[320];
  serializeJson(doc, payload, sizeof(payload));
  Serial.println(payload);

  if (mqtt.connected()) {
    mqtt.publish(TOPIC_VITALS, payload);
  }
}

void publishSosBurst(unsigned long nowMs) {
  if (sosBurstRemaining == 0) return;
  if (!mqtt.connected()) return;

  JsonDocument doc;
  doc["patient_id"] = PATIENT_ID;
  doc["event"] = "SOS_PRESSED";
  doc["seq"] = ++seqCounter;
  doc["uptime_ms"] = nowMs;
  doc["hr_ecg"] = round(hrEcg * 10.0f) / 10.0f;
  doc["spo2"] = round(spo2Pct * 10.0f) / 10.0f;
  doc["rssi"] = WiFi.RSSI();

  char payload[256];
  serializeJson(doc, payload, sizeof(payload));
  if (mqtt.publish(TOPIC_SOS, payload)) {
    sosBurstRemaining--;
    sosPending = (sosBurstRemaining > 0);
    Serial.print(F("[SOS] Published: "));
    Serial.println(payload);
  }
}

// ---------------- Local LCD 2004 Update (Offline Resilient) ----------------
char lcdWant[4][21];
char lcdShown[4][21];

// Write at most one changed character per call (about 2.6 ms at 100 kHz)
void refreshLcdStep() {
  static uint8_t pos = 0;
  for (uint8_t k = 0; k < 80; k++) {
    uint8_t p = (pos + k) % 80, row = p / 20, col = p % 20;
    char c = lcdWant[row][col];
    if (c == 0) c = ' ';
    if (c != lcdShown[row][col]) {
      lcd.setCursor(col, row);
      lcd.write((uint8_t)c);
      lcdShown[row][col] = c;
      pos = (p + 1) % 80;
      return;
    }
  }
}

void updateLcd(unsigned long nowMs) {
  bool sosHold = (nowMs < sosActiveUntilMillis);
  float activeHr = (hrEcg >= 30.0f) ? hrEcg : hrPpg;
  String alertState = evaluateAlert(activeHr, spo2Pct, sosHold);

  // Row 0: Header + Wi-Fi/MQTT status
  const char* netTag = mqtt.connected() ? "MQTT:OK" : (WiFi.status() == WL_CONNECTED ? "WiFi:OK" : "OFFLINE");
  char *line = lcdWant[0];
  snprintf(line, 21, "ID:%-4s %12s", PATIENT_ID, netTag);

  // Row 1: Heart Rate (ECG & PPG)
  line = lcdWant[1];
  snprintf(line, 21, "HR:%3.0f(E) %3.0f(P) BPM", hrEcg, hrPpg);

  // Row 2: SpO2
  line = lcdWant[2];
  if (fingerDetected) {
    snprintf(line, 21, "SpO2:%5.1f%%  %s", spo2Pct, (spo2Pct < THRESH_SPO2_LOW) ? "LOW!  " : "OK    ");
  } else {
    snprintf(line, 21, "SpO2: --.-%% NoFinger");
  }

  // Row 3: Alert / SOS Status
  line = lcdWant[3];
  if (sosHold || sosPending) {
    snprintf(line, 21, "%-20s", sosPending ? "SOS QUEUED - NO LINK" : "SOS ALERT SENT");
  } else {
    snprintf(line, 21, "STAT:%-15s", alertState.c_str());
  }
}

// ---------------- Main Non-Blocking Loop ----------------
void loop() {
  unsigned long nowMs = millis();

  // 1) High-rate ECG sampling @ 250 Hz
  drainEcgRing();

  // 2) Continuous optical PPG reading
  processPpg(nowMs);

  // 3) Emergency SOS physical button
  checkSosButton(nowMs);

  // 4) Non-blocking Wi-Fi/MQTT maintenance
  maintainMqtt(nowMs);
  if (sosPending) {
    publishSosBurst(nowMs);
  }

  // 5) Periodic MQTT telemetry (every 2 s)
  if ((nowMs - lastPubMillis) >= MQTT_PUBLISH_INTERVAL_MS) {
    lastPubMillis = nowMs;
    publishVitals(nowMs);
  }

  // 6) Local offline-resilient LCD refresh (every 500 ms)
  if ((nowMs - lastLcdMillis) >= LCD_UPDATE_INTERVAL_MS) {
    lastLcdMillis = nowMs;
    updateLcd(nowMs);
  }
  refreshLcdStep();
}

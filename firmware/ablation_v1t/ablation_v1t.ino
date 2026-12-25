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
 * Note on MQTT QoS:
 *   PubSubClient publishes at QoS 0 natively; this firmware adds sequential
 *   message IDs (seq) plus 3x SOS burst retransmission for reliability. For
 *   broker-acknowledged QoS 1 PUBACK on UNO R4 WiFi, swap in ArduinoMqttClient.
 */

#include <Wire.h>
#include <WiFiS3.h>
#include <LiquidCrystal_I2C.h>
#include "MAX30105.h"
#include "heartRate.h"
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
const unsigned long ECG_SAMPLE_INTERVAL_US = 4000UL;  // 250 Hz (exact null at 50 Hz with 5-pt MA)
const unsigned long LCD_UPDATE_INTERVAL_MS = 500UL;
const unsigned long MQTT_PUBLISH_INTERVAL_MS = 2000UL;
const unsigned long MQTT_RETRY_INTERVAL_MS = 5000UL;
const unsigned long DEBOUNCE_MS = 50UL;
const unsigned long SOS_DISPLAY_HOLD_MS = 8000UL;

// ---------------- State Variables ----------------
unsigned long lastEcgMicros = 0;
unsigned long lastLcdMillis = 0;
unsigned long lastPubMillis = 0;
unsigned long lastMqttRetryMillis = 0;
unsigned long lastBeatEcgMillis = 0;
unsigned long lastBeatPpgMillis = 0;
unsigned long sosActiveUntilMillis = 0;
unsigned long seqCounter = 0;

bool max30102Ready = false;
bool sosPending = false;
uint8_t sosBurstRemaining = 0;
int lastBtnRaw = HIGH;
int stableBtnState = HIGH;
unsigned long lastBtnChangeMillis = 0;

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
    if (btnLowCount == 13) sosLatched = true;   // one event per press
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
  if (!ecgTimer.begin(TIMER_MODE_PERIODIC, type, ch, 250.0f, 0.0f, onEcgTimer)) return false;
  return ecgTimer.setup_overflow_irq() && ecgTimer.open() && ecgTimer.start();
}

// ---------------- ECG Filter & R-Peak Variables ----------------
float ecgMaBuf[5] = {0, 0, 0, 0, 0};
uint8_t ecgMaIdx = 0;
float ecgBaseline = 8192.0f;  // Mid-scale of 14-bit ADC (0..16383)
float ecgPeakEnv = 350.0f;
float ecgFiltered = 0.0f;
bool ecgInPeak = false;
float ecgRrBuf[6] = {800, 800, 800, 800, 800, 800};
uint8_t ecgRrIdx = 0;
float hrEcg = 0.0f;

// ---------------- PPG / SpO2 Rolling AC/DC Estimator ----------------
// Implements Eq. (3) & Eq. (4): R = (AC_red/DC_red)/(AC_ir/DC_ir), SpO2 = 110 - 25*R
const int PPG_WIN = 100;
long irMin = 9999999, irMax = 0, redMin = 9999999, redMax = 0;
double irSum = 0.0, redSum = 0.0;
int ppgCount = 0;
float hrPpg = 0.0f;
float spo2Pct = 0.0f;
float spo2Ema = 97.5f;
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
      particleSensor.setup(60, 4, 2, 100, 411, 4096);  // Red+IR, 100 Hz, 411 us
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
  connectWiFiNonBlocking();

  startEcgTimer();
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

  // 1) 5-point moving average (exact notch null at 50 Hz for fs = 250 Hz)
  ecgMaBuf[ecgMaIdx] = rawVal;
  ecgMaIdx = (ecgMaIdx + 1) % 5;
  float maVal = 0.0f;
  for (int i = 0; i < 5; i++) maVal += ecgMaBuf[i];
  maVal *= 0.2f;

  // 2) Baseline wander removal (EMA ~0.5 s time constant)
  ecgBaseline = 0.992f * ecgBaseline + 0.008f * maVal;
  ecgFiltered = maVal - ecgBaseline;

  // 3) Adaptive R-peak detector with 280 ms refractory period
  float absVal = fabsf(ecgFiltered);
  if (absVal > ecgPeakEnv) {
    ecgPeakEnv = 0.90f * ecgPeakEnv + 0.10f * absVal;
  } else {
    ecgPeakEnv = 0.999f * ecgPeakEnv + 0.001f * 200.0f;
  }
  float threshold = max(180.0f, 0.55f * ecgPeakEnv);

  if (ecgFiltered > threshold && !ecgInPeak && (nowMs - lastBeatEcgMillis) > 280UL) {
    unsigned long rr = nowMs - lastBeatEcgMillis;
    lastBeatEcgMillis = nowMs;
    ecgInPeak = true;
    if (rr >= 300UL && rr <= 1800UL) {
      ecgRrBuf[ecgRrIdx] = (float)rr;
      ecgRrIdx = (ecgRrIdx + 1) % 6;
      float sumRr = 0.0f;
      for (int i = 0; i < 6; i++) sumRr += ecgRrBuf[i];
      hrEcg = 60000.0f / (sumRr / 6.0f);  // Eq. (2)
    }
  } else if (ecgFiltered < threshold * 0.6f) {
    ecgInPeak = false;
  }
}

// Drain every sample the ISR has stored; time is counted in samples, not in loop passes
unsigned long ecgSampleClockMs = 0;
void drainEcgRing() {
  uint16_t pending = (uint16_t)(ecgHead - ecgTail);
  if (pending > ECG_RING) {                          // overrun: skip lost samples, keep time
    ecgSampleClockMs += (unsigned long)(pending - ECG_RING) * 4UL;
    ecgTail = ecgHead - ECG_RING;
  }
  while (ecgTail != ecgHead) {
    uint16_t v = ecgRing[ecgTail & (ECG_RING - 1)];
    ecgTail++;
    ecgSampleClockMs += 4UL;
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

  long irValue = particleSensor.getIR();
  long redValue = particleSensor.getRed();

  if (irValue < 50000L) {
    fingerDetected = false;
    return;
  }
  fingerDetected = true;

  // PPG heart rate beat detection
  if (checkForBeat(irValue)) {
    unsigned long delta = nowMs - lastBeatPpgMillis;
    lastBeatPpgMillis = nowMs;
    if (delta >= 300UL && delta <= 1800UL) {
      float bpm = 60000.0f / (float)delta;
      if (bpm >= 35.0f && bpm <= 200.0f) {
        hrPpg = (hrPpg == 0.0f) ? bpm : (0.75f * hrPpg + 0.25f * bpm);
      }
    }
  }

  // Rolling window AC/DC Ratio-of-Ratios SpO2 estimation (Eq. 3-4)
  if (irValue < irMin) irMin = irValue;
  if (irValue > irMax) irMax = irValue;
  if (redValue < redMin) redMin = redValue;
  if (redValue > redMax) redMax = redValue;
  irSum += (double)irValue;
  redSum += (double)redValue;
  ppgCount++;

  if (ppgCount >= PPG_WIN) {
    double dcIr = irSum / ppgCount;
    double dcRed = redSum / ppgCount;
    double acIr = (double)(irMax - irMin);
    double acRed = (double)(redMax - redMin);

    if (dcIr > 1000.0 && dcRed > 1000.0 && acIr > 10.0) {
      double R = (acRed / dcRed) / (acIr / dcIr);   // Eq. (3)
      float spo2Raw = (float)(110.0 - 25.0 * R);     // Eq. (4)
      spo2Raw = constrain(spo2Raw, 70.0f, 100.0f);
      spo2Ema = 0.75f * spo2Ema + 0.25f * spo2Raw;
      spo2Pct = spo2Ema;
    }

    // Reset window
    irMin = 9999999; irMax = 0; redMin = 9999999; redMax = 0;
    irSum = 0.0; redSum = 0.0; ppgCount = 0;
  }
}

// ---------------- Debounced SOS Button Check ----------------
void checkSosButton(unsigned long nowMs) {
  int raw = digitalRead(PIN_SOS_BUTTON);
  if (raw != lastBtnRaw) {
    lastBtnChangeMillis = nowMs;
    lastBtnRaw = raw;
  }
  if ((nowMs - lastBtnChangeMillis) > DEBOUNCE_MS && raw != stableBtnState) {
    stableBtnState = raw;
    if (stableBtnState == LOW) {  // Active LOW press
      sosPending = true;
      sosBurstRemaining = 3;  // 3x retransmit burst for reliability
      sosActiveUntilMillis = nowMs + SOS_DISPLAY_HOLD_MS;
      Serial.println(F("[SOS] EMERGENCY BUTTON PRESSED!"));
    }
  }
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
void updateLcd(unsigned long nowMs) {
  bool sosHold = (nowMs < sosActiveUntilMillis);
  float activeHr = (hrEcg >= 30.0f) ? hrEcg : hrPpg;
  String alertState = evaluateAlert(activeHr, spo2Pct, sosHold);
  char line[21];

  // Row 0: Header + Wi-Fi/MQTT status
  const char* netTag = mqtt.connected() ? "MQTT:OK" : (WiFi.status() == WL_CONNECTED ? "WiFi:OK" : "OFFLINE");
  snprintf(line, sizeof(line), "ID:%-4s %12s", PATIENT_ID, netTag);
  lcd.setCursor(0, 0); lcd.print(line);

  // Row 1: Heart Rate (ECG & PPG)
  snprintf(line, sizeof(line), "HR:%3.0f(E) %3.0f(P) BPM", hrEcg, hrPpg);
  lcd.setCursor(0, 1); lcd.print(line);

  // Row 2: SpO2
  if (fingerDetected) {
    snprintf(line, sizeof(line), "SpO2:%5.1f%%  %s", spo2Pct, (spo2Pct < THRESH_SPO2_LOW) ? "LOW!  " : "OK    ");
  } else {
    snprintf(line, sizeof(line), "SpO2: --.-%% NoFinger");
  }
  lcd.setCursor(0, 2); lcd.print(line);

  // Row 3: Alert / SOS Status
  if (sosHold) {
    snprintf(line, sizeof(line), "!! SOS ALERT SENT !!");
  } else {
    snprintf(line, sizeof(line), "STAT:%-15s", alertState.c_str());
  }
  lcd.setCursor(0, 3); lcd.print(line);
}

// ---------------- Main Non-Blocking Loop ----------------
void loop() {
  unsigned long nowUs = micros();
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
}

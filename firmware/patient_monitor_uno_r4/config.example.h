#pragma once
// Copy this file to config.h and replace placeholders before uploading.
// DO NOT commit config.h with real credentials to GitHub!

// Wi-Fi 2.4 GHz Settings (Arduino UNO R4 WiFi uses ESP32-S3-MINI-1)
#define WIFI_SSID       "YOUR_WIFI_SSID"
#define WIFI_PASSWORD   "YOUR_WIFI_PASSWORD"

// MQTT Broker Settings (e.g. local Mosquitto or HiveMQ Cloud)
#define MQTT_HOST       "broker.hivemq.com"
#define MQTT_PORT       1883
#define MQTT_USER       ""
#define MQTT_PASSWORD   ""
#define MQTT_CLIENT_ID  "uno-r4-rpm-p01"

// MQTT Topics
#define TOPIC_VITALS    "rpm/p01/vitals"
#define TOPIC_SOS       "rpm/p01/sos"
#define TOPIC_STATUS    "rpm/p01/status"

// Device Identifier
#define PATIENT_ID      "P01"

// Set to true to test LCD/Wi-Fi/MQTT/Dashboard pipeline without sensors attached
#define SIMULATION_MODE false

// Pin Definitions (Matches AUC2 Paper Table 3)
#define PIN_ECG_ANALOG  A0      // DuinoPeak ECG/EMG Bio-feedback Shield Channel 1
#define PIN_SOS_BUTTON  2       // Red momentary push button to GND (INPUT_PULLUP)
#define LCD_I2C_ADDR    0x27    // HW-061 PCF8574T I2C Backpack (try 0x3F if blank)

// Clinical Alert Thresholds (Educational Prototype Defaults)
#define THRESH_HR_HIGH  100.0f
#define THRESH_HR_LOW   55.0f
#define THRESH_SPO2_LOW 92.0f

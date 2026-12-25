#!/usr/bin/env bash
# Builds the three firmware versions for the PC (Linux, macOS or WSL; needs git, g++, python3).
set -e; cd "$(dirname "$0")"; mkdir -p libs build
get(){ [ -d "libs/$2" ] || { git clone -q "https://github.com/$1/$2" "libs/$2"; git -C "libs/$2" checkout -q "$3"; }; }
get sparkfun SparkFun_MAX3010x_Sensor_Library 72d5308
get bblanchon ArduinoJson 7d842eb
get johnrickman LiquidCrystal_I2C 738765e
one(){ python3 - "$1" "$2" <<'E'
import re,sys
n,p=sys.argv[1:]; s=open(p,encoding='utf8').read()   # add function prototypes, as the Arduino IDE does
pro=[m.group(1)+';' for m in re.finditer(r'^((?:void|bool|String)\s+\w+\([^)]*\))\s*\{',s,re.M)]
k=s.index('// ---------------- Hardware Objects'); s=s[:k]+'\n'.join(pro)+'\n'+s[k:]
open(f'build/{n}.cpp','w',encoding='utf8').write('#include "Arduino.h"\n#include "WiFiS3.h"\n'+s)
E
g++ -O2 -std=c++17 -w -DARDUINO=10800 -DARDUINOJSON_ENABLE_ARDUINO_STRING=0 -DARDUINOJSON_ENABLE_ARDUINO_STREAM=0 -DARDUINOJSON_ENABLE_ARDUINO_PRINT=0 -DARDUINOJSON_ENABLE_PROGMEM=0 -I. -Imock -Ilibs/ArduinoJson/src -Ilibs/SparkFun_MAX3010x_Sensor_Library/src -Ilibs/LiquidCrystal_I2C build/$1.cpp harness.cpp libs/SparkFun*/src/*.cpp libs/LiquidCrystal_I2C/LiquidCrystal_I2C.cpp -o build/$1; }
one V1  ../firmware/patient_monitor_uno_r4/patient_monitor_uno_r4.ino
one V1T ../firmware/ablation_v1t/ablation_v1t.ino
one V2  ../firmware/patient_monitor_uno_r4_v2/patient_monitor_uno_r4_v2.ino
echo "built: build/V1 build/V1T build/V2"

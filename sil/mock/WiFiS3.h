#pragma once
#include "Arduino.h"
enum {WL_CONNECTED=3, WL_CONNECT_FAILED=4, WL_DISCONNECTED=6};
class WiFiClient{};
struct WiFiT { unsigned long to=10000; void setTimeout(unsigned long t){to=t;} int status(); int begin(const char*,const char*); int RSSI(){return -60;} };
extern WiFiT WiFi;

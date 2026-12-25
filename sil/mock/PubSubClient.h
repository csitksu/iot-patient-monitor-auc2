#pragma once
#include "WiFiS3.h"
struct PubSubClient { PubSubClient(WiFiClient&){} void setServer(const char*,int){} void setBufferSize(int){} void setSocketTimeout(int){}
 bool connected(); void loop(){} bool connect(const char*); bool connect(const char*a,const char*,const char*){return connect(a);} int state(){return 0;}
 bool publish(const char*t,const char*p,bool r=false); };

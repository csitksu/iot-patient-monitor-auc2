#pragma once
#include "Arduino.h"
#define I2C_BUFFER_LENGTH 32
class TwoWire { public: uint32_t hz=100000; uint8_t addr=0,buf[64],rbuf[64]; int n=0,rn=0,ri=0;
 void begin(){} void setClock(uint32_t h){hz=h;}
 void beginTransmission(uint8_t a){addr=a;n=0;} size_t write(uint8_t b){buf[n++]=b;return 1;}
 uint8_t endTransmission(bool stop=true); uint8_t requestFrom(int a,int k);
 uint8_t requestFrom(int a,int k,int){return requestFrom(a,k);} int available(){return rn-ri;} int read(){return rbuf[ri++];} };
extern TwoWire Wire;

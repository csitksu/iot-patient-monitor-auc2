#pragma once
// Host-side Arduino API with a virtual clock (software-in-the-loop harness)
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <algorithm>
#include <math.h>
using std::max; using std::min;
typedef uint8_t byte; typedef bool boolean;
#define HIGH 1
#define LOW 0
#define INPUT_PULLUP 2
#define A0 14
#define PI 3.14159265358979f
#define F(x) x
#define PROGMEM
#define constrain(a,l,h) ((a)<(l)?(l):((a)>(h)?(h):(a)))
void sim_advance(uint64_t us);
extern uint64_t sim_us;
static inline unsigned long millis(){ return sim_us/1000; }
static inline unsigned long micros(){ return sim_us; }
static inline void delay(unsigned long ms){ sim_advance((uint64_t)ms*1000); }
static inline void delayMicroseconds(unsigned us){ sim_advance(us); }
int analogRead(int); int digitalRead(int);
static inline void pinMode(int,int){} static inline void analogReadResolution(int){}
static inline void noInterrupts(){} static inline void interrupts(){}
class String: public std::string { public: String(const char*s=""):std::string(s){} };
class Print { public: virtual size_t write(uint8_t)=0; virtual ~Print(){}
 size_t print(const char*s){ size_t n=0; while(*s){ write((uint8_t)*s++); n++;} return n; } };
struct SerialT { void begin(long){} template<class T> void print(T){} template<class T> void println(T){} void println(){} };
extern SerialT Serial;
#define B00000001 0b00000001
#define B00000010 0b00000010
#define B00000100 0b00000100
#define pgm_read_byte_near(x) (*(x))

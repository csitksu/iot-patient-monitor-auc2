// Virtual-clock harness: runs an UNMODIFIED .ino against synthetic signals.
#include "mock/Arduino.h"
#include "mock/Wire.h"
#include "mock/WiFiS3.h"
#include "mock/PubSubClient.h"
#include "mock/FspTimer.h"
#include <vector>
uint64_t sim_us=0; SerialT Serial; TwoWire Wire; WiFiT WiFi;
void (*sim_isr)(timer_callback_args_t*)=nullptr; uint64_t isr_period=0,isr_next=0; bool in_isr=false;
std::vector<float> ecg; std::vector<uint32_t> ir,red; // ecg 1 kHz, ppg 100 Hz(ADC conversions)
double T_end; double out0=-1,out1=-1,press0=-1,press1=-1; // seconds
bool wifi_ok=false,mqtt_ok=false; const uint64_t T_ASSOC=2000000,T_MQTT=100000; uint64_t assoc_at=0;
FILE*fo; std::vector<uint64_t> smp;
static bool ap(){double t=sim_us/1e6;return !(t>=out0&&t<out1);}
static void linkupd(){ if(!ap()){wifi_ok=mqtt_ok=false;assoc_at=0;} else if(assoc_at&&sim_us>=assoc_at){wifi_ok=true;assoc_at=0;} }
void sim_advance(uint64_t us){ uint64_t end=sim_us+us;
 if(sim_isr&&!in_isr){ while(isr_next<=end){ sim_us=isr_next; isr_next+=isr_period; in_isr=true; timer_callback_args_t a; sim_isr(&a); in_isr=false; } }
 sim_us=end; }
int analogRead(int){ smp.push_back(sim_us); double x=sim_us/1000.0; size_t i=(size_t)x; if(i+1>=ecg.size())return 8192; double f=x-i; double v=ecg[i]*(1-f)+ecg[i+1]*f; if(!in_isr)sim_advance(21); return (int)constrain(lround(v),0L,16383L);}
int digitalRead(int){ double t=sim_us/1e6; return (t>=press0&&t<press1)?LOW:HIGH; }
int WiFiT::status(){ linkupd(); return wifi_ok?WL_CONNECTED:WL_DISCONNECTED; }
int WiFiT::begin(const char*,const char*){ uint64_t s=sim_us; linkupd(); if(wifi_ok)return WL_CONNECTED;
 while(sim_us-s<(uint64_t)to*1000){ if(ap()&&!assoc_at)assoc_at=sim_us+T_ASSOC; if(status()==WL_CONNECTED)return WL_CONNECTED; sim_advance(1000);} 
 if(ap()&&!assoc_at)assoc_at=sim_us+T_ASSOC; return WL_CONNECT_FAILED; }
bool PubSubClient::connected(){ linkupd(); return mqtt_ok; }
bool PubSubClient::connect(const char*){ if(WiFi.status()!=WL_CONNECTED)return false; sim_advance(T_MQTT); linkupd(); mqtt_ok=wifi_ok; return mqtt_ok; }
bool PubSubClient::publish(const char*t,const char*p,bool){ if(!connected())return false; fprintf(fo,"P\t%.6f\t%s\t%s\n",sim_us/1e6,t,p); return true; }
// ---- I2C bus: 9 clocks/byte + start/stop; MAX30102 (0x57) register/FIFO model; LCD 0x27
uint8_t reg[256]; uint8_t ptr=0; int64_t taken=0,ovf=0; int lcdn=0; std::vector<uint64_t> lcdT; int64_t t0samp=-1;
static double sps(){ int a=1<<((reg[8]>>5)&7); if(a>32)a=32; static const int r[8]={50,100,200,400,800,1000,1600,3200}; return (double)r[(reg[0x0A]>>2)&7]/a; }
static int64_t produced(){ if(t0samp<0)return 0; return (int64_t)((sim_us-t0samp)/1e6*sps()); }
uint8_t TwoWire::endTransmission(bool){ sim_advance((9*(n+1)+2)*1000000ULL/hz);
 if(addr==0x57){ if(n)ptr=buf[0]; if(n>1){ reg[ptr]=buf[1]; if(ptr==9&&(buf[1]&0x40)){memset(reg,0,sizeof reg);} if(ptr==6||ptr==4){ t0samp=sim_us; taken=0; } } }
 else lcdT.push_back(sim_us); return 0; }
static void fifo(uint8_t*o){ int a=(int)lround(100/sps()); if(a<1)a=1; double st=t0samp/1e6+(taken+1)/sps(); double r=0,i=0; int64_t e=(int64_t)(st*100); for(int k=0;k<a;k++){ int64_t j=e-k; if(j<0)j=0; if(j>=(int64_t)ir.size())j=ir.size()-1; r+=red[j]; i+=ir[j]; } uint32_t R=r/a,I=i/a; o[0]=R>>16;o[1]=R>>8;o[2]=R;o[3]=I>>16;o[4]=I>>8;o[5]=I; taken++; }
uint8_t TwoWire::requestFrom(int a,int k){ sim_advance((9*(k+1)+2)*1000000ULL/hz); ri=0; rn=k; reg[0xFF]=0x15;
 int64_t p=produced(); if(p-taken>31){ ovf+=p-taken-31; taken=p-31; }
 for(int j=0;j<k;j++){ if(ptr==4)rbuf[j]=p&31; else if(ptr==6)rbuf[j]=taken&31; else if(ptr==7){ if(j%6==0){ if(p>taken)fifo(rbuf+j); else memset(rbuf+j,0,6);} } else rbuf[j]=reg[ptr]; } return k; }
void setup(); void loop();
template<class T> void rd(const char*f,std::vector<T>&v){FILE*q=fopen(f,"rb");fseek(q,0,2);long n=ftell(q);rewind(q);v.resize(n/sizeof(T));if(fread(v.data(),1,n,q)){}fclose(q);}
int main(int c,char**v){ std::string d=v[1]; rd((d+".ecg").c_str(),ecg); rd((d+".ir").c_str(),ir); rd((d+".red").c_str(),red); fo=fopen(v[2],"w"); T_end=atof(v[3]);
 if(c>5){out0=atof(v[4]);out1=atof(v[5]);} if(c>7){press0=atof(v[6]);press1=atof(v[7]);}
 setup(); smp.clear(); lcdT.clear(); double t1=sim_us/1e6; double lp=0,lpOut=0; while(sim_us<T_end*1e6){ uint64_t a=sim_us; bool o=!ap(); loop(); sim_advance(100); double d=(sim_us-a)/1e6; lp=std::max(lp,d); if(o)lpOut=std::max(lpOut,d);} 
 double mx=0,sum=0,big=0; for(size_t i=1;i<smp.size();i++){double dt=(smp[i]-smp[i-1])/1e3; if(dt>mx)mx=dt; if(dt>4.5)big++;}
 // display gap and sampling gap inside [15 s, end]
 double g=0; for(size_t i=1;i<lcdT.size();i++) g=std::max(g,(lcdT[i]-lcdT[i-1])/1e6); if(!lcdT.empty()) g=std::max(g,(sim_us-lcdT.back())/1e6);
 fprintf(fo,"S\t%.4f\t%.3f\t%.5f\t%.3f\t%lld\t%.4f\t%.4f\n", smp.size()/(sim_us/1e6-t1), mx, big/std::max<size_t>(1,smp.size()), g,(long long)ovf,lp,lpOut); if(const char*q=getenv("SIL_DUMP")){FILE*z=fopen(q,"w");for(auto s:smp)fprintf(z,"%.6f\n",s/1e6);fclose(z);} fclose(fo); }

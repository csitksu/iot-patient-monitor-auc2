#pragma once
struct timer_callback_args_t{};
enum {TIMER_MODE_PERIODIC, TIMER_SOURCE_DIV_1, GPT_TIMER, AGT_TIMER};
extern void (*sim_isr)(timer_callback_args_t*); extern uint64_t isr_period, isr_next; extern uint64_t sim_us;
struct FspTimer { static int8_t get_available_timer(uint8_t&t){t=GPT_TIMER;return 1;} static int8_t get_available_timer(uint8_t&t,bool){t=GPT_TIMER;return 1;} static void force_use_of_pwm_reserved_timer(){}
 void (*cb)(timer_callback_args_t*)=nullptr; double f=0;
 bool begin(int,uint8_t,uint8_t,float hz,float,void(*c)(timer_callback_args_t*)){cb=c;f=hz;return true;}
 bool setup_overflow_irq(){return true;} bool open(){return true;}
 bool start(){sim_isr=cb;isr_period=(uint64_t)(1e6/f);isr_next=sim_us+isr_period;return true;} };

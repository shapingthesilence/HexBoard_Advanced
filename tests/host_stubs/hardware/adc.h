#pragma once
#include <stdint.h>
#define ADC_CS_EN_BITS 1u
#define ADC_CS_READY_BITS 0x100u
#define ADC_CS_START_ONCE_BITS 4u
#define ADC_CS_START_MANY_BITS 8u
#define ADC_CS_TS_EN_BITS 2u
#define ADC_CS_ERR_BITS 0x200u
#define ADC_CS_RROBIN_LSB 16u
#define ADC_CS_RROBIN_BITS 0x1ff0000u
#define ADC_FCS_EMPTY_BITS 0x100u
#define ADC_FCS_EN_BITS 1u
#define ADC_FCS_OVER_BITS 0x800u
struct FakeAdc { volatile uint32_t cs = 0, fcs = 0x100, fifo = 0, div = 0, result = 0; };
static FakeAdc fake_adc;
static FakeAdc* adc_hw = &fake_adc;
inline unsigned fake_adc_input = 0;
inline void (*fake_adc_start_hook)(unsigned) = nullptr;
inline bool fake_adc_enable_fails = false;
inline void hw_set_bits(volatile uint32_t* reg, uint32_t bits) {
 *reg |= bits;
 if(reg == &adc_hw->cs && bits == ADC_CS_EN_BITS && !fake_adc_enable_fails)*reg |= ADC_CS_READY_BITS;
 if(reg == &adc_hw->cs && bits == ADC_CS_START_ONCE_BITS) {
  *reg = ADC_CS_EN_BITS | ADC_CS_READY_BITS;
  if(fake_adc_start_hook)fake_adc_start_hook(fake_adc_input);
 }
}
inline void adc_init() {fake_adc={};}
inline void adc_set_round_robin(unsigned mask) {adc_hw->cs=(adc_hw->cs & ~ADC_CS_RROBIN_BITS)|(mask<<16);}
inline void adc_set_temp_sensor_enabled(bool) {}
inline void adc_fifo_setup(bool enabled, bool, unsigned, bool, bool) {adc_hw->fcs=ADC_FCS_EMPTY_BITS | (enabled?1u:0u);}
inline void adc_gpio_init(unsigned) {}
inline void adc_select_input(unsigned input) {fake_adc_input=input;}
inline unsigned fake_adc_fifo_index = 0;
inline bool fake_adc_timeout = false;
inline void adc_run(bool run) {
 if(run){adc_hw->cs|=ADC_CS_START_MANY_BITS;fake_adc_fifo_index=0;adc_hw->fcs&=~ADC_FCS_EMPTY_BITS;
  if(fake_adc_start_hook)fake_adc_start_hook(0);
  if(!(adc_hw->cs&ADC_CS_READY_BITS)) {fake_adc_timeout=true;adc_hw->fcs|=ADC_FCS_EMPTY_BITS;}
 }else {adc_hw->cs&=~ADC_CS_START_MANY_BITS;adc_hw->cs|=ADC_CS_READY_BITS;adc_hw->fcs|=ADC_FCS_EMPTY_BITS;fake_adc_timeout=false;}
}
inline uint16_t adc_fifo_get() {
 const uint16_t sample=adc_hw->result | ((adc_hw->cs&ADC_CS_ERR_BITS)?0x8000:0);
 if(++fake_adc_fifo_index<7 && fake_adc_start_hook)fake_adc_start_hook(fake_adc_fifo_index);
 return sample;
}
inline uint16_t adc_fifo_get_blocking(){return adc_fifo_get();}

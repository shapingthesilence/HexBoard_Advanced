#include "led_transport.h"
#if defined(ARDUINO_ARCH_RP2040)
#include <hardware/pio.h>
#include <hardware/dma.h>
#include <hardware/clocks.h>
#include <hardware/timer.h>

void LedTransport::begin() {
  // WS2812: ten PIO cycles/bit, T1=2, T2=5, T3=3. One side-set pin.
  const uint16_t code[] = {
    uint16_t(pio_encode_out(pio_x,1) | pio_encode_sideset(1,0) | pio_encode_delay(2)),
    uint16_t(pio_encode_jmp_not_x(3) | pio_encode_sideset(1,1) | pio_encode_delay(1)),
    uint16_t(pio_encode_jmp(0) | pio_encode_sideset(1,1) | pio_encode_delay(4)),
    uint16_t(pio_encode_nop() | pio_encode_sideset(1,0) | pio_encode_delay(4))};
  const pio_program program = {code,4,-1};
  PIO pio = nullptr;
  unsigned offset;
  if (!pio_claim_free_sm_and_add_program_for_gpio_range(&program, &pio, &sm_, &offset,
      HexBoardHardware::kPinLedsData,1,true)) return;
  dma_ = dma_claim_unused_channel(false);
  if (dma_ < 0) { pio_remove_program_and_unclaim_sm(&program,pio,sm_,offset); return; }
  pio_ = pio;
  auto c = pio_get_default_sm_config();
  sm_config_set_wrap(&c,offset,offset+3);
  sm_config_set_sideset(&c,1,false,false);
  sm_config_set_sideset_pins(&c,HexBoardHardware::kPinLedsData);
  sm_config_set_out_shift(&c,false,true,24);
  sm_config_set_fifo_join(&c,PIO_FIFO_JOIN_TX);
  sm_config_set_clkdiv(&c,float(clock_get_hz(clk_sys))/8000000.f);
  pio_gpio_init(pio,HexBoardHardware::kPinLedsData);
  pio_sm_set_consecutive_pindirs(pio,sm_,HexBoardHardware::kPinLedsData,1,true);
  pio_sm_init(pio,sm_,offset,&c);
  pio_sm_set_enabled(pio,sm_,true);
  auto d = dma_channel_get_default_config(dma_);
  channel_config_set_transfer_data_size(&d,DMA_SIZE_32);
  channel_config_set_read_increment(&d,true);
  channel_config_set_write_increment(&d,false);
  channel_config_set_dreq(&d,pio_get_dreq(pio,sm_,true));
  dma_channel_configure(dma_,&d,&pio->txf[sm_],wire_,0,false);
  ready_ = true;
}
bool LedTransport::busy() {
  if(encoding_)return encode();
  if (!inFlight_) return false;
  if (dma_channel_is_busy(dma_)) return true;
  if (!draining_) { drainedAt_=time_us_32(); draining_=true; }
  // DMA completion is NOT wire completion. Eight FIFO words + shifter can
  // still take 270 us; retain a further 300-us reset/latch interval.
  if (time_us_32()-drainedAt_ < 570) return true;
  inFlight_=draining_=false;
  return false;
}
void LedTransport::transmit(){
  dma_channel_set_read_addr(dma_,wire_,false);
  dma_channel_set_trans_count(dma_,HexBoardHardware::kLedCount,true);
  inFlight_=true;draining_=false;
}
#else
void LedTransport::begin(){ready_=true;}
bool LedTransport::busy(){return encoding_?encode():false;}
void LedTransport::transmit(){}
#endif
bool LedTransport::show(bool limit,bool smooth){
  if(!ready_||busy())return false;
  requestedMa_=LedColorMath::estimatedMa(sum8_,HexBoardHardware::kLedCount);
  renderBoundMa_=limit&&limitMa_<requestedMa_?limitMa_:requestedMa_;
  const uint16_t hard=limit?LedColorMath::limitGain(sum16_,sum8_,limitMa_,HexBoardHardware::kLedCount):65535;
  if(limit&&smooth)gain_=release_.apply(hard,millis());
  else {release_.reset();gain_=hard;}
  if(fade_!=65535)gain_=uint16_t((uint32_t(gain_)*fade_+32767)/65535);
  cursor_=outputSum_=0;wireChanged_=!haveFrame_;encoding_=true;return true;
}
bool LedTransport::encode(){
  for(unsigned n=0;n<16&&cursor_<HexBoardHardware::kLedCount;++n,++cursor_){
    const auto c=pixels_[cursor_];const unsigned r=LedColorMath::output(c.r,gain_),g=LedColorMath::output(c.g,gain_),b=LedColorMath::output(c.b,gain_);
    const uint32_t word=g<<24|r<<16|b<<8;wireChanged_|=wire_[cursor_]!=word;wire_[cursor_]=word;outputSum_+=r+g+b;
  }
  if(cursor_==HexBoardHardware::kLedCount){encoding_=false;previousMa_=estimatedMa_;
    estimatedMa_=LedColorMath::estimatedMa(outputSum_,HexBoardHardware::kLedCount);
    if(wireChanged_){haveFrame_=true;++frames_;transmit();}else ++unchanged_;}
  return true;
}

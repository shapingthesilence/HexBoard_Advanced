#include <cassert>
#include <deque>
#include <vector>
#include <iostream>
#include "../src/app/audio_swd.cpp"
namespace BoardBringup { void resetAudio() {} void setDacReleased(bool) {} }
std::deque<bool> incoming;
std::vector<bool> outgoing;
void bits(uint32_t value,unsigned count) { for(unsigned i=0;i<count;++i)incoming.push_back((value>>i)&1); }
void reply(uint32_t ack,uint32_t value=0,bool badParity=false,bool read=true) {
  bits(0,1);bits(ack,3);
  if(ack==1 && read){bits(value,32);bits(__builtin_parity(value)^badParity,1);}
  bits(0,1);
}
void setup() {
  incoming.clear();outgoing.clear();gpio_set_dir(kPinAudioSwdio,GPIO_OUT);
  fake_gpio_read_hook=[](unsigned){assert(!incoming.empty());bool b=incoming.front();incoming.pop_front();return b;};
  fake_gpio_write_hook=[](unsigned pin,bool value){if(pin==kPinAudioSwclk&&value&&fake_gpio_output[kPinAudioSwdio])outgoing.push_back(fake_gpio_value[kPinAudioSwdio]);};
}
uint8_t header(){uint8_t h=0;for(unsigned i=0;i<8;++i)h|=outgoing[i]<<i;return h;}
int main(){
  uint32_t value=0;
  setup();reply(1,0x4c013477);assert(transfer(false,true,0,value));assert(value==0x4c013477&&header()==0xa5&&incoming.empty());
  setup();reply(2);reply(1,0x12345678);assert(transfer(true,true,12,value));assert(value==0x12345678&&header()==0x9f&&incoming.empty());
  setup();reply(1,0x12345678,true);assert(!transfer(false,true,0,value));assert(std::string(error)=="swd_parity");assert(transferRead&&!transferAp&&transferAck==1&&transferValue==0x12345678);
  setup();reply(4);assert(!transfer(false,true,0,value));assert(std::string(error)=="swd_fault");
  setup();for(unsigned i=0;i<100;++i)reply(2);assert(!transfer(false,true,0,value));assert(std::string(error)=="swd_wait_timeout");
  setup();reply(1,0,false,false);value=0xabcdef01;assert(transfer(false,false,8,value));assert(header()==0xb1&&incoming.empty());
  assert(sizeof(kCallStub)%4==0);
  std::cout<<"SWD headers, posted-read wire responses, parity, WAIT bounds and FAULT handling passed\n";
}

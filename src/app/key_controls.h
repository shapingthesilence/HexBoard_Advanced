#pragma once
#include <stdint.h>
#include "../scanner/hall_scanner.h"

// Keys an on-screen tool borrows from the layout: the sound editor's key
// controls. Core 0 only. The event drain offers every local key event to
// take() before it is published to notes, MIDI, the arpeggiator, Sketchbook,
// the LED animation and a linked board; the tool reads the presses it was
// given with pop(), in its own visit. No scanner state is involved.
//
// Who owns a press is decided at its note-on and holds until that key comes
// up. A note that was already sounding keeps its pressure and its release, and
// a press taken as a control never reaches the layout, even if the tool lets
// the key go while it is still down.
namespace KeyControls {
struct Gate {
  static constexpr unsigned kKeys=HexBoardHardware::kMainKeyCount,kWords=(kKeys+31)/32,kQueue=8;
  // Borrow these keys from now on; none (count 0) gives every key back.
  // Presses not yet read are dropped either way.
  void borrow(const uint8_t* keys,unsigned count){
    for(uint32_t& word:borrowed_)word=0;
    for(unsigned i=0;i<count;++i)if(keys[i]<kKeys)borrowed_[keys[i]>>5]|=1u<<(keys[i]&31);
    borrowing_=count!=0;queued_=0;
  }
  bool borrowing()const{return borrowing_;}
  bool borrowed(unsigned key)const{return key<kKeys&&((borrowed_[key>>5]>>(key&31))&1);}
  // True: the event belongs to the tool and must not be published.
  // sounding: the layout delivered this key's note-on and not yet its note-off.
  bool take(const HallVelocityEvent& e,bool sounding){
    if(e.type==HallVelocityEventType::Reset){for(uint32_t& word:taken_)word=0;queued_=0;return false;}
    if(e.key_id>=kKeys)return false;
    const unsigned word=e.key_id>>5;const uint32_t bit=1u<<(e.key_id&31);
    if(e.type==HallVelocityEventType::NoteOn){
      if(!(borrowed_[word]&bit)){taken_[word]&=~bit;return false;}
      taken_[word]|=bit;
      if(queued_<kQueue)queue_[(head_+queued_++)%kQueue]=uint8_t(e.key_id);
      return true;
    }
    if(!(taken_[word]&bit))return false;
    if(e.type==HallVelocityEventType::NoteOff)taken_[word]&=~bit;
    // A note the layout still holds on this key gets its release.
    return !sounding;
  }
  bool pop(uint8_t& key){
    if(!queued_)return false;
    key=queue_[head_];head_=uint8_t((head_+1)%kQueue);--queued_;return true;
  }
 private:
  uint32_t borrowed_[kWords]={},taken_[kWords]={};
  uint8_t queue_[kQueue]={},head_=0,queued_=0;
  bool borrowing_=false;
};
inline Gate gate;
}

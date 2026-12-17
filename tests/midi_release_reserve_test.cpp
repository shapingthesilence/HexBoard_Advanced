#include <cassert>
#include "../src/app/midi_output.cpp"
int main() {
  MidiOutput::begin();
  HexBoardContent::Key map[133]={};
  HallVelocityEvent e;e.type=HallVelocityEventType::NoteOn;e.velocity=90;
  for(unsigned source=0;source<2;++source) {
    for(unsigned key=0;key<133;++key) {
      map[key].count=4;
      for(unsigned tone=0;tone<4;++tone) {
        const unsigned index=source*532+key*4+tone;
        map[key].tones[tone]={double(index%128),uint8_t(index/128+1)};
      }
    }
    MidiOutput::publishMap(map);
    for(unsigned key=0;key<133;++key) {
      e.key_id=key;
      if(source)MidiOutput::handleLinkedEvent(e);else MidiOutput::handleVelocityEvent(e);
      while(MidiTransport::available()<MidiTransport::kCapacity)MidiTransport::service();
    }
  }
  assert(MidiOutput::status().active_notes==1064);
  MidiUSB.writable=false;
  while(MidiTransport::available()>MidiTransport::kReleaseReserve)
    assert(MidiTransport::note(0xa0,60,1));
  const auto rejected=MidiTransport::rejected();
  uint8_t bulk[]={0xf0,0xf7};
  assert(!MidiTransport::sysex(bulk,sizeof(bulk))); // Bulk cannot consume releases.
  const auto bulkRejected=MidiTransport::rejected();
  MidiOutput::panic();
  assert(bulkRejected==rejected+1);
  assert(MidiOutput::status().active_notes==0 && MidiTransport::rejected()==bulkRejected);
  assert(MidiTransport::available()==MidiTransport::kReleaseReserve-1064);
  MidiUSB.writable=true;
  while(MidiTransport::available()<MidiTransport::kCapacity)MidiTransport::service();
}

// The MIDI inputs' stream parser and echo guard (src/musical/midi_input.h).
#include "../src/musical/midi_input.h"
#include <algorithm>
#include <cassert>
#include <deque>
#include <vector>
using namespace MidiInput;
namespace {
std::vector<Message> channel, realtime;
Parser parser;
void feed(std::vector<uint8_t> bytes) {
  for (auto b : bytes) {
    Message m;
    const auto r = parser.feed(b, m);
    if (r == Parser::Channel) channel.push_back(m);
    if (r == Parser::Realtime) realtime.push_back(m);
  }
}
bool is(const Message& m, uint8_t s, uint8_t a, uint8_t b) { return m.status == s && m.a == a && m.b == b; }
}  // namespace
int main() {
  // Data without a status is not a message; running status carries on; clock
  // bytes fall anywhere, inside a message too, without breaking it.
  feed({60, 90, 0x90, 60, 0xf8, 90, 62, 0xfe, 0, 0xd3, 40, 41});
  assert(channel.size() == 4 && is(channel[0], 0x90, 60, 90) && is(channel[1], 0x90, 62, 0));
  assert(channel[1].noteOff() && !channel[1].noteOn() && is(channel[2], 0xd3, 40, 0) && channel[2].channel() == 4 && is(channel[3], 0xd3, 41, 0));
  assert(realtime.size() == 2 && realtime[0].status == 0xf8 && realtime[1].status == 0xfe);
  // SysEx and song position pass by, and end running status. A cut-off message is dropped.
  channel.clear();
  feed({0xf0, 0x7e, 60, 90, 0xf7, 60, 90, 0xf2, 1, 2, 3, 0x80, 60, 0xb1, 64, 127, 0xe0, 0, 64});
  assert(channel.size() == 2 && is(channel[0], 0xb1, 64, 127) && is(channel[1], 0xe0, 0, 64));

  const Message on{0x90, 60, 90}, off{0x80, 60, 0};
  // Nothing sent: nothing is an echo.
  { EchoGuard g; assert(!g.echo(on, 0) && !g.echo(off, 1) && !g.looping(1)); }
  // A held note's echo, however late, and then its release's; each only once.
  {
    EchoGuard g; g.sent(on, 0);
    assert(!g.echo({0x90, 60, 91}, 5) && !g.echo({0x91, 60, 90}, 5) && !g.echo({0x90, 61, 90}, 5));
    assert(g.echo(on, 300) && !g.echo(on, 301) && g.looping(301));
    assert(!g.echo(off, 400));  // Ours has not been sent, so this one is the player's.
    g.sent(off, 400);
    assert(g.echo(off, 700) && !g.echo(off, 701));
  }
  // Short note: over before its echo arrives.
  { EchoGuard g; g.sent(on, 0); g.sent(off, 10); assert(g.echo(on, 20) && g.echo(off, 30)); }
  // A player repeating a note at one velocity, with no loop, hears every one.
  {
    EchoGuard g;
    for (uint32_t t = 0; t < 4000; t += 80) { assert(!g.echo(on, t)); g.sent(on, t); assert(!g.echo(off, t + 40)); g.sent(off, t + 40); }
    assert(!g.looping(4000));
  }
  // An echo whose release is lost cannot eat a release for long.
  { EchoGuard g; g.sent(on, 0); assert(g.echo(on, 10)); g.sent(off, 20); assert(!g.echo(off, 1100)); }
  // Controls are echoes only in a proven loop, and in order.
  {
    EchoGuard g; const Message one{0xb0, 1, 1}, two{0xb0, 1, 2};
    g.sent(one, 0); assert(!g.echo(one, 5));
    g.sent(on, 10); assert(g.echo(on, 15));
    g.clear(); g.sent(on, 20); assert(g.echo(on, 25)); g.sent(one, 30); g.sent(two, 31);
    assert(g.echo(one, 40) && g.echo(two, 41) && !g.echo(two, 42));
  }
  // Late and uneven echoes, as over real USB from a busy computer (found on the
  // board at 50 ms). Short notes among long ones: 70 ms held, every 100 ms, with
  // echoes from 45 ms to later than the note itself. Echoes slower than
  // the notes are long may slip through until one times the loop, but must not go
  // on circling, and nothing may stay down.
  for (uint32_t slowest : {60u, 85u, 140u}) for (uint32_t seed = 1; seed <= 40; ++seed) {
    EchoGuard g; std::deque<std::pair<uint32_t, Message>> wire; uint32_t random = seed, last = 0; unsigned out = 0; int held = 0; bool ringing[128] = {};
    const auto send = [&](Message m, uint32_t t) {
      g.sent(m, t); random = random * 1103515245 + 12345; last = std::max(last, t + 45 + (random >> 16) % (slowest - 44)); wire.push_back({last, m}); };
    const auto play = [&](Message m, uint32_t t) { // As the board: a repeat ends the note first.
      if (ringing[m.a]) { ringing[m.a] = false; --held; send({0x80, m.a, 0}, t); }
      if (m.noteOn()) { ringing[m.a] = true; ++held; ++out; send(m, t); } };
    for (uint32_t t = 0; t < 12000; ++t) {
      const uint32_t beat = t / 100, in = t % 100; const uint8_t note = uint8_t(60 + beat % 5 * 2);
      if (beat < 50) {
        const uint32_t length = beat < 2 ? 95 : 70; // The first show the delay.
        if (in == 0) play({0x90, note, 60}, t);
        if (in == length) play({0x80, note, 0}, t);
      }
      while (!wire.empty() && wire.front().first <= t) { const Message m = wire.front().second; wire.pop_front(); if (!g.echo(m, t)) play(m, t); }
    }
    assert(wire.empty() && !held && out >= 50 && out <= (slowest <= 85 ? 50u : 75u));
  }
  // A loop that has ended: the same note played again and again is not taken for
  // its echo, but for repeats faster than the loop was, and those not for long.
  { EchoGuard g; const Message hit{0x90, 60, 100}, up{0x80, 60, 0}; g.sent(hit, 0); assert(g.echo(hit, 50)); g.sent(up, 60); assert(g.echo(up, 110));
    unsigned lost = 0; for (uint32_t t = 200; t < 20200; t += 200) { if (g.echo(hit, t)) { ++lost; continue; } g.sent(hit, t); g.echo(up, t + 50); g.sent(up, t + 50); } assert(!lost);
    EchoGuard fast; fast.sent(hit, 0); assert(fast.echo(hit, 50)); fast.sent(up, 60); fast.echo(up, 110);
    for (uint32_t t = 200; t < 20200; t += 100) { if (fast.echo(hit, t)) { assert(t < 10100); continue; } fast.sent(hit, t); fast.echo(up, t + 50); fast.sent(up, t + 50); } }
  // The whole circle: a computer that returns all it is sent, after a delay. The
  // board plays what arrives and sends it on. Each note plays once and ends.
  for (uint32_t delay : {1u, 7u, 20u, 45u, 59u}) {
    EchoGuard g; std::deque<std::pair<uint32_t, Message>> wire; unsigned played = 0; int held = 0; bool down = false;
    for (uint32_t t = 0; t < 6000; ++t) {
      auto take = [&](const Message& m) {
        if (g.echo(m, t)) return;
        if (m.noteOn()) { ++played; if (!down) ++held; down = true; } else { if (!down) return; down = false; --held; }
        g.sent(m, t); wire.push_back({t + delay, m});
      };
      while (!wire.empty() && wire.front().first <= t) { const auto m = wire.front().second; wire.pop_front(); take(m); }
      if (t < 2000 && t % 125 == 0) take(on);
      if (t < 2000 && t % 125 == 90) take(off);
    }
    assert(played == 16 && !held && wire.empty());
  }
}

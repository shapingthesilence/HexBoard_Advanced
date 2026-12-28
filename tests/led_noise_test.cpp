#include <cassert>
#include <iostream>
#include "../src/app/led_diagnostics.cpp"
#include "../src/scanner/key_map.h"
unsigned frameCopyCalls=0;
namespace HallScannerRuntime { bool copyLatestFrame(HallScanFrame&) { ++frameCopyCalls;return false; } }
bool keyHeld = false;
namespace MidiOutput { bool anyHeld() { return keyHeld; } }
uint16_t testPeaks[kMainKeyCount] = {}, testRests[kMainKeyCount] = {};
namespace Calibration {
uint16_t capturedRawDelta(uint16_t key) { return testPeaks[key]; }
uint16_t capturedRestRaw(uint16_t key) { return testRests[key]; }
}
// Content at the resting level and user brightness: the lights at idle.
LedColorMath::Rgb16 resting(uint8_t r,uint8_t g,uint8_t b){
  const auto c=LedTransport::Color(r,g,b);const unsigned l=g_rest_level16;
  return LedColorMath::drive({uint16_t((uint32_t(c.r)*l+32767)/65535),uint16_t((uint32_t(c.g)*l+32767)/65535),
                              uint16_t((uint32_t(c.b)*l+32767)/65535)},g_config.brightness);
}
void testSerpentineColors() {
  // Light each logical key alone and inspect the actual renderer's pixel output.
  // This covers every row, row boundary and the last key, not just the helper.
  bool seen[kLedCount] = {};
  g_web_colors = true;
  for (uint8_t row = 0; row < kRowCount; ++row) {
    const uint16_t start = HexBoardKeyMap::rowStartIndex(row);
    const uint8_t length = HexBoardKeyMap::rowLength(row);
    for (uint8_t col = 0; col < length; ++col) {
      const uint16_t key = start + col;
      const uint16_t expected = start + (length == 10 ? length - 1 - col : col);
      assert(HexBoardLeds::pixelForKey(key) == expected);
      assert(!seen[expected]); seen[expected] = true;
      for (auto& color : g_web_palette) color = {0, 0, 0};
      g_web_palette[key] = {0, 255, 255};
      renderPattern(HallScanFrame{}, 0);
      for (uint16_t pixel = 0; pixel < kLedCount; ++pixel)
        assert(g_strip.getPixelColor(pixel) == (pixel == expected ? resting(255,0,0) : 0u));
    }
  }
  for (bool mapped : seen) assert(mapped);
  LedDiagnostics::clearWebColors();
}
int main() {
  assert(LedDiagnostics::config().power_enabled && LedDiagnostics::config().brightness == 128);
  assert(LedDiagnostics::config().animation == LedAnimation::Mode::Splash);
  LedDiagnostics::setPowerEnabled(false);
  LedDiagnostics::setAnimation(LedAnimation::Mode::Off);
  LedDiagnostics::setBrightness(32);
  LedDiagnostics::service();assert(frameCopyCalls==0); // No raw-frame work for ordinary lighting.
  g_baseline_valid=true;LedDiagnostics::service();assert(frameCopyCalls==1);g_baseline_valid=false;
  LedDiagnostics::setPattern(LedDiagnostics::Pattern::Scan);LedDiagnostics::service();assert(frameCopyCalls==2);
  LedDiagnostics::setPattern(LedDiagnostics::Pattern::CalibrationLive);LedDiagnostics::service();assert(frameCopyCalls==3);
  LedDiagnostics::setPattern(LedDiagnostics::Pattern::Off);
  testSerpentineColors();
  // Animation retains hue and cannot brighten host-owned or calibration colors.
  LedDiagnostics::setBrightness(32);
  HexBoardContent::Color palette[kLedCount];for(auto& c:palette)c={0,255,255};
  const auto renderKey=[](unsigned key){renderWebPixel(key,animated()?g_animation_headroom:0);};
  LedDiagnostics::setWebColors(palette);LedDiagnostics::setAnimation(LedAnimation::Mode::Glow);
  HallVelocityEvent note;note.type=HallVelocityEventType::NoteOn;note.key_id=0;note.velocity=127;
  LedAnimation::engine.event(note,1000);LedAnimation::engine.beginFrame(1000);
  renderKey(0);renderKey(1);
  assert(g_strip.getPixelColor(0).r>g_strip.getPixelColor(1).r);
  assert(g_strip.getPixelColor(0).g==0);
  LedDiagnostics::setAnimation(LedAnimation::Mode::Splash);
  LedAnimation::engine.event(note,1000);LedAnimation::engine.beginFrame(1033);renderKey(1);
  const auto peakPwm=g_strip.getPixelColor(1).r;
  assert(g_strip.getPixelColor(1).g==0 && g_strip.getPixelColor(1).b==0);
  LedAnimation::engine.beginFrame(1153);renderKey(1);const auto halfPwm=g_strip.getPixelColor(1).r;
  LedAnimation::engine.beginFrame(1273);renderKey(1);const auto restPwm=g_strip.getPixelColor(1).r;
  assert(halfPwm>restPwm&&halfPwm<(peakPwm+restPwm)/2); // Half apparent fade is not half PWM.
  const auto apparent=LedAnimation::engine.level16(1);
  assert(g_strip.getPixelColor(1)==LedColorMath::drive({uint16_t(apparent),0,0},32));
  LedDiagnostics::setAnimationContrast(100);renderKey(1);
  assert(g_strip.getPixelColor(1)==LedColorMath::drive({80*257,0,0},32));
  // Without animation, and under the Hall calibration overlay, keys keep the
  // resting brightness the animated lights idle at.
  LedDiagnostics::setWebColors(palette,false);renderKey(1);
  assert(g_strip.getPixelColor(1)==LedColorMath::drive({80*257,0,0},32));
  LedDiagnostics::setCalibrationColors(palette);renderKey(1);
  assert(g_strip.getPixelColor(1)==LedColorMath::drive({80*257,0,0},32));
  LedDiagnostics::setCalibrationColors(nullptr);
  // Key lights: a tool's colour replaces the layout's on its keys, at the
  // user's brightness and outside the animation's level. Black is a dark key,
  // every other key keeps the layout, and the same list again is no new frame.
  {
    const uint8_t keys[]={1,9};const uint16_t colors[]={0xffff,0x0000};
    const auto at=[](unsigned key){return g_strip.getPixelColor(HexBoardLeds::pixelForKey(key));};
    renderKey(2);const auto layout=at(2);assert(layout==LedColorMath::drive({80*257,0,0},32));
    LedDiagnostics::setKeyLights(keys,colors,2);assert(g_dirty&&!g_rendering);
    renderKey(1);renderKey(9);renderKey(2);
    assert(at(1)==LedColorMath::drive(LedTransport::Color(255,255,255),32)&&at(9)==LedColorMath::drive({0,0,0},32)&&at(2)==layout);
    g_dirty=false;LedDiagnostics::setKeyLights(keys,colors,2);assert(!g_dirty);
    const uint16_t dimmer[]={0x8410,0x0000};LedDiagnostics::setKeyLights(keys,dimmer,2);assert(g_dirty);
    renderKey(1);assert(at(1)==LedColorMath::drive(LedTransport::Color(16*255/31,32*255/63,16*255/31),32));
    LedDiagnostics::setKeyLights(nullptr,nullptr,0);assert(g_dirty);renderKey(1);renderKey(9);
    assert(at(1)==layout&&at(9)==layout);
    g_dirty=false;LedDiagnostics::setKeyLights(nullptr,nullptr,0);assert(!g_dirty);
    // Shaded layout keys keep their colour at a lower level; a lit key is not shaded.
    const uint8_t shade[]={2,1};LedDiagnostics::setKeyShade(shade,2);assert(g_dirty);renderKey(2);renderKey(3);
    assert(at(2)==LedColorMath::drive({uint16_t(80*257*96>>8),0,0},32)&&at(3)==layout);
    LedDiagnostics::setKeyLights(keys,colors,2);renderKey(1);assert(at(1)==LedColorMath::drive(LedTransport::Color(255,255,255),32));
    LedDiagnostics::setKeyLights(nullptr,nullptr,0);g_dirty=false;LedDiagnostics::setKeyShade(shade,2);assert(!g_dirty);
    LedDiagnostics::setKeyShade(nullptr,0);assert(g_dirty);renderKey(2);assert(at(2)==layout);
  }
  LedDiagnostics::setAnimationContrast(0);
  LedDiagnostics::setAnimation(LedAnimation::Mode::Off);LedDiagnostics::clearWebColors();
  LedDiagnostics::setBrightness(4);
  LedDiagnostics::setPattern(LedDiagnostics::Pattern::CalibrationPeaks);
  testPeaks[0] = 400; testPeaks[9] = 1600; testPeaks[10] = 4095;
  renderPattern(HallScanFrame{}, 0);
  assert(g_strip.getPixelColor(HexBoardLeds::pixelForKey(9)) == rgb(255,0,0));
  HexBoardContent::Color resumed[kLedCount] = {};
  resumed[0] = {0,255,255};
  LedDiagnostics::setWebColors(resumed); renderPattern(HallScanFrame{}, 0);
  assert(g_strip.getPixelColor(0) == resting(255,0,0)); // A new preview takes LED ownership back.
  LedDiagnostics::clearWebColors(); renderPattern(HallScanFrame{}, 0);
  assert(g_strip.getPixelColor(HexBoardLeds::pixelForKey(10)) == rgb(255,0,0)); // Clamp, never wrap.
  assert(g_strip.getPixelColor(0) != g_strip.getPixelColor(HexBoardLeds::pixelForKey(9)));
  testRests[0] = 2000; testRests[9] = 2400;
  LedDiagnostics::setPattern(LedDiagnostics::Pattern::CalibrationRest);
  renderPattern(HallScanFrame{}, 0);
  assert(g_strip.getPixelColor(0) == rgb(0,0,255));
  assert(g_strip.getPixelColor(HexBoardLeds::pixelForKey(9)) == rgb(255,0,0));
  LedDiagnostics::setPattern(LedDiagnostics::Pattern::CalibrationLive);
  assert(LedDiagnostics::config().pattern == LedDiagnostics::Pattern::CalibrationLive);
  HallScanFrame live{};
  for (auto& raw : live.raw) raw = 2200;
  live.raw[0] = 0; live.raw[9] = 4095;
  renderPattern(live, 0);
  assert(g_strip.getPixelColor(HexBoardLeds::pixelForKey(0)) == rgb(0,0,255));
  assert(g_strip.getPixelColor(HexBoardLeds::pixelForKey(9)) == rgb(255,0,0));
  live.raw[9] = 0; renderPattern(live, 0);
  assert(g_strip.getPixelColor(HexBoardLeds::pixelForKey(9)) == rgb(0,0,255));
  for (auto& raw : live.raw) raw = 2200;
  renderPattern(live, 0);
  assert(g_strip.getPixelColor(HexBoardLeds::pixelForKey(0)) == rgb(0,255,0));
  g_baseline_valid = true;
  if (!g_noise_workspace) g_noise_workspace = new NoiseWorkspace;
  for (auto& base : g_noise_workspace->baseline) base = 1000;
  HallScanFrame frame;
  for (uint32_t i = 1; i <= 4; ++i) {
    frame.frame_id = i;
    for (auto& raw : frame.raw) raw = 1010;
    accumulateStats(frame);
  }
  auto result = buildStats();
  assert(result.mean_delta == 10 && result.noise_rms_x100 == 0);
  assert(result.rms_delta == 10 && result.max_key_pp == 0);
  resetAccumulator();
  for (uint32_t i = 1; i <= 4; ++i) {
    frame.frame_id = i * 2;
    for (auto& raw : frame.raw) raw = i % 2 ? 998 : 1002;
    accumulateStats(frame);
    accumulateStats(frame); // Duplicate snapshot must not inflate samples.
  }
  result = buildStats();
  assert(result.frames == 4 && result.frame_gaps == 3);
  assert(result.mean_delta == 0 && result.noise_rms_x100 == 200);
  assert(result.max_key_pp == 4 && result.rms_delta == 2);
  LedDiagnostics::setPowerEnabled(true);
  g_power_lease_active = true;
  g_power_lease_deadline = 999;
  LedDiagnostics::service();
  assert(!LedDiagnostics::config().power_enabled);
  assert(!LedDiagnostics::startRamp(0,10000));
  assert(!LedDiagnostics::startRamp(64,9999));
  fake_millis = 0xfffffff0u; // Wrap during countdown.
  const uint32_t start = fake_millis;
  assert(LedDiagnostics::startRamp(100,10000));
  auto advance = [&](uint32_t ms) { fake_millis = start+ms; LedDiagnostics::setPowerLeaseMs(10000); LedDiagnostics::service(); };
  advance(4999); assert(LedDiagnostics::config().brightness == 0);
  advance(10000); assert(LedDiagnostics::config().brightness == 50);
  advance(15000); assert(LedDiagnostics::config().brightness == 100 && g_ramp_active);
  advance(20000); assert(!LedDiagnostics::config().power_enabled && !g_ramp_active);
  assert(strcmp(g_ramp_state,"complete") == 0);
  assert(LedDiagnostics::startRamp(64,10000));
  fake_millis += 10000; LedDiagnostics::service();
  assert(!g_ramp_active && !LedDiagnostics::config().power_enabled);
  assert(strcmp(g_ramp_state,"lease_expired") == 0);
  assert(LedDiagnostics::startRamp(64,10000));
  LedDiagnostics::stopRamp();
  assert(!g_ramp_active && !LedDiagnostics::config().power_enabled);
  LedDiagnostics::setPowerLeaseMs(0);
  // Default-current USB can light the board. A charger reservation that
  // consumes its LED allowance still retains the requested brightness.
  LedDiagnostics::begin();LedPower::manual.clear();LedPower::automatic.clear();
  LedDiagnostics::setBrightness(120);LedDiagnostics::setPowerEnabled(true);
  fake_gpio_value[kPinUsbCurrentOut1]=true;fake_gpio_value[kPinUsbCurrentOut2]=false;
  // The brightness reserves space even before the first frame is drawn.
  assert(LedDiagnostics::chargeReserveMa(500)==332); // Default-current USB: LEDs keep priority.
  assert(LedDiagnostics::requestedCurrentMa()==UINT32_MAX);
  for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}
  assert(g_rail_on&&g_budget.available==332&&LedDiagnostics::config().brightness==120);
  assert(LedDiagnostics::requestedCurrentMa()!=UINT32_MAX);
  fake_gpio_value[kPinUsbCurrentOut1]=false;fake_gpio_value[kPinUsbCurrentOut2]=true;
  for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}assert(g_rail_on&&g_budget.available==1332);
  const unsigned fixedBudget=g_last_budget;
  fake_gpio_value[kPinUsbCurrentOut1]=true; // A brief H/H transition must not boost the allowance.
  for(unsigned i=0;i<20;++i){++fake_millis;LedDiagnostics::service();}
  assert(g_rail_on&&g_budget.source==1500&&g_last_budget==fixedBudget);
  assert(LedDiagnostics::usbSourceMa()==0); // Charging stops while the detector reads no USB.
  fake_gpio_value[kPinUsbCurrentOut1]=false;
  ++fake_millis;LedDiagnostics::service();assert(LedDiagnostics::usbSourceMa()==1500);
  LedPower::manual.grant(1332,fake_millis,1000);++fake_millis;LedDiagnostics::service();assert(!g_rail_on&&LedDiagnostics::config().power_enabled);
  fake_millis+=1000;for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}assert(g_rail_on&&LedDiagnostics::config().brightness==120);
  LedDiagnostics::setBrightness(220); // Well into the limiter for full-board red.
  HexBoardContent::Color staticColors[kLedCount];for(auto& c:staticColors)c={0,255,255};
  LedDiagnostics::setWebColors(staticColors);
  // The restored rail opens its iris first; static output follows it.
  for(unsigned i=0;i<1000;++i){++fake_millis;LedDiagnostics::service();}
  const auto sent=g_strip.frames(),skipped=g_strip.unchanged();
  for(unsigned i=0;i<5000;++i){++fake_millis;LedDiagnostics::service();}
  assert(g_strip.frames()==sent&&g_strip.unchanged()==skipped); // No static recomposition either.
  LedDiagnostics::setWebColors(staticColors);for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}assert(g_strip.frames()==sent&&g_strip.unchanged()==skipped);
  LedDiagnostics::setBrightness(221);for(unsigned i=0;i<400;++i){++fake_millis;LedDiagnostics::service();}
  assert(g_rail_on&&g_iris==Iris::None&&g_strip.estimatedMa()<=LedDiagnostics::chargeReserveMa(1500));
  LedDiagnostics::setBrightness(30);
  for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();assert(g_rail_on&&g_iris==Iris::None);}
  assert(g_strip.frames()>sent);
  {
    // Power fade: static colors recompose as they dim, then LED power and its rail switch off.
    LedDiagnostics::setBrightness(120);for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}
    const auto before=g_strip.frames();LedDiagnostics::fadeOut(1500);assert(LedDiagnostics::fading());
    for(unsigned i=0;i<750;++i){++fake_millis;LedDiagnostics::service();}
    assert(LedDiagnostics::fading()&&g_rail_on&&g_strip.fadeGain()<65535/3&&g_strip.fadeGain()>0&&g_strip.frames()>before+10);
    for(unsigned i=0;i<760;++i){++fake_millis;LedDiagnostics::service();}
    assert(!LedDiagnostics::fading()&&!LedDiagnostics::config().power_enabled&&!g_rail_on&&g_strip.fadeGain()==65535);
    assert(LedDiagnostics::config().brightness==120); // The setting is untouched.
    // Enabling lights cancels a fade at full gain.
    LedDiagnostics::setPowerEnabled(true);for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}assert(g_rail_on);
    LedDiagnostics::fadeOut(1500);for(unsigned i=0;i<200;++i){++fake_millis;LedDiagnostics::service();}assert(g_strip.fadeGain()<65535);
    LedDiagnostics::setPowerEnabled(true);assert(!LedDiagnostics::fading()&&g_strip.fadeGain()==65535);
    // Lights that are already off switch off at once.
    LedDiagnostics::setPowerEnabled(false);LedDiagnostics::fadeOut(1500);assert(!LedDiagnostics::fading()&&!LedDiagnostics::config().power_enabled);
    LedDiagnostics::setPowerEnabled(true);for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}assert(g_rail_on);
    LedDiagnostics::setBrightness(30);
  }
  LedDiagnostics::setAnimation(LedAnimation::Mode::Splash);
  LedAnimation::engine.event(note,fake_millis);
  bool changedContrast=false, restartedFrame=false;
  for(unsigned i=0;i<200;++i){
    const unsigned cursor=g_render_cursor;const bool rendering=g_rendering;
    ++fake_millis;LedDiagnostics::service();
    if(rendering&&g_render_cursor>=cursor)assert(g_render_cursor-cursor<=LedDiagnostics::kAnimationSlicePixels);
    if(!rendering&&g_rendering){
      assert(g_render_cursor==0); // Separate frame setup.
      restartedFrame|=changedContrast;
    }
    if(!changedContrast&&g_rendering&&g_render_cursor>0){
      LedDiagnostics::setAnimationContrast(100);
      assert(!g_rendering&&g_dirty); // Restart a partial frame with the new scale.
      changedContrast=true;
    }
  }
  assert(restartedFrame);
  LedDiagnostics::setAnimationContrast(0);
  g_baseline_valid=false; // End the explicit noise collection above.
  // Simulate frequent short scheduler slots, including sliced wire encoding.
  // An encoding slice, including the last one, never also composes pixels.
  while(g_strip.busy()){}
  g_rendering=true;g_render_cursor=0;
  assert(g_strip.show());
  for(unsigned slice=0;slice<9;++slice){LedDiagnostics::service();assert(g_render_cursor==0);}
  assert(!g_strip.encoding());LedDiagnostics::service();assert(g_render_cursor>0);
  const unsigned framesBefore=g_animation_frames;
  for(unsigned ms=0;ms<1000;++ms){++fake_millis;for(unsigned slot=0;slot<20;++slot)LedDiagnostics::service();}
  assert(g_animation_frames-framesBefore>=55&&g_animation_frames-framesBefore<=60);
  assert(LedDiagnostics::servicePeriodUs()==100);
  assert(LedDiagnostics::startAnimationBench());
  for(unsigned ms=0;ms<100;++ms){++fake_millis;for(unsigned slot=0;slot<20;++slot)LedDiagnostics::service();}
  assert(g_animation_bench);
  LedDiagnostics::setAnimation(LedAnimation::Mode::Off);LedDiagnostics::service();assert(!g_animation_bench);
  assert(LedDiagnostics::servicePeriodUs()==500);
  for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}
  // A calibration overlay retains the user's layout and brightness and does
  // not recompose/resend unchanged snapshots. Releasing it restores the layout.
  HexBoardContent::Color calibrationColors[kLedCount];for(auto& c:calibrationColors)c={1200,255,255};
  LedDiagnostics::setCalibrationColors(calibrationColors);
  for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}
  const auto overlaySent=g_strip.frames(),overlaySkipped=g_strip.unchanged();
  assert(g_web_colors&&g_web_palette[0].hue==0&&g_config.brightness==30);
  assert(g_strip.outputColor(0)==0x000800); // Green at the layout's resting level.
  for(unsigned i=0;i<1000;++i){LedDiagnostics::setCalibrationColors(calibrationColors);++fake_millis;LedDiagnostics::service();}
  assert(g_strip.frames()==overlaySent&&g_strip.unchanged()==overlaySkipped);
  LedDiagnostics::setCalibrationColors(nullptr);
  for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}
  assert(g_strip.outputColor(0)==0x080000&&g_config.brightness==30);
  auto service=[](){for(unsigned i=0;i<100;++i){++fake_millis;LedDiagnostics::service();}};
  g_config=LedDiagnostics::Config{};LedDiagnostics::begin();
  assert(LedAnimation::engine.mode() == LedAnimation::Mode::Splash);
  LedDiagnostics::setBrightness(87);
  const uint32_t idleStart = fake_millis;
  service();
  assert(g_rail_on);
  fake_millis = idleStart + LedPower::kIdleTimeoutMs - 1;
  LedDiagnostics::service();
  assert(g_rail_on);
  keyHeld = true;
  ++fake_millis;
  LedDiagnostics::service();
  assert(g_rail_on);
  keyHeld = false;
  LedPower::idle.activity(++fake_millis); // The captured release starts a new idle interval.
  fake_millis += LedPower::kIdleTimeoutMs;
  LedDiagnostics::service();
  // USB idle sleep closes the iris first; activity mid-close opens it again.
  assert(g_rail_on && !LedPower::idle.asleep() && g_iris == Iris::Closing && g_config.power_enabled);
  for(unsigned i=0;i<300;++i){++fake_millis;LedDiagnostics::service();}
  LedPower::idle.activity(++fake_millis);LedDiagnostics::service();
  assert(g_iris == Iris::Opening && g_rail_on && !LedPower::idle.asleep());
  for(unsigned i=0;i<1000;++i){++fake_millis;LedDiagnostics::service();}
  assert(g_iris == Iris::None && g_rail_on);
  fake_millis += LedPower::kIdleTimeoutMs;LedDiagnostics::service();assert(g_iris == Iris::Closing);
  for(unsigned i=0;i<LedDiagnostics::kLightsCloseMs;++i){++fake_millis;LedDiagnostics::service();}
  assert(!g_rail_on && LedPower::idle.asleep() && g_config.power_enabled && g_config.brightness == 87);
  LedPower::idle.activity(++fake_millis);
  service();
  assert(g_rail_on && g_config.brightness == 87 && g_iris == Iris::Opening); // Waking opens again.
  // On battery the power controller owns idle shutdown; the iris keeps the rail
  // until the outer keys have darkened and the closing edge reaches the center.
  fake_gpio_value[kPinUsbCurrentOut1]=fake_gpio_value[kPinUsbCurrentOut2]=true;
  LedDiagnostics::setAnimation(LedAnimation::Mode::Off);
  LedDiagnostics::setWebColors(palette);
  LedDiagnostics::powerOn(700);service();
  const auto advanceLeds=[](unsigned ms){while(ms--){++fake_millis;LedDiagnostics::service();}};
  advanceLeds(150);
  const unsigned center=HexBoardKeyMap::rowStartIndex(7)+4;
  const auto lit=[&](unsigned key){return g_strip.outputColor(HexBoardLeds::pixelForKey(key))!=0;};
  assert(g_rail_on && lit(center) && !lit(0));advanceLeds(600);assert(lit(0));
  fake_millis+=LedPower::kIdleTimeoutMs;LedDiagnostics::service();
  assert(g_rail_on && !LedPower::idle.asleep());
  LedDiagnostics::fadeOut(900,true);advanceLeds(570);
  assert(g_rail_on && lit(center) && !lit(0));advanceLeds(330);assert(!g_rail_on);
  LedDiagnostics::setPowerEnabled(false);
  LedPower::idle.activity(++fake_millis);
  service();
  assert(!g_rail_on);
  {
    // Power-on from dark: a black frame follows the rail at once and the keys
    // stay black through the settle and a short hold, so nothing lit reaches
    // the LEDs before the iris opens. Diagnostic patterns get the same start.
    const auto anyOutput=[](){for(unsigned p=0;p<kLedCount;++p)if(g_strip.outputColor(p))return true;return false;};
    const auto darkStart=[&](){
      LedDiagnostics::powerOn(700);const auto sent=g_strip.frames();bool lit=false;
      for(unsigned ms=0;ms<45;++ms){++fake_millis;LedDiagnostics::service();if(g_rail_on&&anyOutput())lit=true;}
      return g_rail_on&&!lit&&g_strip.frames()>sent;
    };
    assert(darkStart());advanceLeds(200);assert(lit(center)&&!lit(0));advanceLeds(700);assert(lit(0));
    LedDiagnostics::setPowerEnabled(false);service();
    LedDiagnostics::setPattern(LedDiagnostics::Pattern::White);
    assert(darkStart());advanceLeds(150);assert(lit(center)&&!lit(0));advanceLeds(700);assert(lit(0));
    LedDiagnostics::setPowerEnabled(false);service();LedDiagnostics::setPattern(LedDiagnostics::Pattern::Off);
  }
  // Power Lab bypasses every LED budget: the normal path drives red 255 on the
  // whole board unlimited, beyond both the brightness reservation and the source.
  fake_gpio_value[kPinUsbCurrentOut1]=false;fake_gpio_value[kPinUsbCurrentOut2]=true;
  LedPower::automatic.clear();LedPower::manual.clear();service();
  assert(LedDiagnostics::setPowerSample(128,255,0,0));service();
  assert(g_strip.outputColor(kLedCount-1)==0x800000&&g_strip.scale16()==65535);
  assert(LedDiagnostics::setPowerSample(255,255,0,0));service();
  for(unsigned pixel=0;pixel<kLedCount;++pixel)assert(g_strip.outputColor(pixel)==0xff0000);
  assert(g_strip.scale16()==65535&&g_strip.estimatedMa()>g_budget.available);
  assert(LedDiagnostics::chargeReserveMa(1500)>=1332); // Charging stays off during a fixture.
  // A charger reservation ends a fixture and refuses a new one.
  LedPower::manual.grant(100,fake_millis,1000);service();assert(!g_power_sample);
  assert(!LedDiagnostics::setPowerSample(255,255,0,0));
  LedPower::manual.clear();service();
  // Direct full-board PWM bypasses the current limit and color profile.
  assert(LedDiagnostics::setPowerSample(128,255,0,0,true,true));service();
  for(unsigned pixel=0;pixel<kLedCount;++pixel)assert(g_strip.outputColor(pixel)==0x800000);
  assert(LedDiagnostics::setPowerSample(255,255,0,0,true,true));service();
  for(unsigned pixel=0;pixel<kLedCount;++pixel)assert(g_strip.outputColor(pixel)==0xff0000);
  assert(g_strip.scale16()==65535&&g_strip.estimatedMa()>g_budget.available);
  // Patches keep a fixed population across PWM levels.
  for(unsigned level:{128u,255u}){
    assert(LedDiagnostics::setPowerSample(level,255,0,0,true));service();
    unsigned lit=0;
    for(unsigned pixel=0;pixel<kLedCount;++pixel){
      const auto color=g_strip.outputColor(pixel);
      assert(!color||color==(level<<16));lit+=color!=0;
    }
    assert(lit==102&&g_strip.scale16()==65535&&g_strip.estimatedMa()<=g_budget.available);
  }
  fake_gpio_value[kPinUsbCurrentOut1]=true;fake_gpio_value[kPinUsbCurrentOut2]=false;
  service();assert(!g_rail_on&&!g_power_sample);
  assert(LedDiagnostics::setPowerSample(0,0,0,0,true,true));service();
  assert(g_rail_on&&g_strip.outputColor(kLedCount-1)==0); // Powered-black at a 500 mA advertisement.
  fake_millis+=10000;service();assert(!g_rail_on&&!g_power_sample);
  // A fixture starts only once a rising advertisement has settled.
  fake_gpio_value[kPinUsbCurrentOut1]=false;fake_gpio_value[kPinUsbCurrentOut2]=true;
  ++fake_millis;LedDiagnostics::service();
  assert(g_budget.source==500&&!LedDiagnostics::setPowerSample(0,0,0,0,true,true));
  fake_millis+=LedPower::SourceLimit::kRiseMs;LedDiagnostics::service();
  assert(g_budget.source==1500&&LedDiagnostics::setPowerSample(0,0,0,0,true,true));
  LedDiagnostics::setPowerEnabled(false);
  {
    // The colour a key's light rests at, for naming the key on the screen:
    // full strength whatever the scale dims, black for a dark key, and the
    // sampler's colours while they show.
    HexBoardContent::Color named[kLedCount];for(auto& c:named)c={0,255,255};
    named[1]={1200,255,60};named[2]={2400,255,0};named[3]={0,0,255};
    LedDiagnostics::clearSamplerColors();LedDiagnostics::setWebColors(named);
    assert(LedDiagnostics::keyColor565(0)==0xf800&&LedDiagnostics::keyColor565(1)==0x07e0&&LedDiagnostics::keyColor565(2)==0&&LedDiagnostics::keyColor565(3)==0xffff&&LedDiagnostics::keyColor565(kLedCount)==0);
    // As bright as each rests: the turn card's picture.
    assert(LedDiagnostics::keyLight565(0)==0xf800&&LedDiagnostics::keyLight565(1)==(15u<<5)&&!LedDiagnostics::keyLight565(2)&&LedDiagnostics::keyLight565(3)==0xffff&&!LedDiagnostics::keyLight565(kLedCount));
    static uint8_t sampled[kLedCount*4]={};sampled[5*4]=10;sampled[5*4+1]=20;sampled[5*4+3]=1;sampled[6*4]=200;
    LedDiagnostics::setSamplerColors(sampled);
    assert(LedDiagnostics::keyColor565(5)==0x7fe0&&LedDiagnostics::keyColor565(6)==0&&LedDiagnostics::keyColor565(0)==0);
    assert(LedDiagnostics::keyLight565(5)==(1u<<11|5u<<5)&&!LedDiagnostics::keyLight565(6));
    LedDiagnostics::clearSamplerColors();assert(LedDiagnostics::keyColor565(0)==0xf800);
    LedDiagnostics::clearWebColors();assert(LedDiagnostics::keyColor565(0)==(10u<<11|45u<<5|31u));
  }
  std::cout << "LED offset, temporal-noise, sampling, and power-timeout tests passed\n";
}

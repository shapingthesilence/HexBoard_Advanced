#include "../src/app/threshold_strike.h"
#include "../src/app/device_menu.h"
#include "../src/app/performance.h"
#include "host_stubs/engine_switch.h"
// Tests that focus on synth ownership omit the live scanner/menu runtime.
// More specific test fixtures provide strong implementations instead.
namespace {ThresholdStrike::Config response;}
namespace ThresholdStrike {
Config __attribute__((weak)) config(){return response;}
void __attribute__((weak)) configure(const Config& value){response=value;}
}
namespace DeviceMenu {bool __attribute__((weak)) pendingPresetVelocity(ThresholdStrike::Config&){return false;}
bool __attribute__((weak)) pendingPresetPerformance(Arpeggio::Config&){return false;}
void __attribute__((weak)) deferPresetVelocity(const ThresholdStrike::Config&) {}
void __attribute__((weak)) deferPresetPerformance(const Arpeggio::Config&) {}}
namespace Performance {void __attribute__((weak)) clear(){}
const Arpeggio::Config& __attribute__((weak)) config(){static const Arpeggio::Config defaults;return defaults;}}

#include "../src/app/sampler_library.h"
namespace SamplerLibrary {const Catalog& __attribute__((weak)) catalog(){static Catalog c;return c;}const Catalog& __attribute__((weak)) directory(){static Catalog c;return c;}bool __attribute__((weak)) busy(){return false;}bool __attribute__((weak)) loading(){return false;}unsigned __attribute__((weak)) selected(){return 0;}}

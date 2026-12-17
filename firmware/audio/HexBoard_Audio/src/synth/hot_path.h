#pragma once
// SRAM placement. Code every engine runs stays resident (HB_AUDIO_HOT). Code
// only some engines run is copied into the reusable engine region when one of
// them is selected (see engine_overlay.ld and EngineMemory::begin):
//   HB_RACK_HOT      the FX rack, shared by Physical Strings and Wavetable
//   HB_PHYSICAL_HOT  Physical Strings' common code: its voice host and block scheduling
//   HB_PHYSICAL_IMAGE one Physical kernel image per exciter
//   HB_WAVETABLE_HOT the Wavetable engine
//   HB_SAMPLER_HOT   the Sampler engine
// Code in an image runs only while its engine is selected; every call into it
// from resident or flash code is listed in tools/engine_image_entries.txt.
// HB_*_DATA places state that lives for one engine session in that engine's
// image, after its code. It must be constant-initialized (the image copy is
// its initializer) and is reset by the engine's preparation.
#if defined(ARDUINO_ARCH_RP2040)
#define HB_AUDIO_HOT __attribute__((section(".time_critical.hb_audio")))
#define HB_RACK_HOT __attribute__((section(".hb_rack_code")))
#define HB_PHYSICAL_HOT __attribute__((section(".hb_physical_code")))
// A named part of Physical's common image, placed at its own bank phase.
#define HB_PHYSICAL_PART(name) __attribute__((section(".hb_physical_code." name)))
#define HB_PHYSICAL_IMAGE(name) __attribute__((section(name)))
#define HB_WAVETABLE_HOT __attribute__((section(".hb_wavetable_code")))
#define HB_SAMPLER_HOT __attribute__((section(".hb_sampler_code")))
#define HB_PHYSICAL_DATA __attribute__((section(".hb_physical_data")))
#define HB_WAVETABLE_DATA __attribute__((section(".hb_wavetable_data")))
#define HB_SAMPLER_DATA __attribute__((section(".hb_sampler_data")))
#else
#define HB_AUDIO_HOT
#define HB_RACK_HOT
#define HB_PHYSICAL_HOT
#define HB_PHYSICAL_PART(name)
#define HB_PHYSICAL_IMAGE(name)
#define HB_WAVETABLE_HOT
#define HB_SAMPLER_HOT
#define HB_PHYSICAL_DATA
#define HB_WAVETABLE_DATA
#define HB_SAMPLER_DATA
#endif

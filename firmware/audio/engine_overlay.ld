/* Augment the stock Arduino-Pico script; do not alter its SDK/runtime layout.
   One reusable SRAM region holds the code of the selected engine only. Each
   image has a flash load address and a fixed SRAM execution address; images
   of different engines share addresses, and EngineMemory::begin copies in
   the ones the selected engine runs. Code every engine runs stays resident.

     __hb_engine_begin
     | rack | Physical common | exciter kernel | Physical data |
     | rack | Wavetable                                        |
     | rack | Sampler                                          |
     | ... the rest of the region is each engine's allocator pool ...

   The rack is the code every engine shares, so it sits first. The kernel slot holds one Physical exciter
   image (Strike, Sample, Clean bow, Natural bow). Startup does not initialize
   this region; the muted engine lifecycle owns it. */
SECTIONS {
  .hb_engine_base (NOLOAD) : ALIGN(32) {
    __hb_engine_begin = .;
  } > RAM
  OVERLAY __hb_engine_begin : NOCROSSREFS {
    .hb_rack_code {
      __hb_rack_begin = .;
      /* Keep the rack's qualified SRAM bank phase (32-byte stripe offset 24,
         as when it was resident): its peak cost moved with the phase. */
      . += 24;
      *(.hb_rack_code)
      . = ALIGN(32) + 4;
      *(.hb_rack_code.reverb)
      . = ALIGN(32);
      *(.hb_rack_code.*)
      *(.hb_rack_data*)
      . = ALIGN(32);
      __hb_rack_end = .;
    }
  } > RAM AT> FLASH
  __hb_rack_load = LOADADDR(.hb_rack_code);
  OVERLAY __hb_rack_end : NOCROSSREFS {
    .hb_physical_code {
      __hb_physical_begin = .;
      /* Physical's common code first (the voice host and block scheduling),
         then its control-rate targets and its output stage, each at the
         32-byte stripe offset it was qualified with. */
      *(.hb_physical_code)
      . = ALIGN(32) + 24;
      *(.hb_physical_code.targets)
      . = ALIGN(32) + 8;
      *(.hb_physical_code.output)
      *(.hb_physical_code.*)
      /* Physical's session state, after its code. */
      *(.hb_physical_data*)
      . = ALIGN(32);
      __hb_physical_end = .;
    }
    .hb_wavetable_code {
      /* The voice loop first, at stripe offset 0 as when it shared the kernel
         slot; the rack adapter after it. */
      *(.hb_wavetable_code)
      *(.hb_wavetable_code.*)
      /* Wavetable's session state, after its code. */
      *(.hb_wavetable_data*)
      . = ALIGN(16);
      __hb_wavetable_end = .;
    }
    .hb_sampler_code {
      /* Sampler follows the rack as the other engines do. The rack ends on a
         32-byte stripe, so Sampler keeps the phase it had at the region's start. */
      *(.hb_sampler_code*)
      *(.hb_sampler_data*)
      . = ALIGN(16);
      __hb_sampler_end = .;
    }
  } > RAM AT> FLASH
  __hb_physical_load = LOADADDR(.hb_physical_code);
  __hb_wavetable_load = LOADADDR(.hb_wavetable_code);
  __hb_sampler_load = LOADADDR(.hb_sampler_code);
  OVERLAY __hb_physical_end : NOCROSSREFS {
    .hb_physical_strike {
      __hb_kernel_begin = .;
      *(.hb_physical_strike*)
      . = ALIGN(16);
      __hb_strike_end = .;
    }
    .hb_physical_sample {
      *(.hb_physical_sample*)
      . = ALIGN(16);
      __hb_sample_end = .;
    }
    .hb_physical_clean {
      *(.hb_physical_clean*)
      . = ALIGN(16);
      __hb_clean_end = .;
    }
    .hb_physical_natural {
      *(.hb_physical_natural*)
      . = ALIGN(16);
      __hb_natural_end = .;
    }
  } > RAM AT> FLASH
  __hb_strike_load = LOADADDR(.hb_physical_strike);
  __hb_sample_load = LOADADDR(.hb_physical_sample);
  __hb_clean_load = LOADADDR(.hb_physical_clean);
  __hb_natural_load = LOADADDR(.hb_physical_natural);
  __hb_physical_kernel_max = MAX(MAX(MAX(SIZEOF(.hb_physical_strike), SIZEOF(.hb_physical_sample)), SIZEOF(.hb_physical_clean)), SIZEOF(.hb_physical_natural));
  __hb_kernel_end = __hb_kernel_begin + __hb_physical_kernel_max;
  .hb_engine_data (NOLOAD) : ALIGN(32) {
    KEEP(*(.hb_engine_data))
    . = ALIGN(16);
    __hb_physical_data_end = .;
  } > RAM
  /* The region ends after the largest engine. Preserve the qualified native
     heap start as a minimum. */
  .hb_engine_spare (NOLOAD) : {
    . = MAX(ABSOLUTE(.), ABSOLUTE(0x200297b0));
    . = MAX(ABSOLUTE(.), ABSOLUTE(__hb_wavetable_end));
    . = MAX(ABSOLUTE(.), ABSOLUTE(__hb_sampler_end));
    . = ALIGN(16);
    __hb_engine_end = .;
  } > RAM
  /* Match the qualified heap's bank phase. No allocation/render work is
     added; at most 32 bytes are sacrificed at link time. */
  .hb_heap_alignment (NOLOAD) : {
    . += 4;
  } > RAM
  ASSERT(SIZEOF(.hb_rack_code) > 0, "rack image missing")
  ASSERT(SIZEOF(.hb_sampler_code) > 0, "sampler image missing")
  ASSERT(SIZEOF(.hb_physical_code) > 0, "physical image missing")
  ASSERT(SIZEOF(.hb_physical_strike) > 0 && SIZEOF(.hb_physical_sample) > 0 && SIZEOF(.hb_physical_clean) > 0 && SIZEOF(.hb_physical_natural) > 0, "physical kernel image missing")
  ASSERT(SIZEOF(.hb_wavetable_code) > 0, "wavetable image missing")
  ASSERT(SIZEOF(.hb_engine_data) > 0, "engine workspace missing")
  ASSERT(ADDR(.hb_engine_data) >= __hb_kernel_end && ADDR(.hb_engine_data) <= __hb_kernel_end + 32, "physical data must follow the kernel slot")
}
INSERT AFTER .bss;

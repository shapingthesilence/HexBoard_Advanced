#pragma once
#include <stdint.h>
inline bool fake_interrupts_disabled=false;
inline void (*fake_interrupt_restore_hook)()=nullptr;
inline uint32_t save_and_disable_interrupts(){const uint32_t saved=fake_interrupts_disabled;fake_interrupts_disabled=true;return saved;}
inline void restore_interrupts(uint32_t saved){fake_interrupts_disabled=saved;if(!saved && fake_interrupt_restore_hook)fake_interrupt_restore_hook();}

.syntax unified
.cpu cortex-m33
.thumb
.section .text
.global swd_call
.global swd_return
swd_call:
    cpsid i
    movs r5, #0
    msr msplim, r5
    msr psplim, r5
    msr control, r5
    isb
    ldr r5, =0xe000ed88
    ldr r6, [r5]
    orr r6, r6, #0xc000
    str r6, [r5]
    dsb
    isb
    // RP2350 ROM uses RCP. Seed only if not already initialized by boot ROM.
    mrc p7, 1, r15, c0, c0, 0
    bmi 1f
    mcrr p7, 8, r5, r6, c0
    mcrr p7, 8, r5, r6, c1
    sev
1:  blx r4
swd_return:
    bkpt 0
2:  b 2b
    .balign 4

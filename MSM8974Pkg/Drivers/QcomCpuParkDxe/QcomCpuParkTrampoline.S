//
//  Parking trampoline for MSM8974's secondary Krait cores.
//
//  A released core starts executing here with its MMU and caches off, at the
//  address the secure world was given, so everything below is a physical
//  address and every access is uncached. QcomCpuParkDxe copies this code into
//  the parking page at PARK_TRAMPOLINE_OFFSET, which puts it in the same 4 KB
//  page as the mailbox array - that is why the mailbox base is simply this
//  code's own page: one trampoline serves all cores, each finding its own
//  mailbox through MPIDR.
//
//  The mailbox layout is the one ACPI's parking protocol prescribes:
//
//      struct { u32 cpu_id; u32 reserved; u64 entry_point; }
//
//  The .ltorg below matters: the only literal this code needs (the park magic)
//  has to sit inside the blob that gets copied, not after its end.
//
//  Copyright (c) 2026, the MSM8974 port contributors
//  SPDX-License-Identifier: BSD-2-Clause-Patent
//

  .arm
  .syntax unified

#define PARK_CPU_ID       0
#define PARK_RESERVED     4
#define PARK_ENTRY_POINT  8

/* Written into "reserved" once a core is up, so the firmware can see it did. */
#define PARK_MAGIC        0x504B4D31

  .global QcomParkTrampoline
  .align 4
QcomParkTrampoline:
    // Which core is this?
    mrc     p15, 0, r0, c0, c0, 5         // MPIDR
    and     r0, r0, #0xF

    // The mailboxes start at the beginning of the page this code runs from.
    // (0xFFF has to be cleared in two steps: it is not an ARM immediate.)
    adr     r1, QcomParkTrampoline
    bic     r1, r1, #0xF00
    bic     r1, r1, #0x0FF
    add     r0, r1, r0, lsl #4            // r0 = &mailbox[core]

    // Say which core arrived: the firmware polls for this before it gives up.
    ldr     r2, =PARK_MAGIC
    str     r2, [r0, #PARK_RESERVED]

1:  // Wait for the OS to hand this core an entry point.
    ldr     r2, [r0, #PARK_ENTRY_POINT]
    cmp     r2, #0
    beq     1b

    // Take it and clear it, which is how the OS knows the core is up.
    mov     r12, r2
    mov     r3, #0
    str     r3, [r0, #PARK_ENTRY_POINT]
    str     r3, [r0, #(PARK_ENTRY_POINT + 4)]
    dsb
    isb

    // Hand the core over in the state a secondary core is expected to start in:
    // MMU off, caches off, no arguments.
    mov     r0, #0
    mov     r1, #0
    mov     r2, #0
    mov     r3, #0
    bx      r12

    .ltorg

  .global QcomParkTrampolineEnd
QcomParkTrampolineEnd:
    nop

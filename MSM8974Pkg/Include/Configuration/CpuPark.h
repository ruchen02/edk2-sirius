/** @file
  The one page MSM8974's secondary cores park in.

  This address is fixed, and reserved in DeviceMemoryMap.h, because more than
  the firmware needs it: the ACPI parking protocol publishes it to the OS in the
  MADT ("parked address" of each GICC), and the OS writes the entry point it
  wants a core to start at into that core's mailbox. The page therefore has to
  survive ExitBootServices untouched, with nothing else in it.

  It also has to work with the cores running with their MMU off, which is how a
  released Krait core comes out of the pen: the region is mapped device/uncached
  in the memory map, so neither the firmware nor the parked cores depend on
  cache coherency to see each other's writes.

  Layout inside the page (see QcomCpuParkDxe):

      +0x000  four mailboxes, one per core, 16 bytes each
              struct { u32 cpu_id; u32 reserved; u64 entry_point; }
      +0x040  ARM "branch to itself" filler, so a core that arrives anywhere
              unexpected spins here instead of running off the page
      +0x100  the trampoline those cores execute (QcomCpuParkTrampoline.S)

  See docs/PSCI-PARKING.md.

  Copyright (c) 2026, the MSM8974 port contributors
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef CPU_PARK_H_
#define CPU_PARK_H_

/* One page, just below the firmware volume at 0x7CC00000. */
#define CPU_PARK_PAGE_BASE  0x7CBFF000
#define CPU_PARK_PAGE_SIZE  0x00001000

#define CPU_PARK_CORE_COUNT        4
#define CPU_PARK_MAILBOX_SIZE      0x10
#define CPU_PARK_TRAMPOLINE_OFFSET 0x100

#define CPU_PARK_MAILBOX_ADDRESS(Core) \
  (CPU_PARK_PAGE_BASE + ((Core) * CPU_PARK_MAILBOX_SIZE))

#endif /* CPU_PARK_H_ */

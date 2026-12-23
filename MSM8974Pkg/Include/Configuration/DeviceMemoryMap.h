#ifndef _DEVICE_MEMORY_MAP_H_
#define _DEVICE_MEMORY_MAP_H_

/*
 * MSM8974 / Sony Xperia Z2 (D6503, "sirius") memory map.
 *
 * DDR is mapped from 0x00000000 (not 0x80000000 like MSM8909/MSM8905), the
 * device has 3 GiB and the register space lives at 0xF9000000..0xFEFFFFFF.
 *
 * The layout below is the one this device's own boot chain produced, read back
 * from the phone (root adb shell) with
 *
 *   cat /sys/kernel/debug/memblock/memory      # usable RAM handed to Linux
 *   cat /sys/kernel/debug/memblock/reserved
 *   cat /proc/iomem                            # register blocks and gaps
 *
 *   memory  : 0x00000000..0x059fffff
 *             0x0d200000..0x0f9fffff
 *             0x0ff00000..0xb91fffff
 *   reserved: 0x00100000..0x0135456b  (the stock kernel image)
 *             0x01e00000..0x01e3cf72  (device tree / QCDT segment)
 *             0x02000000..0x02371ecd  (ramdisk)
 *             0xa2c00000..0xb8ffffff  (kernel/ION carveout)
 *
 * Everything not in the "memory" list is owned by the boot chain, the secure
 * world or the DSPs (SMEM at 0x0fa00000, the watchdogs/register blocks, the
 * rdtags/last_kmsg windows just below 0xc0000000), so it is reserved here too.
 *
 * Note this is *not* the Lumia 930 layout: on that board the "TZ apps" region
 * sits at 0x7d000000, while on the D6503 0x7d000000 is ordinary usable RAM
 * (Linux uses it). Reserving memory that is actually usable wastes RAM;
 * handing out memory that belongs to the secure world hangs the device - which
 * is why this table follows the measured data instead of the other port.
 *
 * PcdSystemMemoryBase/PcdSystemMemorySize, PcdPreAllocatedMemorySize and
 * PcdUefiMemPoolSize in MSM8974Pkg/Devices/d6503.dsc must stay consistent with
 * this table:
 *   system memory        : 0x00000000 + 0xC0000000
 *   UEFI pool (PrePi)    : 0x78000000 + 0x04000000   (UefiMemoryBase = base + PreAllocated)
 *   firmware volume (FD) : 0x7CC00000 + 0x00100000
 *
 * Both the pool and the FD window sit inside the usable region
 * 0x0ff00000..0xb91fffff, well above the low DRAM the boot chain stages images
 * in and well below the reservations near the top of RAM.
 */

#include <Library/ArmLib.h>

#include <Configuration/CpuPark.h>

#define MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT 64

/* Below flag is used for system memory */
#define SYSTEM_MEMORY_RESOURCE_ATTR_CAPABILITIES                               \
  EFI_RESOURCE_ATTRIBUTE_PRESENT | EFI_RESOURCE_ATTRIBUTE_INITIALIZED |        \
      EFI_RESOURCE_ATTRIBUTE_TESTED | EFI_RESOURCE_ATTRIBUTE_UNCACHEABLE |     \
      EFI_RESOURCE_ATTRIBUTE_WRITE_COMBINEABLE |                               \
      EFI_RESOURCE_ATTRIBUTE_WRITE_THROUGH_CACHEABLE |                         \
      EFI_RESOURCE_ATTRIBUTE_WRITE_BACK_CACHEABLE |                            \
      EFI_RESOURCE_ATTRIBUTE_EXECUTION_PROTECTABLE

typedef enum { NoHob, AddMem, AddDev, HobOnlyNoCacheSetting, MaxMem } DeviceMemoryAddHob;

#define MEMORY_REGION_NAME_MAX_LENGTH 32

typedef struct {
  EFI_PHYSICAL_ADDRESS         Address;
  UINT64                       Length;
  CHAR8                        Name[MEMORY_REGION_NAME_MAX_LENGTH];
  DeviceMemoryAddHob           HobOption;
  EFI_RESOURCE_TYPE            ResourceType;
  EFI_RESOURCE_ATTRIBUTE_TYPE  ResourceAttribute;
  EFI_MEMORY_TYPE              MemoryType;
  ARM_MEMORY_REGION_ATTRIBUTES ArmAttributes;
} ARM_MEMORY_REGION_DESCRIPTOR_EX, *PARM_MEMORY_REGION_DESCRIPTOR_EX;

#define MEM_RES EFI_RESOURCE_MEMORY_RESERVED
#define MMAP_IO EFI_RESOURCE_MEMORY_MAPPED_IO
#define SYS_MEM EFI_RESOURCE_SYSTEM_MEMORY

#define SYS_MEM_CAP SYSTEM_MEMORY_RESOURCE_ATTR_CAPABILITIES
#define INITIALIZED EFI_RESOURCE_ATTRIBUTE_INITIALIZED
#define UNCACHEABLE EFI_RESOURCE_ATTRIBUTE_UNCACHEABLE

#define Reserv EfiReservedMemoryType
#define Conv EfiConventionalMemory
#define BsData EfiBootServicesData
#define RtData EfiRuntimeServicesData
#define BsCode EfiBootServicesCode
#define RtCode EfiRuntimeServicesCode
#define MmIO EfiMemoryMappedIO
#define MaxMem EfiMaxMemoryType

#define DEVICE ARM_MEMORY_REGION_ATTRIBUTE_DEVICE
#define WRITE_THROUGH ARM_MEMORY_REGION_ATTRIBUTE_WRITE_THROUGH
#define WRITE_BACK ARM_MEMORY_REGION_ATTRIBUTE_WRITE_BACK
#define UNCACHED_UNBUFFERED ARM_MEMORY_REGION_ATTRIBUTE_UNCACHED_UNBUFFERED

static ARM_MEMORY_REGION_DESCRIPTOR_EX gDeviceMemoryDescriptorEx[] = {
//MemBase,   MemSize,   MemLabel(32 Char.), BuildHob, ResourceType, ResourceAttribute, MemoryType, CacheAttributes

//------------- DDR Regions ------------------------------------------------
/*
 * Everything the bootloader has staged in DRAM must be reserved: LK loads the
 * boot image (our firmware volume) low in DRAM and keeps the device tree and
 * the ramdisk it extracted from it, and DXE would happily hand those pages out
 * otherwise. The addresses come from LK's own boot log:
 *
 *   boot image  : loaded at 0x00008000 (20 MiB)
 *   device tree : 0x01E00000 (the DTB FdtDxe publishes to the OS)
 *   ramdisk     : 0x02000000 (3.6 MiB, handed to Linux on Android-style boot)
 */
/*
 * Everything the bootloader has staged in DRAM must be reserved: LK loads the
 * boot image (our firmware volume) low in DRAM and keeps the device tree and
 * the ramdisk it extracted from it, and DXE would happily hand those pages out
 * otherwise. The addresses come from LK's own boot log:
 *
 *   boot image  : loaded at 0x00008000 (20 MiB)
 *   device tree : 0x01E00000 (the DTB FdtDxe publishes to the OS)
 *   ramdisk     : 0x02000000 (3.6 MiB, handed to Linux on Android-style boot)
 *
 * The staged *boot image* is the exception. BootShim copies the firmware volume
 * out of it to 0x7CC00000 and jumps there, and nothing reads that copy again -
 * this device's own kernel says so: /proc/iomem has "00000000-059fffff : System
 * RAM" with only the kernel's own transient scratch inside it. Reporting it as
 * reserved, which this port did until a Windows boot stalled on it, contradicts
 * that: a Windows boot manager that wants low memory (its first act was a
 * DxeCore "ConvertPages: failed to find range 102000 - 102FFF") cannot have it,
 * and a real Windows-on-ARM platform reports its equivalent region as usable
 * (the Lumia's uefiplat.cfg calls everything up to 0x0fc00000 HLOS memory).
 *
 * The first 32 KiB stays reserved: LK keeps a small structure there (its own
 * memblock says 0x4000-0x7fff is in use).
 */
{0x00000000, 0x00008000, "LK scratch",        AddMem, MEM_RES, SYS_MEM_CAP, Reserv, DEVICE},
{0x00008000, 0x014F8000, "HLOS 0a (LK staging)", AddMem, SYS_MEM, SYS_MEM_CAP, Conv, WRITE_BACK},
{0x01500000, 0x00900000, "HLOS 0",            AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
{0x01E00000, 0x00080000, "LK staged DTB",     AddMem, MEM_RES, SYS_MEM_CAP, Reserv, DEVICE},
{0x01E80000, 0x00180000, "HLOS 0b",           AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
{0x02000000, 0x00400000, "LK staged ramdisk", AddMem, MEM_RES, SYS_MEM_CAP, Reserv, DEVICE},
{0x02400000, 0x00E00000, "HLOS 0c",           AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
/*
 * The bootloader's splash framebuffer, live at 0x03200000: the panel console
 * writes 1080x1920x3 bytes of text directly into it while MDP5 keeps scanning
 * it (see Drivers/MsmPanelTextOutDxe). It MUST be reserved - with it handed out
 * as conventional memory, DxeCore gave those pages to the UEFI Shell, our
 * console painted over the Shell's own buffers and the heap came apart
 * ("ASSERT [DxeCore] Mem/Pool.c: Head->Signature ..." right after the Shell ran
 * `map`).
 */
{0x03200000, 0x00A00000, "Display (splash)",  AddMem, MEM_RES, SYS_MEM_CAP, Reserv, WRITE_BACK},
{0x03C00000, 0x01E00000, "HLOS 0d",           AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
/* Gap 0x05a00000..0x0d200000: not handed to Linux on this device - boot
 * chain / secure world / DSP memory. */
{0x05A00000, 0x07800000, "Reserved 0",        AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, DEVICE},
/* memblock memory[1] = 0x0d200000..0x0f9fffff */
{0x0D200000, 0x02800000, "HLOS 1",            AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
/* SMEM (0x0fa00000), RPM message RAM and the LK scratch area: the gap
 * 0x0fa00000..0x0fefffff in the boot chain's own map. */
{0x0FA00000, 0x00500000, "SMEM / RPM",        AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, DEVICE},
/* memblock memory[2] = 0x0ff00000..0xb91fffff, carved up below. */
{0x0FF00000, 0x68100000, "HLOS 2",            AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
/* PrePi/DXE permanent memory: base + PcdPreAllocatedMemorySize with size
 * PcdUefiMemPoolSize. */
{0x78000000, 0x04000000, "UEFI pool",         AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
{0x7C000000, 0x00BFF000, "HLOS 3",            AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
/*
 * The CPU parking page (see Configuration/CpuPark.h). Reserved, and mapped
 * device/uncached, because the OS reaches these mailboxes through the MADT and
 * the parked cores run with the MMU off: neither side may depend on caches
 * being coherent. It sits just below the firmware volume, out of the pool.
 */
{CPU_PARK_PAGE_BASE, CPU_PARK_PAGE_SIZE, "CPU parking", AddMem, MEM_RES, SYS_MEM_CAP, Reserv, DEVICE},
/* EDK2 firmware volume: the bootloader loads the image segment that carries
 * the firmware here (PcdFdBaseAddress) and jumps to it. */
{0x7CC00000, 0x00100000, "UEFI FD",           AddMem, SYS_MEM, SYS_MEM_CAP, BsCode, WRITE_BACK},
{0x7CD00000, 0x3C500000, "HLOS 4",            AddMem, SYS_MEM, SYS_MEM_CAP, Conv,   WRITE_BACK},
/* Gap 0xb9200000..0xbfffffff: reserved by the boot chain - the secure world
 * lives in here, and rdtags_mem / last_kmsg / last_amsslog sit at 0xbff00000. */
{0xB9200000, 0x06E00000, "Reserved 1",        AddMem, SYS_MEM, SYS_MEM_CAP, Reserv, DEVICE},

//------------- Register Regions -------------------------------------------
/*
 * Register windows. These must not overlap each other or the DDR regions
 * above: every entry here becomes a separate BuildMemoryAllocationHob(), and
 * overlapping ones leave DxeCore's memory bookkeeping inconsistent (it shows up
 * much later as a corrupted pool header somewhere else). scripts/check_memory_map.py
 * verifies this at build time.
 *
 * Ranges taken from this device's own /proc/iomem:
 *   0xf9017000 msm-watchdog, 0xf9021000 QTimer, 0xf9200000 USB3  -> KPSS window
 *   0xf9824900 mmc1, 0xf98a4900 mmc2, 0xf991e000 msm_serial_hsl -> peripheral NOC
 *   0xfc400000 GCC, 0xfc460000/0xfc468000 NOCs, 0xfc4a8000 tsens,
 *   0xfc4c0000 SPMI, 0xfc820000 RPM, 0xfc880000 qdsp6          -> GCC window
 *   0xfd510000 TLMM, 0xfd900000 MDP, 0xfd922800 DSI, 0xfdb00000 GPU
 *                                                              -> MDSS/TLMM window
 */
  /* KPSS: GIC distributor/CPU interface, APCS, QTimer, APCS watchdog, USB3. */
{0xF9000000, 0x00800000, "REG KPSS",          AddDev, MMAP_IO, UNCACHEABLE, MmIO, DEVICE},
/* Peripheral NOC: BLSP (UART/QUP), SDCC, USB HS. */
{0xF9800000, 0x00800000, "REG PERIPH NOC",    AddDev, MMAP_IO, UNCACHEABLE, MmIO, DEVICE},
/* GCC, BIMC/system/peripheral/ocmem/mmss/config NOCs, SPMI arbiter, RPM. */
{0xFC000000, 0x01000000, "REG GCC/SPMI",      AddDev, MMAP_IO, UNCACHEABLE, MmIO, DEVICE},
/* TLMM (GPIO), MDP/MDSS/DSI, GPU, camera. */
{0xFD000000, 0x01000000, "REG MDSS/TLMM",     AddDev, MMAP_IO, UNCACHEABLE, MmIO, DEVICE},
/* ADSP (qdsp6) register block. */
{0xFE200000, 0x00010000, "REG ADSP",          AddDev, MMAP_IO, UNCACHEABLE, MmIO, DEVICE},
/* IMEM. */
{0xFE800000, 0x00040000, "REG IMEM",          AddDev, MMAP_IO, UNCACHEABLE, MmIO, DEVICE},
/* OCMEM. */
{0xFEC00000, 0x00180000, "REG OCMEM",         AddDev, MMAP_IO, UNCACHEABLE, MmIO, DEVICE},

//------------- Terminator for MMU -----------------------------------------
{0, 0, "Terminator", 0, 0, 0, 0, 0}
};

#endif

/** @file
*
*  Copyright (c) 2011, ARM Limited. All rights reserved.
*  Copyright (c) 2019, RUIKAI LIU and MR TUNNEL. All rights reserved.
*
*  This program and the accompanying materials
*  are licensed and made available under the terms and conditions of the BSD License
*  which accompanies this distribution.  The full text of the license may be found at
*  http://opensource.org/licenses/bsd-license.php
*
*  THE PROGRAM IS DISTRIBUTED UNDER THE BSD LICENSE ON AN "AS IS" BASIS,
*  WITHOUT WARRANTIES OR REPRESENTATIONS OF ANY KIND, EITHER EXPRESS OR IMPLIED.
*
**/

#include <Library/ArmPlatformLib.h>
#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Configuration/DeviceMemoryMap.h>
/**
  Return the Virtual Memory Map of your platform

  This Virtual Memory Map is used by MemoryInitPei Module to initialize the MMU on your platform.

  @param[out]   VirtualMemoryMap    Array of ARM_MEMORY_REGION_DESCRIPTOR describing a Physical-to-
                                    Virtual Memory mapping. This array must be ended by a zero-filled
                                    entry

**/

STATIC
VOID
AddHob
(
    PARM_MEMORY_REGION_DESCRIPTOR_EX Desc
)
{
	/*
	 * A region that lives in DRAM but is not for general use (a reservation:
	 * LK's scratch, the staged device tree and ramdisk, the splash framebuffer,
	 * the CPU parking page, the gaps the boot chain owns) has to be described as
	 * *system memory* with an allocation HOB reserving it inside that memory.
	 *
	 * Describing it as a non-memory resource (EFI_RESOURCE_MEMORY_RESERVED)
	 * instead makes DxeCore append a standalone entry for it after everything
	 * else, and the memory map it hands to an OS comes out unordered:
	 *
	 *   t0x7 a0xF 0x8000 +0x1DF8000
	 *   ...
	 *   t0x0 a0xF 0xB9200000 +0x6E00000
	 *   t0x0 a0xF 0x0 +0x8000        <- declared first, listed last
	 *   t0x0 a0xF 0x1E00000 +0x80000
	 *
	 * GetMemoryMap is required to return a sorted, coalesced map, and an OS
	 * memory manager that walks it in order (Windows builds its page frame
	 * database that way) is entitled to assume that. With the reservation
	 * carved out of real system memory instead, it lands in its place and the
	 * map stays sorted.
	 */
	if (Desc->ResourceType == MEM_RES) {
		BuildResourceDescriptorHob(
			SYS_MEM,
			SYS_MEM_CAP,
			Desc->Address,
			Desc->Length
		);
	} else {
		BuildResourceDescriptorHob(
			Desc->ResourceType,
			Desc->ResourceAttribute,
			Desc->Address,
			Desc->Length
		);
	}

	BuildMemoryAllocationHob(
		Desc->Address,
		Desc->Length,
		Desc->MemoryType
	);
}

VOID
ArmPlatformGetVirtualMemoryMap (
  IN ARM_MEMORY_REGION_DESCRIPTOR** VirtualMemoryMap
  )
{
  //TO-DO:ADD MEMORY MAP HERE
    PARM_MEMORY_REGION_DESCRIPTOR_EX MemoryDescriptorEx = gDeviceMemoryDescriptorEx;
    ARM_MEMORY_REGION_DESCRIPTOR MemoryDescriptor[MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT];
    UINTN Index = 0;

    // Run through each memory descriptor
    while (MemoryDescriptorEx->Address != (EFI_PHYSICAL_ADDRESS)0xFFFFFFFF)
    {
        switch (MemoryDescriptorEx->HobOption)
        {
            case AddMem:
			case AddDev:
                AddHob(MemoryDescriptorEx);
                break;
            case NoHob:
            default:
                goto update;
        }

    update:
        ASSERT(Index < MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT);

        MemoryDescriptor[Index].PhysicalBase = MemoryDescriptorEx->Address;
        MemoryDescriptor[Index].VirtualBase = MemoryDescriptorEx->Address;
        MemoryDescriptor[Index].Length = MemoryDescriptorEx->Length;
		MemoryDescriptor[Index].Attributes = MemoryDescriptorEx->ArmAttributes;

        Index++;
        MemoryDescriptorEx++;
    }

    // Last one (terminator)
    ASSERT(Index < MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT);
    
    *VirtualMemoryMap = MemoryDescriptor;
  //ASSERT(0);
}

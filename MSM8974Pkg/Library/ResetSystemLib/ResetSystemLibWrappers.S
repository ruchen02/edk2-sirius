#include <AsmMacroIoLib.h>

# EfiResetCold, EfiResetWarm, EfiResetShutdown, EfiResetPlatformSpecific
# are 0, 1, 2, and 3 respectively.

ASM_FUNC(ResetCold)
  push  {lr}
  mov   r0, #0
  mov   r1, #0
  mov   r2, #0
  mov   r3, #0
  bl    ASM_PFX(LibResetSystem)
  pop   {pc}

ASM_FUNC(ResetWarm)
  push  {lr}
  mov   r0, #1
  mov   r1, #0
  mov   r2, #0
  mov   r3, #0
  bl    ASM_PFX(LibResetSystem)
  pop   {pc}

ASM_FUNC(ResetShutdown)
  push  {lr}
  mov   r0, #2
  mov   r1, #0
  mov   r2, #0
  mov   r3, #0
  bl    ASM_PFX(LibResetSystem)
  pop   {pc}

ASM_FUNC(ResetPlatformSpecific)
  push  {lr}
  mov   r2, r0
  mov   r3, r1
  mov   r0, #3
  mov   r1, #0
  bl    ASM_PFX(LibResetSystem)
  pop   {pc}

ASM_FUNC(ResetSystem)
  b     ASM_PFX(LibResetSystem)

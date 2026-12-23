.code 32
.text
.globl _start
_start:
	/* see if we need to relocate */
	adr			r0, _Payload 	//Load the payload adress into r0

	ldr			r1, UefiBase 	//Load the expected payload base into r1
	cmp			r0, r1			//Compare the adresses
	beq			_Entry			//Jump to entry if the adress is the same
	ldr 		r2, UefiSize

_CopyLoop:
	/* memcpy */
	ldr		r3, [r0], #4
	str		r3, [r1], #4
	subs	r2, r2, #4		//substract the size that got copied from fd size
	bgt		_CopyLoop		//branch if greater than zero

	/* Make the relocated FD visible to the instruction fetch path. */
	mcr		p15, 0, r0, c7, c10, 4
	ldr		r0, UefiBase
	ldr		r1, UefiSize
	add		r1, r0, r1
	bic		r0, r0, #63
_FlushLoop:
	mcr		p15, 0, r0, c7, c14, 1
	add		r0, r0, #64
	cmp		r0, r1
	blt		_FlushLoop
	mov		r0, #0
	mcr		p15, 0, r0, c7, c5, 0
	mcr		p15, 0, r0, c7, c10, 4
	mcr		p15, 0, r0, c7, c5, 4

	/* we're relocated, jump to the right address */

_Entry:
	/* Also synchronize when the shim was linked at the final address. */
	mov		r0, #0
	mcr		p15, 0, r0, c7, c5, 0
	mcr		p15, 0, r0, c7, c10, 4
	mcr		p15, 0, r0, c7, c5, 4
	ldr		r5, UefiBase
	bx		r5

UefiBase:
	.word UEFI_BASE

UefiSize:
	.word UEFI_SIZE

	/* Emit the literal pool here so that _Payload is the real end of the
	 * shim. Otherwise the pool lands after the label and the payload
	 * address computed below points into the constants instead. */
	.ltorg

.text
.align 4
_Payload:
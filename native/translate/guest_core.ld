/* The guest core as one image that runs at any 16-byte aligned address: code and constants together, addressed from the PC (the tiny
   code model). An undefined symbol fails the link; so does anything that would need writable data or a relocation at load time. */
ENTRY(raven_guest_x87)
SECTIONS
{
	. = 0;
	.text : ALIGN(16) { *(.text.entry) *(.text .text.*) *(.rodata .rodata.*) }
	.data : { *(.data .data.*) *(.got .got.*) }
	.bss : { *(.bss .bss.*) *(COMMON) }
	.rela.dyn : { *(.rela .rela.*) }
	/DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame) *(.ARM.*) *(.llvm*) }
	ASSERT(SIZEOF(.data) == 0, "the guest core has writable data or a GOT")
	ASSERT(SIZEOF(.bss) == 0, "the guest core has zeroed data")
	ASSERT(SIZEOF(.rela.dyn) == 0, "the guest core needs relocation")
}

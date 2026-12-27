/* Keep within the first 256 KiB of the SDK's 384 KiB app RAM region.
 * In particular the v1 boot ROM keeps clock data above 0x7e000. */
MEMORY
{
	RAM (rwx) : ORIGIN = 0x00010000, LENGTH = 256K
}

ENTRY(Reset_Handler)
SECTIONS
{
	.vectors ORIGIN(RAM) : { KEEP(*(.vectors)) } > RAM
	.text : ALIGN(4)
	{
		KEEP(*(.Reset_Handler))
		*(.text*)
		*(.rodata*)
	} > RAM
	.data : ALIGN(4)
	{
		*(.data*)
		. = ALIGN(4);
	} > RAM
	.bss (NOLOAD) : ALIGN(4)
	{
		__bss_start__ = .;
		*(.bss*) *(COMMON)
		. = ALIGN(8);
		__bss_end__ = .;
	} > RAM

	__StackTop = ORIGIN(RAM) + LENGTH(RAM);
	ASSERT(SIZEOF(.vectors) == 0x100, "XR809 vector table must be 256 bytes")
	ASSERT((Reset_Handler & ~1) == 0x10100, "XR809 BROM SetPC is 0x10101")
	ASSERT(__bss_end__ + 0x4000 <= __StackTop, "XR809 requires 16 KiB of stack headroom")

	/DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment*) *(.note*) }
}

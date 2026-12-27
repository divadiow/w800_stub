/* The BROM enters the first Thumb instruction directly. */
MEMORY
{
	RAM (rwx) : ORIGIN = 0x00201000, LENGTH = 252K
}

ENTRY(Reset_Handler)

SECTIONS
{
	.text ORIGIN(RAM) : ALIGN(4)
	{
		KEEP(*(.Reset_Handler))
		*(.text* .rodata*)
		. = ALIGN(4);
	} > RAM

	.data : ALIGN(4)
	{
		*(.data*)
		. = ALIGN(4);
	} > RAM

	.bss (NOLOAD) : ALIGN(4)
	{
		__bss_start__ = .;
		*(.bss* .dram* COMMON)
		. = ALIGN(4);
		__bss_end__ = .;
	} > RAM

	__StackTop = ORIGIN(RAM) + LENGTH(RAM);
	ASSERT(__bss_end__ + 0x1000 <= __StackTop, "XR872 has less than 4 KiB for the stack")

	/DISCARD/ :
	{
		*(.ARM.exidx* .ARM.extab* .comment* .note*)
	}
}

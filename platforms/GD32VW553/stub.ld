OUTPUT_ARCH( "riscv" )

ENTRY( Reset_Handler )

MEMORY
{
    ram   (rwx) : ORIGIN = 0x20002000, LENGTH = 280K
}


SECTIONS
{
	__stack_size = 16K;
	.text ORIGIN(ram) : ALIGN(4)
	{
		KEEP(*(SORT_NONE(.init)))
		*(.text*)
		*(.rodata* .srodata*)
		. = ALIGN(4);
	} > ram


	.data :
	{
		*(.data .data.* .sdata .sdata.*)
		. = ALIGN(4);
		PROVIDE( __global_pointer$ = .);
	} >ram

	. = ALIGN(4);
	.bss (NOLOAD) : ALIGN(4)
	{
		__bss_start__ = .;
		*(.bss* .sbss* COMMON)
		__bss_end__ = .;
	} > ram

	. = ALIGN(8);

	.stack ORIGIN(ram) + LENGTH(ram) - __stack_size (NOLOAD) :
	{
		. += __stack_size;
		PROVIDE( _sp = . );
	} >ram
}

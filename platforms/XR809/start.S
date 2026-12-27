.syntax unified
.thumb

/* Match the v1 factory loader layout used by XR809Flasher.SetPc. */
.section .vectors,"a",%progbits
.global vectors
vectors:
	.word __StackTop
	.word Reset_Handler
	.rept 62
	.word Default_Handler
	.endr

.section .Reset_Handler,"ax",%progbits
.global Reset_Handler
.type Reset_Handler,%function
.thumb_func
Reset_Handler:
	cpsid i
	ldr r0, =__StackTop
	msr msp, r0
	movs r2, #0
	msr control, r2
	isb
	ldr r0, =0xe000ed08
	ldr r1, =vectors
	str r1, [r0]
	dsb
	isb
	ldr r0, =__bss_start__
	ldr r1, =__bss_end__
1:
	cmp r0, r1
	bhs 2f
	str r2, [r0], #4
	b 1b
2:
	bl main
.size Reset_Handler, . - Reset_Handler

.type Default_Handler,%function
.thumb_func
Default_Handler:
	b .
.size Default_Handler, . - Default_Handler

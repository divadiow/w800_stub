.syntax unified
.cpu cortex-m33
.thumb

.section .Reset_Handler, "ax", %progbits
.global Reset_Handler
.type Reset_Handler, %function
.thumb_func
Reset_Handler:
	cpsid i
	ldr r0, =__StackTop
	msr msp, r0

	/* The loader supplies .text and .data. Only clear this image's BSS. */
	ldr r0, =__bss_start__
	ldr r1, =__bss_end__
	movs r2, #0
1:
	cmp r0, r1
	bhs 2f
	str r2, [r0], #4
	b 1b
2:
	bl main
3:
	b 3b
.size Reset_Handler, . - Reset_Handler

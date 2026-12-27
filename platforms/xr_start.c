#include <stdint.h>
#include <string.h>

extern int main(void);
extern uint8_t __bss_start__[], __bss_end__[];

// The ROM jumps directly to this function. Establish the stack before any
// compiled C can spill registers. Keep the naked function basic asm only.
__attribute__((section(".Reset_Handler"), used, naked, noreturn))
void Reset_Handler(void)
{
	__asm volatile ("cpsid i\n"
	                "ldr r0, =__StackTop\n"
	                "msr msp, r0\n"
#if PLATFORM_XR809
	                "movs r0, #0\n"
	                "msr control, r0\n"
	                "isb\n"
#endif
	                "b.w xr_start\n"
	                ".ltorg");
}

__attribute__((used, noinline, noreturn))
static void xr_start(void)
{
	memset(__bss_start__, 0, (uintptr_t)__bss_end__ - (uintptr_t)__bss_start__);
	main();
	for(;;) {}
}

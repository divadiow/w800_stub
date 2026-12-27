// Exercise the production clock and boot C code with callbacks for CPU, RAM and ROM.
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include "platforms/hal_generic.h"
static uint8_t bss[128];
static uint32_t sys[0x10000/4], cache_order, events;
uint8_t cmd_buf[BUF_SIZE] __attribute__((aligned(4)));
static jmp_buf in_main;
static void enter_main(void)
{
	for(unsigned i = 0; i < sizeof bss; ++i) assert(!bss[i]);
	longjmp(in_main, 1);
}
static uint32_t* reg(uintptr_t p)
{
	assert((p & 3) == 0);
	if(p >= (uintptr_t)cmd_buf && p <= (uintptr_t)cmd_buf + sizeof cmd_buf - 4) return (uint32_t*)p;
#if PLATFORM_ECR6600
	assert(p >= 0x202000 && p < 0x204000);
#else
	assert(p >= 0x600000 && p < 0x610000);
#endif
	return &sys[(p & 65535)/4];
}
#undef READ_REG32
#undef WRITE_REG32
#undef OR_REG32
#define READ_REG32(a) (*reg((uintptr_t)(a)))
#define WRITE_REG32(a,v) (*reg((uintptr_t)(a))=(v))
#define OR_REG32(a,v) (*reg((uintptr_t)(a))|=(v))
#define __nds32__cctl_l1d_invalall() assert(cache_order++==0)
#define __nds32__msync_store() assert(cache_order++==1)
#define __nds32__dsb() assert(cache_order++==2)

#if PLATFORM_ECR6600
static unsigned strap, calibrated, restart;
unsigned g_efuse_ctrl;
unsigned efuse_read(unsigned addr){ assert(addr==EFUSE_CTRL_OFFSET); return strap; }
void efuse_read_series(unsigned addr, unsigned* dst, unsigned words)
{
	assert(!addr && words == 32 && dst == (unsigned*)cmd_buf);
	memset(dst, 0xa3, words*4);
}
void efuse_cfg_160m(void) { calibrated++; }
void udelay(unsigned t) { events+=t; }
int flash_boot(int check) { assert(!check); restart++; return 0; }
void sha256(const unsigned char* src, unsigned n, unsigned char* digest)
{
	assert(src==cmd_buf+64 && n==11 && digest==cmd_buf);
	memset(digest, 33, 32);
}
#else
void uart_putc(uint8_t c){ assert(!c && events++==0); }
#define __builtin_nds32_setgie_dis() assert(events++==1)
#define __nds32__enable_unaligned() assert(events++==2)
void _nds32_enable_dcache(int on) { assert(on && events++==3); }
static unsigned fail_at;
static void wait_sample(unsigned n)
{
	unsigned i = READ_REG32(SOC_EFUSE_BASE) >> 4;
	assert(i<8 && n==10000);
	WRITE_REG32(SOC_EFUSE_BASE+4, i==fail_at);
	WRITE_REG32(SOC_EFUSE_BASE+8, i*101);
}
#define delay_loops wait_sample
#endif
#include "nds_boot.inc"
int main(void)
{
	nds32_dcache_invalidate();
	assert(cache_order==3);
	memset(cmd_buf, 0x77, sizeof cmd_buf);
#if PLATFORM_ECR6600
	assert(read_efuse()==128 && cmd_buf[127]==0xa3 && cmd_buf[128]==0x77);
	assert(sha256_memory_hardware((uintptr_t)cmd_buf+64,11)==1 && cmd_buf[31]==33);
	for(strap=0;strap<=65536;strap+=65536)
	{
		calibrated=events=0;
		memset(sys,0,sizeof sys);
		memset(bss,0x77,sizeof bss);
		if(!setjmp(in_main)) boot_main();
		assert(g_efuse_ctrl==strap && calibrated==1 && events==47);
		assert((READ_REG32(SOC_PD_CLK_MUX_BASE)&15U)==6);
		assert(READ_REG32(SOC_PD_UART_CLK_SEL)==1);
		assert(READ_REG32(SOC_DIG_PLL_REG13)==(strap ? 0 : 0x49));
		assert(READ_REG32(SOC_RFC_DIG_PLL3)&(1U<<23));
		boot_from_flash();
		assert((READ_REG32(SOC_PD_CLK_MUX_BASE)&15U)==4);
		assert((READ_REG32(SOC_PD_CLK_DIV_EN)&7U)==3);
	}
	assert(restart==2);
#else
	memset(bss,0xa5,sizeof bss);
	if(!setjmp(in_main)) boot_main();
	assert(events==4 && READ_REG32(CLK_EN_BASE)==UINT32_MAX && READ_REG32(CLK_MUX_BASE)==0x11);
	for(fail_at=0; fail_at<8; ++fail_at) assert(read_efuse()==-1);
	assert(read_efuse()==32 && cmd_buf[32]==0x77);
	for(unsigned i=0;i<8;i++) assert(load_le32(cmd_buf+4*i)==101*i);
#endif
}

// Exercise the MT7697 SFC data window, latch and command waits.
#include <stdio.h>
#include <assert.h>
#include "../platforms/hal_generic.h"
static uint32_t window[40], ctl, cache, in_count, out_count, uart[32];
static unsigned latch, sr, stuck, busy, writes, erase, invalidated, programs;
static uint32_t addr[16];
static uint8_t page[256];
uint32_t flash_size, flash_id;
uint32_t flash_size_from_jedec(uint32_t id) { return 1U << (id >> 16); }

static void reg_write(uint32_t a, uint32_t v)
{
	if(a==RW_SFC_MAC_OUTL) { out_count=v; return; }
	if(a==RW_SFC_MAC_INL) { in_count=v; return; }
	if(a==RW_SFC_DIRECT_CTL) return;
	assert(a == RW_SFC_MAC_CTL);
	ctl=v;
	if(!(v&SFC_TRIG)) return;
	if(stuck==1) { ctl=0; return; }
	ctl=SFC_WIP_READY;
	if(stuck==2) { ctl|=SFC_WIP; return; }
	uint8_t* p=(uint8_t*)window;
	assert(in_count+out_count<=160);
	assert(!busy || p[0]==5);
	switch(p[0])
	{
		case 0x9f: memcpy(p+1,"\xef\x40\x15",3); break;
		case 5:
			assert(in_count==1 && out_count==1);
			p[1]=sr | (latch<<1) | (busy!=0);
			if(busy && stuck!=3) --busy;
			break;
		case 6: latch=stuck!=4; break;
		case 4: latch=0; break;
		case 1:
			assert(latch && out_count==2 && !(p[1]&3));
			sr=p[1]; ++writes; latch=0; busy=2; break;
		case 0xc7: assert(latch && !(sr&0x1c)); ++erase; latch=0; busy=3; break;
		case 0xd8: case 0x20: case 2:
			assert(latch && !in_count && programs<16);
			if(p[0]==2)
				assert(out_count==132 && !memcmp(page+(p[3]&128),p+4,128));
			else assert(out_count==4);
			addr[programs++]=(p[1]<<16)|(p[2]<<8)|p[3];
			latch=0; busy=2; break;
		default: assert(0);
	}
}

#undef RW_SFC_GPRAM_DATA
#undef REG32
#undef REG16
#undef READ_REG32
#undef WRITE_REG32
#undef OR_REG32
#undef CACHE_OP_BASE
#define RW_SFC_GPRAM_DATA window
#define CACHE_OP_BASE (&cache)
#define REG32(a) uart[((a)-CM4_UART1_BASE)/4]
#define REG16(a) REG32(a)
#define READ_REG32(a) ((a)==RW_SFC_MAC_CTL ? ctl : 0U)
#define WRITE_REG32(a,v) do { if((uintptr_t)(a)==(uintptr_t)&cache) ++invalidated; else reg_write((uintptr_t)(a),v); } while(0)
#define OR_REG32(a,v) ((void)0)
#define MT_SPI_POLLS 8
#define MT_WIP_POLLS 8
#include "mt.inc"
int main(void)
{
	for(unsigned i=0;i<256;++i) page[i]=255-i;
	flash_init();
	assert(flash_id==0x1540ef);
	flash_size=1U<<21;
	assert(!sfc_cmd(page,156,page,5));
	for(unsigned flags=0;flags<=0xfc;flags+=4)
	{
		sr=flags; writes=erase=latch=0;
		assert(flash_erase_chip() && erase==1 && !latch && cache==3);
		assert(sr==(flags&~0x1cU) && writes==!!(flags&0x1cU));
	}
	assert(!flash_erase_range(4,4096) && !flash_erase_range(0,1));
	assert(!flash_erase_range(0xfffff000,8192) && !flash_program_page(2,page));
	assert(!flash_program_page(flash_size,page));
	assert(flash_program_page(flash_size-256,page) && programs==2 && invalidated==8);
	assert(addr[0]==flash_size-256 && addr[1]==flash_size-128);
	assert(flash_erase_range(61440,73728) && programs==5);
	assert(addr[2]==61440 && addr[3]==65536 && addr[4]==131072);
	assert(invalidated==8+73728/32);
	erase=0;
	for(stuck=1;stuck<=4;++stuck)
	{
		flash_size=1U<<21; busy=(stuck==3);
		assert(!flash_erase_chip() && !erase);
		assert(stuck==4 || !flash_size);
	}
	unsigned clocks[]={20000000,26000000,40000000,52000000};
	for(unsigned i=0;i<4;++i)
	{
		gXtalFreq=clocks[i];
		assert(!uart_try_set_baud(0) && ((gXtalFreq < 33553920U) == uart_try_set_baud(2)) && !uart_try_set_baud(UINT32_MAX));
		for(uint32_t baud=9600;baud<=3000000;baud+=7901)
		{
			assert(uart_try_set_baud(baud));
			unsigned div=uart[0]+256*uart[1], step=uart[UART_STEP_COUNT/4]+1;
			assert(div && step>=3 && step<=256);
			unsigned frac=(10ULL*gXtalFreq)/(div*baud)-10*step;
			assert(frac<10 && uart[UART_FRACDIV_L/4]==fraction_L_mapping[frac]);
			assert(uart[UART_FRACDIV_M/4]==fraction_M_mapping[frac]);
		}
	}
	puts("MT7697 SFC, WIP/WEL faults, status bits, cache, split pages and UART passed");
}

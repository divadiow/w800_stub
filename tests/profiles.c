// Exercise the actual parser and each compiled handler with a synthetic HAL.
// Build as non-PIE so the protocol's 32-bit addresses fit on a 64-bit host.
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdbool.h>
#if PLATFORM_RDA5981
#define uart_putc rda_hardware_putc
#define uart_write rda_hardware_write
#endif
#include "../platforms/hal_generic.h"
#undef uart_putc
#undef uart_write
#undef WATCHDOG_REFRESH
#define WATCHDOG_REFRESH() ((void)0)
void uart_putc(uint8_t c);
#if PLATFORM_RDA5981
static void uart_write(const void *p, uint32_t n)
{
	const uint8_t* bytes = p;
	while(n--) uart_putc(*bytes++);
}
#endif
#ifndef PLATFORM_NO_XIP
#undef FLASH_BASE
#define FLASH_BASE 0x60000000U
#endif
#define main embedded_main
#include "flasher_stub.c"
#undef main

enum { SIZE = 131072 };
static uint8_t array[SIZE] __attribute__((section(".fixture")));
static uint8_t input[SIZE*2], output[SIZE*2];
static uint32_t received, consumed, sent, fail_read;
static unsigned rebooted, jumped, baud_rate;
static uint32_t word;
static jmp_buf end_prompt;
static int prompt;
static void test_jump(void) { ++jumped; }
void boot_from_flash(void) { ++rebooted; }
void flash_init(void) {}
#if PLATFORM_LN8825 || PLATFORM_LN882H || PLATFORM_MT7697 || PLATFORM_W800 || PLATFORM_XR806 || PLATFORM_XR809 || PLATFORM_XR872 || PLATFORM_ECR6600 || PLATFORM_TR6260 || PLATFORM_GD32VW553
int uart_try_set_baud(uint32_t baud) { baud_rate = baud; return 1; }
#else
void uart_set_baud(uint32_t baud) { baud_rate = baud; }
#endif
void uart_putc(uint8_t c) { assert(sent < sizeof(output)); output[sent++] = c; }
int8_t uart_getc_timeout(uint8_t* out, uint32_t loops)
{
	if(prompt && loops == PROMPT_IDLE_LOOPS)
	{
		if(prompt++ == 1) return 0; // initial idle interval
		if(consumed == received) longjmp(end_prompt, 1);
		assert(prompt < 10);
	}
	if(consumed == received) return 0;
	*out = input[consumed++];
	return 1;
}
int stub_flash_read(void* p, uint32_t off, size_t n)
{
	if(fail_read && !--fail_read) return 0;
	assert(n && n <= SIZE && off <= SIZE - n);
	memcpy(p, array+off, n);
	return 1;
}
int flash_erase_range(uint32_t off, uint32_t n)
{
	assert(n && n <= SIZE && off <= SIZE - n && !(off%4096) && !(n%4096));
	memset(array+off, 255, n);
	return 1;
}
int flash_erase_chip(void)
{
#if PLATFORM_W800
	unsigned keep = 8192;
#elif PLATFORM_RDA5981
	unsigned keep = 4096;
#else
	unsigned keep = 0;
#endif
	return flash_erase_range(keep, SIZE-keep);
}
int flash_program_page(uint32_t off, const uint8_t* p)
{
	assert(!(off%256) && off <= SIZE-256);
	for(unsigned i=0; i<256; ++i) array[off+i] &= p[i];
	return 1;
}
#if defined(XR_SPI_H)
bool xr_mode_complete(void) { return true; }
#endif
int sha256_memory_hardware(uint32_t addr, uint32_t n)
{
	if(!stub_flash_read(cmd_buf, addr - FLASH_BASE, n)) return -1;
	memset(cmd_buf, 0x55, 32);
	return 1;
}
uint8_t get_chip_data(void) { memset(cmd_buf, 0x77, 4); return 4; }
int read_factory_mac(uint8_t* mac) { memset(mac, 0x66, 6); return 1; }
#if !PLATFORM_W800 && !PLATFORM_XR872 && !PLATFORM_XR809
int read_efuse(void) { memset(cmd_buf, 0x88, 16); return 16; }
#endif
uint32_t hal_read_otp(uint32_t size, uint32_t count, uint32_t step, uint32_t start, uint32_t mode)
{
	assert(size * count <= BUF_SIZE);
	memset(cmd_buf, 0x99, size*count);
	return size*count;
}
#if (PLATFORM_RTL8721DA || PLATFORM_RTL8720E) && !defined(DISABLE_KV)
const uint32_t LFS_FLASH_BASE_ADDR=FLASH_BASE+8192, LFS_FLASH_SIZE=16384;
static int mounted;
int rt_kv_mount(int writing) { assert(!mounted); mounted=writing+1; return 0; }
int rt_kv_unmount(void) { assert(mounted); mounted=0; return 0; }
int32_t rt_kv_size(const char* key) { assert(mounted==1 && !strcmp(key,"k")); return 1; }
int32_t rt_kv_set(const char* key, const void* p, int32_t n)
{ assert(mounted==2 && n==1 && !strcmp(key,"k") && *(uint8_t*)p==42); return 0; }
int32_t rt_kv_get(const char* key, void* p, int32_t n)
{ assert(mounted==1 && n==1 && !strcmp(key,"k")); *(uint8_t*)p=42; return 0; }
#endif

static void frame(uint8_t op, const void* payload, unsigned n)
{
	unsigned b=received;
	input[received++]=0xa5;
	input[received++]=op;
	input[received++]=n;
	input[received++]=n>>8;
	if(n) memcpy(input+received, payload, n);
	received+=n;
	uint8_t check=0;
	while(b<received) check+=input[b++];
	input[received++]=check;
}
static void dispatch(uint8_t op, const void* p, unsigned n, unsigned status, unsigned length)
{
	sent=consumed=received=0;
	frame(op,p,n);
	if((op==1 || op==2) && !status) frame(op,(uint8_t[]){0,11,22,33,44},5);
	if(op==0x98) { input[received++]=CRC_MODE; input[received++]=ACK; input[received++]=ACK; }
	assert(input[consumed++]==0xa5);
	handle_obk_frame();
	assert(consumed==received && sent>=6 && output[0]==0x5a && output[1]==op);
	assert(load_le16(output+2)==length && output[4+length]==status);
	assert(output[5+length]==obk_crc8_sum(output,5+length));
	if((op==1 || op==2) && !status) assert(sent==12 && !memcmp(output,output+6,6));
	if(op==0x98) assert(sent==1036 && !memcmp(output+9,&word,4) && output[1035]==EOT);
}
static void internal(void)
{
	// Run the actual top-level poll loop across an idle period, a stray
	// byte, a damaged sync frame and a subsequent successful one.
	received=consumed=sent=0;
	input[received++]=0x55;
	frame(0,NULL,0);
	input[received-1]^=1;
	frame(0,NULL,0);
	prompt=1;
	if(!setjmp(end_prompt)) embedded_main();
	prompt=0;
	assert(sent==12 && output[4]==OBK_STATUS_CRC_ERROR && output[10]==0);
	assert(consumed==received && flash_size==0x200000U && baud_rate==115200);
	flash_size=SIZE;
	uint32_t reg[]={(uint32_t)(uintptr_t)&word,0xdeadbeef}, ram[]={reg[0],4};
	uint32_t addr[] = {8192,4}, erase[]={8192,4096}, rate=230400;
	uint32_t callback=(uint32_t)(uintptr_t)test_jump;
	assert((uintptr_t)&word==reg[0] && (uintptr_t)test_jump==callback);
	dispatch(0,NULL,0,0,0);
	dispatch(0x22,reg,8,0,0);
	assert(word==reg[1]);
	dispatch(0x21,reg,4,0,4);
	assert(load_le32(output+4)==word);
	dispatch(1,ram,8,0,0);
	assert(word==0x2c21160b);
	dispatch(0x98,ram,8,0,0);
	dispatch(0x9f,&callback,4,0,0);
	assert(jumped==1);
#if PLATFORM_OPL1000A2 || PLATFORM_RDA5981
	// Three-byte addressing must reject the whole download before the first sector.
	uint32_t crossing[] = {0xfff000,8192};
	flash_size=0x02000000;
	dispatch(2,crossing,8,OBK_STATUS_ADDR_ERROR,0);
	dispatch(0x91,crossing,8,OBK_STATUS_ADDR_ERROR,0);
#ifndef NO_MINIZ_DECOMPRESSION
	dispatch(0x97,crossing,8,OBK_STATUS_ADDR_ERROR,0);
#endif
	flash_size=SIZE;
#endif
	dispatch(2,addr,8,0,0);
	dispatch(3,addr,8,0,4);
	assert(load_le32(output+4)==word && !array[8196]);
	dispatch(4,erase,8,0,0);
	assert(array[8192]==255 && !array[8191] && !array[12288]);
	dispatch(5,NULL,0,0,0);
	assert(array[SIZE-1]==255);
	dispatch(7,&rate,4,0,0);
	assert(baud_rate==rate);
	dispatch(0x20,NULL,0,0,4);
#if PLATFORM_ECR6600
	dispatch(6,NULL,0,0,0); assert(rebooted);
#else
	dispatch(6,NULL,0,16,0); assert(!rebooted);
#endif
#if PLATFORM_GD32VW553
	dispatch(0x90,NULL,0,16,0);
#else
	dispatch(0x90,NULL,0,0,4); assert(load_le32(output+4)==flash_id);
#endif
#if PLATFORM_RTL8710C || PLATFORM_W800
	dispatch(0x95,NULL,0,0,6);
#endif
#if !PLATFORM_W800 && !PLATFORM_XR809 && !PLATFORM_XR872
	dispatch(0x99,NULL,0,0,16);
#else
	dispatch(0x99,NULL,0,16,0);
#endif
#ifdef PLATFORM_SUPPORTS_OTP
	dispatch(0x9a,NULL,0,0,768);
#else
	dispatch(0x9a,NULL,0,16,0);
#endif
#if (PLATFORM_RTL8721DA || PLATFORM_RTL8720E) && !defined(DISABLE_KV)
	dispatch(0x94,(uint8_t[]){1,1,0,'k',42},5,0,0);
	dispatch(0x93,"k",1,0,1); assert(output[4]==42 && !mounted);
#else
	dispatch(0x94,NULL,0,16,0);
	dispatch(0x93,NULL,0,16,0);
#endif
	dispatch(0x73,NULL,0,3,0);
	dispatch(3,addr,7,4,0);
	sent=consumed=received=0;
	frame(5,NULL,0); input[received-1]^=1;
	++consumed; handle_obk_frame();
	assert(sent==6 && output[4]==5);
}

int main(int argc, char** argv)
{
	flash_id=0x1540ef;
	flash_size=SIZE;
	crc32_init_table();
	assert((uintptr_t)array==0x60000000U);
	if(argc>1) { internal(); return 0; }
	fail_read=getchar();
	assert(fread(array,1,SIZE,stdin)==SIZE);
	received=fread(input,1,sizeof(input),stdin);
	assert(input[consumed++]==0xa5);
	switch(input[1])
	{
		case 0xff: case 9: case 0x8f: case 0x91: case 0x92: case 0x96: case 0x97: break;
		default: return 1;
	}
	handle_obk_frame();
	assert(fwrite(array,1,SIZE,stdout)==SIZE && fwrite(output,1,sent,stdout)==sent);
}

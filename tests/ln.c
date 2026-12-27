/* Exercise the SPI requests made from flash_init. No physical device or register access. */
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <assert.h>
static uint32_t registers[7],flash_id,flash_size;
static uint32_t* lookup(uint32_t addr){
 switch(addr){
  case 0x40100044:return registers;
  case 0x4010004c:return registers+1;
  case 0x40000018:return registers+2;
  case 0x402000f0:return registers+3;
  case 0x40200008:return registers+4;
  case 0x4020002c:return registers+5;
  case 0x40200014:return registers+6;
  default:assert(0);return 0;
 }
}
#define REG32(a) (*lookup(a))
#include "ln882x_flash_hal.h"
static bool flash_fault;
static void invalidate_flash(void) { flash_fault=true; flash_id=flash_size=0; }
static uint32_t flash_size_from_jedec(uint32_t id) { return 1U << ((id >> 16) & 31U); }
static int writes,programs;
static uint8_t sr1,sr2,device_state;
static uint32_t jedec;
static void spi_write(const uint8_t* data,uint32_t len){
 if(data[0]==FLASH_WRITE_STATUS){
   assert(len==3);writes++;sr1=data[1];sr2=data[2];
 }
 if(data[0]==0x42) programs++;
}
static void spi_read(const uint8_t* cmd,uint32_t count,uint8_t *out,uint32_t len){
 switch(*cmd){
 case FLASH_JEDEC:assert(len==3);out[0]=jedec>>16;out[1]=jedec>>8;out[2]=jedec;break;
 case FLASH_READ_SECURITY: *out=device_state;break;
 case FLASH_STATUS1: *out=sr1;break;
 case FLASH_STATUS2: *out=sr2;break;
 default:assert(0);
 }
}
static void cache_enable(void){}
#include "ln.inc"
int main(void)
{
 for(int n=0;n<3;n++) for(int qe=0;qe<=1;qe++) {
   writes=programs=0; sr1=0x1c; sr2=0x40 | (qe<<1); device_state=n==1?0x7c:0xff;
   jedec=n?0xeb6015:0xef4015;
   flash_init();
   assert(writes==!qe && sr1==0x1c && sr2==0x42 && !programs);
   flash_prepare_write();
   assert(writes==!qe+1 && sr1==0 && sr2==2 && programs==(n==2));
   flash_prepare_write();
   assert(writes==!qe+1 && programs==(n==2));
 }
 jedec=0xef4019; writes=0; sr2=0;
 flash_init();
 assert(flash_fault && !flash_id && !flash_size && !writes);
 puts("LN startup and explicit preparation passed");
}

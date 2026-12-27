/* Emulate the RDA DMA completing either instantly or on dma_wait. */
#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#include <string.h>
#include <stdbool.h>
uint8_t cmd_buf[0x6000],srcbuf[50000];
struct dma {uint32_t dma_func_ctrl,crc_gen,crc_init_val,crc_out_xorval,crc_out_val;} d;
#define RDA_DMACFG (&d)
static uint32_t crc32_update_wire(uint32_t crc,uint8_t x){
 crc^=x;for(int j=0;j<8;j++)crc=(crc>>1)^((crc&1)?0xedb88320:0);return crc;
}
static unsigned pending,immediate;
static uint8_t *source;
static int fail_dma;
static int dma_wait(void){if(fail_dma) return 0;for(unsigned i=0;i<pending;i++)d.crc_out_val=crc32_update_wire(d.crc_out_val,source[i]);pending=0;return 1;}
static void rda_crc_start(uint32_t p,uint32_t words){assert(!pending);source=(uint8_t*)(uintptr_t)p;pending=words*4;if(immediate)dma_wait();}
#include "rda_extract.inc"
int main(void){
 assert((uintptr_t)srcbuf<=UINT32_MAX);
 for(int i=0;i<sizeof srcbuf;i++)srcbuf[i]=(i*73u+i/19u)&255;
 for(unsigned chunks=0;chunks<=3;chunks++) {
   unsigned tails[]={0,1,2,3,4,5,6,7,4096,12287};
   for(unsigned i=0;i<sizeof tails/sizeof *tails;i++){
     unsigned len=chunks*CRC_CHUNK_SIZE+tails[i];
     uint32_t ref=~0u,got;
     for(unsigned k=0;k<len;k++) ref=crc32_update_wire(ref,srcbuf[k]);
     for(immediate=0;immediate<2;immediate++){
       d.crc_out_val=~0u;
       assert(crc32_memory((uint32_t)(uintptr_t)srcbuf,len,&got));
       assert(!pending && got==~ref);
     }
   }
 }
 fail_dma=1; immediate=0;
 for(unsigned len=4;len<=49152;len+=12287) {
   uint32_t got=42; pending=0;
   assert(!crc32_memory((uint32_t)(uintptr_t)srcbuf,len,&got) && got==42);
 }
 puts("RDA CRC passed with immediate and delayed DMA");
}

/* Record only command words from a simulated read. No access to flash. */
#include <stdint.h>
#include <stdio.h>
#include <assert.h>
#define FLASH_CTL_TX_BLOCK_SIZE_REG 0
#define FLASH_CTL_TX_CMD_ADDR_REG 1
#define FLASH_CTL_RX_FIFO_DATA_REG 2
#define WRITE_REG32(a,b) do { if((a)==1) words[num++]=(b); } while(0)
#define READ_REG32(a) 0
static uint32_t words[32],num;
static uint8_t cmd_buf[512];
static uint32_t flash_size = 1U << 21;
static int spi_wip_reset(void){return 1;}
static int wait_busy_down(void){return 1;}
#include "rda_otp.inc"
int main(void){
 for(unsigned mode=0;mode<2;mode++){
   num=0; unsigned written=hal_read_otp(512,1,4096,0x1fd000,mode);
   assert(num==32 && written==512);
   printf("RDA OTP mode=%u words=%u first=%08x second=%08x last=%08x\n",mode,num,words[0],words[1],words[31]);
   for(unsigned n=0;n<num;n++)assert(words[n]==(((0x1fd000+n*16)<<8)|(mode?3u:0x48u)));
 }
}

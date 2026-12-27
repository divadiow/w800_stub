/* RAM-based test of the GD32 UART selection and chip erase paths. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define OBK_STUB_MAGIC 0xA5
#define GD32_USART0 0
#define GD32_UART1 1
#define GD32_UART2 2
#define GD32_USART_STAT_ORERR (1u<<3)
#define GD32_USART_STAT_RBNE (1u<<5)
#define GD32_USART_INTC_OREC (1u<<3)
#define GD32_USART_STAT(n) (pending[n]?GD32_USART_STAT_RBNE:0)
#define GD32_USART_INTC(n) icr[n]
#define GD32_USART_RDATA(n) get_byte(n)
static unsigned pending[3], icr[3], stub_uart, consumed;
static uint32_t flash_id, flash_size, pid;
#define GD32_FMC_PID0 pid
static unsigned get_byte(unsigned n){assert(pending[n]);pending[n]--;consumed++;return 0xA5;}
static void uart_init_gd(unsigned index){(void)index;}
static unsigned control,mock_status,started;
#define GD32_FMC_CTL control
static unsigned after_start;
#define GD32_FMC_STAT ((control&GD32_FMC_START)?after_start:mock_status)
#define GD32_FMC_TIMEOUT 10
#define GD32_FMC_BUSY 1
#define GD32_FMC_WPERR (1u<<4)
#define GD32_FMC_MER (1u<<2)
#define GD32_FMC_START (1u<<6)
static void gd32_fmc_unlock(void){}
static void gd32_fmc_clear_operation_flags(void){}
static void gd32_fmc_lock(void){started=!!(control&GD32_FMC_START);}
#include "gd.inc"
int main(void){
 pid='I'<<16; flash_init(); assert(flash_id==0x150000);
 pid='M'<<16; flash_init(); assert(flash_id==0x160000);
 pid=0; flash_init(); assert(flash_id==0 && !flash_erase_chip() && !started);
 flash_size=0x200000;
 for(int receiver=-1;receiver<3;receiver++){
    consumed=0;
    for(int k=0;k<3;k++) pending[k]=(receiver==k);
    uart_init();
    uint8_t byte = 0;
    assert(uart_getc_timeout(&byte,3)==(receiver>=0));
    assert(consumed==(receiver>=0));
    if(receiver<0) continue;
    assert(byte==OBK_STUB_MAGIC && stub_uart==receiver);
    pending[(receiver+1)%3]=1;
    assert(!uart_getc_timeout(&byte,3));
    assert(consumed==1);
 }
 for(int before=0;before<=2;before++) for(int after=0;after<=2;after++){
    control=started=0;
    mock_status=before==2 ? GD32_FMC_WPERR : before;
    after_start=after==2 ? GD32_FMC_WPERR : after;
    assert(flash_erase_chip()==(!before && !after));
    assert(started==!before && !(control&GD32_FMC_MER));
 }
 puts("GD32 UART, geometry and erase status passed");
}

/*
 * PotatoCam experimental native SD host for BK7221U/BK7252.
 * Register map: szymor/rtt_bk7252_sdk, beken378/driver/sdcard/sdio_driver.h.
 * Original implementation with bounded waits, SDHC only, and read-after-write checks.
 * No erase, format or automatic writes.
 */
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "hardware/gpio.h"
#include "hardware/icu.h"
#include "soc/gpio.h"
#include "ff.h"
#include "diskio.h"
#include "sd_host.h"

#define REG(n) (*(volatile uint32_t *)(0x00802D00u+4u*(n)))
enum { CMD=0, ARG=1, CMD_TIMER=2, DATA=3, DATA_TIMER=4, RSP0=5, IRQ=9, MASK=10, TX=11, RX=12, FIFO=13 };
enum { NO_RSP=1u, RSP_END=2u, CMD_TO=4u, RX_END=8u, TX_END=16u, DATA_TO=32u,
       TX_REQ=128u, RX_OVER=256u, TX_EMPTY=512u, CMD_BAD=2048u, DATA_BAD=8192u,
       DATA_BUSY=1u<<23, RX_READY=1u<<18, TX_READY=1u<<19 };
#define R1_ERROR 0xfdffe008u
#define FIFO_RESET ((1u<<16)|(1u<<17))
#define FIFO_STATE_RESET (1u<<20)
#define SPEED_MASK (3u<<21)
#define BLOCK_CFG ((512u<<4)|(1u<<17)|(1u<<2))
static bool opened,ready,writable;
static uint32_t rca,sectors,cid[4],saved_pins[6],saved_mode0,saved_mode1,saved_sd,saved_clk,saved_pwd;
static uint8_t verify_buf[512];
static int error_code;
static unsigned last_cmd;
static uint32_t last_irq;
enum { E_CMD=1,E_RESP=2,E_TIMEOUT=3,E_CRC=4,E_CARD=5,E_RANGE=6,E_VERIFY=7,E_BUSY=8 };
static int fail(int e){ error_code=e;last_irq=REG(IRQ);return -e; }
static bool expired(TickType_t start,unsigned ms){return xTaskGetTickCount()-start>=pdMS_TO_TICKS(ms);}
static bool wait_bits(unsigned reg,uint32_t bits,bool set,unsigned ms){
    TickType_t start=xTaskGetTickCount();unsigned spins=0;
    while(set?!(REG(reg)&bits):(REG(reg)&bits)!=0){
        if(expired(start,ms))return false;
        if((++spins&2047u)==0)vTaskDelay(1);
    }
    return true;
}
static void fifo_reset(unsigned rate){
    REG(FIFO)=FIFO_RESET|FIFO_STATE_RESET|(rate<<21);
    vTaskDelay(1);
    REG(FIFO)=0x0101u|(rate<<21);
}
static int command(unsigned n,uint32_t arg,unsigned flags,uint32_t *response){
    last_cmd=n;
    REG(IRQ)=NO_RSP|RSP_END|CMD_TO|CMD_BAD;
    REG(ARG)=arg;REG(CMD_TIMER)=2000000u;
    REG(CMD)=(n<<4)|(flags<<1)|1u;
    if(!wait_bits(IRQ,NO_RSP|RSP_END|CMD_TO,true,1100))return fail(E_TIMEOUT);
    uint32_t st=REG(IRQ);
    REG(IRQ)=NO_RSP|RSP_END|CMD_TO|CMD_BAD;
    if((st&CMD_TO)||((flags&1u)&&!(st&RSP_END)))return fail(E_RESP);
    if((st&CMD_BAD)&&n!=2&&n!=9&&n!=41)return fail(E_CRC);
    if(response)*response=REG(RSP0);
    return 0;
}
static int short_cmd(unsigned n,uint32_t arg){
    uint32_t r;
    if(command(n,arg,5,&r))return -1;
    if(r&R1_ERROR)return fail(E_CARD);
    return 0;
}
static int card_ready(void){
    if(!wait_bits(IRQ,DATA_BUSY,false,1000))return fail(E_BUSY);
    TickType_t t=xTaskGetTickCount();
    do {
        uint32_t r;
        if(command(13,rca,5,&r))return -1;
        if(r&R1_ERROR)return fail(E_CARD);
        if((r&0x100u)&&((r>>9)&15u)==4u)return 0;
        vTaskDelay(1);
    }while(!expired(t,1500));
    return fail(E_BUSY);
}
void pc_sd_close(void){
    if(!opened)return;
    REG(MASK)=0;REG(DATA)=0;REG(IRQ)=0xffffffffu;
    for(unsigned i=0;i<6;i++)hw_gpio->pin_cfg[14+i].v=saved_pins[i];
    hw_gpio->func_mode_0_15=(hw_gpio->func_mode_0_15&~(15u<<28))|(saved_mode0&(15u<<28));
    hw_gpio->func_mode_16_31=(hw_gpio->func_mode_16_31&~255u)|(saved_mode1&255u);
    hw_gpio->module_select.sd_module=saved_sd;
    hw_icu->peri_clk_mux.sdio=saved_clk;hw_icu->peri_clk_pwd.sdio=saved_pwd;
    opened=ready=writable=false;
}
int pc_sd_open(void){
    pc_sd_close();error_code=0;last_cmd=0;last_irq=0;sectors=0;
    saved_mode0=hw_gpio->func_mode_0_15;saved_mode1=hw_gpio->func_mode_16_31;
    saved_sd=hw_gpio->module_select.sd_module;saved_clk=hw_icu->peri_clk_mux.sdio;saved_pwd=hw_icu->peri_clk_pwd.sdio;
    for(unsigned i=0;i<6;i++){saved_pins[i]=hw_gpio->pin_cfg[14+i].v;gpio_config(14+i,GPIO_SECOND_FUNC_PULLUP);}
    hw_gpio->func_mode_0_15&=~(15u<<28);hw_gpio->func_mode_16_31&=~255u;hw_gpio->module_select.sd_module=1;
    icu_sdio_clk(PERI_CLK_26M_XTAL);hw_icu->peri_clk_pwd.sdio=0;opened=true;
    REG(MASK)=0;REG(DATA)=0;REG(IRQ)=0xffffffffu;fifo_reset(3);
    vTaskDelay(pdMS_TO_TICKS(50)+1);
    uint32_t r=0;
    if(command(0,0,0,0))goto bad;
    vTaskDelay(pdMS_TO_TICKS(10)+1);
    if(command(8,0x1aa,5,&r))goto bad;
    if((r&0xfffu)!=0x1aau){fail(E_CARD);goto bad;}
    {
        TickType_t t=xTaskGetTickCount();
        do{
            if(short_cmd(55,0)||command(41,0x40ff8000u,1,&r))goto bad;
            if(r&0x80000000u)break;
            vTaskDelay(pdMS_TO_TICKS(10)+1);
        }while(!expired(t,2500));
    }
    if((r&0xc0000000u)!=0xc0000000u){fail(E_CARD);goto bad;} // SDHC/SDXC only; FAT32 checked above disk layer
    if(command(2,0,7,0))goto bad;
    for(unsigned i=0;i<4;i++)cid[i]=REG(RSP0+i);
    if(command(3,0,5,&r))goto bad;
    if(!(r>>16)||(r&0xe000u)){fail(E_CARD);goto bad;}
    rca=r&0xffff0000u;
    if(command(9,rca,7,0))goto bad;
    if((REG(RSP0)>>30)!=1u){fail(E_CARD);goto bad;}
    {
        uint32_t csize=((REG(RSP0+1)&0x3fu)<<16)|(REG(RSP0+2)>>16);
        if(csize==0x3fffffu){fail(E_RANGE);goto bad;}
        sectors=(csize+1u)*1024u;
    }
    if(short_cmd(7,rca)||!wait_bits(IRQ,DATA_BUSY,false,1000))goto bad;
    if(short_cmd(55,rca)||short_cmd(6,2))goto bad;
    fifo_reset(2); // SDK 6.5 MHz nominal; low-speed identification precedes this.
    if(card_ready())goto bad;
    ready=true;error_code=0;return 0;
bad:
    if(!error_code)fail(E_TIMEOUT);
    pc_sd_close();return -error_code;
}
uint32_t pc_sd_sectors(void){return sectors;}
void pc_sd_cid(uint32_t out[4]){memcpy(out,cid,sizeof(cid));}
void pc_sd_allow_write(bool enable){writable=ready&&enable;}
int pc_sd_error(void){return error_code;}
unsigned pc_sd_cmd(void){return last_cmd;}
uint32_t pc_sd_irq(void){return last_irq;}
static int read_one(uint32_t lba,uint8_t *dst){
    if(!ready||lba>=sectors)return fail(E_RANGE);
    if(!wait_bits(IRQ,DATA_BUSY,false,1000))return fail(E_BUSY);
    REG(IRQ)=0xffffffffu;
    REG(FIFO)=(REG(FIFO)&SPEED_MASK)|0x3ffffu;
    REG(DATA_TIMER)=10000000u;REG(DATA)=BLOCK_CFG|1u;
    if(short_cmd(17,lba))return -1;
    if(!wait_bits(IRQ,RX_END|DATA_BAD|DATA_TO|RX_OVER,true,1500))return fail(E_TIMEOUT);
    uint32_t st=REG(IRQ);
    if((st&(DATA_BAD|DATA_TO|RX_OVER))||!(st&RX_END))return fail(E_CRC);
    REG(IRQ)=RX_END|DATA_BAD|DATA_TO|RX_OVER;
    for(unsigned i=0;i<512;i+=4){
        if(!wait_bits(FIFO,RX_READY,true,100))return fail(E_TIMEOUT);
        uint32_t v=REG(RX);
        dst[i]=(uint8_t)v;dst[i+1]=(uint8_t)(v>>8);dst[i+2]=(uint8_t)(v>>16);dst[i+3]=(uint8_t)(v>>24);
    }
    REG(DATA)=0;return 0;
}
static int write_one(uint32_t lba,const uint8_t *src){
    if(!ready||!writable||lba>=sectors)return fail(E_RANGE);
    if(card_ready())return -1;
    REG(IRQ)=0xffffffffu;fifo_reset(2);REG(MASK)=0;
    if(short_cmd(25,lba))return -1;
    unsigned i=0;int result=-1;
    while(i<512&&(REG(FIFO)&TX_READY)){
        REG(TX)=((uint32_t)src[i]<<24)|((uint32_t)src[i+1]<<16)|((uint32_t)src[i+2]<<8)|src[i+3];i+=4;
    }
    // The vendor sequence fills the first block before enabling data.
    if(i!=512){fail(E_BUSY);goto stop;}
    REG(MASK)=TX_EMPTY;REG(DATA_TIMER)=10000000u;
    REG(DATA)=BLOCK_CFG|(1u<<3)|(1u<<16);
    if(!wait_bits(IRQ,TX_REQ|DATA_TO|DATA_BAD,true,1500)){fail(E_TIMEOUT);goto stop;}
    if(REG(IRQ)&(DATA_TO|DATA_BAD)){fail(E_CRC);goto stop;}
    if(!wait_bits(FIFO,TX_READY,true,200)){fail(E_TIMEOUT);goto stop;}
    REG(TX)=0; // SDK's final FIFO word to complete the one-block CMD25 transfer.
    if(!wait_bits(IRQ,TX_END|DATA_TO|DATA_BAD,true,1500)){fail(E_TIMEOUT);goto stop;}
    {
        uint32_t st=REG(IRQ);
        if((st&(DATA_TO|DATA_BAD))||!(st&TX_END)||((st>>20)&7u)!=2u){fail(E_CRC);goto stop;}
    }
    result=0;
stop:
    REG(DATA)|=2u;REG(MASK)=0;
    if(short_cmd(12,0))result=-1;
    REG(DATA)=0;REG(IRQ)=0xffffffffu;
    if(card_ready())result=-1;
    if(result)return -1;
    // Every sector is checked before reporting successful write to FatFs.
    if(read_one(lba,verify_buf))return -1;
    if(memcmp(src,verify_buf,512)!=0)return fail(E_VERIFY);
    return 0;
}
DSTATUS disk_initialize(BYTE p){return p||!ready?STA_NOINIT:(writable?0:STA_PROTECT);}
DSTATUS disk_status(BYTE p){return disk_initialize(p);}
DRESULT disk_read(BYTE p,BYTE *buf,LBA_t s,UINT n){
    if(p||!buf||!n)return RES_PARERR;
    if(!ready)return RES_NOTRDY;
    if(s>=sectors||n>sectors-s)return RES_PARERR;
    for(UINT i=0;i<n;i++)if(read_one((uint32_t)s+i,buf+512u*i)){ready=false;return RES_ERROR;}
    return RES_OK;
}
DRESULT disk_write(BYTE p,const BYTE *buf,LBA_t s,UINT n){
    if(p||!buf||!n)return RES_PARERR;
    if(!ready)return RES_NOTRDY;
    if(!writable)return RES_WRPRT;
    if(s>=sectors||n>sectors-s)return RES_PARERR;
    for(UINT i=0;i<n;i++)if(write_one((uint32_t)s+i,buf+512u*i)){ready=false;return RES_ERROR;}
    return RES_OK;
}
DRESULT disk_ioctl(BYTE p,BYTE cmd,void *buf){
    if(p)return RES_PARERR;
    if(!ready)return RES_NOTRDY;
    switch(cmd){
        case CTRL_SYNC: return card_ready()?RES_ERROR:RES_OK;
        case GET_SECTOR_COUNT: if(!buf)return RES_PARERR;*(LBA_t *)buf=sectors;return RES_OK;
        case GET_SECTOR_SIZE: if(!buf)return RES_PARERR;*(WORD *)buf=512;return RES_OK;
        case GET_BLOCK_SIZE: if(!buf)return RES_PARERR;*(DWORD *)buf=1;return RES_OK;
        default:return RES_PARERR;
    }
}

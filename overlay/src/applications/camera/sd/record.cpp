// Experimental recording: one camera owner, SD-only, no automatic overwrite.
// FatFs is the only code that changes the filesystem.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "device/camera.h"
#include "sd_host.h"
#include "ff.h"
#include "record.h"

static constexpr unsigned LIMIT=150, SEGMENT_MS=30000, FRAME_MS=200;
struct Index { uint32_t offset,size; };
static Index idx[LIMIT];
static FATFS fs;
static FIL file;
static uint32_t verified_cid[4];
static bool verified=false;
static unsigned next_file=1;
static volatile bool cancel=false;
static pc_record_status_t status{};
static void publish(const pc_record_status_t &s){taskENTER_CRITICAL();status=s;taskEXIT_CRITICAL();}
void pc_record_status(pc_record_status_t *s){taskENTER_CRITICAL();*s=status;taskEXIT_CRITICAL();}
void pc_record_cancel(){cancel=true;}
void pc_record_prepare(bool record){
    cancel=false;next_file=1;pc_record_status_t s{};s.state=record?PC_REC_STARTING:PC_REC_PROBING;s.verified=verified;publish(s);
}
void pc_record_task_failed(){pc_record_status_t s{};pc_record_status(&s);s.state=PC_REC_ERROR;s.camera_error=-12;publish(s);}
static void sd_info(pc_record_status_t &s){
    s.verified=verified;s.sectors=pc_sd_sectors();s.host_error=pc_sd_error();s.cmd=pc_sd_cmd();s.irq=pc_sd_irq();
}
static bool elapsed(TickType_t t,unsigned ms){return xTaskGetTickCount()-t>=pdMS_TO_TICKS(ms);}
static void put16(uint8_t *p,uint16_t v){p[0]=v;p[1]=v>>8;}
static void put32(uint8_t *p,uint32_t v){for(unsigned i=0;i<4;i++)p[i]=v>>(8*i);}
static void cc(uint8_t *p,const char *s){memcpy(p,s,4);}
static bool write_all(const void *p,UINT n,pc_record_status_t &s){
    UINT actual=0;FRESULT r=f_write(&file,p,n,&actual);
    if(r!=FR_OK||actual!=n){s.fs_error=r==FR_OK?FR_DENIED:r;return false;}return true;
}
static void avi_header(uint8_t h[224],uint32_t n,uint32_t ms,uint32_t end,uint32_t movi,uint32_t biggest){
    memset(h,0,224);if(!ms)ms=1;
    cc(h,"RIFF");put32(h+4,end>8?end-8:0);cc(h+8,"AVI ");
    cc(h+12,"LIST");put32(h+16,192);cc(h+20,"hdrl");cc(h+24,"avih");put32(h+28,56);
    put32(h+32,n?ms*1000u/n:200000u);put32(h+36,n?(movi*1000ull/ms>0xffffffffu?0xffffffffu:(uint32_t)(movi*1000ull/ms)):0);
    put32(h+44,0x10);put32(h+48,n);put32(h+56,1);put32(h+60,biggest);put32(h+64,640);put32(h+68,480);
    cc(h+88,"LIST");put32(h+92,116);cc(h+96,"strl");cc(h+100,"strh");put32(h+104,56);
    cc(h+108,"vids");cc(h+112,"MJPG");put32(h+128,ms);put32(h+132,n?n*1000u:5000u);
    put32(h+140,n);put32(h+144,biggest);put32(h+148,0xffffffffu);put16(h+160,640);put16(h+162,480);
    cc(h+164,"strf");put32(h+168,40);put32(h+172,40);put32(h+176,640);put32(h+180,480);
    put16(h+184,1);put16(h+186,24);cc(h+188,"MJPG");put32(h+192,640*480*3);
    cc(h+212,"LIST");put32(h+216,movi);cc(h+220,"movi");
}
static bool choose_file(char tmp[13],char avi[13],pc_record_status_t &s){
    FILINFO info;
    for(unsigned i=next_file;i<=999999;i++){
        if(cancel)return false;
        snprintf(tmp,13,"PC%06u.TMP",i);snprintf(avi,13,"PC%06u.AVI",i);
        FRESULT a=f_stat(tmp,&info),b=f_stat(avi,&info);
        if((a!=FR_OK&&a!=FR_NO_FILE)||(b!=FR_OK&&b!=FR_NO_FILE)){s.fs_error=a!=FR_OK&&a!=FR_NO_FILE?a:b;return false;}
        if(a==FR_NO_FILE&&b==FR_NO_FILE){
            FRESULT r=f_open(&file,tmp,FA_WRITE|FA_CREATE_NEW);
            if(r!=FR_OK){s.fs_error=r;return false;}next_file=i+1;return true;
        }
        if((i&31u)==0)vTaskDelay(1);
    }
    s.fs_error=FR_DENIED;return false;
}
static bool record_segment(pc_record_status_t &s){
    char tmp[13],avi[13];
    if(!choose_file(tmp,avi,s))return cancel&&s.fs_error==0;
    memcpy(s.file,tmp,sizeof(s.file));publish(s);
    uint8_t h[224];avi_header(h,0,1000,224,4,0);
    bool ok=write_all(h,sizeof(h),s);
    unsigned n=0;uint32_t biggest=0;
    TickType_t start=xTaskGetTickCount(),last=start,last_good=start;
    while(ok&&!cancel&&!elapsed(start,SEGMENT_MS)&&n<LIMIT){
        camera_frame_t f;
        if(camera_stream_get(&f)!=0){
            if(elapsed(last_good,3000)){s.camera_error=-110;ok=false;break;}
            vTaskDelay(1);continue;
        }
        camera_frame_t newer;
        while(camera_stream_get(&newer)==0){camera_stream_release(&f);f=newer;}
        last_good=xTaskGetTickCount();
        if(n&&!elapsed(last,FRAME_MS)){camera_stream_release(&f);vTaskDelay(1);continue;}
        last=xTaskGetTickCount();
        uint32_t pos=(uint32_t)f_tell(&file);
        uint8_t ch[8];cc(ch,"00dc");put32(ch+4,f.size);
        uint8_t pad=0;
        ok=write_all(ch,8,s)&&write_all(f.data,(UINT)f.size,s)&&(!(f.size&1u)||write_all(&pad,1,s));
        if(ok){idx[n++]={pos-220u,(uint32_t)f.size};if(f.size>biggest)biggest=f.size;s.frames++;s.bytes+=(uint32_t)f.size;}
        camera_stream_release(&f);
        if((n%10u)==0){sd_info(s);publish(s);}
        vTaskDelay(1);
    }
    uint32_t ms=pdTICKS_TO_MS(xTaskGetTickCount()-start);
    if(ok&&n){
        uint32_t movi=(uint32_t)f_tell(&file)-220u;
        uint8_t b[16];cc(b,"idx1");put32(b+4,n*16u);
        ok=write_all(b,8,s);
        for(unsigned i=0;ok&&i<n;i++){cc(b,"00dc");put32(b+4,0x10);put32(b+8,idx[i].offset);put32(b+12,idx[i].size);ok=write_all(b,16,s);}
        uint32_t end=(uint32_t)f_tell(&file);
        if(ok){
            avi_header(h,n,ms,end,movi,biggest);
            FRESULT r=f_lseek(&file,0);if(r!=FR_OK){s.fs_error=r;ok=false;}else ok=write_all(h,sizeof(h),s);
        }
        if(ok){FRESULT r=f_sync(&file);if(r!=FR_OK){s.fs_error=r;ok=false;}}
    }else if(!cancel&&!n){s.camera_error=-110;ok=false;}
    FRESULT r=f_close(&file);
    if(r!=FR_OK){s.fs_error=r;ok=false;}
    if(ok&&n){
        r=f_rename(tmp,avi);
        if(r!=FR_OK){s.fs_error=r;ok=false;}else{memcpy(s.file,avi,sizeof(s.file));s.files++;}
    }
    sd_info(s);publish(s);
    return ok;
}
void pc_record_run(bool record,const camera_config_t *cfg,const camera_stream_config_t *stream,bool rotate180){
    pc_record_status_t s{};pc_record_status(&s);
    bool camera=false,ok=false;
    uint32_t cid[4];
    if(!record)verified=false;
    if(pc_sd_open()!=0)goto finish;
    sd_info(s);pc_sd_cid(cid);
    // Probe never enables write. Recording requires the same card that passed probe.
    if(record&&(!verified||memcmp(cid,verified_cid,sizeof(cid)))){verified=false;s.fs_error=FR_NOT_READY;goto finish;}
    {
        FRESULT r=f_mount(&fs,"",1);
        if(r!=FR_OK){s.fs_error=r;goto finish;}
    }
    if(fs.fs_type!=FS_FAT32){s.fs_error=FR_NO_FILESYSTEM;goto finish;}
    if(!record){
        DIR dir;
        FRESULT r=f_opendir(&dir,"/");
        if(r==FR_OK){FILINFO fi;r=f_readdir(&dir,&fi);f_closedir(&dir);}
        if(r!=FR_OK){s.fs_error=r;goto finish;}
        memcpy(verified_cid,cid,sizeof(cid));verified=true;ok=true;goto finish;
    }
    if(cancel){ok=true;goto finish;}
    pc_sd_allow_write(true);
    {
        int rc=camera_start(cfg);
        if(rc==0){camera=true;rc=camera_sensor_write(0x0c,rotate180?0xD6:0x16);}
        if(rc==0)rc=camera_stream_start(stream);
        if(rc){s.camera_error=rc;goto finish;}
    }
    s.state=PC_REC_RECORDING;sd_info(s);publish(s);printf("[sd] recording start\r\n");
    ok=true;
    while(!cancel&&ok)ok=record_segment(s);
finish:
    if(camera)camera_stop();
    // Unregister even after a failed mount: FatFs can retain the object.
    f_mount(nullptr,"",0);
    sd_info(s);pc_sd_allow_write(false);pc_sd_close();
    if(!ok&&record)verified=false;
    s.verified=verified;s.state=ok?(record?PC_REC_STOPPED:PC_REC_READY):PC_REC_ERROR;
    publish(s);
    printf("[sd] state=%u files=%lu frames=%lu fs=%d host=%d cmd=%u irq=%08lx camera=%d\r\n",
        (unsigned)s.state,(unsigned long)s.files,(unsigned long)s.frames,s.fs_error,s.host_error,s.cmd,(unsigned long)s.irq,s.camera_error);
}

#include "app/camera_web.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "FreeRTOS.h"
#include "task.h"

#include "platform/http_server.h"
#include "platform/http_server_defaults.h"

#include "board.h"
#include "device/camera.h"
#include "record.h"
#include "platform/stdio.h"
#include "hardware/sctrl.h"
#include "soc/gpio.h"
#include "soc/uart.h"
#include "soc/icu.h"
#include "soc/sctrl.h"
#include "soc/saradc.h"
extern "C" uint32_t pc_dpll_unlocks(void);

#include "app/config.h"
#include "app/config_json.h"
#include "app/main_task.h"
#include "app/version.h"
#include "hardware/wdt.h"
#include "wifi/scan.h"
#include "wifi/sta.h"

#define HTTP_PORT    80
#define HTTP_WORKERS 2
#define POLL_MS      5
// Without frames nothing is sent, so a closed connection would go unnoticed and hold the stream.
#define FRAME_IDLE_MS 3000

#define FRAME_MIN_BYTES (24 * 1024)
#define FRAME_MAX_BYTES 47104
#define SLOT_BYTES      (48 * 1024)
#define SLOT_COUNT      2

#define BOUNDARY "frame"

// The built frontend, gzipped, generated from frontend/dist/index.html.gz.
extern "C" const unsigned char page_app[];
extern "C" const unsigned      page_app_size;

static void serve_app(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    http_response_set_content_type(response, "text/html");
    http_response_set_content_encoding(response, "gzip");
    http_respond_binary(response, page_app, page_app_size);
}

#ifdef CAMERA_I2C
struct Tuning { unsigned quality, adaptive, low_latency, rotate180; };
struct Metrics { uint32_t sent, bytes, elapsed, length, marker, buffer, stale, recoveries, send_ms, target, active, nodelay; };
static Tuning g_tune{2,1,1,0};
static Metrics g_metrics{};
struct Camera { alignas(4) uint8_t frame_buf[64]; alignas(8) uint8_t slots[3*32*1024]; bool streaming; };
static Camera g_camera{};
static unsigned g_power_mode=PC_POWER_READY;
static uint32_t g_sleep_seconds=0;
static TickType_t g_sleep_start=0;
static bool g_sleep_armed=false;
static bool sd_job=false,sd_recording=false;
bool camera_sd_busy(){taskENTER_CRITICAL();bool busy=sd_job;taskEXIT_CRITICAL();return busy;}

// All ownership and power transitions share the camera lock (FreeRTOS critical section).
// The stream / recorder alone releases its DMA, sensor and file handles.
bool camera_power_request(unsigned mode,uint32_t seconds){
    if(mode>PC_POWER_SHUTDOWN || (mode==PC_POWER_SLEEP&&(seconds==0||seconds>86400)))return false;
    taskENTER_CRITICAL();
    if(mode==PC_POWER_READY&&g_power_mode!=PC_POWER_READY&&g_camera.streaming){
        taskEXIT_CRITICAL();return false;
    }
    g_power_mode=mode;g_sleep_seconds=mode==PC_POWER_SLEEP?seconds:0;
    g_sleep_armed=false;
    if(mode!=PC_POWER_READY&&sd_job&&sd_recording)pc_record_cancel();
    taskEXIT_CRITICAL();
    return true;
}
CameraPowerState camera_power_status(){
    CameraPowerState p{};
    taskENTER_CRITICAL();
    p.mode=g_power_mode;p.draining=(g_power_mode!=PC_POWER_READY&&g_camera.streaming)?1u:0u;
    if(g_power_mode==PC_POWER_SLEEP){
        uint32_t spent=g_sleep_armed?static_cast<uint32_t>((xTaskGetTickCount()-g_sleep_start)/configTICK_RATE_HZ):0u;
        p.seconds_left=spent>=g_sleep_seconds?0u:g_sleep_seconds-spent;
    }
    taskEXIT_CRITICAL();
    return p;
}
void camera_power_poll(){
    taskENTER_CRITICAL();
    if(g_power_mode==PC_POWER_SLEEP&&!g_camera.streaming){
        if(!g_sleep_armed){g_sleep_start=xTaskGetTickCount();g_sleep_armed=true;}
        if(static_cast<uint32_t>((xTaskGetTickCount()-g_sleep_start)/configTICK_RATE_HZ)>=g_sleep_seconds){
            g_power_mode=PC_POWER_READY;g_sleep_armed=false;g_sleep_seconds=0;
        }
    }
    taskEXIT_CRITICAL();
}
static bool power_paused(){
    taskENTER_CRITICAL();bool paused=g_power_mode!=PC_POWER_READY;taskEXIT_CRITICAL();return paused;
}
static constexpr uint32_t lower[]={8*1024,12*1024,16*1024};
static constexpr uint32_t upper[]={16*1024,24*1024,30*1024};
static void publish(const Metrics &m) { taskENTER_CRITICAL(); g_metrics=m; taskEXIT_CRITICAL(); }
static bool start_video(Camera *c, const Tuning &t, unsigned q) {
    const camera_config_t config={.sensor="ov7691",.frame_buf=c->frame_buf,.frame_buf_size=sizeof(c->frame_buf),.frame_min_bytes=lower[q],.frame_max_bytes=upper[q]};
    int rc=camera_start(&config);
    if(rc==0)rc=camera_sensor_write(0x0c,t.rotate180?0xD6:0x16);
    if(rc==0){const camera_stream_config_t stream={.slots=c->slots,.slot_size=32*1024,.slot_count=3,.on_frame=nullptr};rc=camera_stream_start(&stream);}
    if(rc!=0){printf("[http] start failed: %s\r\n",camera_strerror(rc));camera_stop();return false;}
    return true;
}
static void add_diag(Metrics &m,const camera_diag_t &d){m.length+=d.length;m.marker+=d.marker;m.buffer+=d.buffer;}
static void serve_stream(__unused const http_request_t *req,http_response_t *response,void *user){
    auto *c=static_cast<Camera *>(user);Tuning t;
    taskENTER_CRITICAL();bool paused=g_power_mode!=PC_POWER_READY;bool busy=c->streaming;
    if (!busy && !paused) {
        c->streaming = true;
    }
    t = g_tune;
    taskEXIT_CRITICAL();
    if(paused||busy){http_response_set_status(response,503);http_respond_string(response,paused?"camera paused; use wake":"stream busy");return;}
    Metrics m{};unsigned q=t.quality;m.target=upper[q];
    if(start_video(c,t,q)){
        m.active=1;if(t.low_latency)m.nodelay=http_response_low_latency(response)?1u:0u;
        http_response_set_content_type(response,"multipart/x-mixed-replace; boundary=frame");
        http_response_omit_content_length(response);
        TickType_t begin=xTaskGetTickCount(),last=begin,sample=begin,last_publish=begin,last_log=begin;
        uint32_t previous_buf=0,previous_sent=0,previous_send_ms=0,good_windows=0;
        bool retried=false,running=true;Metrics total{};const char *reason="unknown";
        for(;;){
            if(power_paused()){reason="power mode requested";break;}
            TickType_t now=xTaskGetTickCount();camera_diag_t d{};camera_stream_diag(&d);
            m.length=total.length+d.length;m.marker=total.marker+d.marker;m.buffer=total.buffer+d.buffer;m.elapsed=pdTICKS_TO_MS(now-begin);
            if(now-last_publish>=pdMS_TO_TICKS(500)){publish(m);last_publish=now;}
            if(now-last_log>=pdMS_TO_TICKS(60000)){
                printf("[T4] live ms=%lu frames=%lu dma=%lu buf=%lu jpg=%lu resets=%lu\r\n",
                    (unsigned long)m.elapsed,(unsigned long)m.sent,(unsigned long)m.length,(unsigned long)m.buffer,(unsigned long)m.marker,(unsigned long)m.recoveries);
                last_log=now;
            }
            if(t.adaptive && now-sample>=pdMS_TO_TICKS(2000)){
                uint32_t drops=m.buffer-previous_buf,sent=m.sent-previous_sent,duration=m.send_ms-previous_send_ms;
                if(drops>sent || (sent && duration/sent>100)){if(q>0)--q;good_windows=0;}
                else if(sent && drops==0 && duration/sent<60){if(++good_windows>=3){if(q<t.quality)++q;good_windows=0;}}
                else good_windows=0;
                camera_stream_target(lower[q],upper[q]);m.target=upper[q];
                previous_buf=m.buffer;previous_sent=m.sent;previous_send_ms=m.send_ms;sample=now;
            }
            camera_frame_t f;
            if(camera_stream_get(&f)!=0){
                if(now-last>=pdMS_TO_TICKS(FRAME_IDLE_MS)){
                    if(retried){reason="no frames after recovery";break;}
                    retried=true;++m.recoveries;camera_stream_stop();camera_stream_diag(&d);add_diag(total,d);camera_stop();running=false;
                    printf("[http] no frames; reset\r\n");
                    if(power_paused()){reason="power mode requested";break;}
                    if(!start_video(c,t,q)){reason="recovery failed";break;}
                    running=true;last=xTaskGetTickCount();
                }else vTaskDelay(1);
                continue;
            }
            camera_frame_t newer;while(camera_stream_get(&newer)==0){camera_stream_release(&f);f=newer;++m.stale;}
            last=xTaskGetTickCount();char part[96];
            int n=snprintf(part,sizeof(part),"--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %u\r\n\r\n",static_cast<unsigned>(f.size));
            TickType_t send_start=xTaskGetTickCount();http_response_set_more(response,true);
            bool ok=n>0 && n<static_cast<int>(sizeof(part)) && http_respond_binary(response,part,n) && http_respond_binary(response,f.data,f.size);
            http_response_set_more(response,false);ok=ok && http_respond_string(response,"\r\n");
            m.send_ms+=pdTICKS_TO_MS(xTaskGetTickCount()-send_start);
            if(ok){++m.sent;m.bytes+=f.size;retried=false;}camera_stream_release(&f);if(!ok){reason="HTTP send failed or client closed";break;}
        }
        if(running){camera_stream_stop();camera_diag_t d{};camera_stream_diag(&d);add_diag(total,d);camera_stop();}
        m.length=total.length;m.marker=total.marker;m.buffer=total.buffer;m.elapsed=pdTICKS_TO_MS(xTaskGetTickCount()-begin);m.active=0;
        printf("[T4] close: %s; sent=%lu dma=%lu buf=%lu jpg=%lu stale=%lu resets=%lu\r\n",reason,(unsigned long)m.sent,(unsigned long)m.length,(unsigned long)m.buffer,(unsigned long)m.marker,(unsigned long)m.stale,(unsigned long)m.recoveries);
    }else{http_response_set_status(response,503);http_respond_string(response,"camera start failed");}
    publish(m);taskENTER_CRITICAL();c->streaming=false;taskEXIT_CRITICAL();
}
static void serve_camera_stats(__unused const http_request_t *req,http_response_t *r,__unused void *user){
    Metrics m;Tuning t;taskENTER_CRITICAL();m=g_metrics;t=g_tune;taskEXIT_CRITICAL();
    char b[512];
    int n=snprintf(b,sizeof(b),"{\"sent\":%lu,\"bytes\":%lu,\"ms\":%lu,\"dma\":%lu,\"jpg\":%lu,\"buf\":%lu,\"stale\":%lu,\"resets\":%lu,\"send_ms\":%lu,\"target\":%lu,\"active\":%lu,\"nodelay\":%lu,\"quality\":%u,\"adaptive\":%u,\"low_latency\":%u,\"rotate180\":%u}",(unsigned long)m.sent,(unsigned long)m.bytes,(unsigned long)m.elapsed,(unsigned long)m.length,(unsigned long)m.marker,(unsigned long)m.buffer,(unsigned long)m.stale,(unsigned long)m.recoveries,(unsigned long)m.send_ms,(unsigned long)m.target,(unsigned long)m.active,(unsigned long)m.nodelay,t.quality,t.adaptive,t.low_latency,t.rotate180);
    if(n<=0 || n>=static_cast<int>(sizeof(b))){http_response_set_status(r,500);http_respond_string(r,"stats overflow");return;}
    http_response_set_content_type(r,"application/json");http_respond_binary(r,b,n);
}
static void serve_camera_tune(const http_request_t *req,http_response_t *r,__unused void *user){
    char b[7];
    if(req->content_length!=sizeof(b) || http_request_read_body(req,b,sizeof(b))!=static_cast<int>(sizeof(b)) ||
        b[0]<'0'||b[0]>'2'||b[1]!=' '||b[2]<'0'||b[2]>'1'||b[3]!=' '||b[4]<'0'||b[4]>'1'||b[5]!=' '||b[6]<'0'||b[6]>'1'){
        http_response_set_status(r,400);http_respond_string(r,"bad tuning");return;
    }
    Tuning t{unsigned(b[0]-'0'),unsigned(b[2]-'0'),unsigned(b[4]-'0'),unsigned(b[6]-'0')};
    taskENTER_CRITICAL();g_tune=t;taskEXIT_CRITICAL();http_response_set_content_type(r,"text/plain");http_respond_string(r,"applied to next stream; RAM only");
}

static Tuning sd_tune{};
static void sd_worker(void *arg){
    auto *c=static_cast<Camera *>(arg);
    const unsigned q=sd_tune.quality>1?1:sd_tune.quality;
    const camera_config_t cfg={.sensor="ov7691",.frame_buf=c->frame_buf,.frame_buf_size=sizeof(c->frame_buf),
                               .frame_min_bytes=lower[q],.frame_max_bytes=upper[q]};
    const camera_stream_config_t stream={.slots=c->slots,.slot_size=32*1024,.slot_count=3,.on_frame=nullptr};
    pc_record_run(sd_recording,&cfg,&stream,sd_tune.rotate180!=0);
    taskENTER_CRITICAL();sd_job=false;c->streaming=false;taskEXIT_CRITICAL();
    vTaskDelete(nullptr);
}
static void serve_sd_status(__unused const http_request_t *req,http_response_t *r,__unused void *user){
    pc_record_status_t s;pc_record_status(&s);
    char b[384];
    int n=snprintf(b,sizeof(b),"{\"state\":%u,\"verified\":%u,\"sectors\":%lu,\"files\":%lu,\"frames\":%lu,\"bytes\":%lu,\"file\":\"%s\",\"fs_error\":%d,\"host_error\":%d,\"cmd\":%u,\"irq\":%lu,\"camera_error\":%d}",
        s.state,s.verified,(unsigned long)s.sectors,(unsigned long)s.files,(unsigned long)s.frames,(unsigned long)s.bytes,s.file,
        s.fs_error,s.host_error,s.cmd,(unsigned long)s.irq,s.camera_error);
    if(n<=0||n>=static_cast<int>(sizeof(b))){http_response_set_status(r,500);http_respond_string(r,"stats overflow");return;}
    http_response_set_content_type(r,"application/json");http_respond_binary(r,b,n);
}
static void sd_command(http_response_t *r,Camera *c,bool recording){
    pc_record_status_t s;pc_record_status(&s);
    if(recording&&!s.verified){http_response_set_status(r,400);http_respond_string(r,"read-only SD probe required first");return;}
    taskENTER_CRITICAL();
    bool busy=c->streaming,paused=g_power_mode!=PC_POWER_READY;
    if(!busy&&!paused){c->streaming=true;sd_job=true;sd_recording=recording;sd_tune=g_tune;pc_record_prepare(recording);}
    taskEXIT_CRITICAL();
    if(busy||paused){http_response_set_status(r,503);http_respond_string(r,paused?"camera paused; use wake":"stop HTTP/VLC stream first");return;}
    if(xTaskCreate(sd_worker,"sd_record",1024,c,tskIDLE_PRIORITY+2,nullptr)!=pdPASS){
        taskENTER_CRITICAL();sd_job=false;c->streaming=false;taskEXIT_CRITICAL();
        pc_record_task_failed();
        http_response_set_status(r,500);http_respond_string(r,"SD worker allocation failed");return;
    }
    http_respond_string(r,recording?"recording requested":"read-only probe requested");
}
static void serve_sd_probe(__unused const http_request_t *req,http_response_t *r,void *user){sd_command(r,static_cast<Camera *>(user),false);}
static void serve_sd_start(__unused const http_request_t *req,http_response_t *r,void *user){sd_command(r,static_cast<Camera *>(user),true);}
static void serve_sd_stop(__unused const http_request_t *req,http_response_t *r,__unused void *user){
    taskENTER_CRITICAL();if(sd_job&&sd_recording)pc_record_cancel();taskEXIT_CRITICAL();
    http_respond_string(r,"stop requested; wait for final file");
}


extern uint32_t pc_boot_charge,pc_boot_retention,pc_boot_clock,pc_boot_wdt;
extern volatile uint32_t pc_boot_stage,pc_watchdog_stale;
extern volatile TickType_t pc_main_heartbeat;
static void serve_health(__unused const http_request_t *req,http_response_t *r,__unused void *user){
    char b[640];
    int n=snprintf(b,sizeof(b),"{\"uptime_ticks\":%lu,\"cpu_hz\":%lu,\"heap\":%lu,\"uart_fail\":%lu,\"uart_drop\":%lu,\"uart_resets\":%lu,\"uart_cfg\":%lu,\"uart_fifo\":%lu,\"dpll_unlocks\":%lu,\"dpll_irq_enabled\":%u,\"boot_stage\":%lu,\"boot_charge\":%lu,\"boot_retention\":%lu,\"boot_clock\":%lu,\"boot_wdt\":%lu,\"main_age_ms\":%lu,\"watchdog_stale\":%lu}",
        (unsigned long)xTaskGetTickCount(),(unsigned long)sctrl_get_cpu_freq_hz(),(unsigned long)xPortGetFreeHeapSize(),
        (unsigned long)pc_uart_failures(),(unsigned long)pc_uart_dropped(),(unsigned long)pc_uart_resets(),
        (unsigned long)hw_uart2->config.v,(unsigned long)hw_uart2->fifo_status.v,
        (unsigned long)pc_dpll_unlocks(),(unsigned)hw_gpio->extra_int_cfg.dpll_unlock_int_en,
        (unsigned long)pc_boot_stage,(unsigned long)pc_boot_charge,(unsigned long)pc_boot_retention,
        (unsigned long)pc_boot_clock,(unsigned long)pc_boot_wdt,
        (unsigned long)pdTICKS_TO_MS(xTaskGetTickCount()-pc_main_heartbeat),(unsigned long)pc_watchdog_stale);
    if(n<=0||n>=static_cast<int>(sizeof(b))){http_response_set_status(r,500);http_respond_string(r,"health overflow");return;}
    http_response_set_content_type(r,"application/json");http_respond_binary(r,b,n);
}
static void serve_log(__unused const http_request_t *req,http_response_t *r,__unused void *user){
    char *b=static_cast<char *>(pvPortMalloc(2048));
    if(!b){http_response_set_status(r,503);http_respond_string(r,"no memory");return;}
    size_t n=pc_log_snapshot(b,2048);
    http_response_set_content_type(r,"text/plain");http_respond_binary(r,b,n);vPortFree(b);
}
static void serve_uart_reset(__unused const http_request_t *req,http_response_t *r,__unused void *user){
    pc_uart_recover();http_respond_string(r,"UART2 reinitialized at 115200");
}
// Experimental temperature read, explicitly requested, only if ADC clock is gated.
// No ADC interrupt or calibration changes, no periodic probing of the RF driver.
static void serve_temp(__unused const http_request_t *req,http_response_t *r,__unused void *user){
    uint32_t sum=0,count=0;
    taskENTER_CRITICAL();
    if(!hw_icu->peri_clk_pwd.saradc){
        taskEXIT_CRITICAL();http_response_set_status(r,409);http_respond_string(r,"SARADC already powered; probe refused");return;
    }
    unsigned old_clk=hw_icu->peri_clk_mux.saradc;
    uint32_t old_blocks=hw_sctrl->block_enable.v;
    hw_sctrl->block_enable.v=(old_blocks&0xfffffu)|(0xa5cu<<20)|(1u<<12)|(1u<<13);
    hw_icu->peri_clk_mux.saradc=1;hw_icu->peri_clk_pwd.saradc=0;
    uint32_t old_cfg=hw_saradc->config.v&0x1fffffffu;
    uint32_t old_sat=hw_saradc->saturation_cfg.v&7u;
    hw_saradc->config.v=0x100u;
    for(unsigned j=0;j<64&&!hw_saradc->config.fifo_empty;j++)(void)hw_saradc->data;
    hw_saradc->saturation_cfg.v=7;
    hw_saradc->config.v=3u|4u|(8u<<3)|0x100u|(0x10u<<9)|(0x20u<<16);
    taskEXIT_CRITICAL();
    TickType_t start=xTaskGetTickCount();
    while(count<5 && xTaskGetTickCount()-start<pdMS_TO_TICKS(50)+1){
        if(!hw_saradc->config.fifo_empty){
            uint32_t v=hw_saradc->dat_after_sta&0xffffu;
            (void)hw_saradc->data;sum+=v;count++;
        }else vTaskDelay(1);
    }
    taskENTER_CRITICAL();
    hw_saradc->config.v=0x100u;
    for(unsigned j=0;j<64&&!hw_saradc->config.fifo_empty;j++)(void)hw_saradc->data;
    hw_saradc->saturation_cfg.v=old_sat;hw_saradc->config.v=old_cfg|0x100u;
    hw_icu->peri_clk_pwd.saradc=1;hw_icu->peri_clk_mux.saradc=old_clk;
    hw_sctrl->block_enable.v=(hw_sctrl->block_enable.v&0xfcfffu)|(old_blocks&0x3000u)|(0xa5cu<<20);
    taskEXIT_CRITICAL();
    if(count!=5){http_response_set_status(r,503);http_respond_string(r,"temperature ADC timeout");return;}
    char b[96];int n=snprintf(b,sizeof(b),"{\"raw\":%lu,\"samples\":%lu,\"calibrated\":false}",(unsigned long)(sum/count),(unsigned long)count);
    http_response_set_content_type(r,"application/json");http_respond_binary(r,b,n);
}


static void serve_power_status(__unused const http_request_t *req,http_response_t *r,__unused void *user){
    CameraPowerState p=camera_power_status();
    char b[128];
    int n=snprintf(b,sizeof(b),"{\"mode\":%u,\"draining\":%u,\"seconds_left\":%u}",p.mode,p.draining,p.seconds_left);
    http_response_set_content_type(r,"application/json");http_respond_binary(r,b,n);
}
static void respond_power(http_response_t *r,unsigned mode,uint32_t seconds){
    if(!camera_power_request(mode,seconds)){
        http_response_set_status(r,409);http_respond_string(r,"camera still stopping or invalid mode");return;
    }
    http_respond_string(r,mode==PC_POWER_READY?"camera ready; reconnect stream":"pause requested; check power status");
}
static void serve_standby(__unused const http_request_t *req,http_response_t *r,__unused void *user){respond_power(r,PC_POWER_STANDBY,0);}
static void serve_wake(__unused const http_request_t *req,http_response_t *r,__unused void *user){respond_power(r,PC_POWER_READY,0);}
static void serve_shutdown(__unused const http_request_t *req,http_response_t *r,__unused void *user){respond_power(r,PC_POWER_SHUTDOWN,0);}
static void serve_sleep(const http_request_t *req,http_response_t *r,__unused void *user){
    char b[6]={};
    if(req->content_length==0||req->content_length>5||http_request_read_body(req,b,req->content_length)!=static_cast<int>(req->content_length)){
        http_response_set_status(r,400);http_respond_string(r,"seconds 1..86400 required");return;
    }
    uint32_t sec=0;
    for(unsigned i=0;i<req->content_length;i++){
        if(b[i]<'0'||b[i]>'9'){http_response_set_status(r,400);http_respond_string(r,"seconds 1..86400 required");return;}
        sec=sec*10u+static_cast<unsigned>(b[i]-'0');
    }
    if(sec==0||sec>86400){http_response_set_status(r,400);http_respond_string(r,"seconds 1..86400 required");return;}
    respond_power(r,PC_POWER_SLEEP,sec);
}

#endif // CAMERA_I2C

// The config as JSON, with room for every field written at its longest.
#define CONFIG_JSON_MAX 1024

static void respond_error(http_response_t *response, int status, const char *message) {
    http_response_set_status(response, status);
    http_response_set_content_type(response, "text/plain");
    http_respond_string(response, message);
}

static void respond_config(http_response_t *response, char *buf) {
    Config snapshot;
    taskENTER_CRITICAL();
    snapshot = g_config;
    taskEXIT_CRITICAL();

    const size_t length = config_to_json(snapshot, buf, CONFIG_JSON_MAX);
    if (length == 0) {
        respond_error(response, 500, "config does not fit");
        return;
    }

    http_response_set_content_type(response, "application/json");
    http_respond_binary(response, buf, static_cast<uint32_t>(length));
}

static void serve_settings_get(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    char *buf = static_cast<char *>(pvPortMalloc(CONFIG_JSON_MAX));
    if (!buf) {
        respond_error(response, 500, "out of memory");
        return;
    }

    respond_config(response, buf);
    vPortFree(buf);
}

// Replaces g_config with the body, stores it, and tells the main task.
static void serve_settings_post(const http_request_t *request, http_response_t *response, __unused void *user) {
    const uint32_t length = request->content_length;
    if (length == 0) {
        respond_error(response, 400, "empty body");
        return;
    }
    if (length >= CONFIG_JSON_MAX) {
        respond_error(response, 413, "body too large");
        return;
    }

    char *buf = static_cast<char *>(pvPortMalloc(CONFIG_JSON_MAX));
    if (!buf) {
        respond_error(response, 500, "out of memory");
        return;
    }

    Config next;
    taskENTER_CRITICAL();
    next = g_config;
    taskEXIT_CRITICAL();

    if (http_request_read_body(request, buf, length) != static_cast<int>(length) ||
        !config_from_json(buf, length, next)) {
        respond_error(response, 400, "invalid config");
        vPortFree(buf);
        return;
    }

    taskENTER_CRITICAL();
    g_config = next;
    taskEXIT_CRITICAL();

    main_task_config_changed();

    const int error = config_save();
    if (error) {
        printf("[http] config not stored: %d\r\n", error);
        respond_error(response, 500, "config applied but not stored");
    } else {
        respond_config(response, buf);
    }
    vPortFree(buf);
}

struct IpText {
    char text[16];
};

// An address in host byte order as dotted decimal.
static IpText format_ip(const uint32_t address) {
    IpText out;
    snprintf(out.text, sizeof(out.text), "%u.%u.%u.%u", static_cast<unsigned>(address >> 24),
             static_cast<unsigned>((address >> 16) & 0xff), static_cast<unsigned>((address >> 8) & 0xff),
             static_cast<unsigned>(address & 0xff));
    return out;
}

// The station address as a JSON object, or "null" while it has none.
#define NETWORK_JSON_MAX 96

static void format_network(char *out, const size_t size) {
    uint32_t ip, mask, gw;
    if (wifi_sta_get_address(&ip, &mask, &gw)) {
        snprintf(out, size, "{\"ip\": \"%s\", \"mask\": \"%s\", \"gw\": \"%s\"}", format_ip(ip).text,
                 format_ip(mask).text, format_ip(gw).text);
    } else {
        snprintf(out, size, "null");
    }
}

static void serve_system_info(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    char network[NETWORK_JSON_MAX];
    format_network(network, sizeof(network));

    char buf[200];
    snprintf(buf, sizeof(buf), "{\"version\": \"%s\",\"board\": \"%s\",\"network\": %s}", get_version(),
             get_board_name(), network);

    http_response_set_content_type(response, "application/json");
    http_respond_string(response, buf);
}

static void set_config(const Config &config) {
    taskENTER_CRITICAL();
    g_config = config;
    taskEXIT_CRITICAL();
}

// How long a new network gets to hand out an address.
#define SETUP_CONNECT_SECONDS 30

// Joins the network named in the body ({"sta_ssid", "sta_password"}) while the access point stays up.
// On success it stores the station config, answers with the new address, and only then takes the
// access point down. On failure the old config comes back and nothing is stored.
static void serve_setup(const http_request_t *request, http_response_t *response, __unused void *user) {
    const uint32_t length = request->content_length;
    if (length == 0) {
        respond_error(response, 400, "empty body");
        return;
    }
    if (length >= CONFIG_JSON_MAX) {
        respond_error(response, 413, "body too large");
        return;
    }

    char *buf = static_cast<char *>(pvPortMalloc(CONFIG_JSON_MAX));
    if (!buf) {
        respond_error(response, 500, "out of memory");
        return;
    }

    Config backup;
    taskENTER_CRITICAL();
    backup = g_config;
    taskEXIT_CRITICAL();

    Config     trial = backup;
    const bool ok    = http_request_read_body(request, buf, length) == static_cast<int>(length) &&
                    config_from_json(buf, length, trial) && trial.sta_ssid[0] != '\0';
    vPortFree(buf);
    if (!ok) {
        respond_error(response, 400, "invalid ssid or password");
        return;
    }
    trial.sta_enabled = true;

    if (backup.sta_enabled) {
        // A station that is already up on another network has to be taken down first.
        Config off      = backup;
        off.sta_enabled = false;
        set_config(off);
        main_task_config_changed();
        vTaskDelay(pdMS_TO_TICKS(1000));
        wifi_sta_stop();
    }

    set_config(trial);
    main_task_config_changed();

    for (int i = 0; i < SETUP_CONNECT_SECONDS; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (!wifi_sta_get_address(nullptr, nullptr, nullptr)) continue;

        trial.ap_enabled = false;
        set_config(trial);
        const int error = config_save();
        if (error) {
            printf("[http] setup not stored: %d\r\n", error);
            trial.ap_enabled = true;
            set_config(trial);
            respond_error(response, 500, "connected but not stored");
            return;
        }

        char network[NETWORK_JSON_MAX];
        format_network(network, sizeof(network));
        char body[NETWORK_JSON_MAX + 40];
        snprintf(body, sizeof(body), "{\"success\": true, \"network\": %s}", network);

        http_response_set_content_type(response, "application/json");
        http_respond_string(response, body);

        // Gives the answer time to reach the client before the access point goes down.
        vTaskDelay(pdMS_TO_TICKS(2000));
        main_task_config_changed();
        return;
    }

    wifi_sta_stop();
    vTaskDelay(pdMS_TO_TICKS(1000));
    set_config(backup);
    main_task_config_changed();
    vTaskDelay(pdMS_TO_TICKS(1000));

    respond_error(response, 504, "could not connect");
}

// The scan JSON with room for 24 networks at their longest.
#define SCAN_JSON_MAX 4096

// Sweeps every channel and answers with the networks found. Blocks this worker for the whole sweep.
static void serve_scan(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    char *buf = static_cast<char *>(pvPortMalloc(SCAN_JSON_MAX));
    if (!buf) {
        respond_error(response, 500, "out of memory");
        return;
    }

    Shared<Promise<ScanResult>> promise = wifi_scan(nullptr);
    if (promise.empty()) {
        respond_error(response, 503, "scan not started");
        vPortFree(buf);
        return;
    }

    Owned<ScanResult> result = promise->await();
    if (result.empty()) {
        respond_error(response, 500, "scan produced no result");
        vPortFree(buf);
        return;
    }

    const size_t length = scan_to_json(*result, buf, SCAN_JSON_MAX);
    if (length == 0) {
        respond_error(response, 500, "scan does not fit");
    } else {
        http_response_set_content_type(response, "application/json");
        http_respond_binary(response, buf, static_cast<uint32_t>(length));
    }
    vPortFree(buf);
}

static void serve_system_reboot(__unused const http_request_t *request, http_response_t *response,
                                __unused void *user) {
    http_response_set_status(response, 200);
    http_response_set_content_type(response, "application/json");
    http_respond_string(response, "{\"success\": true}");

    printf("\r\nreboot system\r\n");
    vTaskDelay(pdMS_TO_TICKS(200));

    taskENTER_CRITICAL();
    wdt_reboot(1000);
    taskEXIT_CRITICAL();
}

static void serve_system_reset(__unused const http_request_t *request, http_response_t *response, __unused void *user) {
    const auto success = config_reset() == 0;
    vTaskDelay(pdMS_TO_TICKS(1000));

    http_response_set_status(response, 200);
    http_response_set_content_type(response, "application/json");
    http_respond_string(response, success ? "{\"success\": true}" : "{\"success\": false}");

    vTaskDelay(pdMS_TO_TICKS(200));

    main_task_config_changed();
}

void camera_web_start() {
    static constexpr http_route_t routes[] = {
        {"GET", "/favicon.ico", http_default_404, nullptr},
        // pages
        {"GET", "/", serve_app, nullptr},
        {"GET", "/camera", serve_app, nullptr},
        {"GET", "/system", serve_app, nullptr},
        {"GET", "/join", serve_app, nullptr},
        // api
        {"GET", "/settings.json", serve_settings_get, nullptr},
        {"POST", "/settings", serve_settings_post, nullptr},
        {"GET", "/system.json", serve_system_info, nullptr},
        {"GET", "/scan.json", serve_scan, nullptr},
        {"POST", "/setup", serve_setup, nullptr},
        {"POST", "/reboot", serve_system_reboot, nullptr},
        {"POST", "/reset", serve_system_reset, nullptr},
#ifdef CAMERA_I2C
        // camera stream
        {"GET", "/stream", serve_stream, &g_camera},
        {"GET", "/camera-stats.json", serve_camera_stats, nullptr},
        {"POST", "/camera-tune", serve_camera_tune, nullptr},
        {"GET", "/sd-status.json", serve_sd_status, nullptr},
        {"POST", "/sd-probe", serve_sd_probe, &g_camera},
        {"POST", "/sd-start", serve_sd_start, &g_camera},
        {"POST", "/sd-stop", serve_sd_stop, nullptr},
        {"GET", "/health.json", serve_health, nullptr},
        {"GET", "/log.txt", serve_log, nullptr},
        {"POST", "/uart-reset", serve_uart_reset, nullptr},
        {"POST", "/temp-sample", serve_temp, nullptr},
        {"GET", "/power.json", serve_power_status, nullptr},
        {"POST", "/standby", serve_standby, nullptr},
        {"POST", "/wake", serve_wake, nullptr},
        {"POST", "/shutdown", serve_shutdown, nullptr},
        {"POST", "/sleep", serve_sleep, nullptr},
#endif
        {nullptr, nullptr, nullptr, nullptr},
    };

    constexpr http_server_config_t config = {
        .port        = HTTP_PORT,
        .workers     = HTTP_WORKERS,
        .stack_words = (configMINIMAL_STACK_SIZE * 6),
        .handler     = http_default_handler,
        .user        = const_cast<http_route_t *>(routes),
    };

    if (http_server_start(&config)) {
        printf("[http] listening on *:%u\r\n", HTTP_PORT);
    } else {
        printf("[http] could not start\r\n");
    }
}

#pragma once
#include <stdint.h>
#include "device/camera.h"
enum { PC_REC_IDLE=0,PC_REC_PROBING,PC_REC_READY,PC_REC_STARTING,PC_REC_RECORDING,PC_REC_STOPPED,PC_REC_ERROR };
struct pc_record_status_t {
    unsigned state,verified,cmd;
    uint32_t sectors,frames,bytes,files,irq;
    int fs_error,host_error,camera_error;
    char file[13];
};
void pc_record_status(pc_record_status_t *s);
void pc_record_prepare(bool record);
void pc_record_cancel();
void pc_record_task_failed();
void pc_record_run(bool record,const camera_config_t *cfg,const camera_stream_config_t *stream,bool rotate180);

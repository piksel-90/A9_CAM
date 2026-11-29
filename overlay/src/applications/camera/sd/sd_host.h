#pragma once
#include <stdint.h>
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
int pc_sd_open(void);
void pc_sd_close(void);
uint32_t pc_sd_sectors(void);
void pc_sd_cid(uint32_t out[4]);
void pc_sd_allow_write(bool enable);
int pc_sd_error(void);
unsigned pc_sd_cmd(void);
uint32_t pc_sd_irq(void);
#ifdef __cplusplus
}
#endif

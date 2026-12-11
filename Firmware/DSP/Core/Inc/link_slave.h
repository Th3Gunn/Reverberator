#ifndef LINK_SLAVE_H
#define LINK_SLAVE_H

#include "stm32h7xx_hal.h"
#include "fx_dsp.h"
#include <stdint.h>

#define H723_FW_MAJOR 1
#define H723_FW_MINOR 0

// Shared state updated by link_slave_task() and consumed safely at audio block boundaries
typedef struct {
    volatile uint8_t  dirty_params;     // 1 = call rev_update_params() before next block
    volatile uint8_t  dirty_engine;     // 1 = call rev_init() before next block
    volatile uint8_t  preset_id;        // 0..47
    volatile float    preset_vol_gain;  // 0.0f .. 1.0f (from param_id 0)
    volatile float    master_vol_gain;  // 0.0f .. 1.0f (from MASTER_VOL -600..0)
    volatile uint8_t  cpu_load_pct;     // 0..100% (updated by DWT profiler)
    volatile uint8_t  status_flags;     // bit0=clip, bit1=overload, bit2=preset_err
    volatile uint8_t dirty_mix;
} DspControlState;

extern DspControlState g_dsp_ctrl;

void link_slave_init(UART_HandleTypeDef *huart, ReverbFX *rev);
void link_slave_on_rx_cplt(void);
void link_slave_rearm(void);
void link_slave_task(void);   // Call continuously inside while (1)


#endif // LINK_SLAVE_H

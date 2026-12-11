#include "link_slave.h"
#include "link_h723.h"
#include <math.h>
#include <string.h>

#define CMD_QUEUE_SIZE 32u  // Power of 2

DspControlState g_dsp_ctrl = {
    .dirty_params    = 0,
    .dirty_engine    = 0,
    .preset_id       = 0,
    .preset_vol_gain = 1.0f,
    .master_vol_gain = 1.0f,
    .cpu_load_pct    = 0,
    .status_flags    = 0
};

static UART_HandleTypeDef *s_huart = NULL;
static ReverbFX           *s_rev   = NULL;
static link_parser_t       s_parser;
static uint8_t             s_rx_byte;

// Lock-free SPSC queue (ISR producer -> while(1) consumer)
static link_frame_t      s_queue[CMD_QUEUE_SIZE];
static volatile uint8_t  s_q_head = 0;
static volatile uint8_t  s_q_tail = 0;

static void send_frame(uint8_t cmd, const uint8_t *payload, uint8_t len)
{
    uint8_t tx_buf[LINK_MAX_FRAME];
    size_t n = link_build(tx_buf, cmd, payload, len);
    if (n > 0 && s_huart != NULL) {
        HAL_UART_Transmit(s_huart, tx_buf, (uint16_t)n, 10);
    }
}

static void send_ack(uint8_t cmd_echo)
{
    send_frame(LINK_CMD_ACK, &cmd_echo, 1);
}

static void send_nak(uint8_t cmd_echo, uint8_t err_code)
{
    uint8_t p[2] = { cmd_echo, err_code };
    send_frame(LINK_CMD_NAK, p, 2);
}

void link_slave_init(UART_HandleTypeDef *huart, ReverbFX *rev)
{
    s_huart  = huart;
    s_rev    = rev;
    s_q_head = 0;
    s_q_tail = 0;
    link_parser_reset(&s_parser);
    HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
}

void link_slave_on_rx_cplt(void)
{
    link_frame_t frame;
    if (link_parser_feed(&s_parser, s_rx_byte, &frame)) {
        uint8_t next = (uint8_t)((s_q_head + 1u) & (CMD_QUEUE_SIZE - 1u));
        if (next != s_q_tail) {
            s_queue[s_q_head] = frame;
            __DMB(); // Ensure frame writes complete before advancing head on Cortex-M7
            s_q_head = next;
        }
        // If queue is full, frame is dropped and F411 will retry after 50 ms timeout
    }
    HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
}

void link_slave_rearm(void)
{
    if (s_huart != NULL) {
        HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
    }
}

static uint8_t apply_param_set(uint8_t block_id, uint8_t param_id, int16_t val)
{
    if (block_id != 0) {
        return LINK_ERR_RANGE; // Only block_id 0 (ReverbFX) is mapped right now
    }
    if (val < 0 || val > 127) {
        return LINK_ERR_RANGE;
    }

    uint8_t v = (uint8_t)val;

    switch (param_id) {
        case 0: // VOLUME (preset level 0..127)
            g_dsp_ctrl.preset_vol_gain = (float)v / 127.0f;
            break;
        case 1: // MIX
            s_rev->mix = v;
            g_dsp_ctrl.dirty_mix = 1;
            break;
        case 2: // DECAY
            s_rev->decay = v;
            g_dsp_ctrl.dirty_params = 1;
            break;
        case 3: // SIZE
            s_rev->size = v;
            g_dsp_ctrl.dirty_params = 1;
            break;
        case 4: // LOW CUT (HP)
            s_rev->hp = v;
            g_dsp_ctrl.dirty_params = 1;
            break;
        case 5: // HIGH CUT (LP)
            s_rev->lp = v;
            g_dsp_ctrl.dirty_params = 1;
            break;
        case 6: // TYPE (sub-mode within engine)
            if (v > 2) return LINK_ERR_RANGE;
            s_rev->type = v;
            g_dsp_ctrl.dirty_params = 1;
            break;
        case 7: // ENGINE (0=FREEVERB, 1=DATTORRO, 2=FDN, 3=CONV)
            if (v > FDN) return LINK_ERR_RANGE;
            if (s_rev->engine != v) {
                s_rev->engine = v;
                g_dsp_ctrl.dirty_engine = 1;
            }
            break;
        case 8: // PREDELAY
            s_rev->predelay = v;
            g_dsp_ctrl.dirty_params = 1;
            break;
        case 9: // P1
            s_rev->param1 = v;
            g_dsp_ctrl.dirty_params = 1;
            break;
        case 10: // P2
            s_rev->param2 = v;
            g_dsp_ctrl.dirty_params = 1;
            break;
        case 11: // P3 (reserved in protocol.md, accept 0..127)
            s_rev->param3 = v;
            break;
        default:
            return LINK_ERR_RANGE;
    }

    return LINK_ERR_NONE;
}

void link_slave_task(void)
{
    while (s_q_tail != s_q_head) {
        link_frame_t f = s_queue[s_q_tail];
        __DMB();
        s_q_tail = (uint8_t)((s_q_tail + 1u) & (CMD_QUEUE_SIZE - 1u));

        switch (f.cmd) {
            case LINK_CMD_PING: {
                uint8_t pong[2] = { H723_FW_MAJOR, H723_FW_MINOR };
                send_frame(LINK_CMD_PONG, pong, 2);
                break;
            }

            case LINK_CMD_PRESET_LOAD: {
                if (f.len != 1) {
                    send_nak(f.cmd, LINK_ERR_LEN);
                } else if (f.payload[0] >= 48) {
                    send_nak(f.cmd, LINK_ERR_RANGE);
                } else {
                    g_dsp_ctrl.preset_id = f.payload[0];
                    g_dsp_ctrl.status_flags &= ~0x04u; // Clear preset_err bit
                    send_ack(f.cmd);
                }
                break;
            }

            case LINK_CMD_PARAM_SET: {
                if (f.len != 4) {
                    send_nak(f.cmd, LINK_ERR_LEN);
                } else {
                    int16_t val = (int16_t)((uint16_t)f.payload[2] |
                                           ((uint16_t)f.payload[3] << 8));
                    uint8_t err = apply_param_set(f.payload[0], f.payload[1], val);
                    if (err == LINK_ERR_NONE) {
                        send_ack(f.cmd);
                    } else {
                        send_nak(f.cmd, err);
                    }
                }
                break;
            }

            case LINK_CMD_BYPASS_SET: {
                if (f.len != 2) {
                    send_nak(f.cmd, LINK_ERR_LEN);
                } else if (f.payload[0] != 0 || f.payload[1] > 1) {
                    send_nak(f.cmd, LINK_ERR_RANGE);
                } else {
                    s_rev->enabled = f.payload[1];
                    send_ack(f.cmd);
                }
                break;
            }

            case LINK_CMD_MASTER_VOL: {
                if (f.len != 2) {
                    send_nak(f.cmd, LINK_ERR_LEN);
                } else {
                    int16_t db_0p1 = (int16_t)((uint16_t)f.payload[0] |
                                              ((uint16_t)f.payload[1] << 8));
                    if (db_0p1 < -600 || db_0p1 > 0) {
                        send_nak(f.cmd, LINK_ERR_RANGE);
                    } else if (db_0p1 <= -600) {
                        g_dsp_ctrl.master_vol_gain = 0.0f;
                        send_ack(f.cmd);
                    } else {
                        // 10^((db_0p1 * 0.1) / 20) = expf(db_0p1 * ln(10)/200)
                        g_dsp_ctrl.master_vol_gain = expf((float)db_0p1 * 0.011512925f);
                        send_ack(f.cmd);
                    }
                }
                break;
            }

            case LINK_CMD_STATE_GET: {
                uint8_t rep[3] = {
                    g_dsp_ctrl.preset_id,
                    g_dsp_ctrl.cpu_load_pct,
                    g_dsp_ctrl.status_flags
                };
                send_frame(LINK_CMD_STATE_REPORT, rep, 3);
                break;
            }

            default:
                send_nak(f.cmd, LINK_ERR_UNKNOWN);
                break;
        }
    }
}


#include "link_h723.h"

#include <string.h>

/* ------------------------------------------------------------------ */
/* CRC-16/CCITT-FALSE                                                  */
/* ------------------------------------------------------------------ */
uint16_t link_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFu;

    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (uint8_t b = 0; b < 8; b++) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

/* ------------------------------------------------------------------ */
/* Skladanie ramki                                                     */
/* ------------------------------------------------------------------ */
size_t link_build(uint8_t *out, uint8_t cmd, const uint8_t *payload, uint8_t len)
{
    if (len > LINK_MAX_PAYLOAD) {
        return 0;
    }

    out[0] = LINK_SOF;
    out[1] = cmd;
    out[2] = len;
    if (len != 0 && payload != NULL) {
        memcpy(&out[3], payload, len);
    }

    /* CRC liczone po CMD + LEN + PAYLOAD, bez SOF */
    const uint16_t crc = link_crc16(&out[1], (size_t)len + 2u);
    out[3 + len] = (uint8_t)(crc & 0xFFu);        /* little-endian */
    out[4 + len] = (uint8_t)(crc >> 8);

    return (size_t)len + 5u;
}

/* ------------------------------------------------------------------ */
/* Parser strumieniowy                                                 */
/* ------------------------------------------------------------------ */
enum {
    ST_SOF = 0,
    ST_CMD,
    ST_LEN,
    ST_PAYLOAD,
    ST_CRC_LO,
    ST_CRC_HI,
};

void link_parser_reset(link_parser_t *p)
{
    memset(p, 0, sizeof(*p));
    p->state = ST_SOF;
}

bool link_parser_feed(link_parser_t *p, uint8_t byte, link_frame_t *out)
{
    switch (p->state) {
    case ST_SOF:
        /* Wszystko przed SOF jest ignorowane — resynchronizacja po smieciach. */
        if (byte == LINK_SOF) {
            p->state = ST_CMD;
        }
        break;

    case ST_CMD:
        p->cmd   = byte;
        p->state = ST_LEN;
        break;

    case ST_LEN:
        if (byte > LINK_MAX_PAYLOAD) {
            /* Zla dlugosc — to nie byl prawdziwy SOF, szukamy dalej. */
            p->state = ST_SOF;
            break;
        }
        p->len   = byte;
        p->idx   = 0;
        p->state = (byte == 0) ? ST_CRC_LO : ST_PAYLOAD;
        break;

    case ST_PAYLOAD:
        p->payload[p->idx++] = byte;
        if (p->idx >= p->len) {
            p->state = ST_CRC_LO;
        }
        break;

    case ST_CRC_LO:
        p->crc_lo = byte;
        p->state  = ST_CRC_HI;
        break;

    case ST_CRC_HI: {
        const uint16_t got = (uint16_t)p->crc_lo | ((uint16_t)byte << 8);

        uint8_t tmp[LINK_MAX_PAYLOAD + 2];
        tmp[0] = p->cmd;
        tmp[1] = p->len;
        if (p->len != 0) {
            memcpy(&tmp[2], p->payload, p->len);
        }
        const uint16_t want = link_crc16(tmp, (size_t)p->len + 2u);

        p->state = ST_SOF;

        if (got == want) {
            p->rx_frames++;
            if (out != NULL) {
                out->cmd = p->cmd;
                out->len = p->len;
                if (p->len != 0) {
                    memcpy(out->payload, p->payload, p->len);
                }
            }
            return true;
        }
        /* Bledne CRC: cicho odrzucamy, zadnego NAK-a (patrz docs/protocol.md). */
        p->rx_crc_err++;
        break;
    }

    default:
        p->state = ST_SOF;
        break;
    }

    return false;
}

/* ------------------------------------------------------------------ */
/* Buildery payloadow                                                  */
/* ------------------------------------------------------------------ */
size_t link_build_preset_load(uint8_t *out, uint8_t preset_id)
{
    return link_build(out, LINK_CMD_PRESET_LOAD, &preset_id, 1);
}

size_t link_build_param_set(uint8_t *out, uint8_t block_id, uint8_t param_id, int16_t value)
{
    const uint8_t p[4] = {
        block_id,
        param_id,
        (uint8_t)((uint16_t)value & 0xFFu),
        (uint8_t)((uint16_t)value >> 8),
    };
    return link_build(out, LINK_CMD_PARAM_SET, p, sizeof(p));
}

size_t link_build_bypass_set(uint8_t *out, uint8_t block_id, bool active)
{
    const uint8_t p[2] = { block_id, (uint8_t)(active ? 1u : 0u) };
    return link_build(out, LINK_CMD_BYPASS_SET, p, sizeof(p));
}

size_t link_build_master_vol(uint8_t *out, int16_t value_0p1db)
{
    const uint8_t p[2] = {
        (uint8_t)((uint16_t)value_0p1db & 0xFFu),
        (uint8_t)((uint16_t)value_0p1db >> 8),
    };
    return link_build(out, LINK_CMD_MASTER_VOL, p, sizeof(p));
}

size_t link_build_ping(uint8_t *out)
{
    return link_build(out, LINK_CMD_PING, NULL, 0);
}

size_t link_build_state_get(uint8_t *out)
{
    return link_build(out, LINK_CMD_STATE_GET, NULL, 0);
}

/* ================================================================== */
/* Transport — USART2                                                  */
/* ================================================================== */
#ifdef USE_HAL_DRIVER

#define LINK_RX_RING   256u   /* potega dwojki */

static UART_HandleTypeDef *s_huart;
static link_parser_t       s_parser;
static link_stats_t        s_stats;
static link_state_t        s_state = LINK_STATE_INIT;

static volatile uint8_t  s_ring[LINK_RX_RING];
static volatile uint16_t s_head;
static volatile uint16_t s_tail;
static uint8_t           s_rx_byte;

/* Komenda oczekujaca na potwierdzenie */
static uint8_t  s_pending[LINK_MAX_FRAME];
static size_t   s_pending_len;
static uint8_t  s_pending_cmd;
static bool     s_waiting_ack;
static uint8_t  s_attempts;
static uint32_t s_sent_at;

static uint32_t s_last_tx;
static uint8_t  s_missed_heartbeats;

/* Ramki od H723 do oddania wyzej (ACK/NAK sa zjadane tutaj) */
static link_frame_t s_inbox;
static bool         s_inbox_full;

void link_port_init(UART_HandleTypeDef *huart)
{
    s_huart = huart;
    s_head = 0;
    s_tail = 0;
    s_waiting_ack = false;
    s_inbox_full  = false;
    s_state = LINK_STATE_INIT;
    s_missed_heartbeats = 0;
    memset(&s_stats, 0, sizeof(s_stats));
    link_parser_reset(&s_parser);

    HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
}

void link_port_on_rx_cplt(void)
{
    const uint16_t next = (uint16_t)((s_head + 1u) & (LINK_RX_RING - 1u));

    s_stats.rx_bytes++;

    if (next != s_tail) {
        s_ring[s_head] = s_rx_byte;
        s_head = next;
    } else {
        s_stats.rx_overruns++;
    }

    HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
}

void link_port_rearm(void)
{
    if (s_huart != NULL) {
        HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
    }
}

static void tx_raw(const uint8_t *data, size_t len)
{
    (void)HAL_UART_Transmit(s_huart, (uint8_t *)data, (uint16_t)len, 20);
    s_stats.tx_frames++;
}

bool link_port_idle(void)
{
    return !s_waiting_ack;
}

bool link_port_send(uint8_t cmd, const uint8_t *payload, uint8_t len)
{
    if (s_huart == NULL || s_waiting_ack) {
        return false;
    }

    s_pending_len = link_build(s_pending, cmd, payload, len);
    if (s_pending_len == 0) {
        return false;
    }

    s_pending_cmd = cmd;
    s_attempts    = 1;
    s_waiting_ack = true;
    s_sent_at     = HAL_GetTick();
    s_last_tx     = s_sent_at;

    tx_raw(s_pending, s_pending_len);
    return true;
}

/* Rozbior tego, co przyszlo; ACK/NAK zamykaja biezaca komende. */
static void pump_rx(void)
{
    link_frame_t f;

    while (s_tail != s_head) {
        const uint8_t b = s_ring[s_tail];
        s_tail = (uint16_t)((s_tail + 1u) & (LINK_RX_RING - 1u));

        if (!link_parser_feed(&s_parser, b, &f)) {
            continue;
        }

        s_stats.rx_frames  = s_parser.rx_frames;
        s_stats.crc_errors = s_parser.rx_crc_err;

        /* Kazda poprawna ramka dowodzi, ze druga strona zyje. */
        s_state = LINK_STATE_OK;
        s_missed_heartbeats = 0;

        if (f.cmd == LINK_CMD_ACK) {
            /*
             * Potwierdzenie liczy sie tylko wtedy, gdy dotyczy komendy,
             * na ktora czekamy. Spoznione ACK po timeoucie i retransmisji
             * nie moze zamknac kolejnej, juz innej komendy.
             */
            if (s_waiting_ack && f.len >= 1 && f.payload[0] == s_pending_cmd) {
                s_waiting_ack = false;
            }
        } else if (f.cmd == LINK_CMD_NAK) {
            if (s_waiting_ack && f.len >= 1 && f.payload[0] == s_pending_cmd) {
                s_stats.naks++;
                /*
                 * NAK BUSY ma sens do powtorzenia — DSP jeszcze przetwarza.
                 * Pozostale kody to blad trwaly (zla komenda, zly zakres),
                 * wiec powtarzanie tylko zapchaloby lacze.
                 */
                if (f.len >= 2 && f.payload[1] == LINK_ERR_BUSY &&
                    s_attempts < LINK_MAX_RETRIES) {
                    s_attempts++;
                    s_stats.retries++;
                    s_sent_at = HAL_GetTick();
                    tx_raw(s_pending, s_pending_len);
                } else {
                    s_waiting_ack = false;
                }
            }
        } else if (f.cmd == LINK_CMD_PONG) {
            /* PONG jest odpowiedzia na PING — bez tego lacze stoi zajete
               do timeoutu i odrzuca kazde link_port_send(). */
            if (s_waiting_ack && s_pending_cmd == LINK_CMD_PING) {
                s_waiting_ack = false;
            }
        } else {
            /* STATE_REPORT jest odpowiedzia na STATE_GET (zamiast ACK). */
            if (f.cmd == LINK_CMD_STATE_REPORT &&
                s_waiting_ack && s_pending_cmd == LINK_CMD_STATE_GET) {
                s_waiting_ack = false;
            }
            /* Ramka merytoryczna — oddaj wyzej. */
            s_inbox      = f;
            s_inbox_full = true;
        }
    }
}

void link_port_task(uint32_t now_ms)
{
    if (s_huart == NULL) {
        return;
    }

    pump_rx();

    /* Timeout i retransmisja */
    if (s_waiting_ack && (now_ms - s_sent_at) >= LINK_TIMEOUT_MS) {
        if (s_attempts < LINK_MAX_RETRIES) {
            s_attempts++;
            s_stats.retries++;
            s_sent_at = now_ms;
            s_last_tx = now_ms;
            tx_raw(s_pending, s_pending_len);
        } else {
            s_stats.timeouts++;
            s_waiting_ack = false;

            if (s_missed_heartbeats < 3u) {
                s_missed_heartbeats++;
            }
            if (s_missed_heartbeats >= 3u) {
                s_state = LINK_STATE_LOST;
            }
        }
    }

    /* Heartbeat — tylko gdy lacze jest bezczynne. */
    if (!s_waiting_ack && (now_ms - s_last_tx) >= LINK_HEARTBEAT_MS) {
        uint8_t ping[LINK_MAX_FRAME];
        const size_t n = link_build_ping(ping);

        s_pending_len = n;
        s_pending_cmd = LINK_CMD_PING;
        s_attempts    = 1;
        s_waiting_ack = true;
        s_sent_at     = now_ms;
        s_last_tx     = now_ms;
        memcpy(s_pending, ping, n);

        tx_raw(s_pending, n);
    }
}

bool link_port_poll(link_frame_t *out)
{
    if (!s_inbox_full) {
        return false;
    }
    if (out != NULL) {
        *out = s_inbox;
    }
    s_inbox_full = false;
    return true;
}

link_state_t link_port_state(void)
{
    return s_state;
}

void link_port_get_stats(link_stats_t *out)
{
    if (out != NULL) {
        *out = s_stats;
    }
}

#endif /* USE_HAL_DRIVER */

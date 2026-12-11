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


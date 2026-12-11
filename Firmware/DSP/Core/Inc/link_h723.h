/**
 * link_h723.h — protokol STryMon-Link, UART F411 (UI) <-> H723 (DSP).
 * Specyfikacja: docs/protocol.md
 *
 * Warstwa transportowa jest niezalezna od HAL-a: modul buduje i parsuje
 * ramki w buforach, a wysylke/odbior podpina sie przez dwa callbacki.
 * Dzieki temu parser da sie przetestowac na PC bez plytki.
 */
#ifndef LINK_H723_H
#define LINK_H723_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LINK_SOF            0xA5u
#define LINK_MAX_PAYLOAD    64u
#define LINK_MAX_FRAME      (1u + 1u + 1u + LINK_MAX_PAYLOAD + 2u) /* 69 */

#define LINK_TIMEOUT_MS     50u
#define LINK_MAX_RETRIES    3u
#define LINK_HEARTBEAT_MS   500u

/* Komendy — patrz docs/protocol.md */
typedef enum {
    LINK_CMD_PING         = 0x00,
    LINK_CMD_PONG         = 0x0F,
    LINK_CMD_PRESET_LOAD  = 0x01,
    LINK_CMD_PARAM_SET    = 0x02,
    LINK_CMD_BYPASS_SET   = 0x03,
    LINK_CMD_MASTER_VOL   = 0x04,
    LINK_CMD_STATE_GET    = 0x10,
    LINK_CMD_STATE_REPORT = 0x11,
    LINK_CMD_ACK          = 0x7E,
    LINK_CMD_NAK          = 0x7F,
} link_cmd_t;

typedef enum {
    LINK_ERR_NONE     = 0x00,
    LINK_ERR_CRC      = 0x01,
    LINK_ERR_LEN      = 0x02,
    LINK_ERR_UNKNOWN  = 0x03,
    LINK_ERR_RANGE    = 0x04,
    LINK_ERR_BUSY     = 0x05,
} link_err_t;

typedef struct {
    uint8_t cmd;
    uint8_t len;
    uint8_t payload[LINK_MAX_PAYLOAD];
} link_frame_t;

/* --- CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, bez refleksji --- */
uint16_t link_crc16(const uint8_t *data, size_t len);

/**
 * Skladanie ramki do bufora nadawczego.
 * @param out    bufor o rozmiarze >= LINK_MAX_FRAME
 * @return liczba bajtow do wyslania, 0 gdy payload za dlugi
 */
size_t link_build(uint8_t *out, uint8_t cmd, const uint8_t *payload, uint8_t len);

/* --- Parser strumieniowy (karmiony bajt po bajcie z przerwania RX) --- */
typedef struct {
    uint8_t      state;
    uint8_t      idx;
    uint8_t      cmd;
    uint8_t      len;
    uint8_t      payload[LINK_MAX_PAYLOAD];
    uint8_t      crc_lo;
    uint32_t     rx_frames;   /* statystyki — przydadza sie w tekscie pracy */
    uint32_t     rx_crc_err;
} link_parser_t;

void link_parser_reset(link_parser_t *p);

/**
 * Podaj jeden odebrany bajt. Zwraca true, gdy skompletowano poprawna ramke
 * (wtedy wynik jest w *out). Ramki z bledna suma CRC sa cicho odrzucane,
 * zgodnie z docs/protocol.md.
 */
bool link_parser_feed(link_parser_t *p, uint8_t byte, link_frame_t *out);

/* --- Pomocnicze buildery payloadow (little-endian) --- */
size_t link_build_preset_load(uint8_t *out, uint8_t preset_id);
size_t link_build_param_set(uint8_t *out, uint8_t block_id, uint8_t param_id, int16_t value);
size_t link_build_bypass_set(uint8_t *out, uint8_t block_id, bool active);
size_t link_build_master_vol(uint8_t *out, int16_t value_0p1db);
size_t link_build_ping(uint8_t *out);
size_t link_build_state_get(uint8_t *out);

/* ================================================================== */
/* Transport — warstwa sprzetowa na USART2                             */
/* ================================================================== */
/*
 * Realizuje to, co opisuje docs/protocol.md: pojedyncza komenda "w locie",
 * oczekiwanie na ACK/NAK, timeout 50 ms, 3 proby, heartbeat co 500 ms
 * i wykrywanie zerwanego lacza.
 *
 * Model jednej komendy naraz jest celowy — H723 i tak przetwarza polecenia
 * po kolei, a bez tego przy krecenu galka poszlyby dziesiatki ramek bez
 * potwierdzenia i nie dalo by sie odroznic, ktora przepadla.
 */

/** Stan lacza — do pokazania na LCD. */
typedef enum {
    LINK_STATE_INIT = 0,   /* jeszcze nie bylo odpowiedzi */
    LINK_STATE_OK,         /* H723 odpowiada */
    LINK_STATE_LOST,       /* brak odpowiedzi na 3 kolejne heartbeaty */
} link_state_t;

/** Statystyki — material do rozdzialu o testach w pracy. */
typedef struct {
    uint32_t tx_frames;
    uint32_t rx_frames;
    uint32_t crc_errors;
    uint32_t timeouts;
    uint32_t retries;
    uint32_t naks;
    uint32_t rx_overruns;
} link_stats_t;

#endif /* LINK_H723_H */

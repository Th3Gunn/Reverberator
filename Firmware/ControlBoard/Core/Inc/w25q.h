/**
 * w25q.h — sterownik pamieci Flash SPI Winbond W25Qxx (SPI2).
 *
 * Piny (plytka STryMon):
 *   SPI2_SCK  = PB13, SPI2_MISO = PB14, SPI2_MOSI = PB15
 *   CS_FLASH  = PB12 (GPIO, aktywny niski — NIE sprzetowy NSS)
 *
 * SPI: Master, full-duplex, CPOL = 0, CPHA = 0 (Mode 0), 8 bitow, MSB first.
 * W25Q wyrabia 104 MHz, wiec przy APB1 = 48 MHz mozna isc na prescaler 2
 * (24 MHz) — ale na pierwsze uruchomienie zacznij od prescalera 32.
 *
 * PIERWSZY TEST: w25q_read_id(). Jesli manufacturer == 0xEF (Winbond),
 * komunikacja dziala i reszta to juz tylko nota katalogowa. Jesli
 * dostajesz 0x00 albo 0xFF — problem jest w SPI/CS, nie w logice.
 */
#ifndef W25Q_H
#define W25Q_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define W25Q_PAGE_SIZE     256u
#define W25Q_SECTOR_SIZE   4096u
#define W25Q_BLOCK_SIZE    65536u

typedef struct {
    uint8_t  manufacturer;   /* 0xEF = Winbond */
    uint8_t  mem_type;       /* 0x40 dla serii W25Q */
    uint8_t  capacity;       /* 0x15 = W25Q16, 0x16 = W25Q32, 0x17 = W25Q64... */
    uint32_t size_bytes;     /* wyliczone: 1 << capacity */
} w25q_id_t;

typedef enum {
    W25Q_OK = 0,
    W25Q_ERR_TIMEOUT,
    W25Q_ERR_PARAM,
    W25Q_ERR_SPI,
} w25q_status_t;

/** Musi byc wolane po MX_SPI2_Init i MX_GPIO_Init. */
w25q_status_t w25q_init(void);

/** Odczyt JEDEC ID (0x9F) — pierwszy test komunikacji. */
w25q_status_t w25q_read_id(w25q_id_t *id);

/** Odczyt dowolnej dlugosci (komenda 0x03, Read Data). */
w25q_status_t w25q_read(uint32_t addr, uint8_t *buf, size_t len);

/**
 * Zapis. Sam dzieli dane na strony 256 B i czeka na koniec kazdego zapisu.
 * UWAGA: zapis moze tylko zerowac bity (1 -> 0). Obszar musi byc wczesniej
 * skasowany, inaczej dostaniesz iloczyn bitowy starych i nowych danych —
 * to najczestszy blad przy pierwszym uzyciu Flasha SPI.
 */
w25q_status_t w25q_write(uint32_t addr, const uint8_t *data, size_t len);

w25q_status_t w25q_erase_sector(uint32_t addr);   /* 4 KB,  ~45 ms  */
w25q_status_t w25q_erase_block(uint32_t addr);    /* 64 KB, ~400 ms */
w25q_status_t w25q_erase_chip(void);              /* sekundy!       */

bool w25q_is_busy(void);
w25q_status_t w25q_wait_ready(uint32_t timeout_ms);

#endif /* W25Q_H */

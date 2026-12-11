#include "w25q.h"

#ifdef USE_HAL_DRIVER

#include "main.h"
#include <string.h>

extern SPI_HandleTypeDef hspi2;
#define FLASH_SPI   (&hspi2)

#define FLASH_CS_PORT   GPIOB
#define FLASH_CS_PIN    GPIO_PIN_12

/* Komendy W25Qxx */
#define CMD_WRITE_ENABLE     0x06
#define CMD_WRITE_DISABLE    0x04
#define CMD_READ_STATUS1     0x05
#define CMD_READ_DATA        0x03
#define CMD_PAGE_PROGRAM     0x02
#define CMD_SECTOR_ERASE     0x20
#define CMD_BLOCK_ERASE_64K  0xD8
#define CMD_CHIP_ERASE       0xC7
#define CMD_JEDEC_ID         0x9F
#define CMD_RELEASE_PD       0xAB

#define STATUS1_BUSY   0x01

#define SPI_TIMEOUT_MS   1000u

static inline void cs_low(void)  { HAL_GPIO_WritePin(FLASH_CS_PORT, FLASH_CS_PIN, GPIO_PIN_RESET); }
static inline void cs_high(void) { HAL_GPIO_WritePin(FLASH_CS_PORT, FLASH_CS_PIN, GPIO_PIN_SET); }

static w25q_status_t tx(const uint8_t *d, uint16_t n)
{
    return (HAL_SPI_Transmit(FLASH_SPI, (uint8_t *)d, n, SPI_TIMEOUT_MS) == HAL_OK)
           ? W25Q_OK : W25Q_ERR_SPI;
}

static w25q_status_t rx(uint8_t *d, uint16_t n)
{
    return (HAL_SPI_Receive(FLASH_SPI, d, n, SPI_TIMEOUT_MS) == HAL_OK)
           ? W25Q_OK : W25Q_ERR_SPI;
}

static w25q_status_t cmd_only(uint8_t cmd)
{
    cs_low();
    const w25q_status_t st = tx(&cmd, 1);
    cs_high();
    return st;
}

static w25q_status_t write_enable(void)
{
    return cmd_only(CMD_WRITE_ENABLE);
}

static uint8_t read_status1(void)
{
    const uint8_t cmd = CMD_READ_STATUS1;
    uint8_t st = 0xFF;

    cs_low();
    (void)tx(&cmd, 1);
    (void)rx(&st, 1);
    cs_high();

    return st;
}

bool w25q_is_busy(void)
{
    return (read_status1() & STATUS1_BUSY) != 0;
}

w25q_status_t w25q_wait_ready(uint32_t timeout_ms)
{
    const uint32_t t0 = HAL_GetTick();
    while (w25q_is_busy()) {
        if ((HAL_GetTick() - t0) > timeout_ms) {
            return W25Q_ERR_TIMEOUT;
        }
    }
    return W25Q_OK;
}

w25q_status_t w25q_init(void)
{
    cs_high();
    HAL_Delay(10);

    /* Wybudzenie z Power-Down — po zimnym starcie uklad i tak jest aktywny,
       ale ta komenda nie szkodzi, a ratuje po miekkim resecie MCU. */
    (void)cmd_only(CMD_RELEASE_PD);
    HAL_Delay(1);

    return w25q_wait_ready(100);
}

w25q_status_t w25q_read_id(w25q_id_t *id)
{
    if (id == NULL) {
        return W25Q_ERR_PARAM;
    }

    const uint8_t cmd = CMD_JEDEC_ID;
    uint8_t buf[3] = {0};

    cs_low();
    w25q_status_t st = tx(&cmd, 1);
    if (st == W25Q_OK) {
        st = rx(buf, 3);
    }
    cs_high();

    if (st != W25Q_OK) {
        return st;
    }

    id->manufacturer = buf[0];
    id->mem_type     = buf[1];
    id->capacity     = buf[2];
    /* Pojemnosc kodowana jako log2(bajtow): 0x15 -> 2 MB, 0x16 -> 4 MB itd. */
    id->size_bytes   = (buf[2] >= 0x10 && buf[2] <= 0x1A) ? (1UL << buf[2]) : 0;

    return W25Q_OK;
}

w25q_status_t w25q_read(uint32_t addr, uint8_t *buf, size_t len)
{
    if (buf == NULL || len == 0) {
        return W25Q_ERR_PARAM;
    }

    const uint8_t hdr[4] = {
        CMD_READ_DATA,
        (uint8_t)(addr >> 16),
        (uint8_t)(addr >> 8),
        (uint8_t)(addr),
    };

    cs_low();
    w25q_status_t st = tx(hdr, 4);
    if (st == W25Q_OK) {
        /* HAL_SPI_Receive przyjmuje uint16_t — dziel dlugie odczyty. */
        size_t done = 0;
        while (done < len && st == W25Q_OK) {
            const uint16_t chunk = (uint16_t)((len - done > 0xFFFFu) ? 0xFFFFu : (len - done));
            st = rx(&buf[done], chunk);
            done += chunk;
        }
    }
    cs_high();

    return st;
}

static w25q_status_t page_program(uint32_t addr, const uint8_t *data, uint16_t len)
{
    w25q_status_t st = write_enable();
    if (st != W25Q_OK) {
        return st;
    }

    const uint8_t hdr[4] = {
        CMD_PAGE_PROGRAM,
        (uint8_t)(addr >> 16),
        (uint8_t)(addr >> 8),
        (uint8_t)(addr),
    };

    cs_low();
    st = tx(hdr, 4);
    if (st == W25Q_OK) {
        st = tx(data, len);
    }
    cs_high();

    if (st != W25Q_OK) {
        return st;
    }
    return w25q_wait_ready(10);   /* zapis strony: max ~3 ms */
}

w25q_status_t w25q_write(uint32_t addr, const uint8_t *data, size_t len)
{
    if (data == NULL || len == 0) {
        return W25Q_ERR_PARAM;
    }

    size_t done = 0;
    while (done < len) {
        /*
         * Page Program nie moze przekroczyc granicy strony 256 B — uklad
         * zawija adres w obrebie strony i nadpisuje jej poczatek.
         * Dlatego pierwszy kawalek jest przyciety do konca biezacej strony.
         */
        const uint32_t cur       = addr + done;
        const uint32_t page_left = W25Q_PAGE_SIZE - (cur % W25Q_PAGE_SIZE);
        const size_t   remaining = len - done;
        const uint16_t chunk     = (uint16_t)((remaining < page_left) ? remaining : page_left);

        const w25q_status_t st = page_program(cur, &data[done], chunk);
        if (st != W25Q_OK) {
            return st;
        }
        done += chunk;
    }
    return W25Q_OK;
}

static w25q_status_t erase(uint8_t cmd, uint32_t addr, uint32_t timeout_ms)
{
    w25q_status_t st = write_enable();
    if (st != W25Q_OK) {
        return st;
    }

    const uint8_t hdr[4] = {
        cmd,
        (uint8_t)(addr >> 16),
        (uint8_t)(addr >> 8),
        (uint8_t)(addr),
    };

    cs_low();
    st = tx(hdr, 4);
    cs_high();

    if (st != W25Q_OK) {
        return st;
    }
    return w25q_wait_ready(timeout_ms);
}

w25q_status_t w25q_erase_sector(uint32_t addr)
{
    return erase(CMD_SECTOR_ERASE, addr & ~(W25Q_SECTOR_SIZE - 1u), 500);
}

w25q_status_t w25q_erase_block(uint32_t addr)
{
    return erase(CMD_BLOCK_ERASE_64K, addr & ~(W25Q_BLOCK_SIZE - 1u), 3000);
}

w25q_status_t w25q_erase_chip(void)
{
    w25q_status_t st = write_enable();
    if (st != W25Q_OK) {
        return st;
    }
    st = cmd_only(CMD_CHIP_ERASE);
    if (st != W25Q_OK) {
        return st;
    }
    return w25q_wait_ready(200000);   /* pelne kasowanie potrafi trwac minute+ */
}

#endif /* USE_HAL_DRIVER */

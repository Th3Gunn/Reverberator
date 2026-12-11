#include "st7735s.h"

#ifdef USE_HAL_DRIVER

#include "main.h"
#include <string.h>

/* Uchwyt SPI generowany przez CubeMX (MX_SPI3_Init) */
extern SPI_HandleTypeDef hspi3;
#define LCD_SPI   (&hspi3)

/* --- Piny. Jesli CubeMX nada inne nazwy etykiet, popraw tylko tutaj. --- */
#define LCD_DC_PORT     GPIOC
#define LCD_DC_PIN      GPIO_PIN_11
#define LCD_CS_PORT     GPIOD
#define LCD_CS_PIN      GPIO_PIN_2
#define LCD_RST_PORT    GPIOA
#define LCD_RST_PIN     GPIO_PIN_15

/* --- Komendy ST7735S --- */
#define CMD_SWRESET  0x01
#define CMD_SLPOUT   0x11
#define CMD_NORON    0x13
#define CMD_INVOFF   0x20
#define CMD_INVON    0x21
#define CMD_DISPOFF  0x28
#define CMD_DISPON   0x29
#define CMD_CASET    0x2A
#define CMD_RASET    0x2B
#define CMD_RAMWR    0x2C
#define CMD_MADCTL   0x36
#define CMD_COLMOD   0x3A
#define CMD_FRMCTR1  0xB1
#define CMD_FRMCTR2  0xB2
#define CMD_FRMCTR3  0xB3
#define CMD_INVCTR   0xB4
#define CMD_PWCTR1   0xC0
#define CMD_PWCTR2   0xC1
#define CMD_PWCTR3   0xC2
#define CMD_PWCTR4   0xC3
#define CMD_PWCTR5   0xC4
#define CMD_VMCTR1   0xC5
#define CMD_GMCTRP1  0xE0
#define CMD_GMCTRN1  0xE1

/* Bity MADCTL */
#define MADCTL_MY   0x80
#define MADCTL_MX   0x40
#define MADCTL_MV   0x20
#define MADCTL_BGR  0x08

static st_rotation_t s_rot   = ST_ROT_0;
static uint16_t      s_w     = ST7735S_WIDTH;
static uint16_t      s_h     = ST7735S_HEIGHT;
/* s_rot zostaje nadpisane w st7735s_init() wartoscia
   ST7735S_DEFAULT_ROTATION (domyslnie ST_ROT_90). */
static uint16_t      s_xoff  = ST7735S_XOFF;
static uint16_t      s_yoff  = ST7735S_YOFF;

extern const uint8_t font5x7[95][5];   /* font5x7.c */

/* ------------------------------------------------------------------ */
/* Warstwa transportowa                                                */
/* ------------------------------------------------------------------ */
static inline void cs_low(void)  { HAL_GPIO_WritePin(LCD_CS_PORT, LCD_CS_PIN, GPIO_PIN_RESET); }
static inline void cs_high(void) { HAL_GPIO_WritePin(LCD_CS_PORT, LCD_CS_PIN, GPIO_PIN_SET); }
static inline void dc_cmd(void)  { HAL_GPIO_WritePin(LCD_DC_PORT, LCD_DC_PIN, GPIO_PIN_RESET); }
static inline void dc_data(void) { HAL_GPIO_WritePin(LCD_DC_PORT, LCD_DC_PIN, GPIO_PIN_SET); }

static void spi_tx(const uint8_t *data, uint16_t len)
{
    /*
     * Blokujaco. Docelowo warto przepiac wypelnianie duzych obszarow na
     * HAL_SPI_Transmit_DMA — przy 12 MHz pelny ekran to ok. 27 ms, wiec
     * bez DMA rysowanie zablokuje petle UI na ten czas.
     */
    HAL_SPI_Transmit(LCD_SPI, (uint8_t *)data, len, HAL_MAX_DELAY);
}

static void wr_cmd(uint8_t cmd)
{
    dc_cmd();
    cs_low();
    spi_tx(&cmd, 1);
    cs_high();
}

static void wr_data(const uint8_t *data, uint16_t len)
{
    dc_data();
    cs_low();
    spi_tx(data, len);
    cs_high();
}

static void wr_data8(uint8_t v)
{
    wr_data(&v, 1);
}

/* ------------------------------------------------------------------ */
/* Adresowanie okna                                                    */
/* ------------------------------------------------------------------ */
static void set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    const uint16_t x0 = x + s_xoff;
    const uint16_t x1 = x + w - 1 + s_xoff;
    const uint16_t y0 = y + s_yoff;
    const uint16_t y1 = y + h - 1 + s_yoff;

    uint8_t buf[4];

    buf[0] = (uint8_t)(x0 >> 8); buf[1] = (uint8_t)x0;
    buf[2] = (uint8_t)(x1 >> 8); buf[3] = (uint8_t)x1;
    wr_cmd(CMD_CASET);
    wr_data(buf, 4);

    buf[0] = (uint8_t)(y0 >> 8); buf[1] = (uint8_t)y0;
    buf[2] = (uint8_t)(y1 >> 8); buf[3] = (uint8_t)y1;
    wr_cmd(CMD_RASET);
    wr_data(buf, 4);

    wr_cmd(CMD_RAMWR);
}

/* ------------------------------------------------------------------ */
/* Inicjalizacja                                                       */
/* ------------------------------------------------------------------ */
void st7735s_init(void)
{
    /* Twardy reset — ST7735S wymaga min. 10 us w stanie niskim,
       potem 120 ms na wybudzenie kontrolera. */
    cs_high();
    HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_SET);
    HAL_Delay(5);
    HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_RESET);
    HAL_Delay(20);
    HAL_GPIO_WritePin(LCD_RST_PORT, LCD_RST_PIN, GPIO_PIN_SET);
    HAL_Delay(150);

    wr_cmd(CMD_SWRESET);
    HAL_Delay(150);

    wr_cmd(CMD_SLPOUT);
    HAL_Delay(150);          /* KRYTYCZNE — bez tego opoznienia panel zostaje ciemny */

    /* Czestotliwosc odswiezania (wartosci zalecane w nocie ST7735S) */
    { static const uint8_t d[3] = {0x01, 0x2C, 0x2D}; wr_cmd(CMD_FRMCTR1); wr_data(d, 3); }
    { static const uint8_t d[3] = {0x01, 0x2C, 0x2D}; wr_cmd(CMD_FRMCTR2); wr_data(d, 3); }
    { static const uint8_t d[6] = {0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D};
      wr_cmd(CMD_FRMCTR3); wr_data(d, 6); }

    wr_cmd(CMD_INVCTR);  wr_data8(0x07);

    /* Zasilanie */
    { static const uint8_t d[3] = {0xA2, 0x02, 0x84}; wr_cmd(CMD_PWCTR1); wr_data(d, 3); }
    wr_cmd(CMD_PWCTR2);  wr_data8(0xC5);
    { static const uint8_t d[2] = {0x0A, 0x00}; wr_cmd(CMD_PWCTR3); wr_data(d, 2); }
    { static const uint8_t d[2] = {0x8A, 0x2A}; wr_cmd(CMD_PWCTR4); wr_data(d, 2); }
    { static const uint8_t d[2] = {0x8A, 0xEE}; wr_cmd(CMD_PWCTR5); wr_data(d, 2); }
    wr_cmd(CMD_VMCTR1);  wr_data8(0x0E);

    wr_cmd(CMD_INVOFF);

    /* 16 bitow na piksel (RGB565) */
    wr_cmd(CMD_COLMOD);  wr_data8(0x05);

    /* Korekcja gamma */
    { static const uint8_t d[16] = {0x02,0x1C,0x07,0x12,0x37,0x32,0x29,0x2D,
                                    0x29,0x25,0x2B,0x39,0x00,0x01,0x03,0x10};
      wr_cmd(CMD_GMCTRP1); wr_data(d, 16); }
    { static const uint8_t d[16] = {0x03,0x1D,0x07,0x06,0x2E,0x2C,0x29,0x2D,
                                    0x2E,0x2E,0x37,0x3F,0x00,0x00,0x02,0x10};
      wr_cmd(CMD_GMCTRN1); wr_data(d, 16); }

    st7735s_set_rotation(ST7735S_DEFAULT_ROTATION);

    wr_cmd(CMD_NORON);
    HAL_Delay(10);
    wr_cmd(CMD_DISPON);
    HAL_Delay(100);

    st7735s_fill_screen(ST_BLACK);
}

void st7735s_set_rotation(st_rotation_t rot)
{
    uint8_t madctl;
    s_rot = rot;

    switch (rot) {
    case ST_ROT_90:
        madctl = MADCTL_MY | MADCTL_MV | MADCTL_BGR;
        s_w = ST7735S_HEIGHT; s_h = ST7735S_WIDTH;
        s_xoff = ST7735S_YOFF; s_yoff = ST7735S_XOFF;
        break;
    case ST_ROT_180:
        madctl = MADCTL_BGR;
        s_w = ST7735S_WIDTH; s_h = ST7735S_HEIGHT;
        s_xoff = ST7735S_XOFF; s_yoff = ST7735S_YOFF;
        break;
    case ST_ROT_270:
        madctl = MADCTL_MX | MADCTL_MV | MADCTL_BGR;
        s_w = ST7735S_HEIGHT; s_h = ST7735S_WIDTH;
        s_xoff = ST7735S_YOFF; s_yoff = ST7735S_XOFF;
        break;
    case ST_ROT_0:
    default:
        madctl = MADCTL_MX | MADCTL_MY | MADCTL_BGR;
        s_w = ST7735S_WIDTH; s_h = ST7735S_HEIGHT;
        s_xoff = ST7735S_XOFF; s_yoff = ST7735S_YOFF;
        break;
    }

    wr_cmd(CMD_MADCTL);
    wr_data8(madctl);
}

uint16_t st7735s_width(void)  { return s_w; }
uint16_t st7735s_height(void) { return s_h; }

/* ------------------------------------------------------------------ */
/* Rysowanie                                                           */
/* ------------------------------------------------------------------ */
void st7735s_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (x >= s_w || y >= s_h || w == 0 || h == 0) {
        return;
    }
    if (x + w > s_w) { w = s_w - x; }
    if (y + h > s_h) { h = s_h - y; }

    set_window(x, y, w, h);

    /* Bufor linii — jeden zapis SPI na wiersz zamiast jednego na piksel. */
    static uint8_t line[ST7735S_HEIGHT * 2];
    const uint8_t hi = (uint8_t)(color >> 8);
    const uint8_t lo = (uint8_t)(color & 0xFFu);
    for (uint16_t i = 0; i < w; i++) {
        line[2 * i]     = hi;
        line[2 * i + 1] = lo;
    }

    dc_data();
    cs_low();
    for (uint16_t row = 0; row < h; row++) {
        spi_tx(line, (uint16_t)(w * 2));
    }
    cs_high();
}

void st7735s_fill_screen(uint16_t color)
{
    st7735s_fill_rect(0, 0, s_w, s_h, color);
}

void st7735s_draw_pixel(uint16_t x, uint16_t y, uint16_t color)
{
    if (x >= s_w || y >= s_h) {
        return;
    }
    set_window(x, y, 1, 1);
    const uint8_t px[2] = { (uint8_t)(color >> 8), (uint8_t)(color & 0xFFu) };
    wr_data(px, 2);
}

void st7735s_draw_hline(uint16_t x, uint16_t y, uint16_t w, uint16_t color)
{
    st7735s_fill_rect(x, y, w, 1, color);
}

void st7735s_draw_vline(uint16_t x, uint16_t y, uint16_t h, uint16_t color)
{
    st7735s_fill_rect(x, y, 1, h, color);
}

void st7735s_draw_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (w == 0 || h == 0) {
        return;
    }
    st7735s_draw_hline(x, y, w, color);
    st7735s_draw_hline(x, (uint16_t)(y + h - 1), w, color);
    st7735s_draw_vline(x, y, h, color);
    st7735s_draw_vline((uint16_t)(x + w - 1), y, h, color);
}

void st7735s_draw_bitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *data)
{
    if (x >= s_w || y >= s_h || data == NULL) {
        return;
    }
    set_window(x, y, w, h);

    static uint8_t line[ST7735S_HEIGHT * 2];
    dc_data();
    cs_low();
    for (uint16_t row = 0; row < h; row++) {
        for (uint16_t col = 0; col < w; col++) {
            const uint16_t c = data[row * w + col];
            line[2 * col]     = (uint8_t)(c >> 8);
            line[2 * col + 1] = (uint8_t)(c & 0xFFu);
        }
        spi_tx(line, (uint16_t)(w * 2));
    }
    cs_high();
}

/* ------------------------------------------------------------------ */
/* Tekst                                                               */
/* ------------------------------------------------------------------ */
void st7735s_draw_char(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, uint8_t size)
{
    if (size == 0) {
        size = 1;
    }
    if (c < 0x20 || c > 0x7E) {
        c = '?';
    }

    const uint8_t *glyph = font5x7[(uint8_t)c - 0x20];
    const uint16_t cw = (uint16_t)(6u * size);   /* 5 kolumn + 1 odstep */
    const uint16_t ch = (uint16_t)(8u * size);   /* 7 wierszy + 1 odstep */

    if (x >= s_w || y >= s_h) {
        return;
    }

    set_window(x, y, cw, ch);

    static uint8_t line[ST7735S_HEIGHT * 2];
    dc_data();
    cs_low();

    for (uint16_t row = 0; row < ch; row++) {
        const uint8_t bit = (uint8_t)(row / size);   /* 0..7 */
        for (uint16_t col = 0; col < cw; col++) {
            const uint8_t gcol = (uint8_t)(col / size);   /* 0..5 */
            bool on = false;
            if (gcol < 5 && bit < 7) {
                on = (glyph[gcol] >> bit) & 0x01u;
            }
            const uint16_t v = on ? fg : bg;
            line[2 * col]     = (uint8_t)(v >> 8);
            line[2 * col + 1] = (uint8_t)(v & 0xFFu);
        }
        spi_tx(line, (uint16_t)(cw * 2));
    }
    cs_high();
}

void st7735s_draw_string(uint16_t x, uint16_t y, const char *s, uint16_t fg, uint16_t bg, uint8_t size)
{
    if (size == 0) {
        size = 1;
    }
    const uint16_t cw = (uint16_t)(6u * size);

    while (*s != '\0') {
        if (x + cw > s_w) {
            break;   /* bez zawijania — UI ma sam pilnowac dlugosci napisu */
        }
        st7735s_draw_char(x, y, *s++, fg, bg, size);
        x = (uint16_t)(x + cw);
    }
}

void st7735s_display_on(bool on)
{
    wr_cmd(on ? CMD_DISPON : CMD_DISPOFF);
}

void st7735s_sleep(bool sleep)
{
    wr_cmd(sleep ? 0x10 : CMD_SLPOUT);
    HAL_Delay(120);
}

#endif /* USE_HAL_DRIVER */

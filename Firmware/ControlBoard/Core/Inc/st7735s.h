/**
 * st7735s.h — sterownik wyswietlacza ST7735S 128x160 (SPI3, tryb TX-only).
 *
 * Piny (plytka STryMon, STM32F411RET6):
 *   SPI3_SCK  = PC10
 *   SPI3_MOSI = PC12
 *   LCD_A0/DC = PC11   (0 = komenda, 1 = dane)
 *   LCD_CS    = PD2    (aktywny niski)
 *   LCD_RESET = PA15   (aktywny niski)
 *
 * SPI: Master, TX-only, CPOL = 0 (Low), CPHA = 0 (1 Edge), 8 bitow, MSB first.
 * Predkosc: ST7735S wyrabia ~15 MHz na zapisie. Przy APB1 = 48 MHz ustaw
 * prescaler 4 -> 12 MHz. Na start warto zaczac od prescalera 32 (1,5 MHz)
 * i podnosic dopiero, gdy obraz jest poprawny.
 */
#ifndef ST7735S_H
#define ST7735S_H

#include <stdbool.h>
#include <stdint.h>

#define ST7735S_WIDTH    128
#define ST7735S_HEIGHT   160

/*
 * Offsety okna pamieci. Panele 128x160 roznia sie wariantem ("red tab" /
 * "green tab" / "black tab") i maja przesunieta ramke. Jesli po pierwszym
 * uruchomieniu obraz jest przesuniety albo widac pasek smieci przy krawedzi
 * — zmien te dwie wartosci. Typowe kombinacje: (0,0), (2,1), (2,3), (1,2).
 *
 * UWAGA przy obrocie o 90 stopni: offsety tez sie zamieniaja rolami
 * (st7735s_set_rotation robi to samo), wiec te stale opisuja ZAWSZE panel
 * w orientacji naturalnej 128x160, nie biezacy uklad ekranu.
 */
#ifndef ST7735S_XOFF
#define ST7735S_XOFF     0
#endif
#ifndef ST7735S_YOFF
#define ST7735S_YOFF     0
#endif

/* Kolory RGB565 */
#define ST_BLACK    0x0000
#define ST_WHITE    0xFFFF
#define ST_RED      0xF800
#define ST_GREEN    0x07E0
#define ST_BLUE     0x001F
#define ST_YELLOW   0xFFE0
#define ST_CYAN     0x07FF
#define ST_MAGENTA  0xF81F
#define ST_GREY     0x8410

static inline uint16_t st_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
}

typedef enum {
    ST_ROT_0 = 0,   /* 128x160, portret */
    ST_ROT_90,      /* 160x128, poziomo */
    ST_ROT_180,
    ST_ROT_270,
} st_rotation_t;

/*
 * Orientacja ustawiana przez st7735s_init(). ST_ROT_90 = obraz obrocony
 * o 90 stopni, ekran roboczy 160x128 — wymaganie zespolu z 12.09.2026.
 * Jesli obraz wyjdzie obrocony w druga strone (zalezy od tego, ktora
 * krawedzia panel jest wlutowany), zmien na ST_ROT_270 — nic wiecej
 * w kodzie nie wymaga zmiany, UI liczy wszystko od st7735s_width()/height().
 */
#ifndef ST7735S_DEFAULT_ROTATION
#define ST7735S_DEFAULT_ROTATION  ST_ROT_270   /* 90 + 180 stopni: wyswietlacz zamontowany do gory nogami */
#endif

/** Pelna sekwencja startowa. Wolaj raz, po inicjalizacji SPI3 i GPIO. */
void st7735s_init(void);

void st7735s_set_rotation(st_rotation_t rot);
uint16_t st7735s_width(void);
uint16_t st7735s_height(void);

void st7735s_fill_screen(uint16_t color);
void st7735s_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void st7735s_draw_pixel(uint16_t x, uint16_t y, uint16_t color);
void st7735s_draw_hline(uint16_t x, uint16_t y, uint16_t w, uint16_t color);
void st7735s_draw_vline(uint16_t x, uint16_t y, uint16_t h, uint16_t color);
void st7735s_draw_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);

/** Bitmapa RGB565, w*h pikseli, kolejnosc wierszami. */
void st7735s_draw_bitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *data);

/* Tekst — font 5x7, skalowalny calkowicie (size = 1, 2, 3...) */
void st7735s_draw_char(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, uint8_t size);
void st7735s_draw_string(uint16_t x, uint16_t y, const char *s, uint16_t fg, uint16_t bg, uint8_t size);

/** Sterowanie usypianiem panelu — przyda sie przy pomiarach poboru pradu. */
void st7735s_display_on(bool on);
void st7735s_sleep(bool sleep);

#endif /* ST7735S_H */

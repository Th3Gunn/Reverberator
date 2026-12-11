#include "ui_input.h"

#include <string.h>

/* ================================================================== */
/* Enkoder                                                             */
/* ================================================================== */
/*
 * Tablica przejsc: indeks = (poprzedni_stan << 2) | biezacy_stan,
 * gdzie stan = (A << 1) | B. Wartosci 0 to przejscia niemozliwe
 * (odbicie styku albo zgubiona cwiartka) — sa ignorowane, dzieki czemu
 * dekoder nie gubi pozycji przy drganiach.
 */
static const int8_t enc_table[16] = {
     0, -1, +1,  0,
    +1,  0,  0, -1,
    -1,  0,  0, +1,
     0, +1, -1,  0,
};

void ui_enc_init(ui_enc_t *e, int8_t steps_per_detent)
{
    e->prev  = 0;
    e->accum = 0;
    e->steps_per_detent = (steps_per_detent > 0) ? steps_per_detent : 4;
}

int8_t ui_enc_update(ui_enc_t *e, bool a, bool b)
{
    const uint8_t cur = (uint8_t)((a ? 2u : 0u) | (b ? 1u : 0u));

    if (cur == e->prev) {
        return 0;
    }

    const int8_t dir = enc_table[((e->prev & 0x03u) << 2) | cur];
    e->prev = cur;

    if (dir == 0) {
        return 0;   /* przejscie niedozwolone — drganie styku */
    }

    e->accum = (int8_t)(e->accum + dir);

    if (e->accum >= e->steps_per_detent) {
        e->accum = 0;
        return +1;
    }
    if (e->accum <= -e->steps_per_detent) {
        e->accum = 0;
        return -1;
    }
    return 0;
}

/* ================================================================== */
/* Przycisk                                                            */
/* ================================================================== */
void ui_btn_init(ui_btn_t *b, uint16_t long_ms)
{
    memset(b, 0, sizeof(*b));
    b->long_ms = (long_ms != 0) ? long_ms : 800u;
}

ui_btn_event_t ui_btn_update(ui_btn_t *b, bool raw_pressed)
{
    /* 8 kolejnych zgodnych probek (8 ms przy wywolaniu co 1 ms) = stan pewny. */
    b->shift = (uint8_t)((b->shift << 1) | (raw_pressed ? 1u : 0u));

    ui_btn_event_t ev = UI_BTN_NONE;

    if (b->shift == 0xFFu && !b->stable) {
        b->stable    = true;
        b->held_ms   = 0;
        b->long_sent = false;
        ev = UI_BTN_PRESS;
    } else if (b->shift == 0x00u && b->stable) {
        b->stable = false;
        ev = UI_BTN_RELEASE;
    }

    if (b->stable) {
        if (b->held_ms < 0xFFFFu) {
            b->held_ms++;
        }
        if (!b->long_sent && b->held_ms >= b->long_ms) {
            b->long_sent = true;
            ev = UI_BTN_LONG;
        }
    }

    return ev;
}

/* ================================================================== */
/* Potencjometr                                                        */
/* ================================================================== */
void ui_pot_init(ui_pot_t *p, uint8_t shift, uint16_t hysteresis)
{
    memset(p, 0, sizeof(*p));
    p->shift      = (shift != 0) ? shift : 4u;
    p->hysteresis = (hysteresis != 0) ? hysteresis : 8u;
}

bool ui_pot_update(ui_pot_t *p, uint16_t raw)
{
    if (!p->primed) {
        /* Pierwsza probka: nie filtruj, zeby nie bylo najazdu od zera. */
        p->primed = true;
        p->acc    = (int32_t)raw << p->shift;
        p->value  = raw;
        return true;
    }

    /* IIR jednobiegunowy: acc -= acc>>shift; acc += x;  y = acc >> shift */
    p->acc = p->acc - (p->acc >> p->shift) + (int32_t)raw;

    const int32_t filtered = p->acc >> p->shift;
    const int32_t diff     = filtered - (int32_t)p->value;
    const int32_t adiff    = (diff < 0) ? -diff : diff;

    if (adiff > (int32_t)p->hysteresis) {
        p->value = (uint16_t)filtered;
        return true;
    }
    return false;
}

int32_t ui_pot_scale(uint16_t value, int32_t out_min, int32_t out_max)
{
    const int32_t span = out_max - out_min;
    return out_min + (((int32_t)value * span) + 2047) / 4095;
}

/* ================================================================== */
/* Warstwa sprzetowa                                                   */
/* ================================================================== */
/*
 * Ten blok jest jedynym miejscem zaleznym od HAL-a i od konkretnej plytki.
 * Jesli CubeMX wygeneruje inne nazwy etykiet, popraw tylko makra ponizej.
 */
#ifdef USE_HAL_DRIVER

#include "main.h"

/* Plytka UI_PCB: enkoder A=PB1, B=PB10, przycisk PB2 (stan domyslny niski,
   wiec aktywny wysoki). Kanaly, ktorych na plytce nie ma, maja port NULL. */
#if UI_HW_UIPCB
static GPIO_TypeDef *const enc_a_port[UI_ENC_COUNT] = { GPIOB, NULL, NULL };
static const uint16_t      enc_a_pin [UI_ENC_COUNT] = { GPIO_PIN_1, 0, 0 };
static GPIO_TypeDef *const enc_b_port[UI_ENC_COUNT] = { GPIOB, NULL, NULL };
static const uint16_t      enc_b_pin [UI_ENC_COUNT] = { GPIO_PIN_10, 0, 0 };

/* Trzy przyciski nozne (PC0, PC1, PC2) zwieraja do masy. Przycisk przy
   enkoderze (PB2) NIE jest czytany — nie przelacza presetow. */
static GPIO_TypeDef *const btn_port[UI_BTN_COUNT] = { GPIOC, GPIOC, GPIOC };
static const uint16_t      btn_pin [UI_BTN_COUNT] = { GPIO_PIN_0, GPIO_PIN_1, GPIO_PIN_2 };
/* 1 = wcisniety to stan niski (pull-up), 0 = wysoki (pull-down) */
static const uint8_t       btn_active_low[UI_BTN_COUNT] = { 1, 1, 1 };

/* Przycisk przy enkoderze: PB2, stan domyslny niski, wiec aktywny wysoki. */
static GPIO_TypeDef *const encbtn_port = GPIOB;
static const uint16_t      encbtn_pin  = GPIO_PIN_2;
static const uint8_t       encbtn_active_low = 0;
#else
/* Pelny panel: 3 enkodery i 3 przyciski zwierajace do masy (stara mapa). */
static GPIO_TypeDef *const enc_a_port[UI_ENC_COUNT] = { GPIOB, GPIOB, GPIOB };
static const uint16_t      enc_a_pin [UI_ENC_COUNT] = { GPIO_PIN_1, GPIO_PIN_2, GPIO_PIN_10 };
static GPIO_TypeDef *const enc_b_port[UI_ENC_COUNT] = { GPIOC, GPIOC, GPIOC };
static const uint16_t      enc_b_pin [UI_ENC_COUNT] = { GPIO_PIN_8, GPIO_PIN_7, GPIO_PIN_6 };

static GPIO_TypeDef *const btn_port[UI_BTN_COUNT] = { GPIOC, GPIOC, GPIOC };
static const uint16_t      btn_pin [UI_BTN_COUNT] = { GPIO_PIN_0, GPIO_PIN_1, GPIO_PIN_2 };
static const uint8_t       btn_active_low[UI_BTN_COUNT] = { 1, 1, 1 };

static GPIO_TypeDef *const encbtn_port = NULL;
static const uint16_t      encbtn_pin  = 0;
static const uint8_t       encbtn_active_low = 0;
#endif

static ui_btn_t s_encbtn;
static volatile ui_btn_event_t s_encbtn_event;

static ui_enc_t s_enc[UI_ENC_COUNT];
static ui_btn_t s_btn[UI_BTN_COUNT];
static ui_pot_t s_pot[UI_POT_COUNT];

static const volatile uint16_t *s_adc;

static volatile int8_t         s_enc_accum[UI_ENC_COUNT];
static volatile ui_btn_event_t s_btn_event[UI_BTN_COUNT];
static volatile bool           s_pot_changed[UI_POT_COUNT];

/* Bufor DMA dla ui_input_start_adc(). Musi zyc tak dlugo jak DMA. */
extern ADC_HandleTypeDef hadc1;
static volatile uint16_t s_adc_dma[UI_POT_COUNT];

bool ui_input_start_adc(void)
{
    /*
     * Kolejnosc jest wazna: najpierw wskaz bufor modulowi, potem odpal DMA.
     * Odwrotnie przez chwile leciałyby konwersje do bufora, ktorego nikt
     * nie czyta, a pierwszy odczyt trafilby na niezainicjowane dane.
     */
    ui_input_init(s_adc_dma);

    const HAL_StatusTypeDef st =
        HAL_ADC_Start_DMA(&hadc1, (uint32_t *)s_adc_dma, UI_POT_COUNT);

    /*
     * Circular DMA wypelnia bufor sam, a kod tylko go czyta. Przerwania TC/HT
     * przy ciaglym skanie 3 kanalow (ok. 12 us) to ponad 150 tys. wywolan na
     * sekunde na priorytecie 0 — dusza petle glowna i SysTick.
     */
    HAL_NVIC_DisableIRQ(DMA2_Stream0_IRQn);

    return st == HAL_OK;
}

uint16_t ui_input_adc_raw(uint8_t idx)
{
    return (idx < UI_POT_COUNT && s_adc != NULL) ? s_adc[idx] : 0u;
}

void ui_input_init(const volatile uint16_t *adc_dma)
{
    s_adc = adc_dma;

    /* Tryb i podciagniecia ustawiamy tu, zeby nie zalezaly od CubeMX.
       Linie enkodera idzie z 74HC14, wiec bez pull. */
    for (int i = 0; i < UI_BTN_COUNT; i++) {
        if (btn_port[i] == NULL) {
            continue;
        }
        GPIO_InitTypeDef gi = {0};
        gi.Pin  = btn_pin[i];
        gi.Mode = GPIO_MODE_INPUT;
        gi.Pull = btn_active_low[i] ? GPIO_PULLUP : GPIO_PULLDOWN;
        HAL_GPIO_Init(btn_port[i], &gi);
    }
    if (encbtn_port != NULL) {
        GPIO_InitTypeDef gi = {0};
        gi.Pin  = encbtn_pin;
        gi.Mode = GPIO_MODE_INPUT;
        gi.Pull = encbtn_active_low ? GPIO_PULLUP : GPIO_PULLDOWN;
        HAL_GPIO_Init(encbtn_port, &gi);
    }
    ui_btn_init(&s_encbtn, 800);
    s_encbtn_event = UI_BTN_NONE;
    for (int i = 0; i < UI_ENC_COUNT; i++) {
        if (enc_a_port[i] == NULL) {
            continue;
        }
        GPIO_InitTypeDef gi = {0};
        gi.Mode = GPIO_MODE_INPUT;
        gi.Pull = GPIO_NOPULL;
        gi.Pin  = enc_a_pin[i];
        HAL_GPIO_Init(enc_a_port[i], &gi);
        gi.Pin  = enc_b_pin[i];
        HAL_GPIO_Init(enc_b_port[i], &gi);
    }

    for (int i = 0; i < UI_ENC_COUNT; i++) {
        ui_enc_init(&s_enc[i], 4);
        s_enc_accum[i] = 0;
    }
    for (int i = 0; i < UI_BTN_COUNT; i++) {
        ui_btn_init(&s_btn[i], 800);
        s_btn_event[i] = UI_BTN_NONE;
    }
    for (int i = 0; i < UI_POT_COUNT; i++) {
        ui_pot_init(&s_pot[i], 4, 8);
        s_pot_changed[i] = false;
    }
}

void ui_input_poll_1ms(void)
{
    for (int i = 0; i < UI_ENC_COUNT; i++) {
        if (enc_a_port[i] == NULL) {
            continue;
        }
        const bool a = (HAL_GPIO_ReadPin(enc_a_port[i], enc_a_pin[i]) == GPIO_PIN_SET);
        const bool b = (HAL_GPIO_ReadPin(enc_b_port[i], enc_b_pin[i]) == GPIO_PIN_SET);
        const int8_t d = ui_enc_update(&s_enc[i], a, b);
        if (d != 0) {
            s_enc_accum[i] = (int8_t)(s_enc_accum[i] + d);
        }
    }

    for (int i = 0; i < UI_BTN_COUNT; i++) {
        if (btn_port[i] == NULL) {
            continue;
        }
        const GPIO_PinState lvl = HAL_GPIO_ReadPin(btn_port[i], btn_pin[i]);
        const bool pressed = btn_active_low[i] ? (lvl == GPIO_PIN_RESET)
                                               : (lvl == GPIO_PIN_SET);
        const ui_btn_event_t ev = ui_btn_update(&s_btn[i], pressed);
        if (ev != UI_BTN_NONE) {
            s_btn_event[i] = ev;
        }
    }

    if (encbtn_port != NULL) {
        const GPIO_PinState lvl = HAL_GPIO_ReadPin(encbtn_port, encbtn_pin);
        const bool pressed = encbtn_active_low ? (lvl == GPIO_PIN_RESET)
                                               : (lvl == GPIO_PIN_SET);
        const ui_btn_event_t ev = ui_btn_update(&s_encbtn, pressed);
        if (ev != UI_BTN_NONE) {
            s_encbtn_event = ev;
        }
    }

    if (s_adc != NULL) {
        for (int i = 0; i < UI_POT_COUNT; i++) {
            if (ui_pot_update(&s_pot[i], s_adc[i])) {
                s_pot_changed[i] = true;
            }
        }
    }
}

void ui_input_get(ui_input_state_t *out)
{
    const uint32_t primask = __get_PRIMASK();
    __disable_irq();

    for (int i = 0; i < UI_ENC_COUNT; i++) {
        out->enc_delta[i] = s_enc_accum[i];
        s_enc_accum[i]    = 0;
    }
    for (int i = 0; i < UI_BTN_COUNT; i++) {
        out->btn_event[i] = s_btn_event[i];
        s_btn_event[i]    = UI_BTN_NONE;
        out->btn_held[i]  = ui_btn_is_held(&s_btn[i]);
    }
    out->enc_btn_event = s_encbtn_event;
    s_encbtn_event     = UI_BTN_NONE;
    out->enc_btn_held  = ui_btn_is_held(&s_encbtn);
    for (int i = 0; i < UI_POT_COUNT; i++) {
        out->pot[i]         = ui_pot_value(&s_pot[i]);
        out->pot_changed[i] = s_pot_changed[i];
        out->pot_valid[i]   = ui_pot_primed(&s_pot[i]);
        s_pot_changed[i]    = false;
    }

    __set_PRIMASK(primask);
}

#endif /* USE_HAL_DRIVER */

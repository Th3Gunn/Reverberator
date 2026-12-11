#include "hc595.h"

/* ================================================================== */
/* Sekwencer startowy — czysta logika, dziala tez na PC                 */
/* ================================================================== */
void hc595_seq_init(hc595_seq_t *s)
{
    s->phase      = HC595_BOOT_RESET_HOLD;
    s->elapsed_ms = 0;
    s->value      = HC595_PATTERN_MUTED;   /* QE = 0: DAC wyciszony      */
    s->qh_prime   = false;                 /* reset PCM1804 wcisniety    */
    s->pending    = true;                  /* wystaw to od razu          */
}

void hc595_seq_tick(hc595_seq_t *s, uint32_t dt_ms)
{
    if (s->phase == HC595_BOOT_READY) {
        return;
    }

    s->elapsed_ms += dt_ms;

    switch (s->phase) {

    case HC595_BOOT_RESET_HOLD:
        if (s->elapsed_ms >= HC595_RESET_HOLD_MS) {
            /* Zegar zdazyl sie ustabilizowac — zwalniamy reset ADC.
               DAC zostaje wyciszony jeszcze chwile. */
            s->phase      = HC595_BOOT_UNMUTE_WAIT;
            s->elapsed_ms = 0;
            s->qh_prime   = true;
            s->value      = HC595_PATTERN_MUTED;
            s->pending    = true;
        }
        break;

    case HC595_BOOT_UNMUTE_WAIT:
        if (s->elapsed_ms >= HC595_UNMUTE_DELAY_MS) {
            s->phase      = HC595_BOOT_READY;
            s->elapsed_ms = 0;
            s->qh_prime   = true;
            s->value      = HC595_PATTERN_RUN;   /* QE = 1: odciszenie */
            s->pending    = true;
        }
        break;

    default:
        break;
    }
}

bool hc595_seq_take(hc595_seq_t *s, uint8_t *value, bool *qh_prime)
{
    if (!s->pending) {
        return false;
    }
    if (value != NULL) {
        *value = s->value;
    }
    if (qh_prime != NULL) {
        *qh_prime = s->qh_prime;
    }
    s->pending = false;
    return true;
}

/* ================================================================== */
/* Warstwa sprzetowa                                                   */
/* ================================================================== */
#ifdef USE_HAL_DRIVER

#include "main.h"

static uint8_t     s_value    = HC595_PATTERN_MUTED;
static bool        s_qh_prime = false;
static hc595_seq_t s_seq;

static inline void pin(GPIO_TypeDef *port, uint16_t p, bool high)
{
    HAL_GPIO_WritePin(port, p, high ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/** Jedno zbocze zegara: bit wchodzi do rejestru na zboczu rosnacym SRCLK. */
static void shift_bit(bool bit)
{
    pin(VOL_SER_GPIO_Port, VOL_SER_Pin, bit);
    /* Opoznien nie ma: HAL_GPIO_WritePin trwa dluzej niz 20 ns wymagane
       przez 74HC595 przy 3,3 V. */
    pin(VOL_SRCLK_GPIO_Port, VOL_SRCLK_Pin, true);
    pin(VOL_SRCLK_GPIO_Port, VOL_SRCLK_Pin, false);
}

static void latch(void)
{
    /* Dopiero zbocze rosnace RCLK przenosi rejestr przesuwny na wyjscia. */
    pin(VOL_RCLK_GPIO_Port, VOL_RCLK_Pin, true);
    pin(VOL_RCLK_GPIO_Port, VOL_RCLK_Pin, false);
}

void hc595_write(uint8_t value, bool qh_prime)
{
    /* a) osiem bitow wartosci, MSB pierwszy -> po zatrzasnieciu QA..QH */
    uint8_t b = value;
    for (uint8_t i = 0; i < 8u; i++) {
        shift_bit((b & 0x80u) != 0u);
        b = (uint8_t)(b << 1);
    }
    latch();

    /*
     * b) osiem bitow qh_prime BEZ zatrzasku. Po osmiu przesunieciach ostatni
     *    stopien rejestru (czyli QH') trzyma qh_prime, a zatrzasniete
     *    QA..QH nadal pokazuja `value`. Patrz opis w hc595.h — QH' nie jest
     *    wyjsciem zatrzaskowym i inaczej sie go nie ustawi.
     *
     *    Wszystkie osiem bitow ma te sama wartosc celowo: gdyby kiedykolwiek
     *    doszlo do przypadkowego zatrzasku, wyjscia przyjma jednorodny stan,
     *    a nie losowy wzorzec.
     */
    for (uint8_t i = 0; i < 8u; i++) {
        shift_bit(qh_prime);
    }

    s_value    = value;
    s_qh_prime = qh_prime;
}

void hc595_init(void)
{
    pin(VOL_SER_GPIO_Port,   VOL_SER_Pin,   false);
    pin(VOL_SRCLK_GPIO_Port, VOL_SRCLK_Pin, false);
    pin(VOL_RCLK_GPIO_Port,  VOL_RCLK_Pin,  false);

    /*
     * Reset PCM1804 ma byc wcisniety jak najszybciej po wlaczeniu zasilania,
     * dlatego pierwszy zapis idzie tutaj, a nie z petli glownej.
     */
    hc595_seq_init(&s_seq);

    uint8_t v;
    bool    q;
    if (hc595_seq_take(&s_seq, &v, &q)) {
        hc595_write(v, q);
    }
}

void hc595_tick_1ms(void)
{
    hc595_seq_tick(&s_seq, 1u);
}

bool hc595_service(void)
{
    uint8_t v;
    bool    q;

    if (!hc595_seq_take(&s_seq, &v, &q)) {
        return false;
    }
    hc595_write(v, q);
    return true;
}

/* s_seq pisze SysTick, czyta petla glowna — czytamy przez volatile, zeby
   kompilator nie mogl zbuforowac fazy w rejestrze. */
bool hc595_ready(void)
{
    return ((const volatile hc595_seq_t *)&s_seq)->phase == HC595_BOOT_READY;
}

uint8_t hc595_phase(void)
{
    return (uint8_t)((const volatile hc595_seq_t *)&s_seq)->phase;
}

uint32_t hc595_elapsed_ms(void)
{
    return ((const volatile hc595_seq_t *)&s_seq)->elapsed_ms;
}

void hc595_write_byte(uint8_t value)
{
    hc595_write(value, s_qh_prime);
}

void hc595_set_bit(uint8_t bit, bool value)
{
    if (bit > 7u) {
        return;
    }
    const uint8_t mask = (uint8_t)(1u << bit);
    hc595_write(value ? (uint8_t)(s_value | mask)
                      : (uint8_t)(s_value & (uint8_t)~mask),
                s_qh_prime);
}

uint8_t hc595_last_value(void)
{
    return s_value;
}

bool hc595_last_qh_prime(void)
{
    return s_qh_prime;
}

#endif /* USE_HAL_DRIVER */

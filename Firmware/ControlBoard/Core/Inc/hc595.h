/**
 * hc595.h — rejestr przesuwny 74HC595: konfiguracja trybu ADC/DAC
 *           ORAZ sekwencja startowa toru audio (punkt 8).
 *
 * Piny:
 *   SER   = PA1   dane szeregowe
 *   SRCLK = PA4   zegar rejestru (bit wchodzi na zboczu rosnacym)
 *   RCLK  = PA0   zatrzask (przepisuje rejestr przesuwny na wyjscia QA..QH)
 *
 * Sterowanie programowe, nie SPI. Te trzy piny nie sa pinami SPI1 (SPI1 na
 * F411 to PA5 i PA7), a przy osmiu zboczach na bajt nie ma to znaczenia.
 *
 * === CO SIE ZMIENILO 12.09.2026 — TO NIE JEST JUZ UKLAD AWARYJNY ===
 * Wczesniejsza wersja tego modulu celowo niczego nie wysylala, bo domyslna
 * konfiguracja ADC/DAC pochodzi z rezystorow podciagajacych na wyjsciach 595.
 * To przestalo wystarczac: wyjscie **QH' (pin 9, wyjscie przeniesienia)**
 * zostalo podlaczone pod **pin resetu PCM1804**, a PCM1804 wymaga stabilnego
 * zegara ZANIM reset zostanie zwolniony. Dlatego firmware MUSI przy starcie:
 *
 *   1. trzymac QH' w stanie niskim przez kilka sekund (reset ADC wciaz
 *      wcisniety, zegar ma czas sie ustabilizowac), potem podniesc go;
 *   2. trzymac QE w stanie niskim (soft mute DAC — inaczej przy starcie
 *      strzela w glosnikach), a po chwili podniesc;
 *   3. pozostale wyjscia ustawic tak: QA..QH = 0001x001 (x = QE, sterowane sekwencja).
 *
 * === JAK STEROWAC QH', KTORE NIE JEST ZWYKLYM WYJSCIEM ===
 * QH' to wyjscie 8. stopnia **rejestru przesuwnego**, a nie rejestru
 * zatrzaskowego. Pokazuje bit, ktory aktualnie siedzi w ostatnim stopniu
 * przesuwnym — czyli bit wsuniety jako PIERWSZY z ostatnich osmiu.
 * Przy zwyklym zapisie bajtu QH' = bit 7, wiec nie da sie go ustawic
 * niezaleznie od QH jednym zapisem. hc595_write() robi to tak:
 *
 *   a) wsuwa 8 bitow wartosci i zatrzaskuje je RCLK  -> QA..QH = value
 *   b) wsuwa jeszcze 8 bitow o wartosci qh_prime, BEZ RCLK
 *      -> ostatni stopien przesuwny (a wiec QH') = qh_prime,
 *         a zatrzasnietych wyjsc QA..QH to nie rusza
 *
 * Konsekwencja: **kazdy zapis wartosci ustawia tez QH'**, dlatego obie
 * rzeczy podaje sie razem w jednym wywolaniu. Nie da sie zmienic QA..QH
 * "nie ruszajac" QH'.
 *
 * === MAPA WYJSC ===
 * QE  = soft mute DAC (0 = wyciszony)
 * QH' = reset PCM1804 (0 = reset wcisniety)
 * Pozostale bity to piny trybu pracy ADC/DAC; ich znaczenie nie jest znane
 * i dlatego trzyma je wzorzec HC595_PATTERN_* zgodny z podciagnieciami.
 */
#ifndef HC595_H
#define HC595_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Numery bitow: bit N wartosci laduje na wyjsciu Q(N), QA = bit 0 --- */
#define HC595_BIT_QA  0u
#define HC595_BIT_QB  1u
#define HC595_BIT_QC  2u
#define HC595_BIT_QD  3u
#define HC595_BIT_QE  4u   /* soft mute DAC */
#define HC595_BIT_QF  5u
#define HC595_BIT_QG  6u
#define HC595_BIT_QH  7u

/*
 * QA..QH = 0001x001 (kolejnosc jak w notatce kolegi, od QA do QH), czyli
 * QA=0 QB=0 QC=0 QD=1 QE=x QF=0 QG=0 QH=1. Po przelozeniu na bity bajtu
 * (QA = bit 0) wychodzi 0x88 z QE = 0 i 0x98 z QE = 1.
 */
#define HC595_PATTERN_MUTED   0x88u   /* QE = 0 — DAC wyciszony */
#define HC595_PATTERN_RUN     0x98u   /* QE = 1 — normalna praca */

/* --- Czasy sekwencji startowej --------------------------------------- */
/* "Kilka sekund" z notatki. 3 s to kompromis: PCM1804 potrzebuje ulamka
   sekundy, ale nie ma powodu sciskac tego przy wlaczaniu urzadzenia. */
#define HC595_RESET_HOLD_MS    3000u
/* Odstep miedzy zwolnieniem resetu ADC i zdjeciem soft mute z DAC. */
#define HC595_UNMUTE_DELAY_MS   300u

/* ==================================================================== */
/* Sekwencer startowy — czysta logika, bez HAL-a (testowalny na PC)      */
/* ==================================================================== */
typedef enum {
    HC595_BOOT_RESET_HOLD = 0,  /* QH' = 0, QE = 0 — reset ADC + mute DAC */
    HC595_BOOT_UNMUTE_WAIT,     /* QH' = 1, QE = 0 — ADC wystartowal      */
    HC595_BOOT_READY,           /* QH' = 1, QE = 1 — tor audio gra        */
} hc595_boot_phase_t;

typedef struct {
    hc595_boot_phase_t phase;
    uint32_t           elapsed_ms;
    uint8_t            value;     /* co ma byc zatrzasniete na QA..QH */
    bool               qh_prime;  /* co ma byc na QH' (reset PCM1804) */
    bool               pending;   /* jest zmiana do wystawienia na piny */
} hc595_seq_t;

/** Stan poczatkowy: reset ADC wcisniety, DAC wyciszony, zapis do wykonania. */
void hc595_seq_init(hc595_seq_t *s);

/**
 * Postep sekwencji. Nie dotyka sprzetu — tylko przelicza faze i ustawia
 * `pending`, gdy wyjscia powinny sie zmienic.
 * @param dt_ms czas od poprzedniego wywolania (zwykle 1)
 */
void hc595_seq_tick(hc595_seq_t *s, uint32_t dt_ms);

/**
 * Pobiera zmiane do wystawienia i zdejmuje flage `pending`.
 * @return false, gdy nie ma nic nowego do zapisania
 */
bool hc595_seq_take(hc595_seq_t *s, uint8_t *value, bool *qh_prime);

static inline bool hc595_seq_ready(const hc595_seq_t *s)
{
    return s->phase == HC595_BOOT_READY;
}

/* ==================================================================== */
/* Warstwa sprzetowa                                                    */
/* ==================================================================== */
#ifdef USE_HAL_DRIVER

/**
 * Ustawia piny SER/SRCLK/RCLK i NATYCHMIAST wystawia stan startowy
 * (reset PCM1804 wcisniety, DAC wyciszony) — im szybciej po wlaczeniu
 * zasilania, tym lepiej. Uruchamia tez sekwencer.
 */
void hc595_init(void);

/** Wolaj co 1 ms (z SysTicka). Sam nie rusza GPIO — tylko liczy czas. */
void hc595_tick_1ms(void);

/**
 * Wystawia na piny to, co przygotowal sekwencer. Wolaj z petli glownej —
 * bitbang (16 zboczy zegara) nie ma po co siedziec w przerwaniu.
 * @return true, gdy faktycznie cos zapisano
 */
bool hc595_service(void);

/** true, gdy sekwencja startowa sie zakonczyla (tor audio odciszony). */
bool hc595_ready(void);

/** Do ekranu diagnostycznego: numer fazy sekwencji i czas w tej fazie. */
uint8_t  hc595_phase(void);
uint32_t hc595_elapsed_ms(void);

/**
 * Zapis: `value` na zatrzasnietych QA..QH, `qh_prime` na QH'.
 * Patrz naglowek — QH' zawsze ustawia sie razem z wartoscia.
 */
void hc595_write(uint8_t value, bool qh_prime);

/** Jak hc595_write(), zachowujac dotychczasowy stan QH'. */
void hc595_write_byte(uint8_t value);

/** Zmienia jeden bit ostatnio zapisanej wartosci. @param bit 0..7 */
void hc595_set_bit(uint8_t bit, bool value);

/** Ostatnia wartosc podana przez ten modul. */
uint8_t hc595_last_value(void);

/** Ostatni stan QH' (reset PCM1804: false = reset wcisniety). */
bool hc595_last_qh_prime(void);

#endif /* USE_HAL_DRIVER */

#endif /* HC595_H */

/**
 * ui_input.h — wejscia interfejsu uzytkownika STryMon:
 *   3 enkodery obrotowe, 3 przyciski, 3 potencjometry.
 *
 * Rdzen (dekodery i filtry) jest czystą logiką bez HAL-a — mozna go
 * przetestowac na PC, podajac sztuczne przebiegi. Warstwa sprzetowa
 * (ui_input_init / ui_input_poll_1ms) jest na dole pliku .c i to jedyne
 * miejsce, ktore dotyka GPIO.
 *
 * Mapa pinow (STM32F411RET6, plytka STryMon):
 *   ENC1 A=PB1  B=PC8      BUTTON1 = PC0     POT1 = PC4 (ADC1_IN14)
 *   ENC2 A=PB2  B=PC7      BUTTON2 = PC1     POT2 = PC5 (ADC1_IN15)
 *   ENC3 A=PB10 B=PC6      BUTTON3 = PC2     POT3 = PB0 (ADC1_IN8)
 *
 * UI_HW_UIPCB = 1: plytka UI_PCB, jeden enkoder (A=PB1, B=PB10); presety i bank = trzy przyciski nozne PC0..PC2.
 *
 * UWAGA — konflikt EXTI: PB1<->PC1 to ta sama linia EXTI1, PB2<->PC2 to
 * EXTI2. Dlatego przyciski sa odpytywane programowo (polling z SysTick),
 * a nie przez przerwania. Enkodery tez dzialaja w tym samym pollingu 1 ms
 * — plytka ma sprzetowe filtry RC + 74HC14, wiec 1 kHz w zupelnosci
 * wystarcza (typowy enkoder reczny to < 200 zboczy/s).
 */
#ifndef UI_INPUT_H
#define UI_INPUT_H

#include <stdbool.h>
#include <stdint.h>

/* 1 = plytka UI_PCB (1 enkoder + 1 przycisk), 0 = pelny panel 3+3 */
#ifndef UI_HW_UIPCB
#define UI_HW_UIPCB    1
#endif

#define UI_ENC_COUNT   3
#define UI_BTN_COUNT   3
#define UI_POT_COUNT   3

/* ------------------------------------------------------------------ */
/* Enkoder — dekoder kwadraturowy z tablica przejsc Graya               */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t prev;             /* poprzedni stan (A<<1)|B */
    int8_t  accum;            /* akumulator cwiartek */
    int8_t  steps_per_detent; /* zwykle 4; dla enkoderow 2-fazowych 2 */
} ui_enc_t;

void ui_enc_init(ui_enc_t *e, int8_t steps_per_detent);

/** Podaj biezace poziomy A i B. Zwraca -1, 0 lub +1 (pelny zaskok). */
int8_t ui_enc_update(ui_enc_t *e, bool a, bool b);

/* ------------------------------------------------------------------ */
/* Przycisk — debounce + zdarzenia (krotkie / dlugie przytrzymanie)      */
/* ------------------------------------------------------------------ */
typedef enum {
    UI_BTN_NONE = 0,
    UI_BTN_PRESS,        /* zaraz po zdebouncowanym wcisnieciu */
    UI_BTN_RELEASE,
    UI_BTN_LONG,         /* po przekroczeniu progu przytrzymania */
} ui_btn_event_t;

typedef struct {
    uint8_t  shift;        /* rejestr przesuwny debounce'u */
    bool     stable;       /* stan zdebouncowany: true = wcisniety */
    bool     long_sent;
    uint16_t held_ms;
    uint16_t long_ms;      /* prog dlugiego przytrzymania, np. 800 */
} ui_btn_t;

void ui_btn_init(ui_btn_t *b, uint16_t long_ms);

/** Wolaj co 1 ms. @param raw_pressed stan po uwzglednieniu polaryzacji. */
ui_btn_event_t ui_btn_update(ui_btn_t *b, bool raw_pressed);

static inline bool ui_btn_is_held(const ui_btn_t *b) { return b->stable; }

/* ------------------------------------------------------------------ */
/* Potencjometr — filtr IIR + histereza                                 */
/* ------------------------------------------------------------------ */
/*
 * Bez histerezy ostatnie 1-2 bity ADC ciagle drgaja i wartosc na LCD
 * miga, a do H723 leca setki niepotrzebnych ramek PARAM_SET.
 * Filtr: y += (x - y) >> shift  (IIR jednobiegunowy, staloprzecinkowy).
 */
typedef struct {
    int32_t  acc;        /* akumulator w formacie Q<shift> */
    uint16_t value;      /* wartosc wyjsciowa 0..4095, po histerezie */
    uint8_t  shift;      /* sila filtru, np. 4 */
    uint16_t hysteresis; /* np. 8 LSB */
    bool     primed;
} ui_pot_t;

void ui_pot_init(ui_pot_t *p, uint8_t shift, uint16_t hysteresis);

/**
 * Podaj surowa probke z ADC (0..4095).
 * @return true, gdy wartosc wyjsciowa faktycznie sie zmienila — tylko
 *         wtedy warto odswiezyc LCD i wyslac PARAM_SET.
 */
bool ui_pot_update(ui_pot_t *p, uint16_t raw);

static inline uint16_t ui_pot_value(const ui_pot_t *p) { return p->value; }

/**
 * Czy ten potencjometr dostal juz chocz jedna probke z ADC. Do momentu, gdy
 * DMA wypelni bufor, ui_pot_value() zwraca 0 — a zero jest nierozroznialne od
 * "galka skrecona do zera". Warstwa wyzej musi wiedziec, ze tej wartosci
 * jeszcze nie ma, bo inaczej wezmie ja za punkt odniesienia.
 */
static inline bool ui_pot_primed(const ui_pot_t *p) { return p->primed; }

/** Przeskalowanie 0..4095 na dowolny zakres uzytkowy (z zaokragleniem). */
int32_t ui_pot_scale(uint16_t value, int32_t out_min, int32_t out_max);

/* ------------------------------------------------------------------ */
/* Warstwa sprzetowa — zagregowany stan wszystkich wejsc                */
/* ------------------------------------------------------------------ */
typedef struct {
    int8_t         enc_delta[UI_ENC_COUNT];  /* zaskoki od ostatniego odczytu */
    ui_btn_event_t btn_event[UI_BTN_COUNT];
    /*
     * Zdebouncowany stan "trzymany teraz". Zdarzenia (btn_event) to jedna
     * komorka na przycisk, wiec przy dlugim rysowaniu ekranu zdarzenie moze
     * zostac nadpisane kolejnym. Kombinacje przyciskow (bank w gore/w dol)
     * musza dzialac niezawodnie, dlatego czytaja ten stan, a nie zdarzenia.
     */
    bool           btn_held[UI_BTN_COUNT];
    uint16_t       pot[UI_POT_COUNT];
    bool           pot_changed[UI_POT_COUNT];
    /*
     * false, dopoki ADC z DMA nie dostarczy pierwszej probki. Wtedy pot[i]
     * jest zerem, ktore NIE oznacza "galka na zerze" — i nie wolno go brac
     * za pozycje galki (patrz catch-up w ui_menu.c).
     */
    bool           pot_valid[UI_POT_COUNT];
    /*
     * Przycisk przy enkoderze (UI_PCB: PB2). Na plytce bez niego zawsze
     * UI_BTN_NONE / false.
     */
    ui_btn_event_t enc_btn_event;
    bool           enc_btn_held;
} ui_input_state_t;

/** @param adc_dma bufor DMA z ADC1 (3 kanaly, kolejnosc rankow: POT1,2,3) */
void ui_input_init(const volatile uint16_t *adc_dma);

/**
 * Uruchamia ADC1 w trybie ciaglym z DMA (circular) na 3 kanaly i podaje
 * wewnetrzny bufor do ui_input_init(). Wygodniejsze niz trzymanie bufora
 * w main.c — i gwarantuje, ze kolejnosc kanalow zgadza sie z ta, ktorej
 * oczekuje reszta modulu.
 *
 * Wymaga skonfigurowanego w CubeMX: Scan Conversion Mode = Enabled,
 * Continuous Conversion = Enabled, DMA Continuous Requests = Enabled,
 * Number Of Conversion = 3, ranki IN14 / IN15 / IN8, DMA w trybie Circular
 * o szerokosci Half Word.
 *
 * @return false, gdy HAL odrzucil start (najczestsza przyczyna: DMA nie
 *         jest skonfigurowane jako Circular albo brak MX_DMA_Init przed
 *         MX_ADC1_Init — w wygenerowanym main.c kolejnosc bywa odwrotna).
 */
bool ui_input_start_adc(void);

/** Surowe, niefiltrowane odczyty — do diagnostyki i pomiarow do pracy. */
uint16_t ui_input_adc_raw(uint8_t idx);

/** Wolaj dokladnie co 1 ms (np. z HAL_SYSTICK_Callback). */
void ui_input_poll_1ms(void);

/**
 * Pobierz i wyzeruj nagromadzone zdarzenia. Wolaj z petli glownej.
 * Bezpieczne wzgledem przerwan (sekcja krytyczna w srodku).
 */
void ui_input_get(ui_input_state_t *out);

#endif /* UI_INPUT_H */

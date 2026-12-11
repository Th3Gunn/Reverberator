/**
 * ui_menu.h — interfejs uzytkownika STryMon: maszyna stanow menu + rysowanie.
 *
 * Maszyna stanow jest **czysta** — nie dotyka ani LCD, ani UART-a, ani Flasha.
 * Zjada zdarzenia z `ui_input` i wypluwa liste **akcji** do wykonania przez
 * warstwe aplikacji (`app.c`). Dzieki temu cala nawigacja da sie przetestowac
 * na PC, bez plytki: podajesz sekwencje zdarzen, sprawdzasz akcje.
 *
 * Rysowanie (`ui_menu_render`) jest osobno i jest jedyna czescia zalezna
 * od ST7735S.
 *
 * ============ STEROWANIE (wymagania zespolu z 12.09.2026) ============
 *
 * Plytka moze ostatecznie miec **jeden** enkoder zamiast trzech, dlatego cala
 * nawigacja jest zaprojektowana pod ENC1. Obsluga ENC2/ENC3 zostaje w kodzie,
 * ale jest wylaczona flaga UI_EXTRA_ENCODERS — wlaczenie jej niczego nie
 * przebudowuje, tylko dodaje skroty.
 *
 *   ENC1               — kursor po liscie parametrow aktywnych dla wybranego
 *                        silnika pogloru (preset_active_params).
 *                        Kursor wyznacza tez STRONE trzech parametrow
 *                        przypisanych do potencjometrow.
 *   POT1..POT3         — wartosci trzech parametrow z biezacej strony.
 *   BTN1 / BTN2 / BTN3 — preset A / B / C w biezacym banku (na PUSZCZENIE).
 *   BTN1 + BTN2        — bank w gore (natychmiast, na wcisniecie drugiego).
 *   BTN2 + BTN3        — bank w dol.
 *   BTN1 + BTN3        — wejscie do menu MIDI (tylko z ekranu glownego).
 *   BTN1 przytrzymany  — zapis presetu do Flasha.
 *   BTN2 przytrzymany  — tryb live (ekran tylko z nazwa presetu), drugi raz
 *                        wraca na ekran glowny.
 *   BTN3 przytrzymany  — wejscie/wyjscie z edycji nazwy presetu.
 *   Ponowne wcisniecie litery AKTYWNEGO presetu wylacza go (bank dalej ten sam,
 *   poglos omijany); kolejne wcisniecie wlacza go z powrotem.
 *
 * W edycji nazwy: ENC1 zmienia znak, BTN1 kursor w lewo, BTN3 kursor w prawo,
 * BTN2 wstawia spacje, BTN3 przytrzymany wychodzi.
 *
 * W trybie live: widac tylko nazwe presetu (przygaszona, gdy preset jest
 * wylaczony). Przyciski presetow, bank i potencjometry dzialaja jak zwykle,
 * zeby parametr dalo sie zmieniac w trakcie gry; ENC1 i zapis sa zablokowane,
 * zeby nic nie przestawic przypadkiem.
 *
 * W menu MIDI: ENC1 zmienia wartosc zaznaczonej pozycji, BTN1 / BTN3 przesuwaja
 * zaznaczenie, BTN1 przytrzymany zapisuje (preset i ustawienia kanalow),
 * BTN3 przytrzymany wychodzi. Pozycje: kanal RX (OMNI/1..16), kanal TX, typ
 * wiadomosci wysylanej po aktywacji presetu (OFF/PC/CC) z bajtami danych oraz
 * numer PC, ktory aktywuje ten preset (AUTO = jego wlasny numer). Kanaly sa
 * globalne, reszta nalezy do presetu.
 *
 * DLACZEGO PRESET WCHODZI NA PUSZCZENIE, A NIE NA WCISNIECIE
 * Ten sam przycisk obsluguje trzy rzeczy: pojedyncze wcisniecie, kombinacje
 * i przytrzymanie. Gdyby preset ladowal sie na wcisnieciu, to przytrzymanie
 * BTN1 najpierw zaladowaloby preset A, a dopiero potem zapisalo — czyli zapis
 * nadpisalby wlasnie zaladowany preset. Dlatego akcja pojedynczego przycisku
 * czeka na puszczenie i jest pomijana, jesli przycisk brał udzial w
 * kombinacji albo w przytrzymaniu.
 *
 * ZMIANA BANKU NIE LADUJE PRESETU. Pokazuje tylko nowy bank i czeka na
 * litere — tak jak w kazdym pedale z bankami. Inaczej przejscie o 5 bankow
 * przeladowaloby 5 presetow w DSP.
 *
 * POTENCJOMETRY MAJA "CATCH-UP". Po zaladowaniu presetu (albo po zmianie
 * strony parametrow) pozycja galki nie odpowiada zapisanej wartosci. Gdyby
 * potencjometr przejmowal sterowanie od razu, samo zaladowanie presetu
 * zepsuloby trzy parametry. Dlatego galka zaczyna dzialac dopiero po
 * przekreceniu o UI_POT_CATCHUP_DELTA — i dopiero wtedy "lapie" parametr.
 */
#ifndef UI_MENU_H
#define UI_MENU_H

#include <stdbool.h>
#include <stdint.h>

#include "preset.h"
#include "ui_input.h"
#include "link_h723.h"

/* Zakres parametrow jest wlasnoscia presetu — patrz preset.h. */
#define UI_PARAM_MIN   PRESET_PARAM_MIN
#define UI_PARAM_MAX   PRESET_PARAM_MAX

#define UI_VOL_STEP      5   /* 0,5 dB — krok regulacji glosnosci glownej */
#define UI_PARAM_STEP    1   /* krok enkodera przy zmianie parametru      */

/* Ile parametrow widac naraz i ile obsluguja potencjometry. */
#define UI_PARAMS_PER_PAGE  UI_POT_COUNT   /* 3 */

/* Ile trzeba przekrecic galka (w jednostkach parametru), zeby przejela
   sterowanie po zaladowaniu presetu. 3/127 to ok. 2,5% skoku galki —
   dosc, zeby nie wyzwolic tego drganiem, i malo, zeby nie szukac. */
#define UI_POT_CATCHUP_DELTA  3

/* Skroty na ENC2/ENC3. Zostaja wylaczone, dopoki zespol nie potwierdzi,
   ze na plytce sa trzy enkodery, a nie jeden. */
#ifndef UI_EXTRA_ENCODERS
#define UI_EXTRA_ENCODERS  0
#endif

typedef enum {
    UI_SCR_MAIN = 0,     /* bank + litera + nazwa + trzy slidery */
    UI_SCR_NAME,         /* edycja nazwy presetu                 */
    UI_SCR_LIVE,         /* tryb live: tylko nazwa presetu       */
    UI_SCR_MIDI,         /* menu MIDI                            */
    UI_SCR_COUNT,
} ui_screen_t;

typedef enum {
    UI_ACT_NONE = 0,
    UI_ACT_LOAD_PRESET,  /* a = plaski numer presetu */
    UI_ACT_SAVE_PRESET,  /* a = plaski numer presetu */
    UI_ACT_PARAM_SET,    /* a = block, b = param, v = wartosc */
    UI_ACT_BYPASS_SET,   /* a = block, v = 0/1 */
    UI_ACT_MASTER_VOL,   /* v = glosnosc w 0,1 dB */
    UI_ACT_SAVE_CFG,     /* zapis kanalow MIDI (m->cfg) */
} ui_action_type_t;

/* Pozycje menu MIDI. */
typedef enum {
    UI_MIDI_RX = 0,      /* kanal odbioru: 0 = OMNI, 1..16          */
    UI_MIDI_TX,          /* kanal nadawania 1..16                   */
    UI_MIDI_OUT_TYPE,    /* po aktywacji presetu: OFF / PC / CC     */
    UI_MIDI_OUT_D1,      /* numer programu albo CC                  */
    UI_MIDI_OUT_D2,      /* wartosc CC                              */
    UI_MIDI_IN_PC,       /* PC aktywujacy preset: AUTO albo 0..127  */
    UI_MIDI_ITEM_COUNT,
} ui_midi_item_t;

typedef struct {
    ui_action_type_t type;
    uint8_t          a;
    uint8_t          b;
    int16_t          v;
} ui_action_t;

/* Trzy potencjometry w jednym przebiegu + zapis + ladowanie + glosnosc. */
#define UI_MAX_ACTIONS 8

typedef struct {
    ui_screen_t  screen;
    uint8_t      bank;         /* pokazywany bank (0..PRESET_BANK_COUNT-1) */
    uint8_t      cur_preset;   /* faktycznie zaladowany, plaski numer      */
    uint8_t      cursor;       /* pozycja na liscie aktywnych parametrow */
    uint8_t      name_pos;     /* kursor w edytorze nazwy                  */
    bool         dirty;        /* sa niezapisane zmiany                    */
    bool         redraw;       /* cos sie zmienilo — trzeba przerysowac    */

    /* Stan gestow na przyciskach — patrz opis w naglowku. */
    uint8_t      held_mask;    /* bit i = przycisk i jest wcisniety        */
    uint8_t      done_mask;    /* bit i = gest juz obsluzony (kombinacja
                                  albo przytrzymanie), puszczenie pomin    */

    /* Catch-up potencjometrow. */
    bool         pot_armed[UI_POT_COUNT];
    int16_t      pot_ref[UI_POT_COUNT];   /* wartosc galki w chwili rozbrojenia */
    bool         pot_ref_valid[UI_POT_COUNT];

    preset_t     preset;       /* preset roboczy */
    link_state_t link;         /* do pokazania na ekranie glownym */

    midi_cfg_t   cfg;          /* kanaly MIDI RX/TX (globalne)            */
    bool         cfg_dirty;    /* kanaly zmienione, niezapisane           */
    uint8_t      midi_item;    /* zaznaczona pozycja menu MIDI            */
} ui_menu_t;

/** Stan poczatkowy. `p` to preset zaladowany na starcie. */
void ui_menu_init(ui_menu_t *m, const preset_t *p);

/**
 * Jeden krok maszyny stanow.
 * @param in   zdarzenia z ui_input_get()
 * @param acts bufor na akcje (co najmniej UI_MAX_ACTIONS)
 * @return liczba akcji do wykonania
 */
uint8_t ui_menu_update(ui_menu_t *m, const ui_input_state_t *in, ui_action_t *acts);

/** Podmiana presetu roboczego po udanym zaladowaniu z Flasha. */
void ui_menu_set_preset(ui_menu_t *m, const preset_t *p);

/** Ustawienia MIDI wczytane z Flasha na starcie. */
void ui_menu_set_cfg(ui_menu_t *m, const midi_cfg_t *c);

/** Aktualizacja stanu lacza (wymusza przerysowanie przy zmianie). */
void ui_menu_set_link(ui_menu_t *m, link_state_t st);

/**
 * Ustawia parametr poglosu (np. z MIDI CC) tak samo jak potencjometr: z przycieciem do
 * zakresu, z poprawka zaleznego TYPE po zmianie silnika i z akcjami do DSP.
 * @param acts bufor na akcje (co najmniej UI_MAX_ACTIONS)
 * @return liczba akcji
 */
uint8_t ui_menu_set_param(ui_menu_t *m, uint8_t q, int16_t v, ui_action_t *acts);

/** Numer parametru zaznaczonego kursorem (0xFF, gdy lista jest pusta). */
uint8_t ui_menu_cursor_param(const ui_menu_t *m);

/** Numer parametru pod potencjometrem `pot` (0xFF = ten pot nic nie robi). */
uint8_t ui_menu_pot_param(const ui_menu_t *m, uint8_t pot);

#ifdef USE_HAL_DRIVER
/** Rysuje biezacy ekran. Woluj tylko gdy m->redraw, potem zeruj flage. */
void ui_menu_render(ui_menu_t *m);
#endif

#endif /* UI_MENU_H */

#include "ui_menu.h"

#include <stdio.h>
#include <string.h>

#define BTN_BIT(i)   ((uint8_t)(1u << (i)))
#define BTN1  BTN_BIT(0)
#define BTN2  BTN_BIT(1)
#define BTN3  BTN_BIT(2)
#define BTNE  BTN_BIT(3)   /* przycisk przy enkoderze */

/* Zakres znakow w edytorze nazwy — drukowalne ASCII. */
#define NAME_CHAR_FIRST  0x20
#define NAME_CHAR_LAST   0x7E
#define NAME_CHAR_SPAN   (NAME_CHAR_LAST - NAME_CHAR_FIRST + 1)

/* ------------------------------------------------------------------ */
/* Pomocnicze                                                          */
/* ------------------------------------------------------------------ */
static int16_t clamp16(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) { v = lo; }
    if (v > hi) { v = hi; }
    return (int16_t)v;
}

/* Przewijanie z zawijaniem — przy 7 parametrach i 16 bankach wygodniejsze
   niz zatrzymanie na koncu listy. */
static uint8_t wrap_add(uint8_t cur, int16_t delta, uint8_t count)
{
    int32_t v = (int32_t)cur + (int32_t)delta;
    while (v < 0)                  { v += count; }
    while (v >= (int32_t)count)    { v -= count; }
    return (uint8_t)v;
}

static void push(ui_action_t *acts, uint8_t *n, ui_action_type_t t,
                 uint8_t a, uint8_t b, int16_t v)
{
    if (*n >= UI_MAX_ACTIONS) {
        return;   /* nadmiar zdarzen w jednym kroku — reszta poczeka */
    }
    acts[*n].type = t;
    acts[*n].a    = a;
    acts[*n].b    = b;
    acts[*n].v    = v;
    (*n)++;
}

static uint8_t page_of(uint8_t cursor)
{
    return (uint8_t)(cursor / UI_PARAMS_PER_PAGE);
}

/** Rozbrojenie potencjometrow — po kazdej zmianie tego, co pod nimi siedzi. */
static void pots_disarm(ui_menu_t *m)
{
    for (uint8_t i = 0; i < UI_POT_COUNT; i++) {
        m->pot_armed[i]     = false;
        m->pot_ref_valid[i] = false;
    }
}

/** Lista parametrow pokazywanych dla silnika biezacego presetu. */
static uint8_t active_list(const ui_menu_t *m, uint8_t ids[PRESET_PARAM_COUNT])
{
    return preset_active_params(m->preset.param[PRESET_REVERB_BLOCK], ids);
}

uint8_t ui_menu_pot_param(const ui_menu_t *m, uint8_t pot)
{
    if (pot >= UI_PARAMS_PER_PAGE) {
        return 0xFFu;
    }
    uint8_t ids[PRESET_PARAM_COUNT];
    const uint8_t n = active_list(m, ids);
    const uint8_t q = (uint8_t)(page_of(m->cursor) * UI_PARAMS_PER_PAGE + pot);
    return (q < n) ? ids[q] : 0xFFu;
}

/** Numer parametru zaznaczonego kursorem (0xFF, gdy lista jest pusta). */
uint8_t ui_menu_cursor_param(const ui_menu_t *m)
{
    uint8_t ids[PRESET_PARAM_COUNT];
    const uint8_t n = active_list(m, ids);
    return (m->cursor < n) ? ids[m->cursor] : 0xFFu;
}

/** Kursor na podanym parametrze (po zmianie silnika lista sie zmienia). */
static void cursor_follow(ui_menu_t *m, uint8_t id)
{
    uint8_t ids[PRESET_PARAM_COUNT];
    const uint8_t n = active_list(m, ids);
    for (uint8_t i = 0; i < n; i++) {
        if (ids[i] == id) {
            m->cursor = i;
            return;
        }
    }
    if (m->cursor >= n) {
        m->cursor = (uint8_t)(n ? n - 1u : 0u);
    }
}

/* ------------------------------------------------------------------ */
void ui_menu_init(ui_menu_t *m, const preset_t *p)
{
    memset(m, 0, sizeof(*m));
    m->screen = UI_SCR_MAIN;
    m->redraw = true;
    m->link   = LINK_STATE_INIT;
    midi_cfg_defaults(&m->cfg);

    if (p != NULL) {
        m->preset     = *p;
        m->cur_preset = p->index;
        m->bank       = preset_bank_of(p->index);
    } else {
        preset_set_defaults(&m->preset, 0);
    }
    pots_disarm(m);
}

void ui_menu_set_preset(ui_menu_t *m, const preset_t *p)
{
    m->preset     = *p;
    m->cur_preset = p->index;
    m->bank       = preset_bank_of(p->index);
    m->dirty      = false;
    m->redraw     = true;

    /* Nowe wartosci parametrow nie maja nic wspolnego z pozycjami galek. */
    pots_disarm(m);
}

void ui_menu_set_cfg(ui_menu_t *m, const midi_cfg_t *c)
{
    m->cfg       = *c;
    midi_cfg_clamp(&m->cfg);
    m->cfg_dirty = false;
    m->redraw    = true;
}

void ui_menu_set_link(ui_menu_t *m, link_state_t st)
{
    if (m->link != st) {
        m->link   = st;
        m->redraw = true;
    }
}

/* ------------------------------------------------------------------ */
/* Akcje zlozone                                                       */
/* ------------------------------------------------------------------ */
static void set_param(ui_menu_t *m, uint8_t q, int16_t v,
                      ui_action_t *acts, uint8_t *n)
{
    int16_t *const rv   = m->preset.param[PRESET_REVERB_BLOCK];
    int16_t *const slot = &rv[q];
    const int16_t  vv   = clamp16(v, UI_PARAM_MIN, preset_param_max_for(rv, q));

    if (vv == *slot) {
        return;
    }

    /* Po zmianie silnika lista parametrow na stronach jest inna, wiec trzeba
       rozbroic tylko te galki, pod ktorymi wyladowal inny parametr. ENGINE
       stoi zawsze na poczatku listy, wiec jego wlasna galka zostaje. */
    uint8_t before[UI_PARAMS_PER_PAGE];
    for (uint8_t i = 0; i < UI_PARAMS_PER_PAGE; i++) {
        before[i] = ui_menu_pot_param(m, i);
    }

    *slot     = vv;
    m->dirty  = true;
    m->redraw = true;
    push(acts, n, UI_ACT_PARAM_SET, (uint8_t)PRESET_REVERB_BLOCK, q, vv);

    if (q == (uint8_t)PRESET_PARAM_ENGINE) {
        /* Rodzaj nalezy do silnika: nowy silnik moze miec ich mniej. */
        const int16_t tmax = preset_param_max_for(rv, (uint8_t)PRESET_PARAM_TYPE);
        if (rv[PRESET_PARAM_TYPE] > tmax) {
            rv[PRESET_PARAM_TYPE] = tmax;
            push(acts, n, UI_ACT_PARAM_SET, (uint8_t)PRESET_REVERB_BLOCK,
                 (uint8_t)PRESET_PARAM_TYPE, tmax);
        }
    }
    if (q == (uint8_t)PRESET_PARAM_ENGINE || q == (uint8_t)PRESET_PARAM_TYPE) {
        cursor_follow(m, q);
        for (uint8_t i = 0; i < UI_PARAMS_PER_PAGE; i++) {
            if (ui_menu_pot_param(m, i) != before[i]) {
                m->pot_armed[i]     = false;
                m->pot_ref_valid[i] = false;
            }
        }
    }
}

uint8_t ui_menu_set_param(ui_menu_t *m, uint8_t q, int16_t v, ui_action_t *acts)
{
    uint8_t n = 0;
    if (q < (uint8_t)PRESET_PARAM_COUNT) {
        set_param(m, q, v, acts, &n);
    }
    return n;
}

static void toggle_bypass(ui_menu_t *m, ui_action_t *acts, uint8_t *n)
{
    /* Wylaczenie presetu to stan chwilowy, nie edycja — nie zapalamy "*". */
    uint8_t *const b = &m->preset.bypass[PRESET_REVERB_BLOCK];
    *b = (uint8_t)(*b ? 0u : 1u);
    m->redraw = true;
    push(acts, n, UI_ACT_BYPASS_SET, (uint8_t)PRESET_REVERB_BLOCK, 0, (int16_t)*b);
}

static void bank_step(ui_menu_t *m, int8_t delta)
{
    m->bank   = wrap_add(m->bank, delta, (uint8_t)PRESET_BANK_COUNT);
    m->redraw = true;
    /* Celowo bez UI_ACT_LOAD_PRESET — patrz opis w ui_menu.h. */
}

/* ------------------------------------------------------------------ */
/* Menu MIDI i zapis                                                    */
/* ------------------------------------------------------------------ */
static bool is_play_screen(const ui_menu_t *m)
{
    return m->screen == UI_SCR_MAIN || m->screen == UI_SCR_LIVE;
}

/** Zapis presetu, a jesli zmieniono kanaly MIDI — takze ich. */
static void save_all(ui_menu_t *m, ui_action_t *acts, uint8_t *n)
{
    push(acts, n, UI_ACT_SAVE_PRESET, m->cur_preset, 0, 0);
    if (m->cfg_dirty) {
        push(acts, n, UI_ACT_SAVE_CFG, 0, 0, 0);
        m->cfg_dirty = false;
    }
    m->dirty  = false;
    m->redraw = true;
}

static bool adj_u8(uint8_t *v, int8_t e, int lo, int hi)
{
    const int nv = clamp16((int32_t)*v + e, lo, hi);
    if (nv == (int)*v) {
        return false;
    }
    *v = (uint8_t)nv;
    return true;
}

/** ENC1 w menu MIDI: zmiana wartosci zaznaczonej pozycji. */
static void midi_edit(ui_menu_t *m, int8_t e)
{
    bool cfg_changed = false;
    bool pre_changed = false;

    switch ((ui_midi_item_t)m->midi_item) {
    case UI_MIDI_RX:
        cfg_changed = adj_u8(&m->cfg.rx_ch, e, (int)MIDI_CFG_RX_OMNI, (int)MIDI_CFG_CH_MAX);
        break;
    case UI_MIDI_TX:
        cfg_changed = adj_u8(&m->cfg.tx_ch, e, 1, (int)MIDI_CFG_CH_MAX);
        break;
    case UI_MIDI_OUT_TYPE:
        pre_changed = adj_u8(&m->preset.midi_out_type, e,
                             (int)PRESET_MIDI_OUT_OFF, (int)PRESET_MIDI_OUT_CC);
        break;
    case UI_MIDI_OUT_D1:
        pre_changed = adj_u8(&m->preset.midi_out_d1, e, 0, 127);
        break;
    case UI_MIDI_OUT_D2:
        pre_changed = adj_u8(&m->preset.midi_out_d2, e, 0, 127);
        break;
    case UI_MIDI_IN_PC: {
        const int16_t nv = clamp16((int32_t)m->preset.midi_in_pc + e,
                                   PRESET_MIDI_IN_AUTO, 127);
        if (nv != m->preset.midi_in_pc) {
            m->preset.midi_in_pc = nv;
            pre_changed = true;
        }
        break;
    }
    default:
        break;
    }

    if (cfg_changed) { m->cfg_dirty = true; }
    if (pre_changed) { m->dirty     = true; }
    if (cfg_changed || pre_changed) { m->redraw = true; }
}

/* ------------------------------------------------------------------ */
/* Przyciski: kombinacje, przytrzymania i pojedyncze wciskniecia        */
/* ------------------------------------------------------------------ */
static void handle_buttons(ui_menu_t *m, const ui_input_state_t *in,
                           ui_action_t *acts, uint8_t *n)
{
    uint8_t held = 0;
    for (uint8_t i = 0; i < UI_BTN_COUNT; i++) {
        if (in->btn_held[i]) {
            held |= BTN_BIT(i);
        }
    }
    if (in->enc_btn_held) {
        held |= BTNE;
    }
    m->held_mask = held;

    /* --- 1. Kombinacje: zmiana banku (ekran glowny i live) oraz wejscie
           do menu MIDI (tylko ekran glowny). W edytorze nazwy i w menu
           MIDI przyciski sa kursorem. ------------------------------- */
    if (is_play_screen(m)) {
        if ((held & (BTN1 | BTN2)) == (BTN1 | BTN2) &&
            (m->done_mask & (BTN1 | BTN2)) == 0u) {
            bank_step(m, -1);
            m->done_mask |= (uint8_t)(BTN1 | BTN2);
        } else if ((held & (BTN2 | BTN3)) == (BTN2 | BTN3) &&
                   (m->done_mask & (BTN2 | BTN3)) == 0u) {
            bank_step(m, +1);
            m->done_mask |= (uint8_t)(BTN2 | BTN3);
        } else if (m->screen == UI_SCR_MAIN &&
                   (held & (BTN1 | BTN2 | BTN3)) == (BTN1 | BTN3) &&
                   (m->done_mask & (BTN1 | BTN3)) == 0u) {
            m->screen    = UI_SCR_MIDI;
            m->midi_item = 0;
            m->redraw    = true;
            m->done_mask |= (uint8_t)(BTN1 | BTN3);
        }
    }

    /* --- 2. Zdarzenia pojedynczych przyciskow --------------------- */
    for (uint8_t i = 0; i < UI_BTN_COUNT; i++) {
        const uint8_t bit = BTN_BIT(i);

        switch (in->btn_event[i]) {

        case UI_BTN_LONG:
            if ((m->done_mask & bit) != 0u) {
                break;   /* przycisk juz zuzyty w kombinacji */
            }
            m->done_mask |= bit;

            if (m->screen == UI_SCR_MIDI) {
                if (i == 0u) {
                    save_all(m, acts, n);
                } else if (i == 2u) {
                    m->screen = UI_SCR_MAIN;
                    m->redraw = true;
                }
            } else if (m->screen == UI_SCR_LIVE) {
                /* Na scenie nic poza wyjsciem z live'a nie ma sie dziac
                   przypadkiem — zapis i edycja sa zablokowane. */
                if (i == 1u) {
                    m->screen = UI_SCR_MAIN;
                    m->redraw = true;
                }
            } else if (i == 0u) {
                /* Zapis dziala na obu ekranach — po zmianie nazwy chce sie
                   ja od razu utrwalic. */
                save_all(m, acts, n);
            } else if (i == 1u && m->screen == UI_SCR_MAIN) {
                m->screen = UI_SCR_LIVE;
                m->redraw = true;
            } else if (i == 2u) {
                m->screen   = (m->screen == UI_SCR_NAME) ? UI_SCR_MAIN : UI_SCR_NAME;
                m->name_pos = 0;
                m->redraw   = true;
            }
            break;

        case UI_BTN_RELEASE:
            if ((m->done_mask & bit) != 0u) {
                m->done_mask &= (uint8_t)~bit;
                break;   /* gest byl kombinacja albo przytrzymaniem */
            }
            if (m->screen == UI_SCR_NAME) {
                /* Kursor po znakach nazwy. */
                if (i == 0u) {
                    m->name_pos = wrap_add(m->name_pos, -1, (uint8_t)PRESET_NAME_LEN);
                    m->redraw = true;
                } else if (i == 2u) {
                    m->name_pos = wrap_add(m->name_pos, +1, (uint8_t)PRESET_NAME_LEN);
                    m->redraw = true;
                } else if (preset_set_name_char(&m->preset, m->name_pos, ' ')) {
                    m->dirty  = true;
                    m->redraw = true;
                }
            } else if (m->screen == UI_SCR_MIDI) {
                if (i == 0u) {
                    m->midi_item = wrap_add(m->midi_item, -1, (uint8_t)UI_MIDI_ITEM_COUNT);
                    m->redraw = true;
                } else if (i == 2u) {
                    m->midi_item = wrap_add(m->midi_item, +1, (uint8_t)UI_MIDI_ITEM_COUNT);
                    m->redraw = true;
                }
            } else {
                /*
                 * Litera presetu w biezacym banku. Wcisniecie litery juz
                 * aktywnego presetu go wylacza (a nastepne wlacza), zamiast
                 * ladowac go od nowa — tak chce zespol (wiadomosc z 22.11).
                 * Droga do zapisanej wersji po nieudanych przekreceniach
                 * prowadzi teraz przez inny preset i z powrotem.
                 */
                const uint8_t idx = preset_index_of(m->bank, i);
                if (idx == m->cur_preset) {
                    toggle_bypass(m, acts, n);
                } else {
                    push(acts, n, UI_ACT_LOAD_PRESET, idx, 0, 0);
                }
                m->redraw = true;
            }
            break;

        default:
            break;
        }
    }

    /* --- 3. Przycisk przy enkoderze: dlugo = nazwa presetu / wyjscie,
           krotko = nastepna pozycja (menu MIDI) albo nastepny znak (nazwa). */
    switch (in->enc_btn_event) {
    case UI_BTN_LONG:
        if ((m->done_mask & BTNE) != 0u) {
            break;
        }
        m->done_mask |= BTNE;
        if (m->screen == UI_SCR_MAIN) {
            m->screen   = UI_SCR_NAME;
            m->name_pos = 0;
            m->redraw   = true;
        } else if (m->screen == UI_SCR_NAME || m->screen == UI_SCR_MIDI) {
            m->screen   = UI_SCR_MAIN;
            m->name_pos = 0;
            m->redraw   = true;
        }
        break;
    case UI_BTN_RELEASE:
        if ((m->done_mask & BTNE) != 0u) {
            m->done_mask &= (uint8_t)~BTNE;
            break;
        }
        if (m->screen == UI_SCR_NAME) {
            m->name_pos = wrap_add(m->name_pos, +1, (uint8_t)PRESET_NAME_LEN);
            m->redraw = true;
        } else if (m->screen == UI_SCR_MIDI) {
            m->midi_item = wrap_add(m->midi_item, +1, (uint8_t)UI_MIDI_ITEM_COUNT);
            m->redraw = true;
        }
        break;
    default:
        break;
    }

    /* Przycisk puszczony bez zdarzenia (np. zdarzenie nadpisane w kolejce
       przy dlugim rysowaniu ekranu) nie moze zostawic zawieszonego bitu. */
    m->done_mask &= held;
}

/* ------------------------------------------------------------------ */
/* Potencjometry: catch-up i przypisanie do strony parametrow           */
/* ------------------------------------------------------------------ */
static void handle_pots(ui_menu_t *m, const ui_input_state_t *in,
                        ui_action_t *acts, uint8_t *n)
{
    if (!is_play_screen(m)) {
        return;   /* w edytorze nazwy i menu MIDI galki nic nie robia */
    }

    for (uint8_t i = 0; i < UI_POT_COUNT; i++) {
        const uint8_t q = ui_menu_pot_param(m, i);
        if (q == 0xFFu) {
            continue;   /* na tej stronie nie ma trzeciego parametru */
        }

        /*
         * Dopoki ADC nie dostarczy pierwszej probki, pot[i] jest zerem —
         * a zero wyglada jak "galka skrecona do zera". Wziecie go za punkt
         * odniesienia kasowaloby caly sens catch-upu: pierwsza realna probka
         * roznilaby sie od zera o wiecej niz prog i natychmiast przejmowala
         * trzy parametry swiezo zaladowanego presetu.
         */
        if (!in->pot_valid[i]) {
            continue;
        }

        const int16_t scaled =
            (int16_t)ui_pot_scale(in->pot[i], UI_PARAM_MIN,
                                  preset_param_max_for(m->preset.param[PRESET_REVERB_BLOCK], q));

        if (!m->pot_ref_valid[i]) {
            /* Punkt odniesienia dla catch-upu: tu stoi galka teraz. */
            m->pot_ref[i]       = scaled;
            m->pot_ref_valid[i] = true;
            continue;
        }

        if (!m->pot_armed[i]) {
            const int32_t d = (int32_t)scaled - (int32_t)m->pot_ref[i];
            /* Wybory (ENGINE 0..2, TYPE 0..1) maja zakres krotszy niz prog,
               wiec z progiem 3 galka nigdy by ich nie przejela: dla nich
               wystarczy zmiana o jeden krok. */
            const int32_t thr = (preset_param_max_for(m->preset.param[PRESET_REVERB_BLOCK], q)
                                 < 2 * UI_POT_CATCHUP_DELTA) ? 1 : UI_POT_CATCHUP_DELTA;
            if (((d < 0) ? -d : d) < thr) {
                continue;   /* galka jeszcze nie ruszona — nie przejmuj */
            }
            m->pot_armed[i] = true;
        }

        set_param(m, q, scaled, acts, n);
    }
}

/* ------------------------------------------------------------------ */
/* Maszyna stanow                                                      */
/* ------------------------------------------------------------------ */
uint8_t ui_menu_update(ui_menu_t *m, const ui_input_state_t *in, ui_action_t *acts)
{
    uint8_t n = 0;

    const int8_t e1 = in->enc_delta[0];

    handle_buttons(m, in, acts, &n);

    /* --- ENC1: nawigacja (jedyny enkoder, pod ktory projektujemy) --- */
    if (e1 != 0) {
        if (m->screen == UI_SCR_MIDI) {
            midi_edit(m, e1);
        } else if (m->screen == UI_SCR_LIVE) {
            /* Na scenie enkoder nic nie przestawia. */
        } else if (m->screen == UI_SCR_NAME) {
            const char cur = m->preset.name[m->name_pos];
            const int  base = (cur >= NAME_CHAR_FIRST && cur <= NAME_CHAR_LAST)
                                ? (cur - NAME_CHAR_FIRST) : 0;
            int idx = (base + (int)e1) % NAME_CHAR_SPAN;
            if (idx < 0) {
                idx += NAME_CHAR_SPAN;
            }
            if (preset_set_name_char(&m->preset, m->name_pos,
                                     (char)(NAME_CHAR_FIRST + idx))) {
                m->dirty  = true;
                m->redraw = true;
            }
        } else {
            const uint8_t before = page_of(m->cursor);
            uint8_t ids[PRESET_PARAM_COUNT];
            m->cursor = wrap_add(m->cursor, e1, active_list(m, ids));
            if (page_of(m->cursor) != before) {
                /* Pod galkami sa teraz inne parametry — catch-up od nowa. */
                pots_disarm(m);
            }
            m->redraw = true;
        }
    }

#if UI_EXTRA_ENCODERS
    /*
     * Skroty dostepne tylko wtedy, gdy plytka ma faktycznie trzy enkodery.
     * Nawigacja ich NIE wymaga — patrz ui_menu.h.
     *   ENC2 — glosnosc glowna (dziala na kazdym ekranie, celowo)
     *   ENC3 — zaznaczony parametr
     */
    {
        const int8_t e2 = in->enc_delta[1];
        const int8_t e3 = in->enc_delta[2];

        if (e2 != 0) {
            const int16_t v = clamp16((int32_t)m->preset.master_vol
                                        + (int32_t)e2 * UI_VOL_STEP,
                                      PRESET_VOL_MIN, PRESET_VOL_MAX);
            if (v != m->preset.master_vol) {
                m->preset.master_vol = v;
                m->dirty  = true;
                m->redraw = true;
                push(acts, &n, UI_ACT_MASTER_VOL, 0, 0, v);
            }
        }
        if (e3 != 0 && m->screen == UI_SCR_MAIN) {
            uint8_t ids[PRESET_PARAM_COUNT];
            const uint8_t cnt = active_list(m, ids);
            if (m->cursor < cnt) {
                const uint8_t q = ids[m->cursor];
                set_param(m, q,
                          (int16_t)(m->preset.param[PRESET_REVERB_BLOCK][q]
                                    + (int16_t)((int16_t)e3 * UI_PARAM_STEP)),
                          acts, &n);
            }
        }
    }
#endif

    handle_pots(m, in, acts, &n);

    return n;
}

/* ================================================================== */
/* Rysowanie                                                           */
/* ================================================================== */
#ifdef USE_HAL_DRIVER

#include "st7735s.h"

#define COL_BG      ST_BLACK
#define COL_FG      ST_WHITE
#define COL_DIM     ST_GREY
#define COL_SEL_BG  ST_BLUE
#define COL_ACCENT  ST_YELLOW
#define COL_OK      ST_GREEN
#define COL_ERR     ST_RED

/*
 * Ekran jest obrocony o 90 stopni (wymaganie z 12.09.2026), czyli 160x128.
 * Wszystkie wspolrzedne licza sie od st7735s_width()/height(), zeby obrot
 * w druga strone nie wymagal ruszania tego kodu.
 */
#define HDR_H        13
#define CHAR_W        6    /* font 5x7 + odstep */
#define CHAR_H        8

#define ROW_TOP      54    /* pierwszy slider */
#define ROW_PITCH    24
#define BAR_H         8
#define BAR_X        58
#define VAL_W        (4 * CHAR_W)

static void draw_header(ui_menu_t *m)
{
    const uint16_t w = st7735s_width();

    st7735s_fill_rect(0, 0, w, HDR_H, COL_SEL_BG);
    st7735s_draw_string(2, 3,
                        (m->screen == UI_SCR_NAME) ? "NAZWA"
                        : (m->screen == UI_SCR_MIDI) ? "MIDI" : "STryMon",
                        COL_FG, COL_SEL_BG, 1);

    /* Wskaznik stanu lacza z DSP — prawy gorny rog. */
    const char *tag = (m->link == LINK_STATE_OK)   ? "OK"
                    : (m->link == LINK_STATE_LOST) ? "!!"
                                                   : "..";
    const uint16_t c = (m->link == LINK_STATE_OK)   ? COL_OK
                     : (m->link == LINK_STATE_LOST) ? COL_ERR
                                                    : COL_DIM;
    st7735s_draw_string((uint16_t)(w - 2 * CHAR_W - 2), 3, tag, c, COL_SEL_BG, 1);

    /* Gwiazdka = niezapisane zmiany. */
    if (m->dirty || m->cfg_dirty) {
        st7735s_draw_string((uint16_t)(w - 4 * CHAR_W - 2), 3, "*",
                            COL_ACCENT, COL_SEL_BG, 1);
    }

    /* Bypass bloku poglosu — bez tego nie wiadomo, czemu nie ma efektu. */
    if (!m->preset.bypass[PRESET_REVERB_BLOCK]) {
        st7735s_draw_string((uint16_t)(w - 8 * CHAR_W - 2), 3, "BYP",
                            COL_DIM, COL_SEL_BG, 1);
    }
}

/** Poziomy slider: rama + wypelnienie proporcjonalne do wartosci. */
static void draw_slider(uint16_t y, int16_t value, int16_t max, bool selected)
{
    const uint16_t w   = st7735s_width();
    const uint16_t bw  = (uint16_t)(w - BAR_X - VAL_W - 4);
    const uint16_t fill = (max > 0)
        ? (uint16_t)(((uint32_t)(value > 0 ? value : 0) * (uint32_t)(bw - 2))
                     / (uint32_t)max)
        : 0u;

    st7735s_draw_rect(BAR_X, y, bw, BAR_H, selected ? COL_ACCENT : COL_DIM);
    st7735s_fill_rect((uint16_t)(BAR_X + 1), (uint16_t)(y + 1),
                      (uint16_t)(bw - 2), (uint16_t)(BAR_H - 2), COL_BG);
    if (fill > 0u) {
        st7735s_fill_rect((uint16_t)(BAR_X + 1), (uint16_t)(y + 1),
                          fill, (uint16_t)(BAR_H - 2),
                          selected ? COL_ACCENT : COL_FG);
    }
}

/*
 * Przerysowanie przyrostowe. Poprzednio kazde odswiezenie czyscilo caly obszar
 * roboczy, wiec kazda wiadomosc MIDI powodowala mignieciu ekranu. Teraz kazdy
 * fragment (naglowek, gorna czesc, trzy wiersze) pamieta, co ostatnio
 * narysowano, i jest czyszczony i rysowany tylko wtedy, gdy jego zawartosc
 * sie zmienila. Klucze buduje sie po memset(0), wiec memcmp jest wiarygodne.
 */
typedef struct { uint8_t screen, link, dirty, byp; }                 hdr_key_t;
typedef struct { uint8_t bank, preset, pending; int16_t vol;
                 char name[PRESET_NAME_LEN + 1]; }                   top_key_t;
typedef struct { uint8_t q, sel, armed, eng, typ; int16_t val; }     row_key_t;

static bool      s_painted;                    /* ekran ma znana zawartosc */
static ui_screen_t s_painted_screen;
static hdr_key_t s_hdr_key;
static top_key_t s_top_key;
static row_key_t s_row_key[UI_PARAMS_PER_PAGE];

#define ROW_CLEAR_H  10u

static void render_top(ui_menu_t *m);
static void render_row(ui_menu_t *m, uint8_t i, uint8_t q, uint16_t y);

static void render_main(ui_menu_t *m, bool full)
{
    const uint16_t w = st7735s_width();

    /* --- Gorna czesc: bank, glosnosc, nazwa. Przerysowywana razem. --- */
    top_key_t tk;
    memset(&tk, 0, sizeof(tk));
    tk.bank    = m->bank;
    tk.preset  = (uint8_t)m->cur_preset;
    tk.pending = (m->bank != preset_bank_of(m->cur_preset)) ? 1u : 0u;
    tk.vol     = m->preset.master_vol;
    strncpy(tk.name, m->preset.name, PRESET_NAME_LEN);

    if (full || memcmp(&tk, &s_top_key, sizeof(tk)) != 0) {
        s_top_key = tk;
        st7735s_fill_rect(0, HDR_H, w, (uint16_t)(ROW_TOP - HDR_H), COL_BG);
        render_top(m);
    }

    /* --- Trzy parametry biezacej strony, kazdy ze sliderem --- */
    for (uint8_t i = 0; i < UI_PARAMS_PER_PAGE; i++) {
        const uint8_t q = ui_menu_pot_param(m, i);
        const uint16_t y = (uint16_t)(ROW_TOP + i * ROW_PITCH);

        row_key_t rk;
        memset(&rk, 0, sizeof(rk));
        rk.q = q;
        if (q != 0xFFu) {
            rk.sel   = (q == ui_menu_cursor_param(m)) ? 1u : 0u;
            rk.armed = m->pot_armed[i] ? 1u : 0u;
            rk.val   = m->preset.param[PRESET_REVERB_BLOCK][q];
            rk.eng   = (uint8_t)m->preset.param[PRESET_REVERB_BLOCK][PRESET_PARAM_ENGINE];
            rk.typ   = (uint8_t)m->preset.param[PRESET_REVERB_BLOCK][PRESET_PARAM_TYPE];
        }
        if (!full && memcmp(&rk, &s_row_key[i], sizeof(rk)) == 0) {
            continue;
        }
        s_row_key[i] = rk;
        st7735s_fill_rect(0, y, w, ROW_CLEAR_H, COL_BG);
        render_row(m, i, q, y);
    }
}

static void render_top(ui_menu_t *m)
{
    char line[24];

    /* --- Bank i litera, duza czcionka: to jest to, co widac ze sceny. --- */
    snprintf(line, sizeof(line), "B%02u %c",
             (unsigned)m->bank,
             preset_slot_letter(preset_slot_of(m->cur_preset)));
    st7735s_draw_string(4, HDR_H + 4, line, COL_ACCENT, COL_BG, 2);

    /* Bank pokazywany, ale jeszcze niepotwierdzony litera. */
    if (m->bank != preset_bank_of(m->cur_preset)) {
        st7735s_draw_string((uint16_t)(6 * CHAR_W * 2 + 8), HDR_H + 8,
                            "A/B/C?", COL_DIM, COL_BG, 1);
    }

    /* --- Nazwa presetu --- */
    st7735s_draw_string(4, HDR_H + 26, m->preset.name, COL_FG, COL_BG, 1);
}

static void render_row(ui_menu_t *m, uint8_t i, uint8_t q, uint16_t y)
{
    char line[24];
    const uint16_t w = st7735s_width();

    if (q == 0xFFu) {
        return;
    }

    {
        const int16_t *const rv = m->preset.param[PRESET_REVERB_BLOCK];
        const uint8_t eng = (uint8_t)rv[PRESET_PARAM_ENGINE];
        const uint8_t typ = (uint8_t)rv[PRESET_PARAM_TYPE];
        const bool sel = (q == ui_menu_cursor_param(m));
        const int16_t val = rv[q];

        st7735s_draw_string(0, y, sel ? ">" : " ", COL_ACCENT, COL_BG, 1);
        st7735s_draw_string(CHAR_W, y, preset_param_name_for(eng, typ, q),
                            sel ? COL_ACCENT : COL_FG, COL_BG, 1);

        /* ENGINE i TYPE to wybor z listy — slider bylby klamstwem. */
        if (q == (uint8_t)PRESET_PARAM_ENGINE || q == (uint8_t)PRESET_PARAM_TYPE) {
            const char *name = (q == (uint8_t)PRESET_PARAM_ENGINE)
                                 ? preset_engine_name((uint8_t)val)
                                 : preset_type_name(eng, (uint8_t)val);
            st7735s_draw_string(BAR_X, y, name, sel ? COL_ACCENT : COL_FG, COL_BG, 1);
        } else {
            draw_slider(y, val, preset_param_max(q), sel);
            snprintf(line, sizeof(line), "%3d", (int)val);
            st7735s_draw_string((uint16_t)(w - VAL_W), y, line,
                                sel ? COL_ACCENT : COL_DIM, COL_BG, 1);
        }

        /* Galka jeszcze nie przejela parametru (catch-up) — kropka zamiast
           udawania, ze krecenie od razu cos zrobi. */
        if (!m->pot_armed[i]) {
            st7735s_draw_string((uint16_t)(w - VAL_W - CHAR_W), y, ".",
                                COL_DIM, COL_BG, 1);
        }
    }
}

static void render_name(ui_menu_t *m)
{
    char line[PRESET_NAME_LEN + 2];

    st7735s_draw_string(4, HDR_H + 8, m->preset.name, COL_FG, COL_BG, 1);

    /* Kursor pod edytowanym znakiem. */
    memset(line, ' ', sizeof(line));
    line[m->name_pos] = '^';
    line[m->name_pos + 1u] = '\0';
    st7735s_draw_string(4, HDR_H + 18, line, COL_ACCENT, COL_BG, 1);

    st7735s_draw_string(4, HDR_H + 40, "ENC: znak",       COL_DIM, COL_BG, 1);
    st7735s_draw_string(4, HDR_H + 52, "ENC / B1,B3: kursor", COL_DIM, COL_BG, 1);
    st7735s_draw_string(4, HDR_H + 64, "B2: spacja",      COL_DIM, COL_BG, 1);
    st7735s_draw_string(4, HDR_H + 76, "B1 dlugo: zapis", COL_DIM, COL_BG, 1);
    st7735s_draw_string(4, HDR_H + 88, "ENC dlugo: wyjdz", COL_DIM, COL_BG, 1);
}

typedef struct { uint8_t off; char name[PRESET_NAME_LEN + 1]; }       live_key_t;
typedef struct { uint8_t item, rx, tx, ot, d1, d2; int16_t in; }      midi_key_t;

static live_key_t s_live_key;
static midi_key_t s_midi_key;

/* Tryb live: cala plansza to nazwa presetu, wysrodkowana. Gdy preset jest
   wylaczony, nazwa jest przygaszona — to jedyna informacja, jaka zostaje. */
static void render_live(ui_menu_t *m, bool full)
{
    live_key_t k;
    memset(&k, 0, sizeof(k));
    k.off = m->preset.bypass[PRESET_REVERB_BLOCK] ? 0u : 1u;
    strncpy(k.name, m->preset.name, PRESET_NAME_LEN);

    if (!full && memcmp(&k, &s_live_key, sizeof(k)) == 0) {
        return;
    }
    s_live_key = k;

    const uint16_t w = st7735s_width();
    const uint16_t h = st7735s_height();
    st7735s_fill_rect(0, 0, w, h, COL_BG);

    /*
     * Nazwa jak najwieksza: jedna linia, a gdy przy tym wychodzi mniej niz
     * dwukrotny rozmiar (dlugie nazwy), dwie linie ciete na spacji albo w polowie.
     */
    char l1[PRESET_NAME_LEN + 1];
    char l2[PRESET_NAME_LEN + 1];
    strncpy(l1, m->preset.name, PRESET_NAME_LEN);
    l1[PRESET_NAME_LEN] = '\0';
    l2[0] = '\0';

    /* ucinamy spacje z konca */
    size_t len = strlen(l1);
    while (len > 0u && l1[len - 1u] == ' ') { l1[--len] = '\0'; }

    uint8_t scale = (uint8_t)(w / ((uint16_t)(len ? len : 1u) * CHAR_W));
    if (scale < 2u && len > 1u) {
        size_t cut = len / 2u;
        for (size_t d = 0; d < len / 2u; d++) {          /* spacja najblizej srodka */
            if (l1[cut + d] == ' ')                      { cut += d; break; }
            if (cut > d && l1[cut - d] == ' ')           { cut -= d; break; }
        }
        strcpy(l2, l1 + cut + ((l1[cut] == ' ') ? 1u : 0u));
        l1[cut] = '\0';
        size_t m1 = strlen(l1), m2 = strlen(l2);
        size_t mx = (m1 > m2) ? m1 : m2;
        scale = (uint8_t)(w / ((uint16_t)(mx ? mx : 1u) * CHAR_W));
    }
    if (scale < 1u) { scale = 1u; }
    if (scale > 4u) { scale = 4u; }

    const uint16_t lh    = (uint16_t)(CHAR_H * scale);
    const uint16_t lines = (l2[0] != '\0') ? 2u : 1u;
    const uint16_t gap   = 6u;
    const uint16_t total = (uint16_t)(lines * lh + (lines - 1u) * gap);
    uint16_t y = (h > total) ? (uint16_t)((h - total) / 2u) : 0u;
    const uint16_t col = k.off ? COL_DIM : COL_FG;

    for (uint16_t li = 0; li < lines; li++) {
        const char    *t  = (li == 0u) ? l1 : l2;
        const uint16_t tw = (uint16_t)(strlen(t) * CHAR_W * scale);
        const uint16_t x  = (w > tw) ? (uint16_t)((w - tw) / 2u) : 0u;
        st7735s_draw_string(x, y, t, col, COL_BG, scale);
        y = (uint16_t)(y + lh + gap);
    }
}

static void render_midi(ui_menu_t *m, bool full)
{
    midi_key_t k;
    memset(&k, 0, sizeof(k));
    k.item = m->midi_item;
    k.rx   = m->cfg.rx_ch;
    k.tx   = m->cfg.tx_ch;
    k.ot   = m->preset.midi_out_type;
    k.d1   = m->preset.midi_out_d1;
    k.d2   = m->preset.midi_out_d2;
    k.in   = m->preset.midi_in_pc;

    if (!full && memcmp(&k, &s_midi_key, sizeof(k)) == 0) {
        return;
    }
    s_midi_key = k;

    const uint16_t w = st7735s_width();
    st7735s_fill_rect(0, HDR_H, w, (uint16_t)(st7735s_height() - HDR_H), COL_BG);

    static const char *const label[UI_MIDI_ITEM_COUNT] = {
        "RX KAN", "TX KAN", "OUT TYP", "OUT D1", "OUT D2", "IN PC",
    };
    static const char *const otype[3] = { "OFF", "PC", "CC" };

    for (uint8_t i = 0; i < (uint8_t)UI_MIDI_ITEM_COUNT; i++) {
        const uint16_t y   = (uint16_t)(HDR_H + 6u + i * 14u);
        const bool     sel = (i == m->midi_item);
        char val[12];

        switch ((ui_midi_item_t)i) {
        case UI_MIDI_RX:
            if (k.rx == (uint8_t)MIDI_CFG_RX_OMNI) { snprintf(val, sizeof(val), "OMNI"); }
            else                                   { snprintf(val, sizeof(val), "%u", (unsigned)k.rx); }
            break;
        case UI_MIDI_TX:
            snprintf(val, sizeof(val), "%u", (unsigned)k.tx);
            break;
        case UI_MIDI_OUT_TYPE:
            snprintf(val, sizeof(val), "%s", otype[k.ot <= 2u ? k.ot : 0u]);
            break;
        case UI_MIDI_OUT_D1:
            if (k.ot == (uint8_t)PRESET_MIDI_OUT_OFF) { snprintf(val, sizeof(val), "-"); }
            else                                      { snprintf(val, sizeof(val), "%u", (unsigned)k.d1); }
            break;
        case UI_MIDI_OUT_D2:
            if (k.ot != (uint8_t)PRESET_MIDI_OUT_CC) { snprintf(val, sizeof(val), "-"); }
            else                                     { snprintf(val, sizeof(val), "%u", (unsigned)k.d2); }
            break;
        case UI_MIDI_IN_PC:
        default:
            if (k.in < 0) { snprintf(val, sizeof(val), "AUTO"); }
            else          { snprintf(val, sizeof(val), "%d", (int)k.in); }
            break;
        }

        st7735s_draw_string(0, y, sel ? ">" : " ", COL_ACCENT, COL_BG, 1);
        st7735s_draw_string(CHAR_W, y, label[i], sel ? COL_ACCENT : COL_FG, COL_BG, 1);
        st7735s_draw_string(96, y, val, sel ? COL_ACCENT : COL_FG, COL_BG, 1);
    }

    st7735s_draw_string(4, (uint16_t)(st7735s_height() - 22u),
                        "ENC: wart  wcisk: poz", COL_DIM, COL_BG, 1);
    st7735s_draw_string(4, (uint16_t)(st7735s_height() - 12u),
                        "B1 dl: zapis  ENC dl: wyj", COL_DIM, COL_BG, 1);
}

void ui_menu_render(ui_menu_t *m)
{
    /* Pelne czyszczenie tylko przy zmianie ekranu (i na ekranie nazwy, ktory
       jest rzadki i prosty). Poza tym przerysowujemy sam zmienione fragmenty. */
    const bool full = !s_painted || s_painted_screen != m->screen ||
                      m->screen == UI_SCR_NAME;
    if (full) {
        st7735s_fill_rect(0, HDR_H, st7735s_width(),
                          (uint16_t)(st7735s_height() - HDR_H), COL_BG);
    }

    hdr_key_t hk;
    memset(&hk, 0, sizeof(hk));
    hk.screen = (uint8_t)m->screen;
    hk.link   = (uint8_t)m->link;
    hk.dirty  = (m->dirty || m->cfg_dirty) ? 1u : 0u;
    hk.byp    = m->preset.bypass[PRESET_REVERB_BLOCK] ? 1u : 0u;
    /* Tryb live nie ma naglowka — na scenie ma byc tylko nazwa. */
    if (m->screen != UI_SCR_LIVE &&
        (full || memcmp(&hk, &s_hdr_key, sizeof(hk)) != 0)) {
        s_hdr_key = hk;
        draw_header(m);
    }

    switch (m->screen) {
    case UI_SCR_NAME:
        render_name(m);
        break;
    case UI_SCR_LIVE:
        render_live(m, full);
        break;
    case UI_SCR_MIDI:
        render_midi(m, full);
        break;
    case UI_SCR_MAIN:
    default:
        render_main(m, full);
        break;
    }

    s_painted        = true;
    s_painted_screen = m->screen;

    m->redraw = false;
}

#endif /* USE_HAL_DRIVER */

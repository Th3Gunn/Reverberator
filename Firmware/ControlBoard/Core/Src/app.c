#include "app.h"

#ifdef USE_HAL_DRIVER

#include "main.h"

#include "link_h723.h"
#include "hc595.h"
#include "midi.h"
#include "preset.h"
#include "st7735s.h"
#include "ui_input.h"
#include "ui_menu.h"
#include "usb_mode.h"
#include "usb_device.h"
#include "usbd_midi.h"
#include "w25q.h"

extern UART_HandleTypeDef huart1;   /* MIDI  */
extern UART_HandleTypeDef huart2;   /* H723  */

static ui_menu_t s_menu;
static preset_t  s_preset;

/* midi_in_pc wszystkich presetow w RAM-ie: Program Change z zewnatrz trzeba
   przypisac do presetu bez czytania 48 sektorow Flasha przy kazdej wiadomosci.
   Odswiezane przy zapisie presetu. */
static int16_t s_in_pc[PRESET_COUNT];

static void build_pc_map(void);

static uint32_t s_last_param_tx;
static uint32_t s_last_vol_tx;
static uint32_t s_last_redraw;

/* Ostatnia wiadomosc MIDI, ktora dotarla do aplikacji (po parserze) —
   rysowana na glownym ekranie, zeby odroznic "nie dochodzi" od "zle
   interpretowane" bez wchodzenia w ekran diagnostyczny. */
static midi_msg_t s_dbg_msg;
static uint32_t   s_dbg_count;

static bool s_flash_ok;
static bool s_boot_diag;     /* ekran diagnostyczny wciaz na wyswietlaczu */
static w25q_id_t s_flash_id; /* do pokazania na ekranie diagnostycznym */

/* USB MIDI ma wlasny parser — strumien z hosta jest niezalezny od tego,
   co przychodzi gniazdem TRS, i nie moga dzielic stanu running status. */
static midi_parser_t s_usb_parser;

/* Ostatnie wartosci wyslane do DSP — zeby nie powtarzac tych samych ramek. */
static int16_t s_sent_param[PRESET_MAX_BLOCKS][PRESET_MAX_PARAMS];
static int16_t s_sent_vol;

/* DSP (H723) nie trzyma presetow — zna tylko to, co dostal w PARAM_SET.
   Wartosc spoza zakresu 0..127 sprawia, ze flush_pending wysle parametr. */
#define APP_PARAM_UNSYNCED  ((int16_t)-1)

/* Numer presetu czekajacy na wyslanie (-1 = brak), gdy lacze bylo zajete. */
static int16_t s_pending_load = -1;

static void mark_dsp_unsynced(void)
{
    for (uint8_t b = 0; b < PRESET_MAX_BLOCKS; b++) {
        for (uint8_t q = 0; q < PRESET_MAX_PARAMS; q++) {
            s_sent_param[b][q] = APP_PARAM_UNSYNCED;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Ekran bledu — jedyna droga zeby zobaczyc, co poszlo nie tak,        */
/* skoro plytka nie ma innego wyjscia diagnostycznego.                 */
/* ------------------------------------------------------------------ */
static void show_boot_line(uint16_t row, const char *text, bool ok)
{
    st7735s_draw_string(4, (uint16_t)(4 + row * 10), text,
                        ok ? ST_GREEN : ST_RED, ST_BLACK, 1);
}

/* ------------------------------------------------------------------ */
/* Ekran diagnostyczny startu                                          */
/* ------------------------------------------------------------------ */
/*
 * Plytke ma kolega, nie autor firmware'u — wiec kazde pytanie "zmierz
 * oscyloskopem" kosztuje dzien. Ten ekran zamienia je w "popatrz na
 * wyswietlacz": zegar, ID Flasha, stan spoczynkowy linii MIDI RX, poziomy
 * przyciskow i enkoderow, plus ramka 1 px po obwodzie do wyznaczenia
 * offsetow panelu LCD.
 */
static void diag_line(uint8_t row, const char *text, uint16_t color)
{
    st7735s_draw_string(6, (uint16_t)(16 + row * 11), text, color, ST_BLACK, 1);
}

/*
 * Czesc ekranu odswiezana na zywo, zeby bylo widac, CO stoi, gdy ekran wisi:
 *  - TICK rosnie  -> SysTick zyje; stoi -> przerwania go zaglodzily,
 *  - LOOP rosnie  -> petla glowna chodzi; stoi -> zawieszenie w kodzie,
 *  - AUDIO p/ms   -> faza sekwencji 595 (0 reset, 1 czekanie, 2 gotowe)
 *                    i czas w tej fazie,
 *  - HELD         -> przyciski widziane po debounce (1 = wcisniety).
 * Pola maja stala szerokosc, bo tlo tekstu zamazuje tylko wlasne znaki.
 */
static uint32_t s_diag_loops;
static bool     s_diag_midi_high;   /* RX w spoczynku wysoko — wtedy wiersz 3 pokazuje bajty */

static void draw_boot_diag_live(void)
{
    char line[28];
    ui_input_state_t in;
    ui_input_get(&in);

    /* Surowe bajty z gniazda MIDI: ile, ile bledow UART i ostatnie 3. Pokazuje,
       co NAPRAWDE dochodzi do F411, zanim zajmie sie tym parser. */
    if (s_diag_midi_high) {
        uint32_t raw, err;
        uint8_t last[3];
        midi_port_debug(&raw, &err, last);
        snprintf(line, sizeof(line), "RX %lu E%lu %02X %02X %02X   ",
                 (unsigned long)raw, (unsigned long)err,
                 last[0], last[1], last[2]);
        diag_line(3, line, err ? ST_RED : ST_WHITE);
    }

    snprintf(line, sizeof(line), "AUDIO f%u %5lums   ",
             (unsigned)hc595_phase(), (unsigned long)hc595_elapsed_ms());
    diag_line(7, line, hc595_ready() ? ST_GREEN : ST_YELLOW);

    /* HELD = przyciski po debounce (1 = wcisniety) */
    snprintf(line, sizeof(line), "T%lu L%lu H%d%d%d      ",
             (unsigned long)HAL_GetTick(), (unsigned long)s_diag_loops,
             in.btn_held[0], in.btn_held[1], in.btn_held[2]);
    diag_line(8, line, in.btn_held[APP_DIAG_HOLD_BUTTON] ? ST_RED : ST_WHITE);

    /*
     * Lacze z H723 (USART2):
     *   b = surowe bajty z UART, f = poprawne ramki, c = bledy CRC,
     *   t = timeouty komend.
     * b=0          -> z H723 nie dochodzi NIC (kabel, piny, H723 nie odpowiada),
     * b>0 i f=0    -> bajty dochodza, ale to smieci (baudrate, zly zegar H723),
     * f rosnie, t=0 -> lacze zyje.
     */
    {
        link_stats_t st;
        link_port_get_stats(&st);
        const link_state_t ls = link_port_state();
        snprintf(line, sizeof(line), "LINK %s b%lu f%lu c%lu t%lu     ",
                 (ls == LINK_STATE_OK) ? "OK" : (ls == LINK_STATE_LOST) ? "!!" : "..",
                 (unsigned long)st.rx_bytes, (unsigned long)st.rx_frames,
                 (unsigned long)st.crc_errors, (unsigned long)st.timeouts);
        diag_line(9, line, (ls == LINK_STATE_OK) ? ST_GREEN
                         : (ls == LINK_STATE_LOST) ? ST_RED : ST_YELLOW);
    }
}

static void draw_boot_diag(void)
{
    char line[28];

    st7735s_fill_screen(ST_BLACK);

    /*
     * Ramka 1 px po obwodzie + znaczniki w narozach. Jesli panel ma inne
     * offsety niz ST7735S_XOFF/YOFF, ramka bedzie ucieta albo obok niej
     * pojawi sie pasek smieci — wtedy od razu wiadomo, ile poprawic.
     */
    st7735s_draw_rect(0, 0, st7735s_width(), st7735s_height(), ST_GREY);
    st7735s_fill_rect(0, 0, 3, 3, ST_RED);
    st7735s_fill_rect((uint16_t)(st7735s_width() - 3), 0, 3, 3, ST_GREEN);
    st7735s_fill_rect(0, (uint16_t)(st7735s_height() - 3), 3, 3, ST_BLUE);

    /* Godzina kompilacji na ekranie — zeby bylo widac, ktora wersja naprawde
       dziala na plytce (po wgraniu starego .elf wyglada tak samo, jesli nic
       sie nie zmienilo). */
    st7735s_draw_string(6, 4, "diag BTN3=stop " __TIME__, ST_YELLOW, ST_BLACK, 1);

    /* Zegar — bez tego nie ma sensu patrzec na USB ani MIDI. Wartosc bierze
       sie z rejestrow RCC, wiec pokazuje stan FAKTYCZNY, nie deklarowany. */
    {
        const uint32_t hz = HAL_RCC_GetSysClockFreq();
        snprintf(line, sizeof(line), "SYSCLK %lu.%lu MHz",
                 (unsigned long)(hz / 1000000u),
                 (unsigned long)((hz % 1000000u) / 100000u));
        diag_line(0, line, (hz >= 95000000u && hz <= 97000000u) ? ST_GREEN : ST_RED);
    }

    /* Flash: pelne JEDEC ID, nie tylko OK/BLAD. 0xEF 0x40 0x1x = Winbond. */
    if (s_flash_ok) {
        snprintf(line, sizeof(line), "FLASH %02X %02X %02X %luK",
                 s_flash_id.manufacturer, s_flash_id.mem_type, s_flash_id.capacity,
                 (unsigned long)(s_flash_id.size_bytes / 1024u));
        diag_line(1, line, ST_GREEN);
    } else {
        diag_line(1, "FLASH: brak odpowiedzi", ST_RED);
    }

    /*
     * MIDI IN. Stan spoczynkowy UART to WYSOKI. H11L1 odwraca sygnal, a F411
     * nie ma bitow RXINV/TXINV (sa dopiero od F0/F3/F7/L4), wiec jesli linia
     * spoczywa nisko, programowo sie tego nie naprawi — trzeba inwersji na
     * wolnych bramkach 74HC14. Pin jest w trybie AF, ale rejestr IDR nadal
     * pokazuje poziom na nozce, wiec odczyt jest wiarygodny.
     */
    {
        const bool high = (HAL_GPIO_ReadPin(MIDI_RX_GPIO_Port, MIDI_RX_Pin) == GPIO_PIN_SET);
        s_diag_midi_high = high;
        diag_line(2, high ? "MIDI RX spoczynek: WYS" : "MIDI RX: NISKI!",
                  high ? ST_GREEN : ST_RED);
        if (!high) {
            diag_line(3, " -> inwersja 74HC14", ST_YELLOW);
        }
    }

    /* Przyciski: z pull-upem i zwieraniem do masy spoczynek to 111. */
    snprintf(line, sizeof(line), "BTN %d%d%d (spoczynek)",
             HAL_GPIO_ReadPin(BUTTON1_GPIO_Port, BUTTON1_Pin) == GPIO_PIN_SET,
             HAL_GPIO_ReadPin(BUTTON2_GPIO_Port, BUTTON2_Pin) == GPIO_PIN_SET,
             HAL_GPIO_ReadPin(BUTTON3_GPIO_Port, BUTTON3_Pin) == GPIO_PIN_SET);
    diag_line(4, line, ST_WHITE);

    /*
     * Enkodery, kolejnosc A1 B1 A2 B2 A3 B3. DO ROZSTRZYGNIECIA: czy tez
     * zwieraja do masy (wtedy spoczynek 111111 tylko z podciagnieciem,
     * ktorego CubeMX im nie daje), czy sa aktywnie wysterowane przez 74HC14.
     * Ten odczyt wystarczy, zeby odpowiedziec bez oscyloskopu.
     */
    snprintf(line, sizeof(line), "ENC %d%d %d%d %d%d",
             HAL_GPIO_ReadPin(ENCODER1_A_GPIO_Port, ENCODER1_A_Pin) == GPIO_PIN_SET,
             HAL_GPIO_ReadPin(ENCODER1_B_GPIO_Port, ENCODER1_B_Pin) == GPIO_PIN_SET,
             HAL_GPIO_ReadPin(ENCODER2_A_GPIO_Port, ENCODER2_A_Pin) == GPIO_PIN_SET,
             HAL_GPIO_ReadPin(ENCODER2_B_GPIO_Port, ENCODER2_B_Pin) == GPIO_PIN_SET,
             HAL_GPIO_ReadPin(ENCODER3_A_GPIO_Port, ENCODER3_A_Pin) == GPIO_PIN_SET,
             HAL_GPIO_ReadPin(ENCODER3_B_GPIO_Port, ENCODER3_B_Pin) == GPIO_PIN_SET);
    diag_line(5, line, ST_WHITE);

    /* Potencjometry — surowe kody ADC. Zero na wszystkich trzech znaczy, ze
       DMA nie chodzi, a nie ze galki sa skrecone. */
    snprintf(line, sizeof(line), "POT %4u %4u %4u",
             ui_input_adc_raw(0), ui_input_adc_raw(1), ui_input_adc_raw(2));
    diag_line(6, line, ST_WHITE);

    draw_boot_diag_live();
}

/* ------------------------------------------------------------------ */
void app_init(void)
{
    /* SysTick niesie odmierzanie sekwencji 595 i debounce wejsc — musi
       przebijac przerwania ADC/USB, a HAL domyslnie daje mu priorytet 15. */
    HAL_NVIC_SetPriority(SysTick_IRQn, 0, 0);

    /* 1. 74HC595 — NAJPIERW, bo trzyma reset PCM1804 (QH') i soft mute DAC
          (QE). Im szybciej po wlaczeniu zasilania reset bedzie wcisniety,
          tym mniejsza szansa, ze ADC wystartuje bez stabilnego zegara.
          hc595_init() wystawia stan startowy od razu i uruchamia sekwencje;
          jej dalszy przebieg idzie przez hc595_tick_1ms() + hc595_service(),
          zeby kilkusekundowe czekanie NIE blokowalo petli glownej. */
    hc595_init();

    /* 2. LCD — zeby kolejne bledy bylo gdzie pokazac. */
    st7735s_init();
    st7735s_fill_screen(ST_BLACK);
    st7735s_draw_string(4, 4, "STryMon boot", ST_WHITE, ST_BLACK, 1);

    /* 3. USB: tryb DEVICE, VBUS wylaczony. usb_mode_set podnosi stos
          przez hook usb_mode_start_device() z usb_device.c. */
    usb_mode_init();
    midi_parser_reset(&s_usb_parser);
    usb_mode_set(USB_MODE_DEVICE);

    /* 4. Flash i presety. */
    s_flash_ok = (w25q_init() == W25Q_OK) &&
                 (preset_storage_init() == PRESET_OK);
    (void)w25q_read_id(&s_flash_id);
    show_boot_line(2, s_flash_ok ? "Flash OK" : "Flash BLAD", s_flash_ok);

    if (s_flash_ok) {
        /*
         * Pierwsze uruchomienie (albo pierwsze po zmianie formatu slotu na
         * wersje 2) — w sektorze presetu 0 nie ma nic czytelnego. Wtedy
         * zapisujemy caly zestaw wartosci domyslnych, zamiast oddawac je
         * tylko w RAM-ie: inaczej urzadzenie po kazdym restarcie wyglada
         * jak sformatowane na nowo, a pierwszy zapis presetu trafialby do
         * sektora obok slotow w starym formacie.
         */
        if (preset_load(0, &s_preset) == PRESET_ERR_EMPTY) {
            show_boot_line(3, "Flash: pierwszy start", true);
            if (preset_format_all() == PRESET_OK) {
                (void)preset_load(0, &s_preset);
            }
        }
    } else {
        preset_set_defaults(&s_preset, 0);
    }

    /* 5. Wejscia: ADC z DMA + polling enkoderow/przyciskow z SysTicka. */
    const bool adc_ok = ui_input_start_adc();
    show_boot_line(4, adc_ok ? "ADC OK" : "ADC BLAD", adc_ok);

    /* 6. Komunikacja. */
    midi_port_init(&huart1);
    link_port_init(&huart2);

    /* 7. UI. */
    ui_menu_init(&s_menu, &s_preset);
    {
        midi_cfg_t cfg;
        midi_cfg_defaults(&cfg);
        if (s_flash_ok) {
            (void)midi_cfg_load(&cfg);
        }
        ui_menu_set_cfg(&s_menu, &cfg);
    }
    build_pc_map();

    /*
     * Zamiast HAL_Delay czekamy tym, co i tak trwa: sekwencja startowa toru
     * audio zajmuje ok. 3,3 s, wiec ekran diagnostyczny wisi dokladnie tyle,
     * ile trzeba, i nie kradnie ani milisekundy.
     */
    HAL_Delay(150);            /* zeby dolecialy pierwsze probki z ADC */
    draw_boot_diag();
    s_boot_diag = true;

    /* Stan poczatkowy do DSP. Glosnosc jest po stronie DSP — na tej
       plytce nie ma tlumika, ktory dalo by sie ustawic lokalnie. */
    s_sent_vol = s_preset.master_vol;
    /* DSP po starcie ma wlasne wartosci domyslne — wyslij mu caly zestaw. */
    mark_dsp_unsynced();

}

/* ------------------------------------------------------------------ */
void app_tick_1ms(void)
{
    ui_input_poll_1ms();
    hc595_tick_1ms();   /* tylko odmierza czas sekwencji, nie rusza GPIO */
}

/* ------------------------------------------------------------------ */
/* Wykonanie akcji z menu                                              */
/* ------------------------------------------------------------------ */
static void build_pc_map(void)
{
    for (uint8_t i = 0; i < PRESET_COUNT; i++) {
        preset_t t;
        s_in_pc[i] = (int16_t)PRESET_MIDI_IN_AUTO;
        if (s_flash_ok && preset_load(i, &t) != PRESET_ERR_FLASH) {
            s_in_pc[i] = t.midi_in_pc;
        }
    }
}

/* Wiadomosc ustawiona w menu MIDI presetu — na DIN i na USB, kanal TX z menu. */
static void send_midi_out(const preset_t *p)
{
    uint8_t msg[3];
    size_t  n;
    const uint8_t ch = (uint8_t)(s_menu.cfg.tx_ch - 1u);

    if (p->midi_out_type == PRESET_MIDI_OUT_PC) {
        n = midi_build_program_change(msg, ch, p->midi_out_d1);
    } else if (p->midi_out_type == PRESET_MIDI_OUT_CC) {
        n = midi_build_cc(msg, ch, p->midi_out_d1, p->midi_out_d2);
    } else {
        return;
    }
    (void)midi_port_send(msg, (uint16_t)n);
    (void)usb_midi_send_msg(msg, (uint8_t)n);
}

static void do_load_preset(uint8_t idx)
{
    preset_t p;

    if (s_flash_ok) {
        (void)preset_load(idx, &p);
    } else {
        preset_set_defaults(&p, idx);
    }
    p.index = idx;

    ui_menu_set_preset(&s_menu, &p);
    s_preset = p;

    /* PRESET_LOAD zapamietuje tylko numer — parametry DSP dostaje potem
       z flush_pending (ENGINE pierwszy). Gdy lacze zajete, ponowimy. */
    s_pending_load = (int16_t)idx;
    if (link_port_send(LINK_CMD_PRESET_LOAD, &idx, 1)) {
        s_pending_load = -1;
    }
    mark_dsp_unsynced();

    s_sent_vol = p.master_vol;

    /* Wiadomosc z menu MIDI presetu; gdy jej nie ma, rozglos numer presetu
       do hosta USB — dzieki temu DAW nadaza za tym, co uzytkownik wybral
       na urzadzeniu. */
    if (p.midi_out_type != PRESET_MIDI_OUT_OFF) {
        send_midi_out(&p);
    } else {
        uint8_t pc[2];
        const size_t n = midi_build_program_change(
            pc, (uint8_t)(s_menu.cfg.tx_ch - 1u), idx);
        (void)usb_midi_send_msg(pc, (uint8_t)n);
    }

}

static void do_action(const ui_action_t *a, uint32_t now)
{
    switch (a->type) {

    case UI_ACT_LOAD_PRESET:
        do_load_preset(a->a);
        break;

    case UI_ACT_SAVE_PRESET:
        if (s_flash_ok) {
            (void)preset_save(a->a, &s_menu.preset);
            s_in_pc[a->a] = s_menu.preset.midi_in_pc;
        }
        break;

    case UI_ACT_SAVE_CFG:
        if (s_flash_ok) {
            (void)midi_cfg_save(&s_menu.cfg);
        }
        break;

    case UI_ACT_PARAM_SET:
        if ((now - s_last_param_tx) < APP_PARAM_MIN_INTERVAL_MS) {
            break;   /* za wczesnie — kolejna zmiana i tak zaraz przyjdzie */
        }
        if (a->v == s_sent_param[a->a][a->b]) {
            break;   /* nic sie nie zmienilo wzgledem tego, co DSP juz ma */
        }
        {
            const uint8_t payload[4] = {
                a->a, a->b,
                (uint8_t)((uint16_t)a->v & 0xFFu),
                (uint8_t)((uint16_t)a->v >> 8),
            };
            if (link_port_send(LINK_CMD_PARAM_SET, payload, 4)) {
                s_sent_param[a->a][a->b] = a->v;
                s_last_param_tx = now;
            }
        }
        break;

    case UI_ACT_BYPASS_SET: {
        const uint8_t payload[2] = { a->a, (uint8_t)(a->v ? 1u : 0u) };
        (void)link_port_send(LINK_CMD_BYPASS_SET, payload, 2);
        break;
    }

    case UI_ACT_MASTER_VOL:
        if ((now - s_last_vol_tx) >= APP_VOL_MIN_INTERVAL_MS && a->v != s_sent_vol) {
            const int16_t wire = (a->v < APP_MASTER_VOL_WIRE_MIN)
                                     ? (int16_t)APP_MASTER_VOL_WIRE_MIN : a->v;
            const uint8_t payload[2] = {
                (uint8_t)((uint16_t)wire & 0xFFu),
                (uint8_t)((uint16_t)wire >> 8),
            };
            if (link_port_send(LINK_CMD_MASTER_VOL, payload, 2)) {
                s_sent_vol   = a->v;
                s_last_vol_tx = now;
            }
        }
        break;

    default:
        break;
    }
}

/*
 * Zmiana, ktora wpadla w okno ograniczenia czestotliwosci, jest tylko
 * odlozona — wysylamy ja przy pierwszym obiegu, w ktorym wolno. Bez tego
 * ostatnia wartosc szybkiego sweepu (potencjometr, CC z DAW) ginie i DSP
 * zostaje na przedostatniej.
 */
static void flush_pending(uint32_t now)
{
    if (s_menu.preset.master_vol != s_sent_vol) {
        const ui_action_t a = { UI_ACT_MASTER_VOL, 0, 0, s_menu.preset.master_vol };
        do_action(&a, now);
    }
    /* Najpierw numer presetu, dopiero po nim parametry. */
    if (s_pending_load >= 0) {
        const uint8_t idx = (uint8_t)s_pending_load;
        if (link_port_send(LINK_CMD_PRESET_LOAD, &idx, 1)) {
            s_pending_load = -1;
        }
        return;
    }
    /* ENGINE i TYPE przed reszta: zmiana silnika w DSP przebudowuje pogłos. */
    static const uint8_t order[PRESET_PARAM_COUNT] = {
        PRESET_PARAM_ENGINE, PRESET_PARAM_TYPE, PRESET_PARAM_VOLUME,
        PRESET_PARAM_MIX, PRESET_PARAM_DECAY, PRESET_PARAM_SIZE,
        PRESET_PARAM_LOW_CUT, PRESET_PARAM_HIGH_CUT, PRESET_PARAM_PREDELAY,
        PRESET_PARAM_P1, PRESET_PARAM_P2, PRESET_PARAM_P3,
    };
    for (uint8_t i = 0; i < (uint8_t)PRESET_PARAM_COUNT; i++) {
        const uint8_t q = order[i];
        const int16_t v = s_menu.preset.param[PRESET_REVERB_BLOCK][q];
        if (v != s_sent_param[PRESET_REVERB_BLOCK][q]) {
            const ui_action_t a = { UI_ACT_PARAM_SET,
                                    (uint8_t)PRESET_REVERB_BLOCK, q, v };
            do_action(&a, now);
        }
    }
}

/* ------------------------------------------------------------------ */
/* MIDI IN                                                             */
/* ------------------------------------------------------------------ */
static void handle_midi_msg(const midi_msg_t *m, uint32_t now)
{
    midi_msg_t msg = *m;
    s_dbg_msg = msg;
    s_dbg_count++;
    s_menu.redraw = true;   /* odswiez linie diagnostyczna nawet przy nieznanym CC */

    /* Kanal RX z menu MIDI. Filtr stoi PO zapisie do s_dbg_msg: gdy ktos
       pomyli kanaly, na ekranie widac, ze wiadomosc dochodzi, tylko jest
       odrzucana. Komunikaty systemowe i czasu rzeczywistego nie maja kanalu. */
    if (msg.status < 0xF0u && !midi_cfg_rx_accepts(&s_menu.cfg, msg.channel)) {
        return;
    }
    {
        switch (msg.status) {

        case MIDI_PROGRAM_CHANGE:
            /* Standardowy sposob zmiany presetu z kontrolera nozniego. */
            {
                /* PC przypisany jawnie w menu MIDI wygrywa z numerem presetu. */
                const int16_t idx = preset_resolve_pc(s_in_pc, msg.data1);
                if (idx >= 0) {
                    do_load_preset((uint8_t)idx);
                    s_menu.redraw = true;
                }
            }
            break;

        case MIDI_CONTROL_CHANGE:
            /* CC 70..76 -> parametry poglosu. Skala CC i skala parametru to
               ta sama 0..127, wiec nie ma tu zadnego przeliczania. */
            if (msg.data1 >= APP_MIDI_CC_PARAM_FIRST &&
                msg.data1 <  APP_MIDI_CC_PARAM_FIRST + (uint8_t)PRESET_PARAM_COUNT) {
                const uint8_t q = (uint8_t)(msg.data1 - APP_MIDI_CC_PARAM_FIRST);

                /* To samo przycinanie i te same akcje co przy potencjometrze;
                   zmiana silnika poprawia tez zalezny od niego TYPE. */
                ui_action_t acts[UI_MAX_ACTIONS];
                const uint8_t cnt = ui_menu_set_param(&s_menu, q, (int16_t)msg.data2, acts);
                for (uint8_t i = 0; i < cnt; i++) {
                    do_action(&acts[i], now);
                }
                s_menu.redraw = true;
            } else if (msg.data1 == APP_MIDI_CC_VOLUME ||
                       msg.data1 == APP_MIDI_CC_EXPRESSION) {
                /* CC 0..127 -> zakres tlumika w 0,1 dB */
                const int32_t span = PRESET_VOL_MAX - APP_MASTER_VOL_WIRE_MIN;
                const int16_t v = (int16_t)(APP_MASTER_VOL_WIRE_MIN
                                    + (int32_t)msg.data2 * span / 127);
                s_menu.preset.master_vol = v;
                s_menu.dirty  = true;
                s_menu.redraw = true;

                const ui_action_t a = { UI_ACT_MASTER_VOL, 0, 0, v };
                do_action(&a, now);
            }
            break;

        default:
            break;
        }
    }
}

static void handle_midi(uint32_t now)
{
    midi_msg_t msg;

    /* Gniazdo TRS (USART1) */
    while (midi_port_poll(&msg)) {
        handle_midi_msg(&msg, now);
    }

    /* Host USB — te same komunikaty, ten sam skutek. */
    uint8_t buf[64];
    const uint16_t n = usbd_midi_receive(buf, sizeof(buf));
    for (uint16_t i = 0; i < n; i++) {
        if (midi_parser_feed(&s_usb_parser, buf[i], &msg)) {
            handle_midi_msg(&msg, now);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Ramki od DSP                                                        */
/* ------------------------------------------------------------------ */
static void handle_link_frames(void)
{
    link_frame_t f;

    while (link_port_poll(&f)) {
        if (f.cmd == LINK_CMD_STATE_REPORT && f.len >= 3) {
            /* f.payload[0] = preset, [1] = obciazenie CPU, [2] = flagi.
               Na razie tylko odswiezamy ekran; wskaznik obciazenia DSP
               dojdzie, gdy kolega ustali znaczenie flag. */
            s_menu.redraw = true;
        }
    }
}

/* ------------------------------------------------------------------ */
void app_run_once(void)
{
    const uint32_t now = HAL_GetTick();

    ui_input_state_t in;
    ui_input_get(&in);

    /*
     * Ekran diagnostyczny wisi, dopoki tor audio wychodzi z resetu, a jesli
     * ktos trzyma BTN3 — tak dlugo, jak go trzyma. Zdarzenia z wejsc sa w tym
     * czasie odczytywane i wyrzucane, zeby po wejsciu do UI nie wystrzelila
     * salwa nagromadzonych akcji.
     */
    if (s_boot_diag) {
        static uint32_t s_diag_last;
        s_diag_loops++;
        if ((now - s_diag_last) >= 200u) {
            s_diag_last = now;
            draw_boot_diag_live();
        }
        (void)hc595_service();
        link_port_task(now);   /* lacze zyje tez na ekranie diagnostycznym */
        if (hc595_ready() && !in.btn_held[APP_DIAG_HOLD_BUTTON]) {
            s_boot_diag   = false;
            s_menu.redraw = true;
            ui_menu_render(&s_menu);
        }
        return;
    }

    ui_action_t acts[UI_MAX_ACTIONS];
    const uint8_t n = ui_menu_update(&s_menu, &in, acts);
    for (uint8_t i = 0; i < n; i++) {
        do_action(&acts[i], now);
    }

    /* Potencjometry obsluguje ui_menu_update() razem z reszta wejsc —
       przypisanie galek do parametrow i catch-up to czesc nawigacji. */
    handle_midi(now);
    flush_pending(now);

    /* Kolejny krok sekwencji startowej toru audio, jesli jest gotowy. */
    if (hc595_service()) {
        s_menu.redraw = true;
    }

    link_port_task(now);
    handle_link_frames();
    ui_menu_set_link(&s_menu, link_port_state());

    if (s_menu.redraw && (now - s_last_redraw) >= APP_REDRAW_MIN_INTERVAL_MS) {
        ui_menu_render(&s_menu);
        s_last_redraw = now;
    }
}

#endif /* USE_HAL_DRIVER */

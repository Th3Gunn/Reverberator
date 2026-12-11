/**
 * preset.h — presety STryMon: banki, struktura, serializacja i zapis do Flasha.
 *
 * BANKI (wymaganie z 12.09.2026)
 * -----------------------------
 * Presety sa zorganizowane w banki po trzy: **A, B, C**. Przycisk 1/2/3
 * wybiera litere w biezacym banku, kombinacje przyciskow zmieniaja bank
 * (patrz ui_menu.h). Numer presetu widziany przez Flash, MIDI i DSP jest
 * plaski: `index = bank * PRESET_PER_BANK + slot`.
 *
 * PRESET_BANK_COUNT = 16 daje 48 presetow. Dwa powody wlasnie tyle:
 *   - MIDI Program Change ma zakres 0..127, wiec caly zestaw adresuje sie
 *     jednym komunikatem bez bankow MIDI (CC 0/32);
 *   - 48 sektorow po 4 KB = 192 KB Flasha, czyli miesci sie nawet w W25Q16.
 * Zmiana tej liczby nie wymaga niczego poza przeliczeniem miejsca we Flashu
 * (preset_storage_init() to sprawdza).
 *
 * ROZMIESZCZENIE W PAMIECI W25Qxx
 * -------------------------------
 * Kazdy preset ma wlasny sektor 4 KB (preset i -> adres i * 4096) — zapis
 * jednego presetu nigdy nie wymaga przepisywania sasiednich, bo kasowanie
 * w W25Q dziala na calych sektorach.
 *
 * Wewnatrz sektora jest 16 slotow po 256 B (rozmiar strony). **Slot ma stala,
 * niezmienna dlugosc** — nie ma tu zadnego pakowania o zmiennej dlugosci,
 * wiec adres kazdego slotu jest znany z gory, a zapis nie moze "urosnac"
 * i wejsc na sasiada (wymaganie z 12.09.2026). Zapis idzie do pierwszego
 * wolnego slotu, a kasowanie sektora nastepuje dopiero, gdy wszystkie 16
 * sie zapelni. To zmniejsza liczbe cykli kasowania 16-krotnie: przy
 * deklarowanych 100 000 cykli na sektor daje 1,6 mln zapisow presetu
 * zamiast 100 000. Wazny wynik do opisania w pracy.
 *
 * Aktualny jest slot o najwyzszym numerze sekwencyjnym `seq` z poprawnym CRC.
 * Slot uszkodzony (np. zanik zasilania w trakcie zapisu) ma zle CRC i jest
 * pomijany — wtedy obowiazuje poprzedni. Zapis presetu nie moze wiec
 * zniszczyc poprzedniej dzialajacej wersji.
 *
 * SERIALIZACJA
 * ------------
 * Jawna, bajt po bajcie, little-endian — NIE memcpy struktury. Powody:
 *   1. H723 moze czytac te same dane (dump presetow po USB/UART), a padding
 *      struktur bywa rozny miedzy kompilacjami;
 *   2. format zapisany w pamieci nie zmienia sie przy zmianie kolejnosci
 *      pol w strukturze C — inaczej po refaktorze wszystkie presety
 *      uzytkownika staja sie smieciami.
 *
 * Uklad slotu (256 B) — WERSJA 3 (nazwa 16 znakow, 12 parametrow poglosu w bloku):
 *   0    4  magic "STRY"
 *   4    1  wersja formatu (2)
 *   5    1  numer presetu (plaski, 0..PRESET_COUNT-1)
 *   6    4  seq (LE)
 *   10  16  nazwa ASCII, dopelniona zerami
 *   26   2  glosnosc glowna, int16 LE, jednostka 0,1 dB (<= 0)
 *   28   8  bypass[8]  (0 = omijany, 1 = aktywny)
 *   36 192  params[8][12], int16 LE
 *   228  1  MIDI OUT: typ wiadomosci wysylanej po aktywacji (0 brak, 1 PC, 2 CC)
 *   229  1  MIDI OUT: bajt danych 1 (numer programu albo numer CC)
 *   230  1  MIDI OUT: bajt danych 2 (wartosc CC)
 *   231  1  MIDI IN: numer PC aktywujacy ten preset + 1 (0 = domyslny, czyli
 *           numer presetu)
 *   232 22  rezerwa (zera) — miejsce na dodatkowe parametry bez zmiany wersji
 *   254  2  CRC-16/CCITT-FALSE z bajtow 0..253
 *
 * Pola MIDI siedza w dawnej rezerwie, ktora byla zerami, wiec slot zapisany
 * przed ich dodaniem czyta sie poprawnie jako "brak wiadomosci, PC domyslny"
 * i nie trzeba podnosic wersji formatu.
 *
 * Presety zapisane w starszej wersji sa odrzucane (inna wersja formatu =
 * ignoruj): wersja 3 poszerzyla macierz parametrow z 8 do 12 kolumn, wiec
 * przesunely sie pola za nia. Po wgraniu tego firmware'u pierwszy start
 * formatuje pamiec sam (preset 0 jest nieczytelny). Nikt nie ma jeszcze
 * presetow na plytce, wiec migracja nie ma sensu.
 */
#ifndef PRESET_H
#define PRESET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* --- Banki ----------------------------------------------------------- */
#define PRESET_PER_BANK      3u              /* A, B, C */
#define PRESET_BANK_COUNT   16u
#define PRESET_COUNT        (PRESET_BANK_COUNT * PRESET_PER_BANK)   /* 48 */

#define PRESET_MAX_BLOCKS    8u
#define PRESET_MAX_PARAMS   12u
#define PRESET_NAME_LEN     16u

#define PRESET_SLOT_SIZE   256u
#define PRESET_SECTOR_SIZE 4096u
#define PRESET_SLOTS_PER_SECTOR  (PRESET_SECTOR_SIZE / PRESET_SLOT_SIZE)  /* 16 */

#define PRESET_MAGIC0 'S'
#define PRESET_MAGIC1 'T'
#define PRESET_MAGIC2 'R'
#define PRESET_MAGIC3 'Y'

#define PRESET_FORMAT_VERSION 3u

/* Zakres glosnosci glownej: 0 = 0 dB, -775 = -77,5 dB */
#define PRESET_VOL_MIN  (-775)
#define PRESET_VOL_MAX  (0)

/* --- Parametry efektu ------------------------------------------------ */
/*
 * Parametry poglosu z kodu DSP (STM32Core, fx_dsp.h, struktura ReverbFX).
 * Siedza w bloku PRESET_REVERB_BLOCK macierzy param[][], bo protokol do DSP
 * adresuje parametry para (block_id, param_id).
 *
 * Zakres **0..127** dla wszystkich oprocz wyborow (ENGINE, TYPE) — tak jak w
 * DSP i bez przeliczania zgodny z MIDI CC.
 *
 * Silnik (ENGINE) i rodzaj (TYPE) wybieraja algorytm. Nie kazdy rodzaj uzywa
 * wszystkich parametrow, a P1..P3 maja znaczenie zalezne od silnika:
 *
 *   FREEVERB  TYPE: brak (1 rodzaj)   P1 = SPREAD (rozstaw stereo)
 *                                     SIZE i P2 nie sa uzywane
 *   DATTORRO  TYPE: PLATE / BLOOM     P1 = LFO RATE, P2 = DIFFUS (plate)
 *                                     albo SWELL (bloom)
 *   FDN       TYPE: HADAMARD /        P1 = MTX SIZE (4, 8 albo 16),
 *             HOUSEHOLDER             P2 = DIFFUS
 *   P3        nie jest jeszcze uzywany przez DSP (commit "added param3")
 *
 * UWAGA na dwie rozne "glosnosci":
 *   - PRESET_PARAM_VOLUME  — poziom wyjsciowy TEGO presetu (0..127),
 *     zapisywany w presecie i wysylany jako PARAM_SET;
 *   - preset_t.master_vol  — glosnosc globalna w 0,1 dB, sterowana MIDI CC 7
 *     i wysylana ramka LINK_CMD_MASTER_VOL.
 *
 * Numery 0..6 zostaly bez zmian od 12.09 (MIDI CC 70..76); nowe dostaly
 * kolejne numery, wiec CC 77..81.
 */
typedef enum {
    PRESET_PARAM_VOLUME = 0,
    PRESET_PARAM_MIX,
    PRESET_PARAM_DECAY,
    PRESET_PARAM_SIZE,
    PRESET_PARAM_LOW_CUT,       /* filtr gornoprzepustowy DSP (hp) */
    PRESET_PARAM_HIGH_CUT,      /* filtr dolnoprzepustowy DSP (lp) */
    PRESET_PARAM_TYPE,          /* rodzaj w ramach silnika */
    PRESET_PARAM_ENGINE,        /* silnik poglosu: PRESET_ENGINE_* */
    PRESET_PARAM_PREDELAY,
    PRESET_PARAM_P1,            /* znaczenie zalezy od silnika */
    PRESET_PARAM_P2,
    PRESET_PARAM_P3,
    PRESET_PARAM_COUNT,         /* 12 */
} preset_param_id_t;

typedef enum {
    PRESET_ENGINE_FREEVERB = 0,
    PRESET_ENGINE_DATTORRO = 1,
    PRESET_ENGINE_FDN      = 2,
    PRESET_ENGINE_COUNT,
} preset_engine_t;

#define PRESET_REVERB_BLOCK   0u
#define PRESET_PARAM_MIN      0
#define PRESET_PARAM_MAX      127

/* --- MIDI presetu ---------------------------------------------------- */
#define PRESET_MIDI_OUT_OFF   0u   /* nic nie wysylaj po aktywacji */
#define PRESET_MIDI_OUT_PC    1u   /* Program Change, d1 = program */
#define PRESET_MIDI_OUT_CC    2u   /* Control Change, d1 = CC, d2 = wartosc */
#define PRESET_MIDI_IN_AUTO   (-1) /* aktywuje go PC rowny jego numerowi */

typedef struct {
    uint8_t index;                                   /* 0..PRESET_COUNT-1 */
    uint32_t seq;                                    /* rosnie z kazdym zapisem */
    char    name[PRESET_NAME_LEN + 1];               /* +1 na terminator */
    int16_t master_vol;                              /* 0,1 dB, <= 0 */
    uint8_t bypass[PRESET_MAX_BLOCKS];               /* 0/1 */
    int16_t param[PRESET_MAX_BLOCKS][PRESET_MAX_PARAMS];

    /* Wiadomosc wysylana po aktywacji presetu (MIDI OUT i USB). */
    uint8_t midi_out_type;                           /* PRESET_MIDI_OUT_* */
    uint8_t midi_out_d1;                             /* 0..127 */
    uint8_t midi_out_d2;                             /* 0..127 */
    /* Wiadomosc aktywujaca preset: numer PC 0..127 albo PRESET_MIDI_IN_AUTO. */
    int16_t midi_in_pc;
} preset_t;

/* --- Ustawienia MIDI wspolne dla calego urzadzenia --------------------- */
/*
 * Kanaly sa globalne, a nie per preset: kontroler nozny jest ustawiony na
 * jeden kanal i zmiana presetu nie moze zmieniac, kogo urzadzenie slucha.
 * Leza w osobnym sektorze Flasha (numer PRESET_COUNT), tuz za presetami,
 * zapisywane ta sama metoda co presety (kolejne sloty, kasowanie dopiero
 * po zapelnieniu sektora).
 */
#define MIDI_CFG_RX_OMNI   0u     /* nasluchuj na wszystkich kanalach */
#define MIDI_CFG_CH_MAX    16u

typedef struct {
    uint8_t  rx_ch;   /* 0 = OMNI, 1..16 */
    uint8_t  tx_ch;   /* 1..16 */
    uint32_t seq;
} midi_cfg_t;

void midi_cfg_defaults(midi_cfg_t *c);
void midi_cfg_clamp(midi_cfg_t *c);
void midi_cfg_serialize(const midi_cfg_t *c, uint8_t *out);
bool midi_cfg_deserialize(const uint8_t *in, midi_cfg_t *out);

/** Czy komunikat z kanalu `ch` (0..15) ma byc przyjety przy tym ustawieniu RX. */
bool midi_cfg_rx_accepts(const midi_cfg_t *c, uint8_t ch);

/**
 * Ktory preset aktywuje Program Change `pc`.
 * @param in_pc tablica midi_in_pc wszystkich presetow (PRESET_COUNT pozycji)
 * @return numer presetu albo -1, gdy zaden. Najpierw wygrywa preset z jawnie
 *         przypisanym numerem; potem preset o numerze rownym pc, o ile sam
 *         nie oddal swojego numeru komus innemu.
 */
int16_t preset_resolve_pc(const int16_t in_pc[PRESET_COUNT], uint8_t pc);

typedef enum {
    PRESET_OK = 0,
    PRESET_ERR_PARAM,
    PRESET_ERR_EMPTY,     /* sektor pusty albo bez poprawnego slotu */
    PRESET_ERR_FLASH,
} preset_status_t;

/* ---------------- Banki (czysta arytmetyka) ---------------------------- */

static inline uint8_t preset_index_of(uint8_t bank, uint8_t slot)
{
    return (uint8_t)(bank * PRESET_PER_BANK + slot);
}

static inline uint8_t preset_bank_of(uint8_t index)
{
    return (uint8_t)(index / PRESET_PER_BANK);
}

static inline uint8_t preset_slot_of(uint8_t index)
{
    return (uint8_t)(index % PRESET_PER_BANK);
}

/** 'A', 'B' albo 'C'. */
static inline char preset_slot_letter(uint8_t slot)
{
    return (char)('A' + (slot % PRESET_PER_BANK));
}

/* ---------------- Opis parametrow -------------------------------------- */

/** Ogolna nazwa parametru (maks. 8 znakow, bez ogonkow), niezalezna od silnika. */
const char *preset_param_name(uint8_t param_id);

/** Nazwa parametru dla wybranego silnika i rodzaju (P1/P2 zmieniaja znaczenie). */
const char *preset_param_name_for(uint8_t engine, uint8_t type, uint8_t param_id);

/** Gorny kraniec zakresu parametru, najszerszy ze wszystkich silnikow. */
int16_t preset_param_max(uint8_t param_id);

/**
 * Gorny kraniec zakresu parametru w presecie o parametrach `rv` (blok poglosu):
 * zakres TYPE zalezy od wybranego silnika.
 */
int16_t preset_param_max_for(const int16_t *rv, uint8_t param_id);

/** Ile rodzajow ma silnik (FREEVERB 1, DATTORRO 2, FDN 2). */
uint8_t preset_type_count(uint8_t engine);

/** Nazwy do wyswietlenia (maks. 8 znakow). */
const char *preset_engine_name(uint8_t engine);
const char *preset_type_name(uint8_t engine, uint8_t type);

/** Czy dany silnik i rodzaj w ogole uzywaja tego parametru. */
bool preset_param_active(uint8_t engine, uint8_t type, uint8_t param_id);

/**
 * Lista parametrow do pokazania w UI, w kolejnosci wyswietlania: ENGINE,
 * TYPE, VOLUME, MIX, DECAY, SIZE, PREDELAY, LOW CUT, HIGH CUT, P1..P3 —
 * bez tych, ktorych wybrany silnik nie uzywa. ENGINE jest zawsze pierwszy,
 * wiec jego potencjometr nie zmienia miejsca po przelaczeniu silnika.
 * @param rv  parametry bloku poglosu presetu
 * @param out miejsce na PRESET_PARAM_COUNT identyfikatorow
 * @return liczba pozycji
 */
uint8_t preset_active_params(const int16_t *rv, uint8_t out[PRESET_PARAM_COUNT]);

/* ---------------- Serializacja (czysta logika, testowalna na PC) -------- */

/** @param out bufor o rozmiarze dokladnie PRESET_SLOT_SIZE */
void preset_serialize(const preset_t *p, uint8_t *out);

/**
 * @return true, gdy bufor zawiera poprawny slot (magic, wersja, CRC).
 *         Slot skasowany (same 0xFF) zwraca false — to nie jest blad,
 *         tylko "tu jeszcze nic nie zapisano".
 */
bool preset_deserialize(const uint8_t *in, preset_t *out);

/** Wypelnia preset sensownymi wartosciami domyslnymi. */
void preset_set_defaults(preset_t *p, uint8_t index);

/** Przycina wartosci do dopuszczalnych zakresow. */
void preset_clamp(preset_t *p);

/**
 * Ustawia znak nazwy. Poza zakresem znakow drukowalnych ASCII nic nie robi —
 * font 5x7 nie ma ogonkow ani znakow sterujacych.
 * @return true, gdy nazwa faktycznie sie zmienila
 */
bool preset_set_name_char(preset_t *p, uint8_t pos, char c);

/* ---------------- Warstwa Flash ---------------------------------------- */
#ifdef USE_HAL_DRIVER

/** Wolaj po w25q_init(). */
preset_status_t preset_storage_init(void);

/**
 * Odczyt presetu. Gdy sektor jest pusty albo wszystkie sloty maja zle CRC,
 * zwraca PRESET_ERR_EMPTY i wypelnia *out wartosciami domyslnymi — dzieki
 * temu warstwa wyzej nie musi tego obslugiwac osobno.
 */
preset_status_t preset_load(uint8_t index, preset_t *out);

/** Zapis do nastepnego wolnego slotu; kasuje sektor dopiero gdy pelny. */
preset_status_t preset_save(uint8_t index, const preset_t *p);

/** Kasuje wszystkie sektory presetow i wpisuje wartosci domyslne. */
preset_status_t preset_format_all(void);

/** Ustawienia MIDI z Flasha; przy braku zapisu oddaje domyslne i PRESET_ERR_EMPTY. */
preset_status_t midi_cfg_load(midi_cfg_t *out);
preset_status_t midi_cfg_save(const midi_cfg_t *c);

#endif /* USE_HAL_DRIVER */

#endif /* PRESET_H */

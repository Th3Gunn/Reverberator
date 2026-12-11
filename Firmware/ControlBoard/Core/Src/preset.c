#include "preset.h"

#include <string.h>

#include "link_h723.h"   /* link_crc16 — juz przetestowane, nie dublujemy CRC */

/* Offsety pol w slocie — patrz opis ukladu w preset.h */
#define OFF_MAGIC    0u
#define OFF_VERSION  4u
#define OFF_INDEX    5u
#define OFF_SEQ      6u
#define OFF_NAME     10u
#define OFF_VOL      26u    /* nazwa ma teraz 16 znakow, nie 12 */
#define OFF_BYPASS   28u
#define OFF_PARAMS   36u
#define OFF_MIDI     228u   /* out_type, out_d1, out_d2, in_pc + 1 */
#define OFF_CRC      254u

/* Straznik: gdyby ktos poszerzyl macierz parametrow, CRC nie moze wejsc
   na dane. Blad kompilacji jest tu duzo lepszy niz cicha korupcja Flasha. */
#if (OFF_PARAMS + PRESET_MAX_BLOCKS * PRESET_MAX_PARAMS * 2u) > OFF_CRC
#error "Uklad slotu presetu nie miesci sie w 256 B — patrz opis w preset.h"
#endif
#if (OFF_PARAMS + PRESET_MAX_BLOCKS * PRESET_MAX_PARAMS * 2u) > OFF_MIDI
#error "Parametry wchodza na pola MIDI presetu"
#endif

static void put_u16(uint8_t *b, uint16_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)(v >> 8);
}

static uint16_t get_u16(const uint8_t *b)
{
    return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}

static void put_u32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t get_u32(const uint8_t *b)
{
    return (uint32_t)b[0]
         | ((uint32_t)b[1] << 8)
         | ((uint32_t)b[2] << 16)
         | ((uint32_t)b[3] << 24);
}

/* ------------------------------------------------------------------ */
/* Opis parametrow                                                     */
/* ------------------------------------------------------------------ */
/*
 * Kolejnosc MUSI zgadzac sie z preset_param_id_t. Nazwy sa krotkie, bo
 * mieszcza sie w kolumnie etykiety obok slidera (font 5x7, ekran 160 px).
 */
static const char *const s_param_name[PRESET_PARAM_COUNT] = {
    "VOLUME",
    "MIX",
    "DECAY",
    "SIZE",
    "LOW CUT",
    "HI CUT",
    "TYPE",
    "ENGINE",
    "PREDELAY",
    "PARAM 1",
    "PARAM 2",
    "PARAM 3",
};

const char *preset_param_name(uint8_t param_id)
{
    return (param_id < PRESET_PARAM_COUNT) ? s_param_name[param_id] : "?";
}

static uint8_t engine_of(const int16_t *rv)
{
    const int16_t e = rv[PRESET_PARAM_ENGINE];
    return (e >= 0 && e < (int16_t)PRESET_ENGINE_COUNT) ? (uint8_t)e : 0u;
}

uint8_t preset_type_count(uint8_t engine)
{
    /* FREEVERB nie ma rodzajow; DATTORRO: PLATE/BLOOM; FDN: HADAMARD/HOUSEHOLDER. */
    return (engine == (uint8_t)PRESET_ENGINE_DATTORRO ||
            engine == (uint8_t)PRESET_ENGINE_FDN) ? 2u : 1u;
}

const char *preset_engine_name(uint8_t engine)
{
    switch (engine) {
    case PRESET_ENGINE_DATTORRO: return "DATTORRO";
    case PRESET_ENGINE_FDN:      return "FDN";
    case PRESET_ENGINE_FREEVERB:
    default:                     return "FREEVERB";
    }
}

const char *preset_type_name(uint8_t engine, uint8_t type)
{
    if (engine == (uint8_t)PRESET_ENGINE_DATTORRO) {
        return (type == 1u) ? "BLOOM" : "PLATE";
    }
    if (engine == (uint8_t)PRESET_ENGINE_FDN) {
        return (type == 1u) ? "HOUSEHLD" : "HADAMARD";
    }
    return "-";
}

const char *preset_param_name_for(uint8_t engine, uint8_t type, uint8_t param_id)
{
    if (param_id == (uint8_t)PRESET_PARAM_P1) {
        switch (engine) {
        case PRESET_ENGINE_DATTORRO: return "LFO RATE";
        case PRESET_ENGINE_FDN:      return "MTX SIZE";
        default:                     return "SPREAD";
        }
    }
    if (param_id == (uint8_t)PRESET_PARAM_P2) {
        if (engine == (uint8_t)PRESET_ENGINE_DATTORRO && type == 1u) {
            return "SWELL";
        }
        return "DIFFUS";
    }
    return preset_param_name(param_id);
}

int16_t preset_param_max(uint8_t param_id)
{
    if (param_id == (uint8_t)PRESET_PARAM_ENGINE) {
        return (int16_t)(PRESET_ENGINE_COUNT - 1u);
    }
    if (param_id == (uint8_t)PRESET_PARAM_TYPE) {
        return 1;   /* najwiecej rodzajow ma DATTORRO i FDN: dwa */
    }
    return (int16_t)PRESET_PARAM_MAX;
}

int16_t preset_param_max_for(const int16_t *rv, uint8_t param_id)
{
    if (param_id == (uint8_t)PRESET_PARAM_TYPE) {
        return (int16_t)(preset_type_count(engine_of(rv)) - 1u);
    }
    return preset_param_max(param_id);
}

bool preset_param_active(uint8_t engine, uint8_t type, uint8_t param_id)
{
    (void)type;
    switch (param_id) {
    case PRESET_PARAM_SIZE:
    case PRESET_PARAM_P2:
        return engine != (uint8_t)PRESET_ENGINE_FREEVERB;   /* FREEVERB ich nie uzywa */
    case PRESET_PARAM_TYPE:
        return preset_type_count(engine) > 1u;
    case PRESET_PARAM_P3:
        return false;                                       /* DSP jeszcze nie uzywa */
    default:
        return param_id < (uint8_t)PRESET_PARAM_COUNT;
    }
}

uint8_t preset_active_params(const int16_t *rv, uint8_t out[PRESET_PARAM_COUNT])
{
    static const uint8_t order[PRESET_PARAM_COUNT] = {
        PRESET_PARAM_ENGINE, PRESET_PARAM_TYPE, PRESET_PARAM_VOLUME, PRESET_PARAM_MIX,
        PRESET_PARAM_DECAY, PRESET_PARAM_SIZE, PRESET_PARAM_PREDELAY,
        PRESET_PARAM_LOW_CUT, PRESET_PARAM_HIGH_CUT,
        PRESET_PARAM_P1, PRESET_PARAM_P2, PRESET_PARAM_P3,
    };
    const uint8_t engine = engine_of(rv);
    const uint8_t type   = (rv[PRESET_PARAM_TYPE] > 0) ? (uint8_t)rv[PRESET_PARAM_TYPE] : 0u;
    uint8_t n = 0;

    for (uint8_t i = 0; i < PRESET_PARAM_COUNT; i++) {
        if (preset_param_active(engine, type, order[i])) {
            out[n++] = order[i];
        }
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* Serializacja                                                        */
/* ------------------------------------------------------------------ */
void preset_serialize(const preset_t *p, uint8_t *out)
{
    memset(out, 0, PRESET_SLOT_SIZE);

    out[OFF_MAGIC + 0] = PRESET_MAGIC0;
    out[OFF_MAGIC + 1] = PRESET_MAGIC1;
    out[OFF_MAGIC + 2] = PRESET_MAGIC2;
    out[OFF_MAGIC + 3] = PRESET_MAGIC3;

    out[OFF_VERSION] = (uint8_t)PRESET_FORMAT_VERSION;
    out[OFF_INDEX]   = p->index;

    put_u32(&out[OFF_SEQ], p->seq);

    /* Nazwa bez terminatora — pole ma stala dlugosc, reszta to zera. */
    for (uint8_t i = 0; i < PRESET_NAME_LEN; i++) {
        out[OFF_NAME + i] = (uint8_t)p->name[i];
        if (p->name[i] == '\0') {
            break;
        }
    }

    put_u16(&out[OFF_VOL], (uint16_t)p->master_vol);

    for (uint8_t b = 0; b < PRESET_MAX_BLOCKS; b++) {
        out[OFF_BYPASS + b] = (uint8_t)(p->bypass[b] ? 1u : 0u);
    }

    for (uint8_t b = 0; b < PRESET_MAX_BLOCKS; b++) {
        for (uint8_t q = 0; q < PRESET_MAX_PARAMS; q++) {
            const size_t off = OFF_PARAMS + ((size_t)b * PRESET_MAX_PARAMS + q) * 2u;
            put_u16(&out[off], (uint16_t)p->param[b][q]);
        }
    }

    out[OFF_MIDI + 0] = p->midi_out_type;
    out[OFF_MIDI + 1] = p->midi_out_d1;
    out[OFF_MIDI + 2] = p->midi_out_d2;
    out[OFF_MIDI + 3] = (p->midi_in_pc >= 0 && p->midi_in_pc <= 127)
                          ? (uint8_t)(p->midi_in_pc + 1) : 0u;

    put_u16(&out[OFF_CRC], link_crc16(out, OFF_CRC));
}

bool preset_deserialize(const uint8_t *in, preset_t *out)
{
    if (in[OFF_MAGIC + 0] != PRESET_MAGIC0 || in[OFF_MAGIC + 1] != PRESET_MAGIC1 ||
        in[OFF_MAGIC + 2] != PRESET_MAGIC2 || in[OFF_MAGIC + 3] != PRESET_MAGIC3) {
        return false;   /* pusty slot (0xFF) albo smieci */
    }
    if (in[OFF_VERSION] != (uint8_t)PRESET_FORMAT_VERSION) {
        return false;   /* inna wersja formatu — nie zgaduj, zignoruj */
    }
    if (link_crc16(in, OFF_CRC) != get_u16(&in[OFF_CRC])) {
        return false;   /* przerwany zapis albo uszkodzona komorka */
    }

    memset(out, 0, sizeof(*out));

    out->index      = in[OFF_INDEX];
    out->seq        = get_u32(&in[OFF_SEQ]);
    out->master_vol = (int16_t)get_u16(&in[OFF_VOL]);

    memcpy(out->name, &in[OFF_NAME], PRESET_NAME_LEN);
    out->name[PRESET_NAME_LEN] = '\0';

    for (uint8_t b = 0; b < PRESET_MAX_BLOCKS; b++) {
        out->bypass[b] = (uint8_t)(in[OFF_BYPASS + b] ? 1u : 0u);
    }

    for (uint8_t b = 0; b < PRESET_MAX_BLOCKS; b++) {
        for (uint8_t q = 0; q < PRESET_MAX_PARAMS; q++) {
            const size_t off = OFF_PARAMS + ((size_t)b * PRESET_MAX_PARAMS + q) * 2u;
            out->param[b][q] = (int16_t)get_u16(&in[off]);
        }
    }

    out->midi_out_type = in[OFF_MIDI + 0];
    out->midi_out_d1   = in[OFF_MIDI + 1];
    out->midi_out_d2   = in[OFF_MIDI + 2];
    out->midi_in_pc    = (in[OFF_MIDI + 3] >= 1u && in[OFF_MIDI + 3] <= 128u)
                           ? (int16_t)(in[OFF_MIDI + 3] - 1u)
                           : (int16_t)PRESET_MIDI_IN_AUTO;

    preset_clamp(out);
    return true;
}

void preset_set_defaults(preset_t *p, uint8_t index)
{
    memset(p, 0, sizeof(*p));

    p->index      = index;
    p->seq        = 0;
    p->midi_in_pc = (int16_t)PRESET_MIDI_IN_AUTO;
    p->master_vol = -120;   /* -12 dB — bezpieczny start, nie pelna glosnosc */

    /* Nazwa domyslna to adres presetu: "BANK 03 C". Bez polskich znakow,
       font 5x7 ich nie ma. */
    {
        const uint8_t bank = preset_bank_of(index);
        p->name[0] = 'B'; p->name[1] = 'A'; p->name[2] = 'N'; p->name[3] = 'K';
        p->name[4] = ' ';
        p->name[5] = (char)('0' + ((bank / 10u) % 10u));
        p->name[6] = (char)('0' + (bank % 10u));
        p->name[7] = ' ';
        p->name[8] = preset_slot_letter(preset_slot_of(index));
        p->name[9] = '\0';
    }

    /* Blok poglosu wlaczony — to jedyny blok, ktorego parametry sa opisane
       przez zespol. Pozostale zostaja omijane, dopoki DSP nie poda listy. */
    for (uint8_t b = 0; b < PRESET_MAX_BLOCKS; b++) {
        p->bypass[b] = 0;
    }
    p->bypass[PRESET_REVERB_BLOCK] = 1;

    /* Wartosci startowe poglosu: sredni pokoj, w polowie podmieszany,
       pasmo otwarte. Nic tu nie jest na 0, bo preset bez sygnalu wyglada
       jak zepsuty. */
    {
        int16_t *const rv = p->param[PRESET_REVERB_BLOCK];
        rv[PRESET_PARAM_VOLUME]   = 100;
        rv[PRESET_PARAM_MIX]      = 48;
        rv[PRESET_PARAM_DECAY]    = 64;
        rv[PRESET_PARAM_SIZE]     = 64;
        rv[PRESET_PARAM_LOW_CUT]  = 0;
        rv[PRESET_PARAM_HIGH_CUT] = 127;
        rv[PRESET_PARAM_TYPE]     = 0;
        rv[PRESET_PARAM_ENGINE]   = PRESET_ENGINE_FREEVERB;
        rv[PRESET_PARAM_PREDELAY] = 12;
        rv[PRESET_PARAM_P1]       = 64;
        rv[PRESET_PARAM_P2]       = 64;
        rv[PRESET_PARAM_P3]       = 0;
    }
}

void preset_clamp(preset_t *p)
{
    if (p->master_vol > PRESET_VOL_MAX) {
        p->master_vol = PRESET_VOL_MAX;
    }
    if (p->master_vol < PRESET_VOL_MIN) {
        p->master_vol = PRESET_VOL_MIN;
    }
    if (p->index >= PRESET_COUNT) {
        p->index = (uint8_t)(PRESET_COUNT - 1u);
    }

    if (p->midi_out_type > PRESET_MIDI_OUT_CC) {
        p->midi_out_type = PRESET_MIDI_OUT_OFF;
    }
    if (p->midi_out_d1 > 127u) { p->midi_out_d1 = 127u; }
    if (p->midi_out_d2 > 127u) { p->midi_out_d2 = 127u; }
    if (p->midi_in_pc < 0 || p->midi_in_pc > 127) {
        p->midi_in_pc = (int16_t)PRESET_MIDI_IN_AUTO;
    }

    /* Parametry opisane przez zespol maja wlasne zakresy; reszta macierzy
       jest przycinana do wspolnego 0..PRESET_PARAM_MAX, zeby smiec z Flasha
       nie trafil do DSP jako wartosc ujemna albo kilkutysieczna. */
    /* Najpierw silnik: od niego zalezy zakres TYPE. */
    if (p->param[PRESET_REVERB_BLOCK][PRESET_PARAM_ENGINE] < 0 ||
        p->param[PRESET_REVERB_BLOCK][PRESET_PARAM_ENGINE] >= (int16_t)PRESET_ENGINE_COUNT) {
        p->param[PRESET_REVERB_BLOCK][PRESET_PARAM_ENGINE] = (int16_t)PRESET_ENGINE_FREEVERB;
    }

    for (uint8_t b = 0; b < PRESET_MAX_BLOCKS; b++) {
        for (uint8_t q = 0; q < PRESET_MAX_PARAMS; q++) {
            const int16_t hi = (b == PRESET_REVERB_BLOCK)
                                 ? preset_param_max_for(p->param[b], q)
                                 : (int16_t)PRESET_PARAM_MAX;
            if (p->param[b][q] < PRESET_PARAM_MIN) {
                p->param[b][q] = (int16_t)PRESET_PARAM_MIN;
            }
            if (p->param[b][q] > hi) {
                p->param[b][q] = hi;
            }
        }
    }

    /* Nazwa: tylko ASCII drukowalne, zawsze zakonczona zerem. */
    for (uint8_t i = 0; i < PRESET_NAME_LEN; i++) {
        const char c = p->name[i];
        if (c == '\0') {
            break;
        }
        if (c < 0x20 || c > 0x7E) {
            p->name[i] = ' ';
        }
    }
    p->name[PRESET_NAME_LEN] = '\0';
}

bool preset_set_name_char(preset_t *p, uint8_t pos, char c)
{
    if (pos >= PRESET_NAME_LEN || c < 0x20 || c > 0x7E) {
        return false;
    }
    if (p->name[pos] == c) {
        return false;
    }

    /* Nazwa moze byc krotsza niz pozycja, ktora edytujemy — wtedy dziure
       miedzy koncem napisu i nowym znakiem trzeba wypelnic spacjami,
       inaczej za terminatorem siedzialyby smieci. */
    for (uint8_t i = 0; i < pos; i++) {
        if (p->name[i] == '\0') {
            p->name[i] = ' ';
        }
    }
    p->name[pos] = c;
    p->name[PRESET_NAME_LEN] = '\0';
    return true;
}

/* ================================================================== */
/* Ustawienia MIDI i adresowanie presetow przez Program Change          */
/* ================================================================== */
#define CFG_OFF_VERSION  4u
#define CFG_OFF_SEQ      5u
#define CFG_OFF_RX       9u
#define CFG_OFF_TX       10u
#define CFG_VERSION      1u

void midi_cfg_defaults(midi_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    c->rx_ch = (uint8_t)MIDI_CFG_RX_OMNI;
    c->tx_ch = 1u;
}

void midi_cfg_clamp(midi_cfg_t *c)
{
    if (c->rx_ch > MIDI_CFG_CH_MAX) { c->rx_ch = (uint8_t)MIDI_CFG_RX_OMNI; }
    if (c->tx_ch < 1u || c->tx_ch > MIDI_CFG_CH_MAX) { c->tx_ch = 1u; }
}

void midi_cfg_serialize(const midi_cfg_t *c, uint8_t *out)
{
    memset(out, 0, PRESET_SLOT_SIZE);
    out[0] = 'S'; out[1] = 'T'; out[2] = 'C'; out[3] = 'F';
    out[CFG_OFF_VERSION] = (uint8_t)CFG_VERSION;
    put_u32(&out[CFG_OFF_SEQ], c->seq);
    out[CFG_OFF_RX] = c->rx_ch;
    out[CFG_OFF_TX] = c->tx_ch;
    put_u16(&out[OFF_CRC], link_crc16(out, OFF_CRC));
}

bool midi_cfg_deserialize(const uint8_t *in, midi_cfg_t *out)
{
    if (in[0] != 'S' || in[1] != 'T' || in[2] != 'C' || in[3] != 'F') {
        return false;
    }
    if (in[CFG_OFF_VERSION] != (uint8_t)CFG_VERSION) {
        return false;
    }
    if (link_crc16(in, OFF_CRC) != get_u16(&in[OFF_CRC])) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->seq   = get_u32(&in[CFG_OFF_SEQ]);
    out->rx_ch = in[CFG_OFF_RX];
    out->tx_ch = in[CFG_OFF_TX];
    midi_cfg_clamp(out);
    return true;
}

bool midi_cfg_rx_accepts(const midi_cfg_t *c, uint8_t ch)
{
    return c->rx_ch == (uint8_t)MIDI_CFG_RX_OMNI || (uint8_t)(c->rx_ch - 1u) == ch;
}

int16_t preset_resolve_pc(const int16_t in_pc[PRESET_COUNT], uint8_t pc)
{
    for (uint8_t i = 0; i < PRESET_COUNT; i++) {
        if (in_pc[i] == (int16_t)pc) {
            return (int16_t)i;
        }
    }
    if (pc < PRESET_COUNT && in_pc[pc] == (int16_t)PRESET_MIDI_IN_AUTO) {
        return (int16_t)pc;
    }
    return -1;
}

/* ================================================================== */
/* Warstwa Flash                                                       */
/* ================================================================== */
#ifdef USE_HAL_DRIVER

#include "w25q.h"

/* Presety zaczynaja sie od poczatku pamieci. */
#define PRESET_BASE_ADDR  0x000000u

static uint8_t s_slot[PRESET_SLOT_SIZE];

static uint32_t sector_addr(uint8_t index)
{
    return PRESET_BASE_ADDR + (uint32_t)index * PRESET_SECTOR_SIZE;
}

preset_status_t preset_storage_init(void)
{
    w25q_id_t id;
    if (w25q_read_id(&id) != W25Q_OK) {
        return PRESET_ERR_FLASH;
    }
    /* 0xEF = Winbond. Inna wartosc znaczy, ze SPI2 nie gada z ukladem. */
    if (id.manufacturer != 0xEFu) {
        return PRESET_ERR_FLASH;
    }
    /* Czy w ogole miesci sie tyle presetow, ile deklarujemy. */
    if (id.size_bytes != 0 &&
        id.size_bytes < ((uint32_t)PRESET_COUNT + 1u) * PRESET_SECTOR_SIZE) {
        return PRESET_ERR_FLASH;
    }
    return PRESET_OK;
}

/**
 * Znajduje slot z najwyzszym seq i poprawnym CRC.
 * @param out_slot indeks znalezionego slotu (albo pierwszego wolnego)
 * @param out_free indeks pierwszego wolnego slotu, PRESET_SLOTS_PER_SECTOR
 *                 gdy sektor jest pelny
 */
static preset_status_t scan_sector(uint8_t index, preset_t *best,
                                   uint8_t *out_free)
{
    const uint32_t base = sector_addr(index);
    bool     found    = false;
    uint32_t best_seq = 0;
    uint8_t  first_free = PRESET_SLOTS_PER_SECTOR;

    for (uint8_t s = 0; s < PRESET_SLOTS_PER_SECTOR; s++) {
        if (w25q_read(base + (uint32_t)s * PRESET_SLOT_SIZE,
                      s_slot, PRESET_SLOT_SIZE) != W25Q_OK) {
            return PRESET_ERR_FLASH;
        }

        preset_t tmp;
        if (preset_deserialize(s_slot, &tmp)) {
            if (!found || tmp.seq >= best_seq) {
                found    = true;
                best_seq = tmp.seq;
                if (best != NULL) {
                    *best = tmp;
                }
            }
        } else if (first_free == PRESET_SLOTS_PER_SECTOR) {
            /*
             * Pierwszy slot bez poprawnych danych. Uwaga: to moze byc slot
             * uszkodzony, nie tylko pusty — ale i tak nadaje sie do nadpisania
             * tylko jesli jest faktycznie skasowany. Sprawdzamy 0xFF.
             */
            bool erased = true;
            for (uint16_t i = 0; i < PRESET_SLOT_SIZE; i++) {
                if (s_slot[i] != 0xFFu) {
                    erased = false;
                    break;
                }
            }
            if (erased) {
                first_free = s;
            }
        }
    }

    if (out_free != NULL) {
        *out_free = first_free;
    }
    return found ? PRESET_OK : PRESET_ERR_EMPTY;
}

preset_status_t preset_load(uint8_t index, preset_t *out)
{
    if (index >= PRESET_COUNT || out == NULL) {
        return PRESET_ERR_PARAM;
    }

    const preset_status_t st = scan_sector(index, out, NULL);

    if (st == PRESET_ERR_EMPTY) {
        /* Pusto — oddaj domyslny, zeby warstwa wyzej miala czym operowac. */
        preset_set_defaults(out, index);
    }
    return st;
}

preset_status_t preset_save(uint8_t index, const preset_t *p)
{
    if (index >= PRESET_COUNT || p == NULL) {
        return PRESET_ERR_PARAM;
    }

    preset_t current;
    uint8_t  free_slot = 0;
    const preset_status_t scan = scan_sector(index, &current, &free_slot);

    if (scan == PRESET_ERR_FLASH) {
        return PRESET_ERR_FLASH;
    }

    preset_t to_write = *p;
    to_write.index = index;
    /* Nowy zapis musi miec wyzszy seq niz cokolwiek juz w sektorze. */
    to_write.seq = (scan == PRESET_OK) ? (current.seq + 1u) : 1u;
    preset_clamp(&to_write);

    if (free_slot >= PRESET_SLOTS_PER_SECTOR) {
        /* Sektor pelny — dopiero teraz kasujemy i zaczynamy od slotu 0. */
        if (w25q_erase_sector(sector_addr(index)) != W25Q_OK) {
            return PRESET_ERR_FLASH;
        }
        free_slot = 0;
    }

    preset_serialize(&to_write, s_slot);

    if (w25q_write(sector_addr(index) + (uint32_t)free_slot * PRESET_SLOT_SIZE,
                   s_slot, PRESET_SLOT_SIZE) != W25Q_OK) {
        return PRESET_ERR_FLASH;
    }
    return PRESET_OK;
}

preset_status_t preset_format_all(void)
{
    for (uint8_t i = 0; i < PRESET_COUNT; i++) {
        if (w25q_erase_sector(sector_addr(i)) != W25Q_OK) {
            return PRESET_ERR_FLASH;
        }

        preset_t p;
        preset_set_defaults(&p, i);
        p.seq = 1;
        preset_serialize(&p, s_slot);

        if (w25q_write(sector_addr(i), s_slot, PRESET_SLOT_SIZE) != W25Q_OK) {
            return PRESET_ERR_FLASH;
        }
    }
    return PRESET_OK;
}

/* Ustawienia MIDI: sektor tuz za ostatnim presetem. */
preset_status_t midi_cfg_load(midi_cfg_t *out)
{
    const uint32_t base = sector_addr((uint8_t)PRESET_COUNT);
    bool found = false;

    midi_cfg_defaults(out);
    for (uint8_t s = 0; s < PRESET_SLOTS_PER_SECTOR; s++) {
        midi_cfg_t tmp;
        if (w25q_read(base + (uint32_t)s * PRESET_SLOT_SIZE,
                      s_slot, PRESET_SLOT_SIZE) != W25Q_OK) {
            return PRESET_ERR_FLASH;
        }
        if (midi_cfg_deserialize(s_slot, &tmp) && (!found || tmp.seq >= out->seq)) {
            *out  = tmp;
            found = true;
        }
    }
    return found ? PRESET_OK : PRESET_ERR_EMPTY;
}

preset_status_t midi_cfg_save(const midi_cfg_t *c)
{
    const uint32_t base = sector_addr((uint8_t)PRESET_COUNT);
    midi_cfg_t cur;
    const preset_status_t st = midi_cfg_load(&cur);
    if (st == PRESET_ERR_FLASH) {
        return PRESET_ERR_FLASH;
    }

    uint8_t free_slot = PRESET_SLOTS_PER_SECTOR;
    for (uint8_t s = 0; s < PRESET_SLOTS_PER_SECTOR; s++) {
        bool erased = true;
        if (w25q_read(base + (uint32_t)s * PRESET_SLOT_SIZE,
                      s_slot, PRESET_SLOT_SIZE) != W25Q_OK) {
            return PRESET_ERR_FLASH;
        }
        for (uint16_t i = 0; i < PRESET_SLOT_SIZE; i++) {
            if (s_slot[i] != 0xFFu) { erased = false; break; }
        }
        if (erased) { free_slot = s; break; }
    }
    if (free_slot >= PRESET_SLOTS_PER_SECTOR) {
        if (w25q_erase_sector(base) != W25Q_OK) {
            return PRESET_ERR_FLASH;
        }
        free_slot = 0;
    }

    midi_cfg_t w = *c;
    w.seq = (st == PRESET_OK) ? (cur.seq + 1u) : 1u;
    midi_cfg_clamp(&w);
    midi_cfg_serialize(&w, s_slot);
    return (w25q_write(base + (uint32_t)free_slot * PRESET_SLOT_SIZE,
                       s_slot, PRESET_SLOT_SIZE) == W25Q_OK)
               ? PRESET_OK : PRESET_ERR_FLASH;
}

#endif /* USE_HAL_DRIVER */

#include "midi.h"

#include <string.h>

/* Ile bajtow danych ma komunikat kanalowy o danym statusie */
static uint8_t data_len_for(uint8_t status)
{
    switch (status & 0xF0u) {
    case MIDI_PROGRAM_CHANGE:
    case MIDI_CHAN_AFTERTOUCH:
        return 1;
    case MIDI_NOTE_OFF:
    case MIDI_NOTE_ON:
    case MIDI_POLY_AFTERTOUCH:
    case MIDI_CONTROL_CHANGE:
    case MIDI_PITCH_BEND:
        return 2;
    default:
        return 0;
    }
}

void midi_parser_reset(midi_parser_t *p)
{
    memset(p, 0, sizeof(*p));
}

void midi_parser_abort(midi_parser_t *p)
{
    /* Zgubiony bajt moglby byc statusem, wiec nie wiemy, do czego nalezy
       reszta — porzucamy rozpoczety komunikat i running status. Licznik
       odebranych komunikatow zostaje. */
    p->status   = 0;
    p->idx      = 0;
    p->expected = 0;
    p->in_sysex = false;
}

/* Statusy, ktorych firmware nie uzywa. Dane po nich ignorujemy, zamiast
   skladac z nich komunikat — pojedynczy smieciowy bajt 0xEn na linii (a tak
   wyglada start bit rozjechany o kilka bitow) nie zje wtedy dwoch bajtow
   danych nastepnego, poprawnego komunikatu w running status. */
static bool status_ignored(uint8_t status)
{
    switch (status & 0xF0u) {
    case MIDI_POLY_AFTERTOUCH:
    case MIDI_CHAN_AFTERTOUCH:
    case MIDI_PITCH_BEND:
        return true;
    default:
        return false;
    }
}

bool midi_parser_feed(midi_parser_t *p, uint8_t byte, midi_msg_t *out)
{
    /*
     * Komunikaty czasu rzeczywistego (0xF8..0xFF) moga wystapic w dowolnym
     * momencie, takze pomiedzy bajtami innego komunikatu — i NIE kasuja
     * running status. Dlatego obslugujemy je pierwsze i wychodzimy.
     */
    if (byte >= 0xF8u) {
        if (out != NULL) {
            out->status  = byte;
            out->channel = 0;
            out->data1   = 0;
            out->data2   = 0;
        }
        return true;
    }

    if (byte & 0x80u) {
        /* Bajt statusu */
        if (byte == 0xF0u) {           /* poczatek SysEx */
            p->in_sysex = true;
            p->status   = 0;
            p->idx      = 0;
            return false;
        }
        if (byte == 0xF7u) {           /* koniec SysEx */
            p->in_sysex = false;
            return false;
        }
        if (byte >= 0xF1u) {
            /* Komunikaty systemowe wspolne — kasuja running status. */
            p->status = 0;
            p->idx    = 0;
            return false;
        }

        p->status   = status_ignored(byte) ? 0u : byte;
        p->expected = data_len_for(byte);
        p->idx      = 0;
        p->in_sysex = false;
        return false;
    }

    /* Bajt danych */
    if (p->in_sysex) {
        return false;                  /* zawartosc SysEx pomijamy */
    }
    if (p->status == 0) {
        return false;                  /* dane bez statusu — smieci po resecie */
    }

    p->data[p->idx++] = byte;

    if (p->idx < p->expected) {
        return false;
    }

    if (out != NULL) {
        out->status  = (uint8_t)(p->status & 0xF0u);
        out->channel = (uint8_t)(p->status & 0x0Fu);
        out->data1   = p->data[0];
        out->data2   = (p->expected > 1) ? p->data[1] : 0;
    }

    /* Running status: zostawiamy p->status, zerujemy tylko licznik danych,
       zeby kolejne bajty bez statusu tworzyly nastepny taki sam komunikat. */
    p->idx = 0;
    p->rx_msgs++;

    return true;
}

/* ------------------------------------------------------------------ */
/* Nadawanie                                                           */
/* ------------------------------------------------------------------ */
static size_t build3(uint8_t *out, uint8_t status, uint8_t ch, uint8_t d1, uint8_t d2)
{
    out[0] = (uint8_t)(status | (ch & 0x0Fu));
    out[1] = (uint8_t)(d1 & 0x7Fu);
    out[2] = (uint8_t)(d2 & 0x7Fu);
    return 3;
}

size_t midi_build_note_on(uint8_t *out, uint8_t ch, uint8_t note, uint8_t vel)
{
    return build3(out, MIDI_NOTE_ON, ch, note, vel);
}

size_t midi_build_note_off(uint8_t *out, uint8_t ch, uint8_t note, uint8_t vel)
{
    return build3(out, MIDI_NOTE_OFF, ch, note, vel);
}

size_t midi_build_cc(uint8_t *out, uint8_t ch, uint8_t cc, uint8_t value)
{
    return build3(out, MIDI_CONTROL_CHANGE, ch, cc, value);
}

size_t midi_build_program_change(uint8_t *out, uint8_t ch, uint8_t program)
{
    out[0] = (uint8_t)(MIDI_PROGRAM_CHANGE | (ch & 0x0Fu));
    out[1] = (uint8_t)(program & 0x7Fu);
    return 2;
}

/* ================================================================== */
/* Transport — USART1                                                  */
/* ================================================================== */
#ifdef USE_HAL_DRIVER

#define MIDI_RX_RING   256u   /* potega dwojki — maska zamiast modulo */
#define MIDI_RING_ERR  0x100u /* znacznik bledu UART w strumieniu bajtow */

static UART_HandleTypeDef *s_huart;
static midi_parser_t       s_parser;

static volatile uint16_t s_ring[MIDI_RX_RING];
static volatile uint16_t s_head;      /* pisze przerwanie */
static volatile uint16_t s_tail;      /* czyta petla glowna */
static volatile uint32_t s_overruns;

static uint8_t s_rx_byte;             /* bufor jednobajtowy dla HAL-a */

/* Dluzsza cisza miedzy bajtami = koniec komunikatu. Running status nie moze
   przezyc takiej przerwy: jesli nadawca wyslal pelny komunikat, a jego bajt
   statusu zostal zgubiony albo przeklamany na linii, to dane z kolejnego
   komunikatu dolepilyby sie do STAREGO statusu (CC 7 wyszloby jako Program
   Change). Zaobserwowane na plytce 12.10. */
#define MIDI_IDLE_ABORT_MS  300u
static uint32_t s_last_rx_ms;

/* Diagnostyka: surowe bajty z gniazda, zanim dotknie ich parser. */
static volatile uint32_t s_raw_count;
static volatile uint32_t s_err_count;
static volatile uint8_t  s_last[3];

void midi_port_init(UART_HandleTypeDef *huart)
{
    s_huart    = huart;
    s_head     = 0;
    s_tail     = 0;
    s_overruns = 0;
    midi_parser_reset(&s_parser);

    HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
}

static void ring_push_abort(void);

void midi_port_on_rx_cplt(void)
{
    const uint32_t t = HAL_GetTick();
    if (s_raw_count != 0u && (t - s_last_rx_ms) > MIDI_IDLE_ABORT_MS) {
        ring_push_abort();
    }
    s_last_rx_ms = t;

    s_last[0] = s_last[1];
    s_last[1] = s_last[2];
    s_last[2] = s_rx_byte;
    s_raw_count++;

    const uint16_t next = (uint16_t)((s_head + 1u) & (MIDI_RX_RING - 1u));

    if (next != s_tail) {
        s_ring[s_head] = s_rx_byte;
        s_head = next;
    } else {
        /*
         * Bufor pelny — gubimy bajt. Nie nadpisujemy najstarszych danych,
         * bo w MIDI zgubienie bajtu statusu rozjezdza caly strumien;
         * lepiej stracic najnowszy i policzyc zdarzenie.
         */
        s_overruns++;
    }

    /* Ponowne uzbrojenie odbioru — bez tego przyjdzie tylko jeden bajt. */
    HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
}

/*
 * Blad UART wstawiamy do strumienia jako znacznik, w miejscu w ktorym
 * wystapil. Parser zostanie przerwany dokladnie tam, a nie przed albo po
 * bajtach, ktore juz stoja w buforze.
 */
static void ring_push_abort(void)
{
    const uint16_t next = (uint16_t)((s_head + 1u) & (MIDI_RX_RING - 1u));
    if (next != s_tail) {
        s_ring[s_head] = MIDI_RING_ERR;
        s_head = next;
    } else {
        s_overruns++;
    }
}

void midi_port_note_error(void)
{
    s_err_count++;
    ring_push_abort();
}

void midi_port_debug(uint32_t *raw, uint32_t *err, uint8_t last[3])
{
    *raw = s_raw_count;
    *err = s_err_count;
    last[0] = s_last[0];
    last[1] = s_last[1];
    last[2] = s_last[2];
}

void midi_port_rearm(void)
{
    if (s_huart != NULL) {
        HAL_UART_Receive_IT(s_huart, &s_rx_byte, 1);
    }
}

bool midi_port_poll(midi_msg_t *out)
{
    while (s_tail != s_head) {
        const uint16_t b = s_ring[s_tail];
        s_tail = (uint16_t)((s_tail + 1u) & (MIDI_RX_RING - 1u));

        if (b == MIDI_RING_ERR) {
            midi_parser_abort(&s_parser);
            continue;
        }
        if (midi_parser_feed(&s_parser, (uint8_t)b, out)) {
            return true;
        }
    }
    return false;
}

bool midi_port_send(const uint8_t *data, uint16_t len)
{
    if (s_huart == NULL || data == NULL || len == 0) {
        return false;
    }
    /* 3 bajty przy 31250 bd to ok. 1 ms — blokujaco jest tu akceptowalnie. */
    return HAL_UART_Transmit(s_huart, (uint8_t *)data, len, 10) == HAL_OK;
}

uint32_t midi_port_overruns(void)
{
    return s_overruns;
}

#endif /* USE_HAL_DRIVER */

/**
 * midi.h — parser i nadajnik MIDI (USART1, 31250 bd, 8N1).
 *
 * Piny: MIDI_TX = PB6, MIDI_RX = PB7, przez optoizolator H11L1.
 *
 * !!! POLARYZACJA SYGNALU — SPRAWDZIC OSCYLOSKOPEM !!!
 * Opis ukladu mowi, ze H11L1 odwraca sygnal. STM32F4 NIE MA bitow
 * RXINV/TXINV w USART (pojawily sie dopiero w F0/F3/F7/L4), wiec jesli
 * polaryzacja faktycznie jest odwrocona, NIE DA SIE tego naprawic
 * programowo — trzeba wpiac inwersje sprzetowo (na plytce sa wolne
 * bramki 74HC14).
 * Test: zmierz PB7 przy braku transmisji MIDI. Stan spoczynkowy UART to
 * WYSOKI. Jesli jest niski — potrzebna inwersja sprzetowa.
 *
 * Baud: przy SYSCLK 96 MHz i APB2 = 96 MHz dzielnik dla 31250 bd wychodzi
 * calkowity (3072), wiec blad predkosci jest zerowy.
 *
 * Parser obsluguje running status (MIDI dopuszcza pomijanie powtorzonego
 * bajtu statusu — bez tego zgubisz czesc komunikatow z klawiatur i
 * kontrolerow) oraz komunikaty czasu rzeczywistego (0xF8..0xFF), ktore
 * moga pojawic sie w SRODKU innego komunikatu.
 */
#ifndef MIDI_H
#define MIDI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MIDI_BAUDRATE   31250u

typedef enum {
    MIDI_NOTE_OFF        = 0x80,
    MIDI_NOTE_ON         = 0x90,
    MIDI_POLY_AFTERTOUCH = 0xA0,
    MIDI_CONTROL_CHANGE  = 0xB0,
    MIDI_PROGRAM_CHANGE  = 0xC0,
    MIDI_CHAN_AFTERTOUCH = 0xD0,
    MIDI_PITCH_BEND      = 0xE0,
} midi_status_t;

/* Komunikaty czasu rzeczywistego */
#define MIDI_RT_CLOCK    0xF8
#define MIDI_RT_START    0xFA
#define MIDI_RT_CONTINUE 0xFB
#define MIDI_RT_STOP     0xFC
#define MIDI_RT_RESET    0xFF

typedef struct {
    uint8_t status;    /* typ komunikatu bez numeru kanalu, np. MIDI_NOTE_ON */
    uint8_t channel;   /* 0..15 */
    uint8_t data1;
    uint8_t data2;     /* 0 dla komunikatow jednobajtowych */
} midi_msg_t;

typedef struct {
    uint8_t  status;        /* biezacy status (running status) */
    uint8_t  data[2];
    uint8_t  idx;
    uint8_t  expected;      /* ile bajtow danych potrzeba dla tego statusu */
    bool     in_sysex;
    uint32_t rx_msgs;
} midi_parser_t;

void midi_parser_reset(midi_parser_t *p);

/**
 * Porzuca rozpoczety komunikat i running status. Wolac po bledzie UART:
 * zgubiony bajt mogl byc statusem, a bez tego nastepne dane zlozylyby sie
 * w komunikat o przypadkowej wartosci.
 */
void midi_parser_abort(midi_parser_t *p);

/**
 * Podaj jeden odebrany bajt. Zwraca true, gdy skompletowano komunikat.
 * Komunikaty czasu rzeczywistego zwracane sa natychmiast, ze status
 * ustawionym na wartosc 0xF8..0xFF i channel = 0.
 * Statusy 0xAn / 0xDn / 0xEn (aftertouch, pitch bend) sa rozpoznawane, ale ich
 * dane ignorowane — firmware ich nie uzywa.
 * Zawartosc SysEx jest pomijana (przydatne dopiero przy dumpach presetow).
 */
bool midi_parser_feed(midi_parser_t *p, uint8_t byte, midi_msg_t *out);

/* --- Nadawanie: skladanie komunikatu do bufora --- */
size_t midi_build_note_on(uint8_t *out, uint8_t ch, uint8_t note, uint8_t vel);
size_t midi_build_note_off(uint8_t *out, uint8_t ch, uint8_t note, uint8_t vel);
size_t midi_build_cc(uint8_t *out, uint8_t ch, uint8_t cc, uint8_t value);
size_t midi_build_program_change(uint8_t *out, uint8_t ch, uint8_t program);

/* ================================================================== */
/* Transport — warstwa sprzetowa na USART1                             */
/* ================================================================== */
/*
 * Sam parser nic nie odbiera. Ta czesc podpina go pod USART1: odbior
 * przerwaniem bajt po bajcie do bufora cyklicznego, a rozbior ramek
 * w petli glownej. Dzieki temu w przerwaniu nie ma zadnej logiki —
 * przy 31250 bd nowy bajt przychodzi co 320 us i przerwanie musi byc
 * krotkie, zeby nie gubic danych przy jednoczesnym rysowaniu po LCD.
 */
#ifdef USE_HAL_DRIVER

#include "main.h"

/** Wolaj po MX_USART1_UART_Init. Uruchamia ciagly odbior przerwaniem. */
void midi_port_init(UART_HandleTypeDef *huart);

/** Wolaj z HAL_UART_RxCpltCallback dla USART1. */
void midi_port_on_rx_cplt(void);
/** Ponowne uzbrojenie odbioru po bledzie UART (wolane z HAL_UART_ErrorCallback). */
void midi_port_rearm(void);
/** Zlicza blad odbioru UART (ramka/szum/overrun) — do ekranu diagnostycznego. */
void midi_port_note_error(void);
/** Surowe liczniki: odebrane bajty, bledy UART, ostatnie 3 bajty (stare->nowe). */
void midi_port_debug(uint32_t *raw, uint32_t *err, uint8_t last[3]);

/**
 * Wolaj z petli glownej. Przetwarza to, co przyszlo do bufora.
 * @return true, gdy odebrano kompletny komunikat (wtedy jest w *out)
 */
bool midi_port_poll(midi_msg_t *out);

/** Nadawanie surowych bajtow MIDI (blokujaco, ramka ma 2-3 bajty). */
bool midi_port_send(const uint8_t *data, uint16_t len);

/** Ile bajtow przepadlo przez przepelnienie bufora — do diagnostyki. */
uint32_t midi_port_overruns(void);

#endif /* USE_HAL_DRIVER */

#endif /* MIDI_H */

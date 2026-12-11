/**
 * usbd_midi.h — klasa USB MIDI 1.0 (Audio Class 1.0, podklasa MIDIStreaming).
 *
 * ST nie dostarcza tej klasy w STM32_USB_Device_Library — jest AUDIO, CDC,
 * HID, MSC, ale nie MIDI. Ta implementacja jest napisana od zera wg
 * "Universal Serial Bus Device Class Definition for MIDI Devices, Release 1.0".
 *
 * Konfiguracja: jeden port MIDI IN i jeden OUT (16 kanalow kazdy),
 * dwa punkty koncowe bulk po 64 B. Urzadzenie jest widoczne w systemie jako
 * zwykly interfejs MIDI — bez sterownikow, klasa jest wspierana natywnie
 * przez Windows, macOS i Linux.
 *
 * FORMAT DANYCH
 * -------------
 * USB MIDI nie przesyla surowego strumienia bajtow, tylko **pakiety
 * 4-bajtowe**:
 *
 *   bajt 0: [numer kabla (4 b) | Code Index Number (4 b)]
 *   bajt 1..3: bajty komunikatu MIDI (dopelnione zerami)
 *
 * CIN dla komunikatow kanalowych rowna sie gornemu polbajtowi statusu:
 * 0x8 Note Off, 0x9 Note On, 0xA Poly Key, 0xB Control Change,
 * 0xE Pitch Bend (po 3 bajty); 0xC Program Change, 0xD Channel Pressure
 * (po 2 bajty). Dlatego zamiana w obie strony sprowadza sie do
 * przepakowania, a nie do parsowania.
 */
#ifndef USBD_MIDI_H
#define USBD_MIDI_H

#include <stdbool.h>

#include "usbd_ioreq.h"

#define MIDI_IN_EP        0x81U   /* do hosta */
#define MIDI_OUT_EP       0x01U   /* z hosta */
#define MIDI_EP_SIZE      64U

#define MIDI_CONFIG_DESC_SIZE  101U

extern USBD_ClassTypeDef USBD_MIDI_ClassDriver;

/**
 * Wysyla kompletny komunikat MIDI (2 lub 3 bajty) do hosta.
 * @return USBD_OK, USBD_BUSY gdy poprzedni transfer trwa, USBD_FAIL przy
 *         niepodlaczonym urzadzeniu albo zlej dlugosci.
 */
uint8_t usbd_midi_send(USBD_HandleTypeDef *pdev, const uint8_t *msg, uint8_t len);

/**
 * Pobiera odebrane z hosta bajty MIDI (juz rozpakowane z pakietow USB).
 * @return liczba pobranych bajtow, 0 gdy nic nie przyszlo
 */
uint16_t usbd_midi_receive(uint8_t *out, uint16_t max);

/** Czy host skonfigurowal urzadzenie (czyli czy warto cokolwiek wysylac). */
bool usbd_midi_ready(void);

#endif /* USBD_MIDI_H */

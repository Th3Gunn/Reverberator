/**
 * usb_device.h — start i zatrzymanie stosu USB Device (klasa MIDI).
 *
 * Nadpisuje hooki __weak z usb_mode.c, wiec przelaczenie trybu przez
 * usb_mode_set(USB_MODE_DEVICE) automatycznie podnosi ten stos.
 */
#ifndef USB_DEVICE_H
#define USB_DEVICE_H

#include <stdbool.h>

#include "usbd_def.h"

extern USBD_HandleTypeDef hUsbDeviceFS;

void MX_USB_DEVICE_Init(void);
void MX_USB_DEVICE_DeInit(void);

/** Przekazuje komunikat MIDI do hosta (2 lub 3 bajty). */
bool usb_midi_send_msg(const uint8_t *msg, uint8_t len);

#endif /* USB_DEVICE_H */

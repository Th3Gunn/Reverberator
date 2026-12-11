#include "usb_device.h"

#include "usbd_core.h"
#include "usbd_desc.h"
#include "usbd_midi.h"
#include "usb_mode.h"

USBD_HandleTypeDef hUsbDeviceFS;

#define DEVICE_FS  0

static bool s_started;

void MX_USB_DEVICE_Init(void)
{
    if (s_started) {
        return;
    }
    if (USBD_Init(&hUsbDeviceFS, &STryMon_Desc, DEVICE_FS) != USBD_OK) {
        return;
    }
    if (USBD_RegisterClass(&hUsbDeviceFS, &USBD_MIDI_ClassDriver) != USBD_OK) {
        return;
    }
    if (USBD_Start(&hUsbDeviceFS) != USBD_OK) {
        return;
    }
    s_started = true;
}

void MX_USB_DEVICE_DeInit(void)
{
    if (!s_started) {
        return;
    }
    (void)USBD_Stop(&hUsbDeviceFS);
    (void)USBD_DeInit(&hUsbDeviceFS);
    s_started = false;
}

bool usb_midi_send_msg(const uint8_t *msg, uint8_t len)
{
    if (!s_started || !usbd_midi_ready()) {
        return false;
    }
    return usbd_midi_send(&hUsbDeviceFS, msg, len) == (uint8_t)USBD_OK;
}

/* --- Podpiecie pod usb_mode.c (nadpisuje wersje __weak) --------------- */

void usb_mode_start_device(void)
{
    MX_USB_DEVICE_Init();
}

void usb_mode_stop_stack(void)
{
    MX_USB_DEVICE_DeInit();
}

/*
 * usb_mode_start_host() celowo NIE jest tu nadpisywane — stos USB Host
 * (klasa MSC pod pendrive z presetami) to osobny temat. Do tego czasu
 * przelaczenie w tryb HOST ustawi linie ID i VBUS, ale nie wystartuje
 * zadnego stosu, wiec nic sie nie wyenumeruje. To jest stan oczekiwany,
 * nie blad.
 */

/**
 * usb_mode.h — przelaczanie trybu USB OTG FS: DEVICE <-> HOST.
 *
 * Punkt 4 z listy zadan: "USB OTG + PA9 zwarty z PA10 (USB_OTG_FS_ID) by
 * zmieniac tryb urzadzenia (HOST/DEVICE) i PC9 do sterowania zasilaniem
 * USB (potrzebne w trybie HOST)".
 *
 * Piny:
 *   PA11 = USB_OTG_FS_DM, PA12 = USB_OTG_FS_DP
 *   PA10 = USB_OTG_FS_ID  (wejscie rdzenia OTG, ma wewnetrzny pull-up)
 *   PA9  = GPIO_Output, zwarty z PA10 -> steruje linia ID
 *   PC9  = GPIO_Output  -> zalacza +5 V na VBUS (tryb HOST)
 *
 * Jak dziala przelaczanie:
 *   HOST   -> PA9 wymuszone w stan NISKI  -> ID = 0 -> rdzen OTG w trybie A
 *   DEVICE -> PA9 zwolnione (stan wysoki) -> ID = 1 -> rdzen OTG w trybie B
 *
 * PA9 MUSI byc skonfigurowane jako OPEN-DRAIN (GPIO_MODE_OUTPUT_OD).
 * Przy push-pull stan wysoki walczylby z wewnetrznym pull-upem linii ID,
 * a przy stanie niskim zwiera go do masy przez wyjscie MCU. Open-drain
 * daje dokladnie to, czego trzeba: albo twarde zero, albo puszczenie
 * linii na pull-up.
 *
 * !!! DWIE RZECZY DO POTWIERDZENIA NA SCHEMACIE !!!
 *
 * 1) POLARYZACJA PC9. Zalozenie robocze: PC9 = 1 zalacza VBUS.
 *    Uzasadnienie ze schematu: PC9 -> R67 1k -> bramka Q7 (ZN7002, N-MOS).
 *    PC9 wysoko -> Q7 przewodzi -> sciaga bramke Q6 (AO3401A, P-MOS) do
 *    masy -> P-MOS przewodzi -> +5 V trafia na VBUS gniazda.
 *    Jesli na plytce jest inaczej, zmien USB_VBUS_ACTIVE_HIGH na 0.
 *
 * 2) VBUS SENSING MUSI BYC WYLACZONY w konfiguracji USB_OTG_FS
 *    (vbus_sensing_enable = DISABLE). PA9 jest tu uzyte jako zwykle GPIO,
 *    a domyslnie jest to pin USB_OTG_FS_VBUS. Przy wlaczonym VBUS sensing
 *    urzadzenie sie NIE WYENUMERUJE.
 */
#ifndef USB_MODE_H
#define USB_MODE_H

#include <stdbool.h>
#include <stdint.h>

/* Zmien na 0, jesli schemat pokaze polaryzacje odwrotna (patrz wyzej). */
#ifndef USB_VBUS_ACTIVE_HIGH
#define USB_VBUS_ACTIVE_HIGH   1
#endif

/*
 * Czas na ustabilizowanie sie linii ID zanim rdzen OTG przelaczy rola.
 * Rdzen probkuje ID i generuje przerwanie zmiany trybu; 50 ms to zapas
 * z duzym marginesem wzgledem czasu narastania na pull-upie.
 */
#ifndef USB_ID_SETTLE_MS
#define USB_ID_SETTLE_MS       50u
#endif

/* Czas na oplyniecie VBUS po zalaczeniu, zanim zaczniemy enumeracje. */
#ifndef USB_VBUS_SETTLE_MS
#define USB_VBUS_SETTLE_MS     150u
#endif

typedef enum {
    USB_MODE_DEVICE = 0,   /* STryMon jako urzadzenie: USB MIDI / CDC do PC */
    USB_MODE_HOST,         /* STryMon jako host: pendrive z presetami */
} usb_mode_t;

/**
 * Stan poczatkowy: DEVICE, VBUS wylaczony.
 * Wolaj PO MX_GPIO_Init, a PRZED inicjalizacja stosu USB.
 */
void usb_mode_init(void);

/**
 * Przelaczenie trybu. Sekwencja jest istotna i wygląda tak:
 *   1. wylacz VBUS (nigdy nie zostawiamy 5 V na gniezdzie przy zmianie roli)
 *   2. zatrzymaj obecny stos USB (hook usb_mode_stop_stack)
 *   3. ustaw linie ID i odczekaj USB_ID_SETTLE_MS
 *   4. wystartuj wlasciwy stos (hook usb_mode_start_device / _start_host)
 *   5. w trybie HOST zalacz VBUS i odczekaj USB_VBUS_SETTLE_MS
 *
 * Wywolanie z trybem juz ustawionym nie robi nic.
 */
void usb_mode_set(usb_mode_t mode);

usb_mode_t usb_mode_get(void);

/** Reczne sterowanie VBUS — do obslugi przeciazenia i testow. */
void usb_mode_vbus(bool on);
bool usb_mode_vbus_is_on(void);

/**
 * Hooki stosu USB. Domyslne implementacje sa puste (__weak) — nadpisz je
 * w main.c, gdy dolozysz USB Device Library albo USB Host Library:
 *
 *   void usb_mode_start_device(void) { MX_USB_DEVICE_Init(); }
 *   void usb_mode_start_host(void)   { USBH_Init(...); USBH_Start(...); }
 *   void usb_mode_stop_stack(void)   { ... DeInit ... }
 */
void usb_mode_start_device(void);
void usb_mode_start_host(void);
void usb_mode_stop_stack(void);

#endif /* USB_MODE_H */

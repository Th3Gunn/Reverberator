#include "usb_mode.h"

#ifdef USE_HAL_DRIVER

#include "main.h"

/* PA9 — sterowanie linia ID (zwarte z PA10). MUSI byc open-drain. */
#define USB_ID_PORT      GPIOA
#define USB_ID_PIN       GPIO_PIN_9

/* PC9 — zalaczanie +5 V na VBUS gniazda (tryb HOST). */
#define USB_VBUS_PORT    GPIOC
#define USB_VBUS_PIN     GPIO_PIN_9

static usb_mode_t s_mode    = USB_MODE_DEVICE;
static bool       s_vbus_on = false;

/* ------------------------------------------------------------------ */
/* Hooki stosu USB — do nadpisania w main.c                            */
/* ------------------------------------------------------------------ */
__weak void usb_mode_start_device(void) { }
__weak void usb_mode_start_host(void)   { }
__weak void usb_mode_stop_stack(void)   { }

/* ------------------------------------------------------------------ */
/* Linia ID                                                            */
/* ------------------------------------------------------------------ */
static void id_drive_low(void)
{
    /* Twarde zero na ID -> rdzen OTG wchodzi w role A (HOST). */
    HAL_GPIO_WritePin(USB_ID_PORT, USB_ID_PIN, GPIO_PIN_RESET);
}

static void id_release(void)
{
    /*
     * Open-drain: zapis jedynki zwalnia linie, ktora idzie w gore na
     * wewnetrznym pull-upie rdzenia OTG -> rola B (DEVICE).
     * Przy push-pull byloby to wymuszanie stanu wysokiego przeciw
     * pull-upowi — dziala, ale niepotrzebnie obciaza wyjscie.
     */
    HAL_GPIO_WritePin(USB_ID_PORT, USB_ID_PIN, GPIO_PIN_SET);
}

/* ------------------------------------------------------------------ */
/* VBUS                                                                */
/* ------------------------------------------------------------------ */
void usb_mode_vbus(bool on)
{
#if USB_VBUS_ACTIVE_HIGH
    const GPIO_PinState lvl = on ? GPIO_PIN_SET : GPIO_PIN_RESET;
#else
    const GPIO_PinState lvl = on ? GPIO_PIN_RESET : GPIO_PIN_SET;
#endif
    HAL_GPIO_WritePin(USB_VBUS_PORT, USB_VBUS_PIN, lvl);
    s_vbus_on = on;
}

bool usb_mode_vbus_is_on(void)
{
    return s_vbus_on;
}

/* ------------------------------------------------------------------ */
/* Tryb                                                                */
/* ------------------------------------------------------------------ */
void usb_mode_init(void)
{
    /*
     * Kolejnosc ma znaczenie: najpierw zdejmujemy 5 V z gniazda, dopiero
     * potem ustawiamy role. Odwrotna kolejnosc oznaczalaby moment, w
     * ktorym plytka podaje VBUS bedac jeszcze w roli urzadzenia — czyli
     * dwa zrodla 5 V naprzeciw siebie, jesli po drugiej stronie jest host.
     */
    usb_mode_vbus(false);
    id_release();
    s_mode = USB_MODE_DEVICE;
}

void usb_mode_set(usb_mode_t mode)
{
    if (mode == s_mode) {
        return;
    }

    /* 1. VBUS zawsze w dol przed zmiana roli. */
    usb_mode_vbus(false);

    /* 2. Zatrzymanie obecnego stosu — inaczej nowy wystartuje na
          niewyzerowanych strukturach poprzedniego. */
    usb_mode_stop_stack();

    /* 3. Ustawienie ID i czas na ustabilizowanie linii. */
    if (mode == USB_MODE_HOST) {
        id_drive_low();
    } else {
        id_release();
    }
    HAL_Delay(USB_ID_SETTLE_MS);

    s_mode = mode;

    /* 4. Start wlasciwego stosu. */
    if (mode == USB_MODE_HOST) {
        usb_mode_start_host();
        /* 5. Dopiero teraz zasilanie dla urzadzenia podlaczonego do nas. */
        usb_mode_vbus(true);
        HAL_Delay(USB_VBUS_SETTLE_MS);
    } else {
        usb_mode_start_device();
    }
}

usb_mode_t usb_mode_get(void)
{
    return s_mode;
}

#endif /* USE_HAL_DRIVER */

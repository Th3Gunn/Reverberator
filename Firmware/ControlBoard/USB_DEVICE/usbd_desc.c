/**
 * usbd_desc.c — deskryptory urzadzenia USB dla STryMon.
 *
 * !!! VID/PID !!!
 * 0x0483 to VID nalezacy do STMicroelectronics, uzywany tu wylacznie do
 * prototypu na czas pracy inzynierskiej — tak jak w przykladach ST.
 * Do jakiejkolwiek dystrybucji urzadzenia potrzebny jest wlasny VID/PID
 * (USB-IF) albo przydzial z puli typu pid.codes. NIE zostawiac tego
 * w wersji, ktora wychodzi poza laboratorium.
 */
#include "usbd_desc.h"
#include "usbd_conf.h"
#include "usbd_core.h"

#define USBD_VID           0x0483
#define USBD_PID           0x5711
#define USBD_LANGID        0x0409   /* angielski (US) */
#define USBD_MANUFACTURER  "Politechnika Gdanska ETI"
#define USBD_PRODUCT       "STryMon MIDI"
#define USBD_CONFIG_STR    "STryMon Config"
#define USBD_INTERFACE_STR "STryMon MIDI Interface"

static uint8_t *Device_Desc(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *LangID_Desc(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *Manufacturer_Desc(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *Product_Desc(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *Serial_Desc(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *Config_Desc(USBD_SpeedTypeDef speed, uint16_t *length);
static uint8_t *Interface_Desc(USBD_SpeedTypeDef speed, uint16_t *length);

USBD_DescriptorsTypeDef STryMon_Desc = {
    Device_Desc,
    LangID_Desc,
    Manufacturer_Desc,
    Product_Desc,
    Serial_Desc,
    Config_Desc,
    Interface_Desc,
};

/* Deskryptor urzadzenia. bDeviceClass = 0 — klasa jest deklarowana
   na poziomie interfejsu (Audio/MIDIStreaming). */
__ALIGN_BEGIN static uint8_t s_dev_desc[USB_LEN_DEV_DESC] __ALIGN_END = {
    USB_LEN_DEV_DESC,           /* bLength */
    USB_DESC_TYPE_DEVICE,       /* bDescriptorType */
    0x00, 0x02,                 /* bcdUSB = 2.00 */
    0x00,                       /* bDeviceClass */
    0x00,                       /* bDeviceSubClass */
    0x00,                       /* bDeviceProtocol */
    USB_MAX_EP0_SIZE,           /* bMaxPacketSize0 */
    LOBYTE(USBD_VID), HIBYTE(USBD_VID),
    LOBYTE(USBD_PID), HIBYTE(USBD_PID),
    0x00, 0x01,                 /* bcdDevice = 1.00 */
    USBD_IDX_MFC_STR,
    USBD_IDX_PRODUCT_STR,
    USBD_IDX_SERIAL_STR,
    USBD_MAX_NUM_CONFIGURATION,
};

__ALIGN_BEGIN static uint8_t s_langid_desc[USB_LEN_LANGID_STR_DESC] __ALIGN_END = {
    USB_LEN_LANGID_STR_DESC,
    USB_DESC_TYPE_STRING,
    LOBYTE(USBD_LANGID), HIBYTE(USBD_LANGID),
};

__ALIGN_BEGIN static uint8_t s_str_desc[USBD_MAX_STR_DESC_SIZ] __ALIGN_END;

/* Numer seryjny z unikalnego ID ukladu — dzieki temu dwie plytki wpiete
   naraz nie beda mialy tego samego numeru. */
__ALIGN_BEGIN static uint8_t s_serial_desc[26] __ALIGN_END = {
    26, USB_DESC_TYPE_STRING,
};

static void hex_to_unicode(uint32_t value, uint8_t *pbuf, uint8_t len)
{
    for (uint8_t i = 0; i < len; i++) {
        const uint8_t nib = (uint8_t)((value >> (28U - 4U * i)) & 0x0FU);
        pbuf[2U * i]      = (uint8_t)((nib < 10U) ? (nib + '0') : (nib + 'A' - 10U));
        pbuf[2U * i + 1U] = 0;
    }
}

static uint8_t *Device_Desc(USBD_SpeedTypeDef speed, uint16_t *length)
{
    (void)speed;
    *length = (uint16_t)sizeof(s_dev_desc);
    return s_dev_desc;
}

static uint8_t *LangID_Desc(USBD_SpeedTypeDef speed, uint16_t *length)
{
    (void)speed;
    *length = (uint16_t)sizeof(s_langid_desc);
    return s_langid_desc;
}

static uint8_t *Manufacturer_Desc(USBD_SpeedTypeDef speed, uint16_t *length)
{
    (void)speed;
    USBD_GetString((uint8_t *)USBD_MANUFACTURER, s_str_desc, length);
    return s_str_desc;
}

static uint8_t *Product_Desc(USBD_SpeedTypeDef speed, uint16_t *length)
{
    (void)speed;
    USBD_GetString((uint8_t *)USBD_PRODUCT, s_str_desc, length);
    return s_str_desc;
}

static uint8_t *Serial_Desc(USBD_SpeedTypeDef speed, uint16_t *length)
{
    (void)speed;
    *length = (uint16_t)sizeof(s_serial_desc);

    const uint32_t id0 = HAL_GetUIDw0();
    const uint32_t id1 = HAL_GetUIDw1();
    const uint32_t id2 = HAL_GetUIDw2();

    hex_to_unicode(id0 + id2, &s_serial_desc[2], 8);
    hex_to_unicode(id1, &s_serial_desc[18], 4);

    return s_serial_desc;
}

static uint8_t *Config_Desc(USBD_SpeedTypeDef speed, uint16_t *length)
{
    (void)speed;
    USBD_GetString((uint8_t *)USBD_CONFIG_STR, s_str_desc, length);
    return s_str_desc;
}

static uint8_t *Interface_Desc(USBD_SpeedTypeDef speed, uint16_t *length)
{
    (void)speed;
    USBD_GetString((uint8_t *)USBD_INTERFACE_STR, s_str_desc, length);
    return s_str_desc;
}

#include "usbd_midi.h"

#include "usbd_ctlreq.h"

/* ------------------------------------------------------------------ */
/* Stan klasy                                                          */
/* ------------------------------------------------------------------ */
#define MIDI_RX_RING  256U   /* potega dwojki */

typedef struct {
    uint8_t  rx_packet[MIDI_EP_SIZE];
    uint8_t  tx_packet[MIDI_EP_SIZE];
    uint32_t tx_busy;
} usbd_midi_handle_t;

static volatile uint8_t  s_ring[MIDI_RX_RING];
static volatile uint16_t s_head;
static volatile uint16_t s_tail;
static volatile bool     s_ready;

/* ------------------------------------------------------------------ */
/* Deskryptor konfiguracji                                             */
/* ------------------------------------------------------------------ */
/*
 * Uklad (razem 101 bajtow):
 *   9  konfiguracja
 *   9  interfejs AudioControl
 *   9  klasowy deskryptor AC (naglowek)
 *   9  interfejs MIDIStreaming
 *   7  klasowy deskryptor MS (naglowek)
 *   6  MIDI IN Jack  (Embedded, ID 1)
 *   6  MIDI IN Jack  (External, ID 2)
 *   9  MIDI OUT Jack (Embedded, ID 3) <- zrodlo: External IN (ID 2)
 *   9  MIDI OUT Jack (External, ID 4) <- zrodlo: Embedded IN (ID 1)
 *   9  punkt koncowy bulk OUT + 5 klasowy
 *   9  punkt koncowy bulk IN  + 5 klasowy
 *
 * Powiazania gniazd sa krzyzowe i to jest celowe: to, co przychodzi
 * z hosta (Embedded IN), wychodzi na zewnatrz (External OUT), a to, co
 * przychodzi z zewnatrz (External IN), leci do hosta (Embedded OUT).
 */
__ALIGN_BEGIN static uint8_t s_cfg_desc[MIDI_CONFIG_DESC_SIZE] __ALIGN_END = {
    /* --- Konfiguracja --- */
    0x09, USB_DESC_TYPE_CONFIGURATION,
    LOBYTE(MIDI_CONFIG_DESC_SIZE), HIBYTE(MIDI_CONFIG_DESC_SIZE),
    0x02,                   /* bNumInterfaces */
    0x01,                   /* bConfigurationValue */
    0x00,                   /* iConfiguration */
    0x80,                   /* bmAttributes: zasilane z magistrali */
    0x32,                   /* bMaxPower = 100 mA */

    /* --- Interfejs AudioControl --- */
    0x09, USB_DESC_TYPE_INTERFACE,
    0x00,                   /* bInterfaceNumber */
    0x00,                   /* bAlternateSetting */
    0x00,                   /* bNumEndpoints */
    0x01,                   /* bInterfaceClass = AUDIO */
    0x01,                   /* bInterfaceSubClass = AUDIOCONTROL */
    0x00, 0x00,

    /* --- Klasowy AC: naglowek --- */
    0x09, 0x24, 0x01,
    0x00, 0x01,             /* bcdADC = 1.00 */
    0x09, 0x00,             /* wTotalLength = 9 */
    0x01,                   /* bInCollection */
    0x01,                   /* baInterfaceNr(1) = interfejs MS */

    /* --- Interfejs MIDIStreaming --- */
    0x09, USB_DESC_TYPE_INTERFACE,
    0x01,                   /* bInterfaceNumber */
    0x00,
    0x02,                   /* bNumEndpoints */
    0x01,                   /* bInterfaceClass = AUDIO */
    0x03,                   /* bInterfaceSubClass = MIDISTREAMING */
    0x00, 0x00,

    /* --- Klasowy MS: naglowek (wTotalLength = 7+6+6+9+9+5+5 = 47) --- */
    0x07, 0x24, 0x01,
    0x00, 0x01,
    0x2F, 0x00,

    /* --- MIDI IN Jack, Embedded, ID 1 --- */
    0x06, 0x24, 0x02, 0x01, 0x01, 0x00,
    /* --- MIDI IN Jack, External, ID 2 --- */
    0x06, 0x24, 0x02, 0x02, 0x02, 0x00,

    /* --- MIDI OUT Jack, Embedded, ID 3, zrodlo: ID 2 pin 1 --- */
    0x09, 0x24, 0x03, 0x01, 0x03, 0x01, 0x02, 0x01, 0x00,
    /* --- MIDI OUT Jack, External, ID 4, zrodlo: ID 1 pin 1 --- */
    0x09, 0x24, 0x03, 0x02, 0x04, 0x01, 0x01, 0x01, 0x00,

    /* --- Bulk OUT (standardowy deskryptor MIDI ma 9 B, nie 7) --- */
    0x09, USB_DESC_TYPE_ENDPOINT,
    MIDI_OUT_EP,
    0x02,                   /* bulk */
    LOBYTE(MIDI_EP_SIZE), HIBYTE(MIDI_EP_SIZE),
    0x00, 0x00, 0x00,
    /* --- Klasowy MS dla OUT: powiazany z Embedded IN Jack (ID 1) --- */
    0x05, 0x25, 0x01, 0x01, 0x01,

    /* --- Bulk IN --- */
    0x09, USB_DESC_TYPE_ENDPOINT,
    MIDI_IN_EP,
    0x02,
    LOBYTE(MIDI_EP_SIZE), HIBYTE(MIDI_EP_SIZE),
    0x00, 0x00, 0x00,
    /* --- Klasowy MS dla IN: powiazany z Embedded OUT Jack (ID 3) --- */
    0x05, 0x25, 0x01, 0x01, 0x03,
};

__ALIGN_BEGIN static uint8_t s_dev_qualifier[USB_LEN_DEV_QUALIFIER_DESC] __ALIGN_END = {
    USB_LEN_DEV_QUALIFIER_DESC,
    USB_DESC_TYPE_DEVICE_QUALIFIER,
    0x00, 0x02,
    0x00, 0x00, 0x00,
    0x40,
    0x01,
    0x00,
};

/* ------------------------------------------------------------------ */
/* Bufor odbiorczy                                                     */
/* ------------------------------------------------------------------ */
static void ring_push(uint8_t b)
{
    const uint16_t next = (uint16_t)((s_head + 1U) & (MIDI_RX_RING - 1U));
    if (next != s_tail) {
        s_ring[s_head] = b;
        s_head = next;
    }
    /* Przepelnienie: gubimy najnowszy bajt. Tak samo jak w transporcie
       sprzetowego MIDI — nadpisanie starszych rozjechaloby strumien. */
}

uint16_t usbd_midi_receive(uint8_t *out, uint16_t max)
{
    uint16_t n = 0;
    while (n < max && s_tail != s_head) {
        out[n++] = s_ring[s_tail];
        s_tail = (uint16_t)((s_tail + 1U) & (MIDI_RX_RING - 1U));
    }
    return n;
}

bool usbd_midi_ready(void)
{
    return s_ready;
}

/* Ile bajtow MIDI niesie pakiet o danym CIN */
static uint8_t cin_len(uint8_t cin)
{
    switch (cin) {
    case 0x5: case 0xF:            return 1;   /* SysEx 1 bajt / single byte */
    case 0x2: case 0x6: case 0xC:
    case 0xD:                      return 2;
    case 0x3: case 0x4: case 0x7:
    case 0x8: case 0x9: case 0xA:
    case 0xB: case 0xE:            return 3;
    default:                       return 0;
    }
}

/* ------------------------------------------------------------------ */
/* Callbacki klasy                                                     */
/* ------------------------------------------------------------------ */
static uint8_t midi_init(USBD_HandleTypeDef *pdev, uint8_t cfgidx)
{
    (void)cfgidx;

    usbd_midi_handle_t *h = (usbd_midi_handle_t *)USBD_malloc(sizeof(usbd_midi_handle_t));
    if (h == NULL) {
        pdev->pClassDataCmsit[pdev->classId] = NULL;
        return (uint8_t)USBD_EMEM;
    }
    (void)USBD_memset(h, 0, sizeof(*h));

    pdev->pClassDataCmsit[pdev->classId] = h;
    pdev->pClassData = h;

    (void)USBD_LL_OpenEP(pdev, MIDI_IN_EP,  USBD_EP_TYPE_BULK, MIDI_EP_SIZE);
    (void)USBD_LL_OpenEP(pdev, MIDI_OUT_EP, USBD_EP_TYPE_BULK, MIDI_EP_SIZE);
    pdev->ep_in[MIDI_IN_EP & 0xFU].is_used   = 1U;
    pdev->ep_out[MIDI_OUT_EP & 0xFU].is_used = 1U;

    /* Uzbrojenie odbioru — bez tego host nie ma dokad pisac. */
    (void)USBD_LL_PrepareReceive(pdev, MIDI_OUT_EP, h->rx_packet, MIDI_EP_SIZE);

    s_head = 0;
    s_tail = 0;
    s_ready = true;

    return (uint8_t)USBD_OK;
}

static uint8_t midi_deinit(USBD_HandleTypeDef *pdev, uint8_t cfgidx)
{
    (void)cfgidx;

    s_ready = false;

    (void)USBD_LL_CloseEP(pdev, MIDI_IN_EP);
    (void)USBD_LL_CloseEP(pdev, MIDI_OUT_EP);
    pdev->ep_in[MIDI_IN_EP & 0xFU].is_used   = 0U;
    pdev->ep_out[MIDI_OUT_EP & 0xFU].is_used = 0U;

    if (pdev->pClassDataCmsit[pdev->classId] != NULL) {
        USBD_free(pdev->pClassDataCmsit[pdev->classId]);
        pdev->pClassDataCmsit[pdev->classId] = NULL;
        pdev->pClassData = NULL;
    }
    return (uint8_t)USBD_OK;
}

static uint8_t midi_setup(USBD_HandleTypeDef *pdev, USBD_SetupReqTypedef *req)
{
    uint16_t status = 0;

    /*
     * Klasa MIDI 1.0 nie definiuje wlasnych zadan sterujacych — obsluga
     * ogranicza sie do standardowych zapytan o interfejs. Wszystko inne
     * zatrzymujemy STALL-em, zamiast po cichu ignorowac.
     */
    switch (req->bmRequest & USB_REQ_TYPE_MASK) {
    case USB_REQ_TYPE_STANDARD:
        switch (req->bRequest) {
        case USB_REQ_GET_STATUS:
            if (pdev->dev_state == USBD_STATE_CONFIGURED) {
                (void)USBD_CtlSendData(pdev, (uint8_t *)&status, 2U);
            } else {
                USBD_CtlError(pdev, req);
                return (uint8_t)USBD_FAIL;
            }
            break;

        case USB_REQ_GET_INTERFACE:
            if (pdev->dev_state == USBD_STATE_CONFIGURED) {
                (void)USBD_CtlSendData(pdev, (uint8_t *)&status, 1U);
            } else {
                USBD_CtlError(pdev, req);
                return (uint8_t)USBD_FAIL;
            }
            break;

        case USB_REQ_SET_INTERFACE:
            if (pdev->dev_state != USBD_STATE_CONFIGURED) {
                USBD_CtlError(pdev, req);
                return (uint8_t)USBD_FAIL;
            }
            break;

        case USB_REQ_CLEAR_FEATURE:
            break;

        default:
            USBD_CtlError(pdev, req);
            return (uint8_t)USBD_FAIL;
        }
        break;

    default:
        USBD_CtlError(pdev, req);
        return (uint8_t)USBD_FAIL;
    }
    return (uint8_t)USBD_OK;
}

static uint8_t midi_data_in(USBD_HandleTypeDef *pdev, uint8_t epnum)
{
    usbd_midi_handle_t *h = (usbd_midi_handle_t *)pdev->pClassDataCmsit[pdev->classId];
    (void)epnum;

    if (h != NULL) {
        h->tx_busy = 0U;
    }
    return (uint8_t)USBD_OK;
}

static uint8_t midi_data_out(USBD_HandleTypeDef *pdev, uint8_t epnum)
{
    usbd_midi_handle_t *h = (usbd_midi_handle_t *)pdev->pClassDataCmsit[pdev->classId];
    if (h == NULL) {
        return (uint8_t)USBD_FAIL;
    }

    const uint32_t len = USBD_LL_GetRxDataSize(pdev, epnum);

    /* Rozpakowanie pakietow 4-bajtowych na surowy strumien MIDI. */
    for (uint32_t i = 0; (i + 3U) < (len + 1U) && (i + 4U) <= len; i += 4U) {
        const uint8_t cin = (uint8_t)(h->rx_packet[i] & 0x0FU);
        const uint8_t n   = cin_len(cin);

        for (uint8_t k = 0; k < n; k++) {
            ring_push(h->rx_packet[i + 1U + k]);
        }
    }

    (void)USBD_LL_PrepareReceive(pdev, MIDI_OUT_EP, h->rx_packet, MIDI_EP_SIZE);
    return (uint8_t)USBD_OK;
}

uint8_t usbd_midi_send(USBD_HandleTypeDef *pdev, const uint8_t *msg, uint8_t len)
{
    if (pdev == NULL || msg == NULL || len < 2U || len > 3U) {
        return (uint8_t)USBD_FAIL;
    }
    if (pdev->dev_state != USBD_STATE_CONFIGURED) {
        return (uint8_t)USBD_FAIL;
    }

    usbd_midi_handle_t *h = (usbd_midi_handle_t *)pdev->pClassDataCmsit[pdev->classId];
    if (h == NULL) {
        return (uint8_t)USBD_FAIL;
    }
    if (h->tx_busy != 0U) {
        return (uint8_t)USBD_BUSY;
    }

    /* CIN komunikatu kanalowego = gorny polbajt statusu; kabel 0. */
    h->tx_packet[0] = (uint8_t)((msg[0] >> 4) & 0x0FU);
    h->tx_packet[1] = msg[0];
    h->tx_packet[2] = msg[1];
    h->tx_packet[3] = (len == 3U) ? msg[2] : 0U;

    h->tx_busy = 1U;
    if (USBD_LL_Transmit(pdev, MIDI_IN_EP, h->tx_packet, 4U) != USBD_OK) {
        h->tx_busy = 0U;
        return (uint8_t)USBD_FAIL;
    }
    return (uint8_t)USBD_OK;
}

static uint8_t *midi_get_cfg_desc(uint16_t *length)
{
    *length = (uint16_t)sizeof(s_cfg_desc);
    return s_cfg_desc;
}

static uint8_t *midi_get_dev_qualifier(uint16_t *length)
{
    *length = (uint16_t)sizeof(s_dev_qualifier);
    return s_dev_qualifier;
}

USBD_ClassTypeDef USBD_MIDI_ClassDriver = {
    midi_init,
    midi_deinit,
    midi_setup,
    NULL,                    /* EP0_TxSent */
    NULL,                    /* EP0_RxReady */
    midi_data_in,
    midi_data_out,
    NULL,                    /* SOF */
    NULL,                    /* IsoINIncomplete */
    NULL,                    /* IsoOUTIncomplete */
    midi_get_cfg_desc,       /* HS — OTG FS i tak nie osiaga High Speed */
    midi_get_cfg_desc,       /* FS */
    midi_get_cfg_desc,       /* Other speed */
    midi_get_dev_qualifier,
};

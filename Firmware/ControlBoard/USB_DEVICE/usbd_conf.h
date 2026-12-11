/**
 * usbd_conf.h — konfiguracja biblioteki USB Device dla STryMon.
 *
 * Napisane recznie, bez middleware CubeMX. Powod: CubeMX generuje stos USB
 * tylko przez GUI (kreator middleware), a projekt jest generowany wsadowo
 * ze skryptu. Ten plik + usbd_desc.c + usbd_midi.c zastepuja to, co
 * wyklikalby kreator.
 *
 * Alokacja jest STATYCZNA — biblioteka ST domyslnie uzywa malloc/free,
 * ale na F411 ze stertą 0x200 to proszenie sie o kłopoty. Makra
 * USBD_malloc/USBD_free wskazuja na jeden statyczny blok klasy.
 */
#ifndef USBD_CONF_H
#define USBD_CONF_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "main.h"

/* Jedna konfiguracja, dwa interfejsy (AudioControl + MIDIStreaming) */
#define USBD_MAX_NUM_INTERFACES        2U
#define USBD_MAX_NUM_CONFIGURATION     1U
#define USBD_MAX_STR_DESC_SIZ          512U
#define USBD_DEBUG_LEVEL               0U
#define USBD_LPM_ENABLED               0U
#define USBD_SELF_POWERED              0U

/* Alokacja statyczna — patrz komentarz na gorze pliku. */
void *USBD_static_malloc(uint32_t size);
void  USBD_static_free(void *p);

#define USBD_malloc   USBD_static_malloc
#define USBD_free     USBD_static_free
#define USBD_memset   memset
#define USBD_memcpy   memcpy
#define USBD_Delay    HAL_Delay

#if (USBD_DEBUG_LEVEL > 0U)
#define USBD_UsrLog(...)   do { printf(__VA_ARGS__); printf("\n"); } while (0)
#else
#define USBD_UsrLog(...)   do {} while (0)
#endif
#define USBD_ErrLog(...)   do {} while (0)
#define USBD_DbgLog(...)   do {} while (0)

#endif /* USBD_CONF_H */

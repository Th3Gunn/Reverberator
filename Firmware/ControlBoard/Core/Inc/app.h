/**
 * app.h — warstwa aplikacji: spina wejscia, menu, Flash, tlumik, MIDI i lacze
 *         do DSP w jedna calosc.
 *
 * Uzycie w wygenerowanym main.c:
 *
 *   // USER CODE BEGIN Includes
 *   #include "app.h"
 *   // USER CODE END Includes
 *
 *   // USER CODE BEGIN 2
 *   app_init();
 *   // USER CODE END 2
 *
 *   // USER CODE BEGIN WHILE
 *   while (1) { app_run_once(); }
 *   // USER CODE END WHILE
 *
 * oraz w stm32f4xx_it.c albo przez HAL_SYSTICK_Callback:
 *
 *   // USER CODE BEGIN SysTick_IRQn 1
 *   app_tick_1ms();
 *   // USER CODE END SysTick_IRQn 1
 *
 * i w HAL_UART_RxCpltCallback:
 *
 *   if (huart->Instance == USART1) { midi_port_on_rx_cplt(); }
 *   if (huart->Instance == USART2) { link_port_on_rx_cplt(); }
 */
#ifndef APP_H
#define APP_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Ograniczenia tempa wysylki. Bez nich jedno przekrecenie galki generuje
 * kilkadziesiat ramek PARAM_SET na sekunde i zapycha UART, a DSP i tak nie
 * nadazy ich przetworzyc. 20 ms = 50 aktualizacji/s, czyli plynnie dla ucha
 * i spokojnie dla lacza.
 */
#define APP_PARAM_MIN_INTERVAL_MS   20u
#define APP_VOL_MIN_INTERVAL_MS     20u

/* Odswiezanie LCD. Pelne przerysowanie przy 12 MHz na SPI3 trwa ok. 27 ms,
   wiec czesciej niz 25 Hz nie ma sensu — a petla ma jeszcze co robic. */
#define APP_REDRAW_MIN_INTERVAL_MS  40u

/*
 * Mapowanie potencjometrow na parametry siedzi teraz w ui_menu.c (strona
 * parametrow wyznaczana kursorem + catch-up), bo to czesc nawigacji i musi
 * byc testowalna bez sprzetu. app.c tylko wykonuje akcje.
 */

/* MIDI: glosnosc glowna — CC 7 (Channel Volume) lub CC 11 (Expression),
   bo kontrolery nozne i DAW uzywaja jednego albo drugiego. */
#define APP_MIDI_CC_VOLUME    7
#define APP_MIDI_CC_EXPRESSION 11

/* Zakres MASTER_VOL na lacu do H723 wg docs/protocol.md: -600..0 (0,1 dB).
   Zakres lokalny (PRESET_VOL_MIN = -775) jest szerszy; poza -600 DSP moze
   odpowiedziec NAK 0x04 (parametr poza zakresem), wiec na kabel idzie
   wartosc przycieta, a CC 0..127 jest rozciagniete na zakres lacza. */
#define APP_MASTER_VOL_WIRE_MIN  (-600)

/*
 * MIDI: parametry poglosu na kontrolerach CC 70..76 (General Purpose /
 * Sound Controller w standardzie MIDI 1.0 — CC 70-79 sa wolne wlasnie na
 * parametry barwy, wiec nie kolidujemy z niczym powszechnie uzywanym).
 *   CC 70 = VOLUME, 71 = MIX, 72 = DECAY, 73 = SIZE,
 *   CC 74 = LOW CUT, 75 = HIGH CUT, 76 = TYPE, 77 = ENGINE, 78 = PREDELAY,
 *   CC 79 = P1, 80 = P2, 81 = P3
 * Wartosc CC (0..127) idzie wprost na parametr — skala parametru to tez
 * 0..127, wiec nie ma tu zadnego przeliczania. ENGINE i TYPE sa wyborami
 * (0..2 i 0..1), wiec wartosci powyzej zakresu sa przycinane.
 */
#define APP_MIDI_CC_PARAM_FIRST  70

/*
 * Ekran diagnostyczny startu trzyma sie na wyswietlaczu, dopoki tor audio
 * wychodzi z resetu (ok. 3,3 s) — czyli za darmo, bo w tym czasie i tak nie
 * ma co grac. Przytrzymanie BTN3 przy wlaczaniu zatrzymuje go na dluzej.
 */
#define APP_DIAG_HOLD_BUTTON   2

#ifdef USE_HAL_DRIVER

/** Inicjalizacja wszystkich podsystemow. Wolaj po wygenerowanych MX_*_Init. */
void app_init(void);

/** Jeden przebieg petli glownej. Nie blokuje. */
void app_run_once(void);

/** Wolaj co 1 ms (z SysTicka). */
void app_tick_1ms(void);

#endif /* USE_HAL_DRIVER */

#endif /* APP_H */

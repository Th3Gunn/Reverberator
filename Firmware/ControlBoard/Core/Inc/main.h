/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.h
  * @brief          : Header for main.c file.
  *                   This file contains the common defines of the application.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/
#include "stm32f4xx_hal.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Exported types ------------------------------------------------------------*/
/* USER CODE BEGIN ET */

/* USER CODE END ET */

/* Exported constants --------------------------------------------------------*/
/* USER CODE BEGIN EC */

/* USER CODE END EC */

/* Exported macro ------------------------------------------------------------*/
/* USER CODE BEGIN EM */

/* USER CODE END EM */

/* Exported functions prototypes ---------------------------------------------*/
void Error_Handler(void);

/* USER CODE BEGIN EFP */

/* USER CODE END EFP */

/* Private defines -----------------------------------------------------------*/
#define BUTTON1_Pin GPIO_PIN_0
#define BUTTON1_GPIO_Port GPIOC
#define BUTTON2_Pin GPIO_PIN_1
#define BUTTON2_GPIO_Port GPIOC
#define BUTTON3_Pin GPIO_PIN_2
#define BUTTON3_GPIO_Port GPIOC
#define VOL_RCLK_Pin GPIO_PIN_0
#define VOL_RCLK_GPIO_Port GPIOA
#define VOL_SER_Pin GPIO_PIN_1
#define VOL_SER_GPIO_Port GPIOA
#define VOL_SRCLK_Pin GPIO_PIN_4
#define VOL_SRCLK_GPIO_Port GPIOA
#define ADC_POT1_Pin GPIO_PIN_4
#define ADC_POT1_GPIO_Port GPIOC
#define ADC_POT2_Pin GPIO_PIN_5
#define ADC_POT2_GPIO_Port GPIOC
#define ADC_POT3_Pin GPIO_PIN_0
#define ADC_POT3_GPIO_Port GPIOB
#define ENCODER1_A_Pin GPIO_PIN_1
#define ENCODER1_A_GPIO_Port GPIOB
#define ENCODER2_A_Pin GPIO_PIN_2
#define ENCODER2_A_GPIO_Port GPIOB
#define ENCODER3_A_Pin GPIO_PIN_10
#define ENCODER3_A_GPIO_Port GPIOB
#define CS_FLASH_Pin GPIO_PIN_12
#define CS_FLASH_GPIO_Port GPIOB
#define CLK_FLASH_Pin GPIO_PIN_13
#define CLK_FLASH_GPIO_Port GPIOB
#define MISO_FLASH_Pin GPIO_PIN_14
#define MISO_FLASH_GPIO_Port GPIOB
#define MOSI_FLASH_Pin GPIO_PIN_15
#define MOSI_FLASH_GPIO_Port GPIOB
#define ENCODER3_B_Pin GPIO_PIN_6
#define ENCODER3_B_GPIO_Port GPIOC
#define ENCODER2_B_Pin GPIO_PIN_7
#define ENCODER2_B_GPIO_Port GPIOC
#define ENCODER1_B_Pin GPIO_PIN_8
#define ENCODER1_B_GPIO_Port GPIOC
#define USB_PWR_CTRL_Pin GPIO_PIN_9
#define USB_PWR_CTRL_GPIO_Port GPIOC
#define USB_MODE_CTRL_Pin GPIO_PIN_9
#define USB_MODE_CTRL_GPIO_Port GPIOA
#define LCD_RESET_Pin GPIO_PIN_15
#define LCD_RESET_GPIO_Port GPIOA
#define LCD_CLK_Pin GPIO_PIN_10
#define LCD_CLK_GPIO_Port GPIOC
#define LCD_A0_Pin GPIO_PIN_11
#define LCD_A0_GPIO_Port GPIOC
#define LCD_SDA_Pin GPIO_PIN_12
#define LCD_SDA_GPIO_Port GPIOC
#define LCD_CS_Pin GPIO_PIN_2
#define LCD_CS_GPIO_Port GPIOD
#define MIDI_TX_Pin GPIO_PIN_6
#define MIDI_TX_GPIO_Port GPIOB
#define MIDI_RX_Pin GPIO_PIN_7
#define MIDI_RX_GPIO_Port GPIOB

/* USER CODE BEGIN Private defines */

/* USER CODE END Private defines */

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */

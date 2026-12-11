/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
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
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "fx_dsp.h"
#include <math.h>
#include <string.h>
#include "link_slave.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define BUF_WORDS        128                 // 64 stereo frames (32 frames per DMA half)
#define SDRAM_REV_BASE   ((float *)0xC0000000UL)

#define LM1972_CS_PORT   GPIOE
#define LM1972_CS_PIN    GPIO_PIN_4
#define LM1972_CH_L      0x00u
#define LM1972_CH_R      0x01u
#define LM1972_MUTE      0x7Fu
#define WET_TRIM         0.35f               // Calibrates digital wet level to analog dry
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
SAI_HandleTypeDef hsai_BlockA1;
SAI_HandleTypeDef hsai_BlockB1;
DMA_HandleTypeDef hdma_sai1_b;
DMA_HandleTypeDef hdma_sai1_a;

SPI_HandleTypeDef hspi4;

UART_HandleTypeDef huart5;

SDRAM_HandleTypeDef hsdram1;

/* USER CODE BEGIN PV */
__attribute__((section(".dma_buf"), aligned(32))) static int32_t rxBuf[BUF_WORDS];
__attribute__((section(".dma_buf"), aligned(32))) static int32_t txBuf[BUF_WORDS];

static ReverbFX rev = {
    .enabled  = 1,
    .engine   = FDN,
    .type     = FDN_HADAMARD, // FDN_HADAMARD or FDN_HOUSEHOLDER
    .decay    = 127,
    .size     = 85,
    .predelay = 12,
    .lp       = 80,
    .hp       = 15,
    .mix      = 80,
    .param1   = 127,          // 16x16 matrix (0 = 4x4, 64 = 8x8, 127 = 16x16)
    .param2   = 70,           // Input diffusion & tank modulation
    .param3   = 0
};

static uint8_t phase_flip = 1;
static volatile float   wet_gain   = 0.0f;
volatile uint32_t sai_err;
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
void PeriphCommonClock_Config(void);
static void MPU_Config(void);
static void MX_GPIO_Init(void);
static void MX_DMA_Init(void);
static void MX_FMC_Init(void);
static void MX_SAI1_Init(void);
static void MX_SPI4_Init(void);
static void MX_UART5_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
static void SDRAM_InitSequence(SDRAM_HandleTypeDef *hsdram)
{
    FMC_SDRAM_CommandTypeDef cmd = {0};

    cmd.CommandMode       = FMC_SDRAM_CMD_CLK_ENABLE;
    cmd.CommandTarget     = FMC_SDRAM_CMD_TARGET_BANK1;
    cmd.AutoRefreshNumber = 1;
    HAL_SDRAM_SendCommand(hsdram, &cmd, 0xFFFF);
    HAL_Delay(1);

    cmd.CommandMode = FMC_SDRAM_CMD_PALL;
    HAL_SDRAM_SendCommand(hsdram, &cmd, 0xFFFF);

    cmd.CommandMode       = FMC_SDRAM_CMD_AUTOREFRESH_MODE;
    cmd.AutoRefreshNumber = 8;
    HAL_SDRAM_SendCommand(hsdram, &cmd, 0xFFFF);

    cmd.CommandMode            = FMC_SDRAM_CMD_LOAD_MODE;
    cmd.AutoRefreshNumber      = 1;
    cmd.ModeRegisterDefinition = 0x0230; // CAS latency = 3, burst length = 1
    HAL_SDRAM_SendCommand(hsdram, &cmd, 0xFFFF);

    HAL_SDRAM_ProgramRefreshRate(hsdram, 680);
}

static inline void lm1972_delay(uint32_t cycles)
{
    for (volatile uint32_t i = 0; i < cycles; i++)
    {
        __NOP();
    }
}

static void lm1972_write(uint8_t ch, uint8_t val)
{
    uint8_t frame[2] = { ch, val };

    HAL_GPIO_WritePin(LM1972_CS_PORT, LM1972_CS_PIN, GPIO_PIN_RESET);
    lm1972_delay(50);

    HAL_SPI_Transmit(&hspi4, frame, 2, 10);

    lm1972_delay(50);
    HAL_GPIO_WritePin(LM1972_CS_PORT, LM1972_CS_PIN, GPIO_PIN_SET);
    lm1972_delay(200);
}

static int lm1972_cur_code = -1;
static int lm1972_tgt_code = 0;

static void lm1972_set_target_gain(float lin)
{
    int code = 80; // Cap at -40 dB

    if (lin > 0.01f) {
        float atten_db = -20.0f * log10f(lin);
        if (atten_db < 0.0f) atten_db = 0.0f;
        code = (int)(atten_db * 2.0f + 0.5f);
        if (code > 80) code = 80;
    }

    // Coarsen step grid where dry signal is already attenuated:
    // 0 .. -6 dB (0..12):   0.5 dB steps (1 code)
    // -6 .. -18 dB (12..36): 1.0 dB steps (2 codes)
    // -18 .. -40 dB (36..80): 2.0 dB steps (4 codes)
    if (code > 36) {
        code &= ~3;
    } else if (code > 12) {
        code &= ~1;
    }

    lm1972_tgt_code = code;
}

static void lm1972_slew_task(void)
{
    static uint32_t last_tick = 0;
    if (lm1972_cur_code == lm1972_tgt_code) return;

    uint32_t now = HAL_GetTick();
    if ((now - last_tick) < 10u) return;
    last_tick = now;

    if (lm1972_cur_code < 0) {
        lm1972_cur_code = lm1972_tgt_code;
    } else {
        int ref  = (lm1972_cur_code > lm1972_tgt_code) ? lm1972_cur_code : lm1972_tgt_code;
        int step = (ref > 36) ? 4 : ((ref > 12) ? 2 : 1);

        if (lm1972_cur_code < lm1972_tgt_code) {
            lm1972_cur_code += step;
            if (lm1972_cur_code > lm1972_tgt_code) lm1972_cur_code = lm1972_tgt_code;
        } else {
            lm1972_cur_code -= step;
            if (lm1972_cur_code < lm1972_tgt_code) lm1972_cur_code = lm1972_tgt_code;
        }
    }

    lm1972_write(LM1972_CH_L, (uint8_t)lm1972_cur_code);
    lm1972_write(LM1972_CH_R, (uint8_t)lm1972_cur_code);
}

static void set_mix(uint8_t mix)
{
    const float vol = g_dsp_ctrl.preset_vol_gain * g_dsp_ctrl.master_vol_gain;

    if (!rev.enabled) {
        lm1972_set_target_gain(vol); // Analog dry tracks preset & master volume
        wet_gain = 0.0f;
        return;
    }

    const float angle = (mix / 127.0f) * 1.5707963f; // 0 .. pi/2
    lm1972_set_target_gain(cosf(angle) * vol);       // Analog dry target
    wet_gain = sinf(angle) * vol * WET_TRIM;         // Digital wet target
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MPU Configuration--------------------------------------------------------*/
  MPU_Config();
  SCB_EnableICache();
  SCB_EnableDCache();
  __set_FPSCR(__get_FPSCR() | (1U << 24) | (1U << 25));

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* Configure the peripherals common clocks */
  PeriphCommonClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_DMA_Init();
  MX_FMC_Init();
  MX_SAI1_Init();
  MX_SPI4_Init();
  MX_UART5_Init();
  /* USER CODE BEGIN 2 */
  HAL_NVIC_SetPriority(DMA1_Stream0_IRQn, 1, 0);
  HAL_NVIC_SetPriority(DMA1_Stream1_IRQn, 1, 0);

  HAL_GPIO_WritePin(LM1972_CS_PORT, LM1972_CS_PIN, GPIO_PIN_SET); // CubeMX leaves CS low

  SDRAM_InitSequence(&hsdram1);
  rev_init(&rev, SDRAM_REV_BASE);

  HAL_Delay(250);
  set_mix(rev.mix);

  memset(rxBuf, 0, sizeof(rxBuf));
  memset(txBuf, 0, sizeof(txBuf));

  if (HAL_SAI_Receive_DMA(&hsai_BlockA1, (uint8_t *)rxBuf, BUF_WORDS) != HAL_OK)  Error_Handler();
  if (HAL_SAI_Transmit_DMA(&hsai_BlockB1, (uint8_t *)txBuf, BUF_WORDS) != HAL_OK) Error_Handler();
  link_slave_init(&huart5, &rev);
    /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
	link_slave_task();
    if (g_dsp_ctrl.dirty_mix) 
    {
        g_dsp_ctrl.dirty_mix = 0;
        set_mix(rev.mix);
    }
    lm1972_slew_task();
    /* USER CODE END WHILE */
    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Supply configuration update enable
  */
  HAL_PWREx_ConfigSupply(PWR_LDO_SUPPLY);

  /** Configure the main internal regulator output voltage
  */
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE0);

  while(!__HAL_PWR_GET_FLAG(PWR_FLAG_VOSRDY)) {}

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_BYPASS;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 2;
  RCC_OscInitStruct.PLL.PLLN = 91;
  RCC_OscInitStruct.PLL.PLLP = 1;
  RCC_OscInitStruct.PLL.PLLQ = 3;
  RCC_OscInitStruct.PLL.PLLR = 2;
  RCC_OscInitStruct.PLL.PLLRGE = RCC_PLL1VCIRANGE_2;
  RCC_OscInitStruct.PLL.PLLVCOSEL = RCC_PLL1VCOWIDE;
  RCC_OscInitStruct.PLL.PLLFRACN = 0;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2
                              |RCC_CLOCKTYPE_D3PCLK1|RCC_CLOCKTYPE_D1PCLK1;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.SYSCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB3CLKDivider = RCC_APB3_DIV2;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_APB1_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_APB2_DIV2;
  RCC_ClkInitStruct.APB4CLKDivider = RCC_APB4_DIV2;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_3) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief Peripherals Common Clock Configuration
  * @retval None
  */
void PeriphCommonClock_Config(void)
{
  RCC_PeriphCLKInitTypeDef PeriphClkInitStruct = {0};

  /** Initializes the peripherals clock
  */
  PeriphClkInitStruct.PeriphClockSelection = RCC_PERIPHCLK_SAI1;
  PeriphClkInitStruct.PLL2.PLL2M = 3;
  PeriphClkInitStruct.PLL2.PLL2N = 112;
  PeriphClkInitStruct.PLL2.PLL2P = 40;
  PeriphClkInitStruct.PLL2.PLL2Q = 2;
  PeriphClkInitStruct.PLL2.PLL2R = 2;
  PeriphClkInitStruct.PLL2.PLL2RGE = RCC_PLL2VCIRANGE_2;
  PeriphClkInitStruct.PLL2.PLL2VCOSEL = RCC_PLL2VCOWIDE;
  PeriphClkInitStruct.PLL2.PLL2FRACN = 7340;
  PeriphClkInitStruct.Sai1ClockSelection = RCC_SAI1CLKSOURCE_PLL2;
  if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInitStruct) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief SAI1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_SAI1_Init(void)
{

  /* USER CODE BEGIN SAI1_Init 0 */

  /* USER CODE END SAI1_Init 0 */

  /* USER CODE BEGIN SAI1_Init 1 */

  /* USER CODE END SAI1_Init 1 */
  hsai_BlockA1.Instance = SAI1_Block_A;
  hsai_BlockA1.Init.AudioMode = SAI_MODESLAVE_RX;
  hsai_BlockA1.Init.Synchro = SAI_SYNCHRONOUS;
  hsai_BlockA1.Init.OutputDrive = SAI_OUTPUTDRIVE_DISABLE;
  hsai_BlockA1.Init.FIFOThreshold = SAI_FIFOTHRESHOLD_EMPTY;
  hsai_BlockA1.Init.SynchroExt = SAI_SYNCEXT_DISABLE;
  hsai_BlockA1.Init.MonoStereoMode = SAI_STEREOMODE;
  hsai_BlockA1.Init.CompandingMode = SAI_NOCOMPANDING;
  hsai_BlockA1.Init.TriState = SAI_OUTPUT_NOTRELEASED;
  if (HAL_SAI_InitProtocol(&hsai_BlockA1, SAI_I2S_STANDARD, SAI_PROTOCOL_DATASIZE_24BIT, 2) != HAL_OK)
  {
    Error_Handler();
  }
  hsai_BlockB1.Instance = SAI1_Block_B;
  hsai_BlockB1.Init.AudioMode = SAI_MODEMASTER_TX;
  hsai_BlockB1.Init.Synchro = SAI_ASYNCHRONOUS;
  hsai_BlockB1.Init.OutputDrive = SAI_OUTPUTDRIVE_DISABLE;
  hsai_BlockB1.Init.NoDivider = SAI_MASTERDIVIDER_ENABLE;
  hsai_BlockB1.Init.FIFOThreshold = SAI_FIFOTHRESHOLD_EMPTY;
  hsai_BlockB1.Init.AudioFrequency = SAI_AUDIO_FREQUENCY_44K;
  hsai_BlockB1.Init.SynchroExt = SAI_SYNCEXT_DISABLE;
  hsai_BlockB1.Init.MonoStereoMode = SAI_STEREOMODE;
  hsai_BlockB1.Init.CompandingMode = SAI_NOCOMPANDING;
  hsai_BlockB1.Init.TriState = SAI_OUTPUT_NOTRELEASED;
  hsai_BlockB1.Init.MckOutput       = SAI_MCK_OUTPUT_ENABLE;
  hsai_BlockB1.Init.MckOverSampling = SAI_MCK_OVERSAMPLING_DISABLE;
  if (HAL_SAI_InitProtocol(&hsai_BlockB1, SAI_I2S_STANDARD, SAI_PROTOCOL_DATASIZE_24BIT, 2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN SAI1_Init 2 */

  /* USER CODE END SAI1_Init 2 */

}

/**
  * @brief SPI4 Initialization Function
  * @param None
  * @retval None
  */
static void MX_SPI4_Init(void)
{

  /* USER CODE BEGIN SPI4_Init 0 */

  /* USER CODE END SPI4_Init 0 */

  /* USER CODE BEGIN SPI4_Init 1 */

  /* USER CODE END SPI4_Init 1 */
  /* SPI4 parameter configuration*/
  hspi4.Instance = SPI4;
  hspi4.Init.Mode = SPI_MODE_MASTER;
  hspi4.Init.Direction = SPI_DIRECTION_2LINES_TXONLY;
  hspi4.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi4.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi4.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi4.Init.NSS = SPI_NSS_SOFT;
  hspi4.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_256;
  hspi4.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi4.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi4.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi4.Init.CRCPolynomial = 0x0;
  hspi4.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
  hspi4.Init.NSSPolarity = SPI_NSS_POLARITY_LOW;
  hspi4.Init.FifoThreshold = SPI_FIFO_THRESHOLD_01DATA;
  hspi4.Init.TxCRCInitializationPattern = SPI_CRC_INITIALIZATION_ALL_ZERO_PATTERN;
  hspi4.Init.RxCRCInitializationPattern = SPI_CRC_INITIALIZATION_ALL_ZERO_PATTERN;
  hspi4.Init.MasterSSIdleness = SPI_MASTER_SS_IDLENESS_00CYCLE;
  hspi4.Init.MasterInterDataIdleness = SPI_MASTER_INTERDATA_IDLENESS_00CYCLE;
  hspi4.Init.MasterReceiverAutoSusp = SPI_MASTER_RX_AUTOSUSP_DISABLE;
  hspi4.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_DISABLE;
  hspi4.Init.IOSwap = SPI_IO_SWAP_DISABLE;
  if (HAL_SPI_Init(&hspi4) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN SPI4_Init 2 */

  /* USER CODE END SPI4_Init 2 */

}

/**
  * @brief UART5 Initialization Function
  * @param None
  * @retval None
  */
static void MX_UART5_Init(void)
{

  /* USER CODE BEGIN UART5_Init 0 */

  /* USER CODE END UART5_Init 0 */

  /* USER CODE BEGIN UART5_Init 1 */

  /* USER CODE END UART5_Init 1 */
  huart5.Instance = UART5;
  huart5.Init.BaudRate = 115200;
  huart5.Init.WordLength = UART_WORDLENGTH_8B;
  huart5.Init.StopBits = UART_STOPBITS_1;
  huart5.Init.Parity = UART_PARITY_NONE;
  huart5.Init.Mode = UART_MODE_TX_RX;
  huart5.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart5.Init.OverSampling = UART_OVERSAMPLING_16;
  huart5.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart5.Init.ClockPrescaler = UART_PRESCALER_DIV1;
  huart5.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart5) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetTxFifoThreshold(&huart5, UART_TXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_SetRxFifoThreshold(&huart5, UART_RXFIFO_THRESHOLD_1_8) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_UARTEx_DisableFifoMode(&huart5) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN UART5_Init 2 */
  if (HAL_UARTEx_EnableFifoMode(&huart5) != HAL_OK)
    {
      Error_Handler();
    }
  HAL_NVIC_SetPriority(UART5_IRQn, 2, 0);
  HAL_NVIC_EnableIRQ(UART5_IRQn);
  /* USER CODE END UART5_Init 2 */

}

/**
  * Enable DMA controller clock
  */
static void MX_DMA_Init(void)
{

  /* DMA controller clock enable */
  __HAL_RCC_DMA1_CLK_ENABLE();

  /* DMA interrupt init */
  /* DMA1_Stream0_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Stream0_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(DMA1_Stream0_IRQn);
  /* DMA1_Stream1_IRQn interrupt configuration */
  HAL_NVIC_SetPriority(DMA1_Stream1_IRQn, 0, 0);
  HAL_NVIC_EnableIRQ(DMA1_Stream1_IRQn);

}

/* FMC initialization function */
static void MX_FMC_Init(void)
{

  /* USER CODE BEGIN FMC_Init 0 */

  /* USER CODE END FMC_Init 0 */

  FMC_SDRAM_TimingTypeDef SdramTiming = {0};

  /* USER CODE BEGIN FMC_Init 1 */

  /* USER CODE END FMC_Init 1 */

  /** Perform the SDRAM1 memory initialization sequence
  */
  hsdram1.Instance = FMC_SDRAM_DEVICE;
  /* hsdram1.Init */
  hsdram1.Init.SDBank = FMC_SDRAM_BANK1;
  hsdram1.Init.ColumnBitsNumber = FMC_SDRAM_COLUMN_BITS_NUM_9;
  hsdram1.Init.RowBitsNumber = FMC_SDRAM_ROW_BITS_NUM_13;
  hsdram1.Init.MemoryDataWidth = FMC_SDRAM_MEM_BUS_WIDTH_16;
  hsdram1.Init.InternalBankNumber = FMC_SDRAM_INTERN_BANKS_NUM_4;
  hsdram1.Init.CASLatency = FMC_SDRAM_CAS_LATENCY_3;
  hsdram1.Init.WriteProtection = FMC_SDRAM_WRITE_PROTECTION_DISABLE;
  hsdram1.Init.SDClockPeriod = FMC_SDRAM_CLOCK_PERIOD_3;
  hsdram1.Init.ReadBurst = FMC_SDRAM_RBURST_ENABLE;
  hsdram1.Init.ReadPipeDelay = FMC_SDRAM_RPIPE_DELAY_0;
  /* SdramTiming */
  SdramTiming.LoadToActiveDelay = 2;
  SdramTiming.ExitSelfRefreshDelay = 8;
  SdramTiming.SelfRefreshTime = 6;
  SdramTiming.RowCycleDelay = 8;
  SdramTiming.WriteRecoveryTime = 4;
  SdramTiming.RPDelay = 2;
  SdramTiming.RCDDelay = 2;

  if (HAL_SDRAM_Init(&hsdram1, &SdramTiming) != HAL_OK)
  {
    Error_Handler( );
  }

  /* USER CODE BEGIN FMC_Init 2 */

  /* USER CODE END FMC_Init 2 */
}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOE_CLK_ENABLE();
  __HAL_RCC_GPIOF_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOG_CLK_ENABLE();
  __HAL_RCC_GPIOD_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOE, GPIO_PIN_4, GPIO_PIN_RESET);

  /*Configure GPIO pin : PE4 */
  GPIO_InitStruct.Pin = GPIO_PIN_4;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOE, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */
static inline float   s24_to_float(int32_t x)
{
	return (float)(((int32_t)((uint32_t)x << 8)) >> 8) * (1.0f / 8388608.0f);
}

static inline int32_t float_to_s24(float x)
{
    if (x >  0.999f)
    {
    	x =  0.999f;
    }
    else if (x < -0.999f)
    {
    	x = -0.999f;
    }
    return (int32_t)(x * 8388607.0f);
}

static float s_smooth_out_gain = 1.0f;

static inline void dsp_param(void)
{
    if (g_dsp_ctrl.dirty_engine || g_dsp_ctrl.dirty_params)
    {
        g_dsp_ctrl.dirty_engine = 0;
        g_dsp_ctrl.dirty_params = 0;
        rev_update_params(&rev);
    }
}

static inline void audio_unpack_block(uint32_t word_offset, float *bufL, float *bufR)
{
    const uint32_t half_bytes = (BUF_WORDS / 2) * sizeof(int32_t);
    SCB_InvalidateDCache_by_Addr((uint32_t *)&rxBuf[word_offset], half_bytes);

    for (uint32_t n = 0; n < FX_BLOCK_SIZE; n++)
    {
        bufL[n] = s24_to_float(rxBuf[word_offset + n * 2]);
        bufR[n] = s24_to_float(rxBuf[word_offset + n * 2 + 1]);
    }
}

static inline void audio_pack_block(uint32_t word_offset, const float *bufL, const float *bufR)
{
    const uint32_t half_bytes = (BUF_WORDS / 2) * sizeof(int32_t);

    if (!rev.enabled) {
        s_smooth_out_gain = 0.0f;
        memset(&txBuf[word_offset], 0, half_bytes);
        SCB_CleanDCache_by_Addr((uint32_t *)&txBuf[word_offset], half_bytes);
        return;
    }

    float sign        = phase_flip ? -1.0f : 1.0f;
    float target_gain = sign * wet_gain;

    for (uint32_t n = 0; n < FX_BLOCK_SIZE; n++) {
        s_smooth_out_gain += 0.002f * (target_gain - s_smooth_out_gain);
        float outL = bufL[n] * s_smooth_out_gain;
        float outR = bufR[n] * s_smooth_out_gain;

        if (outL > 0.999f || outL < -0.999f || outR > 0.999f || outR < -0.999f) {
            g_dsp_ctrl.status_flags |= 0x01u;
        }

        txBuf[word_offset + n * 2]     = float_to_s24(outL);
        txBuf[word_offset + n * 2 + 1] = float_to_s24(outR);
    }

    SCB_CleanDCache_by_Addr((uint32_t *)&txBuf[word_offset], half_bytes);
}

static void pass(uint32_t word_offset)
{
    float bufL[FX_BLOCK_SIZE];
    float bufR[FX_BLOCK_SIZE];

    dsp_param();
    audio_unpack_block(word_offset, bufL, bufR);

    if (rev.enabled)
    {
        rev_process(&rev, bufL, bufR, FX_BLOCK_SIZE);
    }

    audio_pack_block(word_offset, bufL, bufR);
}

void HAL_SAI_RxHalfCpltCallback(SAI_HandleTypeDef *h)
{
	(void)h;
	pass(0);
}
void HAL_SAI_RxCpltCallback(SAI_HandleTypeDef *h)
{
	(void)h;
	pass(BUF_WORDS / 2);
}
void HAL_SAI_ErrorCallback(SAI_HandleTypeDef *h)
{
	(void)h;
	sai_err++;
}

void UART5_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart5);
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *h)
{
    if (h == &huart5) link_slave_on_rx_cplt();
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *h)
{
    if (h != &huart5) return;
    __HAL_UART_CLEAR_PEFLAG(h);
    __HAL_UART_CLEAR_FEFLAG(h);
    __HAL_UART_CLEAR_NEFLAG(h);
    __HAL_UART_CLEAR_OREFLAG(h);
    link_slave_rearm();
}
/* USER CODE END 4 */

 /* MPU Configuration */

void MPU_Config(void)
{
  MPU_Region_InitTypeDef MPU_InitStruct = {0};


  HAL_MPU_Disable();
  /** Initializes and configures the Region and the memory to be protected
  */
  MPU_InitStruct.Enable = MPU_REGION_ENABLE;
  MPU_InitStruct.Number = MPU_REGION_NUMBER0;
  MPU_InitStruct.BaseAddress = 0x0;
  MPU_InitStruct.Size = MPU_REGION_SIZE_4GB;
  MPU_InitStruct.SubRegionDisable = 0x87;
  MPU_InitStruct.TypeExtField = MPU_TEX_LEVEL0;
  MPU_InitStruct.AccessPermission = MPU_REGION_NO_ACCESS;
  MPU_InitStruct.DisableExec = MPU_INSTRUCTION_ACCESS_DISABLE;
  MPU_InitStruct.IsShareable = MPU_ACCESS_SHAREABLE;
  MPU_InitStruct.IsCacheable = MPU_ACCESS_NOT_CACHEABLE;
  MPU_InitStruct.IsBufferable = MPU_ACCESS_NOT_BUFFERABLE;

  HAL_MPU_ConfigRegion(&MPU_InitStruct);

  /* Region 1: External W9825 SDRAM (32 MB at 0xC0000000) - Cached for fast DSP */
  MPU_InitStruct.Enable = MPU_REGION_ENABLE;
  MPU_InitStruct.Number = MPU_REGION_NUMBER1;
  MPU_InitStruct.BaseAddress = 0xC0000000;
  MPU_InitStruct.Size = MPU_REGION_SIZE_32MB;
  MPU_InitStruct.SubRegionDisable = 0x00;
  MPU_InitStruct.TypeExtField = MPU_TEX_LEVEL1;
  MPU_InitStruct.AccessPermission = MPU_REGION_FULL_ACCESS;
  MPU_InitStruct.DisableExec = MPU_INSTRUCTION_ACCESS_DISABLE;
  MPU_InitStruct.IsShareable = MPU_ACCESS_NOT_SHAREABLE;
  MPU_InitStruct.IsCacheable = MPU_ACCESS_CACHEABLE;
  MPU_InitStruct.IsBufferable = MPU_ACCESS_BUFFERABLE;
  HAL_MPU_ConfigRegion(&MPU_InitStruct);
  /* Enables the MPU */
  HAL_MPU_Enable(MPU_PRIVILEGED_DEFAULT);

}

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */

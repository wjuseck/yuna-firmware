// Subsystem tests at power-on. Each one fills `st` (tests.h); main.c reports it.
#include "board.h"
#include "tests.h"
#include "voice.h"
#include <math.h>
#include <string.h>

status_t st;

// ════════════════════════════ panel inputs ════════════════════════════
static GPIO_TypeDef* const jack_port[8] = {GPIOG, GPIOG, GPIOG, GPIOG, GPIOG, GPIOG, GPIOG, GPIOB};
static const uint16_t      jack_pin[8]  = {GPIO_PIN_9, GPIO_PIN_10, GPIO_PIN_11, GPIO_PIN_12,
                                           GPIO_PIN_13, GPIO_PIN_14, GPIO_PIN_15, GPIO_PIN_9};

void inputs_init(void) {
  GPIO_InitTypeDef g = {0};
  g.Mode = GPIO_MODE_INPUT; g.Speed = GPIO_SPEED_FREQ_LOW;
  g.Pull = JACK_NO_PULL;
  for (int i = 0; i < 8; i++) { g.Pin = jack_pin[i]; HAL_GPIO_Init(jack_port[i], &g); }
  g.Pull = GPIO_NOPULL;  g.Pin = SD_CD_PIN;  HAL_GPIO_Init(SD_CD_PORT, &g);   // 47k external pull-up
  g.Pull = GPIO_NOPULL;  g.Pin = ACC_INT_PIN; HAL_GPIO_Init(ACC_INT_PORT, &g);
  g.Pull = GPIO_PULLUP;  g.Pin = SHH_SW_PIN | CHATPERF_PIN; HAL_GPIO_Init(GPIOD, &g);

  // gate / clock: count rising edges by EXTI (U8 is a Schmitt inverter: polarity reported as-is)
  g.Mode = GPIO_MODE_IT_RISING; g.Pull = GPIO_NOPULL; g.Pin = GATE_PIN | CLK_PIN;
  HAL_GPIO_Init(GPIOD, &g);
  HAL_NVIC_SetPriority(EXTI0_IRQn, 6, 0); HAL_NVIC_EnableIRQ(EXTI0_IRQn);
  HAL_NVIC_SetPriority(EXTI1_IRQn, 6, 0); HAL_NVIC_EnableIRQ(EXTI1_IRQn);

  // SHH LED + DAC mute (muted until the audio test unmutes it)
  g.Mode = GPIO_MODE_OUTPUT_PP; g.Pull = GPIO_NOPULL; g.Speed = GPIO_SPEED_FREQ_LOW;
  g.Pin = SHH_LED_PIN | DAC_XSMT_PIN; HAL_GPIO_Init(GPIOD, &g);
  HAL_GPIO_WritePin(GPIOD, SHH_LED_PIN | DAC_XSMT_PIN, GPIO_PIN_RESET);
}

void EXTI0_IRQHandler(void) { HAL_GPIO_EXTI_IRQHandler(GATE_PIN); }
void EXTI1_IRQHandler(void) { HAL_GPIO_EXTI_IRQHandler(CLK_PIN); }
void HAL_GPIO_EXTI_Callback(uint16_t pin) {
  if (pin == GATE_PIN) st.gate_edges++;
  if (pin == CLK_PIN)  st.clk_edges++;
}

void inputs_poll(void) {
  uint8_t j = 0;
  for (int i = 0; i < 8; i++) if (HAL_GPIO_ReadPin(jack_port[i], jack_pin[i])) j |= 1u << i;
  st.jacks = j;
  st.shh      = HAL_GPIO_ReadPin(SHH_SW_PORT, SHH_SW_PIN) == GPIO_PIN_RESET;
  st.chatperf = HAL_GPIO_ReadPin(CHATPERF_PORT, CHATPERF_PIN) == GPIO_PIN_RESET;
  st.gate     = HAL_GPIO_ReadPin(GATE_PORT, GATE_PIN);
  st.clk      = HAL_GPIO_ReadPin(CLK_PORT, CLK_PIN);
  st.sd_cd    = HAL_GPIO_ReadPin(SD_CD_PORT, SD_CD_PIN);
  st.acc_int  = HAL_GPIO_ReadPin(ACC_INT_PORT, ACC_INT_PIN);
}

// ════════════════════════════ microSD ════════════════════════════
static SD_HandleTypeDef hsd;
// AXI SRAM (.bss): SDMMC1's IDMA cannot reach D2 SRAM (learned on the prototype). D-cache is off in this build.
static uint8_t sd_buf[64 * 512] __attribute__((aligned(32)));

void HAL_SD_MspInit(SD_HandleTypeDef* h) {
  (void)h;
  __HAL_RCC_SDMMC1_CLK_ENABLE();
  GPIO_InitTypeDef g = {0};
  g.Mode = GPIO_MODE_AF_PP; g.Pull = GPIO_PULLUP; g.Speed = GPIO_SPEED_FREQ_VERY_HIGH; g.Alternate = GPIO_AF12_SDMMC1;
  g.Pin = GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10 | GPIO_PIN_11; HAL_GPIO_Init(GPIOC, &g);  // D0..D3
  g.Pin = GPIO_PIN_2; HAL_GPIO_Init(GPIOD, &g);                                          // CMD
  g.Pull = GPIO_NOPULL; g.Pin = GPIO_PIN_12; HAL_GPIO_Init(GPIOC, &g);                   // CLK
}

void sd_test(void) {
  st.sd = T_FAIL; st.sd_err = 0; st.sd_gb = 0; st.sd_mbs = 0; st.sd_mbr = false;
  st.sd_cd_low = HAL_GPIO_ReadPin(SD_CD_PORT, SD_CD_PIN) == GPIO_PIN_RESET;
  if (hsd.Instance) HAL_SD_DeInit(&hsd);
  __HAL_RCC_SDMMC1_FORCE_RESET(); __HAL_RCC_SDMMC1_RELEASE_RESET();
  memset(&hsd, 0, sizeof hsd);
  hsd.Instance = SDMMC1;
  hsd.Init.ClockEdge = SDMMC_CLOCK_EDGE_RISING;
  hsd.Init.ClockPowerSave = SDMMC_CLOCK_POWER_SAVE_DISABLE;
  hsd.Init.BusWide = SDMMC_BUS_WIDE_4B;
  hsd.Init.HardwareFlowControl = SDMMC_HARDWARE_FLOW_CONTROL_ENABLE;
  hsd.Init.ClockDiv = 2;                               // 100 MHz / (2*2) = 25 MHz
  if (HAL_SD_Init(&hsd) != HAL_OK) { st.sd_err = hsd.ErrorCode | 0x80000000u; return; }

  HAL_SD_CardInfoTypeDef ci;
  HAL_SD_GetCardInfo(&hsd, &ci);
  st.sd_gb = (float)ci.LogBlockNbr * (float)ci.LogBlockSize / 1e9f;

  if (HAL_SD_ReadBlocks(&hsd, sd_buf, 0, 1, 1000) != HAL_OK) { st.sd_err = hsd.ErrorCode; return; }
  while (HAL_SD_GetCardState(&hsd) != HAL_SD_CARD_TRANSFER) {}
  st.sd_mbr = sd_buf[510] == 0x55 && sd_buf[511] == 0xAA;

  // read speed: 4 MB in 32 KB multi-block reads from sector 2048 (past the MBR/partition gap)
  uint32_t t0 = HAL_GetTick(), blocks = 0;
  for (uint32_t s = 2048; s < 2048 + 8192; s += 64) {
    if (HAL_SD_ReadBlocks(&hsd, sd_buf, s, 64, 1000) != HAL_OK) { st.sd_err = hsd.ErrorCode; st.sd = T_WARN; return; }
    while (HAL_SD_GetCardState(&hsd) != HAL_SD_CARD_TRANSFER) {}
    blocks += 64;
  }
  uint32_t dt = HAL_GetTick() - t0; if (!dt) dt = 1;
  st.sd_mbs = (float)blocks * 512.f / 1e6f / ((float)dt / 1000.f);
  st.sd = T_OK;
}

// ════════════════════════════ accelerometer (LIS3DH) ════════════════════════════
static I2C_HandleTypeDef hi2c;

static HAL_StatusTypeDef acc_w(uint8_t reg, uint8_t v) { return HAL_I2C_Mem_Write(&hi2c, ACC_ADDR, reg, 1, &v, 1, 20); }

void acc_init_test(void) {
  st.acc = T_FAIL; st.acc_who = 0;
  __HAL_RCC_I2C2_CLK_ENABLE();
  GPIO_InitTypeDef g = {0};
  g.Mode = GPIO_MODE_AF_OD; g.Pull = GPIO_NOPULL; g.Speed = GPIO_SPEED_FREQ_LOW; g.Alternate = GPIO_AF4_I2C2;
  g.Pin = GPIO_PIN_0 | GPIO_PIN_1; HAL_GPIO_Init(GPIOF, &g);   // R78/R79 4.7k external pull-ups
  hi2c.Instance = I2C2;
  hi2c.Init.Timing = 0x90422731;   // 100 kHz from a 100 MHz kernel (PRESC 9, SCLDEL 4, SDADEL 2, SCLH 39, SCLL 49)
  hi2c.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c) != HAL_OK) return;
  if (HAL_I2C_Mem_Read(&hi2c, ACC_ADDR, 0x0F, 1, &st.acc_who, 1, 20) != HAL_OK) return;   // WHO_AM_I
  if (st.acc_who != 0x33) { st.acc = T_WARN; return; }
  acc_w(0x20, 0x57);   // CTRL_REG1: 100 Hz, XYZ on
  acc_w(0x23, 0xA8);   // CTRL_REG4: BDU, high-resolution, +-8 g (the startle needs headroom above 2 g)
  st.acc = T_OK;
}

void acc_poll(void) {
  if (st.acc != T_OK) return;
  uint8_t b[6];
  if (HAL_I2C_Mem_Read(&hi2c, ACC_ADDR, 0x28 | 0x80, 1, b, 6, 20) != HAL_OK) return;
  // 12-bit left-justified, HR +-8 g: 4 mg/digit -> st.a* in mg
  st.ax = (int16_t)(((int16_t)(b[0] | b[1] << 8) >> 4) * 4);
  st.ay = (int16_t)(((int16_t)(b[2] | b[3] << 8) >> 4) * 4);
  st.az = (int16_t)(((int16_t)(b[4] | b[5] << 8) >> 4) * 4);
}

// ════════════════════════════ DAC (PCM5102A on SAI1 A) ════════════════════════════
static SAI_HandleTypeDef hsai;
static DMA_HandleTypeDef hdma_sai;
#define AUD_FRAMES 64                                   // per half buffer: 1.3 ms blocks
static int32_t aud_buf[2 * AUD_FRAMES * 2] __attribute__((aligned(32)));   // AXI SRAM, DMA1 reaches it

void HAL_SAI_MspInit(SAI_HandleTypeDef* h) {
  __HAL_RCC_SAI1_CLK_ENABLE();
  __HAL_RCC_DMA1_CLK_ENABLE();
  GPIO_InitTypeDef g = {0};
  g.Mode = GPIO_MODE_AF_PP; g.Pull = GPIO_NOPULL; g.Speed = GPIO_SPEED_FREQ_HIGH; g.Alternate = GPIO_AF6_SAI1;
  g.Pin = GPIO_PIN_4 | GPIO_PIN_5 | GPIO_PIN_6; HAL_GPIO_Init(GPIOE, &g);   // FS, SCK, SD
  hdma_sai.Instance = DMA1_Stream0;
  hdma_sai.Init.Request = DMA_REQUEST_SAI1_A;
  hdma_sai.Init.Direction = DMA_MEMORY_TO_PERIPH;
  hdma_sai.Init.PeriphInc = DMA_PINC_DISABLE;
  hdma_sai.Init.MemInc = DMA_MINC_ENABLE;
  hdma_sai.Init.PeriphDataAlignment = DMA_PDATAALIGN_WORD;
  hdma_sai.Init.MemDataAlignment = DMA_MDATAALIGN_WORD;
  hdma_sai.Init.Mode = DMA_CIRCULAR;
  hdma_sai.Init.Priority = DMA_PRIORITY_HIGH;
  hdma_sai.Init.FIFOMode = DMA_FIFOMODE_DISABLE;
  HAL_DMA_Init(&hdma_sai);
  __HAL_LINKDMA(h, hdmatx, hdma_sai);
  HAL_NVIC_SetPriority(DMA1_Stream0_IRQn, 1, 0);   // audio: highest priority in the system
  HAL_NVIC_EnableIRQ(DMA1_Stream0_IRQn);
}
void DMA1_Stream0_IRQHandler(void) { HAL_DMA_IRQHandler(&hdma_sai); }

// scope: the last 4,096 output samples (left = the module output), for the Scope screen mode.
int16_t scope_ring[4096];
volatile uint32_t scope_head = 0;
static void aud_fill(int32_t* p) {
  voice_process(p, AUD_FRAMES);
  { uint32_t h = scope_head; for (int i = 0; i < AUD_FRAMES; i++) scope_ring[(h + i) & 4095u] = (int16_t)(p[2 * i] >> 16); scope_head = h + AUD_FRAMES; }
  SCB_CleanDCache_by_Addr((uint32_t*)p, AUD_FRAMES * 2 * sizeof(int32_t));   // D-cache is ON in yuna_voice
  st.audio_blocks++;
}
void HAL_SAI_TxHalfCpltCallback(SAI_HandleTypeDef* h) { (void)h; aud_fill(&aud_buf[0]); }
void HAL_SAI_TxCpltCallback(SAI_HandleTypeDef* h)     { (void)h; aud_fill(&aud_buf[AUD_FRAMES * 2]); }

void audio_set(bool on, float hz) { st.tone_on = on; st.tone_hz = hz; }

void audio_init(void) {
  st.dac = T_FAIL;
  hsai.Instance = SAI1_Block_A;
  hsai.Init.AudioMode = SAI_MODEMASTER_TX;
  hsai.Init.Synchro = SAI_ASYNCHRONOUS;
  hsai.Init.OutputDrive = SAI_OUTPUTDRIVE_DISABLE;
  hsai.Init.NoDivider = SAI_MASTERDIVIDER_ENABLE;     // MCKDIV = 49.152 MHz / (48 kHz * 256) = 4
  hsai.Init.FIFOThreshold = SAI_FIFOTHRESHOLD_EMPTY;
  hsai.Init.AudioFrequency = SAI_AUDIO_FREQUENCY_48K;
  hsai.Init.SynchroExt = SAI_SYNCEXT_DISABLE;
  hsai.Init.MonoStereoMode = SAI_STEREOMODE;
  hsai.Init.CompandingMode = SAI_NOCOMPANDING;
  hsai.Init.TriState = SAI_OUTPUT_NOTRELEASED;
  hsai.Init.MckOutput = SAI_MCK_OUTPUT_DISABLE;        // PCM5102A SCK is strapped: it locks to BCK
  hsai.Init.MckOverSampling = SAI_MCK_OVERSAMPLING_DISABLE;
  hsai.Init.PdmInit.Activation = DISABLE;
  // I2S, 32-bit slots, stereo -> 64-bit frame -> BCK = 64 fs = 3.072 MHz
  if (HAL_SAI_InitProtocol(&hsai, SAI_I2S_STANDARD, SAI_PROTOCOL_DATASIZE_32BIT, 2) != HAL_OK) return;
  aud_fill(&aud_buf[0]); aud_fill(&aud_buf[AUD_FRAMES * 2]);
  if (HAL_SAI_Transmit_DMA(&hsai, (uint8_t*)aud_buf, 2 * AUD_FRAMES * 2) != HAL_OK) return;
  HAL_Delay(20);                                       // let the DAC's PLL lock on BCK before unmuting
  HAL_GPIO_WritePin(DAC_XSMT_PORT, DAC_XSMT_PIN, GPIO_PIN_SET);
  st.dac = T_OK;   // "OK" = the SAI is clocking and DMA is running; the ear/scope is the real test
}

// ════════════════════════════ ADC ════════════════════════════
static ADC_HandleTypeDef hadc;
static const uint32_t adc_ch[ADC_NCH] = {ADC_CHANNEL_19, ADC_CHANNEL_3, ADC_CHANNEL_2, ADC_CHANNEL_4, ADC_CHANNEL_8};
// order = ADC1 (PA5), ADC2 (PA6), ADC3 (PF11), ADC4 (PC4), VOCT (PC5)

static ADC_HandleTypeDef hadc3; static int adc3_ok;
void adc_init(void) {
  // VREF+ is driven by the +3V3A LDO (U13). Keep the internal VREFBUF off and high-impedance
  // (ENVR=0, HIZ=1) so it never pulls the pin toward VSSA.
  __HAL_RCC_VREF_CLK_ENABLE();
  VREFBUF->CSR = VREFBUF_CSR_HIZ;
  __HAL_RCC_ADC12_CLK_ENABLE();
  GPIO_InitTypeDef g = {0};
  g.Mode = GPIO_MODE_ANALOG; g.Pull = GPIO_NOPULL;
  g.Pin = GPIO_PIN_5 | GPIO_PIN_6; HAL_GPIO_Init(GPIOA, &g);
  g.Pin = GPIO_PIN_4 | GPIO_PIN_5; HAL_GPIO_Init(GPIOC, &g);
  g.Pin = GPIO_PIN_11;             HAL_GPIO_Init(GPIOF, &g);
  hadc.Instance = ADC1;
  hadc.Init.ClockPrescaler = ADC_CLOCK_ASYNC_DIV2;     // per_ck 64 MHz / 2
  hadc.Init.Resolution = ADC_RESOLUTION_16B;
  hadc.Init.ScanConvMode = ADC_SCAN_DISABLE;
  hadc.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
  hadc.Init.LowPowerAutoWait = DISABLE;
  hadc.Init.ContinuousConvMode = DISABLE;
  hadc.Init.NbrOfConversion = 1;
  hadc.Init.DiscontinuousConvMode = DISABLE;
  hadc.Init.ExternalTrigConv = ADC_SOFTWARE_START;
  hadc.Init.ConversionDataManagement = ADC_CONVERSIONDATA_DR;
  hadc.Init.Overrun = ADC_OVR_DATA_OVERWRITTEN;
  hadc.Init.LeftBitShift = ADC_LEFTBITSHIFT_NONE;
  hadc.Init.OversamplingMode = DISABLE;
  if (HAL_ADC_Init(&hadc) != HAL_OK) return;
  HAL_ADCEx_Calibration_Start(&hadc, ADC_CALIB_OFFSET_LINEARITY, ADC_SINGLE_ENDED);
  // ADC3 reads the internal VREFINT (factory-calibrated at VREF+ = 3.30 V) -> the real VREF+ in mV
  __HAL_RCC_ADC3_CLK_ENABLE();
  hadc3.Instance = ADC3;
  hadc3.Init = hadc.Init;
  if (HAL_ADC_Init(&hadc3) != HAL_OK) return;
  HAL_ADCEx_Calibration_Start(&hadc3, ADC_CALIB_OFFSET_LINEARITY, ADC_SINGLE_ENDED);
  ADC_ChannelConfTypeDef cc = {0};
  cc.Channel = ADC_CHANNEL_VREFINT; cc.Rank = ADC_REGULAR_RANK_1;
  cc.SamplingTime = ADC_SAMPLETIME_810CYCLES_5;      // VREFINT needs >= 4.3 us
  cc.SingleDiff = ADC_SINGLE_ENDED; cc.OffsetNumber = ADC_OFFSET_NONE;
  if (HAL_ADC_ConfigChannel(&hadc3, &cc) == HAL_OK) adc3_ok = 1;
}

// VREF+ in mV from VREFINT (0 if unavailable). raw_out = averaged VREFINT counts, cal_out = factory VREFINT_CAL.
uint32_t adc_vref_mv(uint16_t* raw_out, uint16_t* cal_out) {
  if (!adc3_ok) return 0;
  uint32_t sum = 0, n = 0;
  for (int k = 0; k < 16; k++) {
    HAL_ADC_Start(&hadc3);
    if (HAL_ADC_PollForConversion(&hadc3, 2) == HAL_OK) { sum += HAL_ADC_GetValue(&hadc3); n++; }
  }
  if (!n) return 0;
  const uint16_t raw = (uint16_t)(sum / n), cal = *VREFINT_CAL_ADDR;
  if (raw_out) *raw_out = raw;
  if (cal_out) *cal_out = cal;
  return raw ? (uint32_t)VREFINT_CAL_VREF * cal / raw : 0;
}

void adc_poll(void) {
  for (int c = 0; c < ADC_NCH; c++) {
    ADC_ChannelConfTypeDef cc = {0};
    cc.Channel = adc_ch[c];
    cc.Rank = ADC_REGULAR_RANK_1;
    cc.SamplingTime = ADC_SAMPLETIME_64CYCLES_5;
    cc.SingleDiff = ADC_SINGLE_ENDED;
    cc.OffsetNumber = ADC_OFFSET_NONE;
    if (HAL_ADC_ConfigChannel(&hadc, &cc) != HAL_OK) continue;
    uint32_t sum = 0;
    for (int k = 0; k < 8; k++) {
      HAL_ADC_Start(&hadc);
      if (HAL_ADC_PollForConversion(&hadc, 2) == HAL_OK) sum += HAL_ADC_GetValue(&hadc);
    }
    st.adc[c] = (uint16_t)(sum / 8);
  }
}

// ════════════════════════════ character bus (FDCAN2 + TCAN1042) ════════════════════════════
static FDCAN_HandleTypeDef hcan;
static uint32_t can_my_id;
static uint32_t can_last_tx;

void can_init_test(void) {
  st.can = T_FAIL; st.can_lec = 0;
  __HAL_RCC_FDCAN_CLK_ENABLE();
  GPIO_InitTypeDef g = {0};
  g.Mode = GPIO_MODE_AF_PP; g.Pull = GPIO_NOPULL; g.Speed = GPIO_SPEED_FREQ_HIGH; g.Alternate = GPIO_AF9_FDCAN2;
  g.Pin = GPIO_PIN_12 | GPIO_PIN_13; HAL_GPIO_Init(GPIOB, &g);
  hcan.Instance = FDCAN2;
  hcan.Init.FrameFormat = FDCAN_FRAME_FD_BRS;
  hcan.Init.Mode = FDCAN_MODE_NORMAL;
  hcan.Init.AutoRetransmission = DISABLE;   // a lone node must not spam the bus
  hcan.Init.TransmitPause = DISABLE;
  hcan.Init.ProtocolException = ENABLE;
  // 100 MHz kernel. Nominal 1 Mbit/s: 100 tq (1+79+20), SP 80 %. Data 5 Mbit/s: 20 tq (1+15+4), SP 80 %.
  hcan.Init.NominalPrescaler = 1; hcan.Init.NominalTimeSeg1 = 79; hcan.Init.NominalTimeSeg2 = 20; hcan.Init.NominalSyncJumpWidth = 20;
  hcan.Init.DataPrescaler = 1;    hcan.Init.DataTimeSeg1 = 15;    hcan.Init.DataTimeSeg2 = 4;    hcan.Init.DataSyncJumpWidth = 4;
  hcan.Init.MessageRAMOffset = 0;
  hcan.Init.StdFiltersNbr = 0; hcan.Init.ExtFiltersNbr = 0;
  hcan.Init.RxFifo0ElmtsNbr = 8; hcan.Init.RxFifo0ElmtSize = FDCAN_DATA_BYTES_64;
  hcan.Init.RxFifo1ElmtsNbr = 0; hcan.Init.RxFifo1ElmtSize = FDCAN_DATA_BYTES_64;
  hcan.Init.RxBuffersNbr = 0;    hcan.Init.RxBufferSize = FDCAN_DATA_BYTES_64;
  hcan.Init.TxEventsNbr = 0; hcan.Init.TxBuffersNbr = 0;
  hcan.Init.TxFifoQueueElmtsNbr = 4; hcan.Init.TxFifoQueueMode = FDCAN_TX_FIFO_OPERATION;
  hcan.Init.TxElmtSize = FDCAN_DATA_BYTES_64;
  if (HAL_FDCAN_Init(&hcan) != HAL_OK) return;
  HAL_FDCAN_ConfigGlobalFilter(&hcan, FDCAN_ACCEPT_IN_RX_FIFO0, FDCAN_ACCEPT_IN_RX_FIFO0,
                               FDCAN_REJECT_REMOTE, FDCAN_REJECT_REMOTE);
  HAL_FDCAN_ConfigTxDelayCompensation(&hcan, 16, 0);   // TDCO = DataPrescaler * (DataTimeSeg1 + 1)
  HAL_FDCAN_EnableTxDelayCompensation(&hcan);
  if (HAL_FDCAN_Start(&hcan) != HAL_OK) return;
  can_my_id = (HAL_GetUIDw0() ^ HAL_GetUIDw1() ^ HAL_GetUIDw2());
  st.can = T_WARN;   // running; becomes OK once the bus echo or a peer proves the transceiver path
}

void can_poll(uint32_t now) {
  if (st.can == T_FAIL) return;
  // receive: any frame from another Yuna counts as a peer
  FDCAN_RxHeaderTypeDef rh; uint8_t rd[64];
  while (HAL_FDCAN_GetRxFifoFillLevel(&hcan, FDCAN_RX_FIFO0) > 0) {
    if (HAL_FDCAN_GetRxMessage(&hcan, FDCAN_RX_FIFO0, &rh, rd) != HAL_OK) break;
    st.can_rx++;
    if (rh.Identifier == 0x7A0 && rh.DataLength == FDCAN_DLC_BYTES_8) {
      st.can_peer = rd[4] | rd[5] << 8 | rd[6] << 16 | (uint32_t)rd[7] << 24;
      st.can = T_OK;
    }
  }
  // heartbeat every 500 ms: "YUNA" + 32-bit node id, FD + bit-rate switch
  if (now - can_last_tx >= 500) {
    can_last_tx = now;
    FDCAN_ProtocolStatusTypeDef ps;
    HAL_FDCAN_GetProtocolStatus(&hcan, &ps);
    if (ps.LastErrorCode != FDCAN_PROTOCOL_ERROR_NO_CHANGE) st.can_lec = (uint8_t)ps.LastErrorCode;
    st.can_busoff = ps.BusOff;
    if (ps.BusOff) { HAL_FDCAN_Stop(&hcan); HAL_FDCAN_Start(&hcan); }   // recover and keep trying
    // A lone node gets "ACK error" (3): its frame went out through the TCAN1042 and came back on RX,
    // nobody acknowledged. That proves TX -> transceiver -> bus -> RX. Bit errors (4/5) mean it didn't.
    if (st.can != T_OK) st.can = (st.can_lec == FDCAN_PROTOCOL_ERROR_ACK || st.can_lec == FDCAN_PROTOCOL_ERROR_NONE) ? T_WARN
                               : (st.can_lec == FDCAN_PROTOCOL_ERROR_BIT0 || st.can_lec == FDCAN_PROTOCOL_ERROR_BIT1) ? T_FAIL : T_WARN;
    FDCAN_TxHeaderTypeDef th = {0};
    th.Identifier = 0x7A0; th.IdType = FDCAN_STANDARD_ID; th.TxFrameType = FDCAN_DATA_FRAME;
    th.DataLength = FDCAN_DLC_BYTES_8; th.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
    th.BitRateSwitch = FDCAN_BRS_ON; th.FDFormat = FDCAN_FD_CAN;
    th.TxEventFifoControl = FDCAN_NO_TX_EVENTS; th.MessageMarker = 0;
    uint8_t d[8] = {'Y', 'U', 'N', 'A', (uint8_t)can_my_id, (uint8_t)(can_my_id >> 8), (uint8_t)(can_my_id >> 16), (uint8_t)(can_my_id >> 24)};
    if (HAL_FDCAN_GetTxFifoFreeLevel(&hcan) > 0 && HAL_FDCAN_AddMessageToTxFifoQ(&hcan, &th, d) == HAL_OK) st.can_tx++;
  }
}

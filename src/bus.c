// Yuna: the band bus driver: FDCAN2 (PB12 RX / PB13 TX, AF9) -> TCAN1042 -> the two side ports J14/J15.
// The protocol (who is here, inventories, the talking floor) is ybus.c; this file only moves frames.
//
// Timing: 100 MHz kernel clock. Nominal 1 Mbit/s (100 tq: 1+79+20, sample point 80 %), data phase 2 Mbit/s with
// bit-rate switching (50 tq: 1+39+10, 80 %). 2 Mbit/s (not the 5 the bring-up used) leaves margin for a chain of
// several modules on loose ribbon cables; a HELLO is ~25 bytes, so the bus stays under 1 % busy.
//
// Automatic retransmission is ON (a frame lost to a collision or noise is resent by the hardware). A frame nobody
// acknowledges — Yuna alone on the bus, or a cable without a partner — would be resent forever, so any frame still
// pending after BUS_TX_STALE_MS is aborted. Bus-off (a broken cable shorting CANH/CANL) restarts the controller.
#include "board.h"
#include "tests.h"
#include "ybus.h"
#include "bus.h"
#include <string.h>

#define BUS_TX_STALE_MS 100u
#define TXQ_N 4

static FDCAN_HandleTypeDef hcan;
static ybus_t s_bus;
static bool s_up = false;
static uint32_t s_add_t[TXQ_N];
static uint32_t s_stat_t = 0;
static bus_stats_t s_st;

ybus_t* bus_get(void) { return s_up ? &s_bus : NULL; }
const bus_stats_t* bus_stats(void) { return &s_st; }

static const uint8_t kLenToDlc[65] = {
  0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 9, 10, 10, 10, 10, 11, 11, 11, 11, 12, 12, 12, 12,
  13, 13, 13, 13, 13, 13, 13, 13, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14,
  15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15 };
static const uint8_t kDlcToLen[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64};

// Bit timing (FDCAN2 kernel = PLL1Q = 100 MHz). Checked at compile time against the H743's register field limits.
#define NOM_BRP 1u
#define NOM_TSEG1 79u
#define NOM_TSEG2 20u
#define NOM_SJW 20u
#define DATA_BRP 2u
#define DATA_TSEG1 19u
#define DATA_TSEG2 5u
#define DATA_SJW 5u
#define DATA_TDCO (DATA_BRP * (1u + DATA_TSEG1))   // the data-phase sample point, in kernel clocks (40 = 80 % of 50)
_Static_assert(NOM_BRP >= 1 && NOM_BRP <= 512 && NOM_TSEG1 >= 1 && NOM_TSEG1 <= 256 && NOM_TSEG2 >= 1 && NOM_TSEG2 <= 128 &&
               NOM_SJW >= 1 && NOM_SJW <= 128 && NOM_SJW <= NOM_TSEG2, "FDCAN nominal timing out of range");
_Static_assert(DATA_BRP >= 1 && DATA_BRP <= 32 && DATA_TSEG1 >= 1 && DATA_TSEG1 <= 32 && DATA_TSEG2 >= 1 && DATA_TSEG2 <= 16 &&
               DATA_SJW >= 1 && DATA_SJW <= 16 && DATA_SJW <= DATA_TSEG2, "FDCAN data timing out of range");
_Static_assert(DATA_TDCO <= 127, "FDCAN TDC offset out of range");
_Static_assert(100000000u / (NOM_BRP * (1u + NOM_TSEG1 + NOM_TSEG2)) == 1000000u, "nominal rate must be 1 Mbit/s");
_Static_assert(100000000u / (DATA_BRP * (1u + DATA_TSEG1 + DATA_TSEG2)) == 2000000u, "data rate must be 2 Mbit/s");

static bool fdcan_start(void) {
  hcan.Instance = FDCAN2;
  hcan.Init.FrameFormat = FDCAN_FRAME_FD_BRS;
  hcan.Init.Mode = FDCAN_MODE_NORMAL;
  hcan.Init.AutoRetransmission = ENABLE;
  hcan.Init.TransmitPause = ENABLE;           // fairness: after each frame, others get a chance to win arbitration
  hcan.Init.ProtocolException = ENABLE;
  // 100 MHz kernel. Nominal 1 Mbit/s: 100 tq (1+79+20), sample point 80 %.
  // Data 2 Mbit/s: prescaler 2 -> 25 tq of 20 ns (1+19+5), sample point 80 %. The H7 limits the data phase to
  // TSEG1 <= 32, TSEG2 <= 16, SJW <= 16 and HAL does not check (asserts are off): an out-of-range value is silently
  // truncated into the register. 0.9.0-0.9.6 had TSEG1 = 39 here, which made every frame fail its own bit check.
  hcan.Init.NominalPrescaler = NOM_BRP;  hcan.Init.NominalTimeSeg1 = NOM_TSEG1;  hcan.Init.NominalTimeSeg2 = NOM_TSEG2;  hcan.Init.NominalSyncJumpWidth = NOM_SJW;
  hcan.Init.DataPrescaler = DATA_BRP;    hcan.Init.DataTimeSeg1 = DATA_TSEG1;    hcan.Init.DataTimeSeg2 = DATA_TSEG2;    hcan.Init.DataSyncJumpWidth = DATA_SJW;
  hcan.Init.MessageRAMOffset = 0;
  hcan.Init.StdFiltersNbr = 0; hcan.Init.ExtFiltersNbr = 0;
  hcan.Init.RxFifo0ElmtsNbr = 16; hcan.Init.RxFifo0ElmtSize = FDCAN_DATA_BYTES_64;
  hcan.Init.RxFifo1ElmtsNbr = 0;  hcan.Init.RxFifo1ElmtSize = FDCAN_DATA_BYTES_64;
  hcan.Init.RxBuffersNbr = 0;     hcan.Init.RxBufferSize = FDCAN_DATA_BYTES_64;
  hcan.Init.TxEventsNbr = 0; hcan.Init.TxBuffersNbr = 0;
  hcan.Init.TxFifoQueueElmtsNbr = TXQ_N; hcan.Init.TxFifoQueueMode = FDCAN_TX_FIFO_OPERATION;
  hcan.Init.TxElmtSize = FDCAN_DATA_BYTES_64;
  if (HAL_FDCAN_Init(&hcan) != HAL_OK) return false;
  // Standard-id frames (the bring-up heartbeat of older firmware) are dropped in hardware; extended ids go to FIFO 0.
  HAL_FDCAN_ConfigGlobalFilter(&hcan, FDCAN_REJECT, FDCAN_ACCEPT_IN_RX_FIFO0, FDCAN_REJECT_REMOTE, FDCAN_REJECT_REMOTE);
  HAL_FDCAN_ConfigTxDelayCompensation(&hcan, DATA_TDCO, 0);   // secondary sample point = loop delay + TDCO (in kernel clocks)
  HAL_FDCAN_EnableTxDelayCompensation(&hcan);
  return HAL_FDCAN_Start(&hcan) == HAL_OK;
}

void bus_init(uint32_t fw_version) {
  memset(&s_st, 0, sizeof s_st);
  st.can = T_FAIL; st.can_lec = 0;
  __HAL_RCC_FDCAN_CLK_ENABLE();
  GPIO_InitTypeDef g = {0};
  g.Mode = GPIO_MODE_AF_PP; g.Pull = GPIO_NOPULL; g.Speed = GPIO_SPEED_FREQ_HIGH; g.Alternate = GPIO_AF9_FDCAN2;
  g.Pin = GPIO_PIN_12 | GPIO_PIN_13; HAL_GPIO_Init(GPIOB, &g);
  if (!fdcan_start()) return;
  uint8_t uid[12]; memcpy(uid, (const void*)UID_BASE, 12);
  ybus_init(&s_bus, "YUNA", 4, fw_version, uid);
  s_up = true;
  st.can = T_WARN;                              // running; OK once a peer is heard
}

static bool send(const ybus_frame_t* f, uint32_t now) {
  if (HAL_FDCAN_GetTxFifoFreeLevel(&hcan) == 0) return false;
  FDCAN_TxHeaderTypeDef th;
  memset(&th, 0, sizeof th);
  th.Identifier = f->id & 0x1FFFFFFFu; th.IdType = FDCAN_EXTENDED_ID; th.TxFrameType = FDCAN_DATA_FRAME;
  th.DataLength = kLenToDlc[f->len > 64 ? 64 : f->len];
  th.ErrorStateIndicator = FDCAN_ESI_ACTIVE; th.BitRateSwitch = FDCAN_BRS_ON; th.FDFormat = FDCAN_FD_CAN;
  th.TxEventFifoControl = FDCAN_NO_TX_EVENTS; th.MessageMarker = 0;
  uint8_t d[64];
  const uint8_t n = kDlcToLen[th.DataLength];
  memcpy(d, f->data, f->len); if (n > f->len) memset(d + f->len, 0, n - f->len);   // pad to the DLC length
  if (HAL_FDCAN_AddMessageToTxFifoQ(&hcan, &th, d) != HAL_OK) return false;
  const uint32_t req = HAL_FDCAN_GetLatestTxFifoQRequestBuffer(&hcan);
  for (int i = 0; i < TXQ_N; i++) if (req & (1u << i)) s_add_t[i] = now;
  s_st.tx++; st.can_tx++;
  return true;
}

void bus_poll(uint32_t now) {
  if (!s_up) return;
  FDCAN_RxHeaderTypeDef rh; ybus_frame_t f;
  for (int guard = 0; guard < 16 && HAL_FDCAN_GetRxFifoFillLevel(&hcan, FDCAN_RX_FIFO0) > 0; guard++) {
    if (HAL_FDCAN_GetRxMessage(&hcan, FDCAN_RX_FIFO0, &rh, f.data) != HAL_OK) break;
    s_st.rx++; st.can_rx++;
    if (rh.IdType != FDCAN_EXTENDED_ID || rh.RxFrameType != FDCAN_DATA_FRAME || rh.DataLength > 15) { s_st.rx_ignored++; continue; }
    f.id = rh.Identifier; f.len = kDlcToLen[rh.DataLength];
    ybus_rx(&s_bus, &f, now);
  }
  ybus_tick(&s_bus, now);
  // abort frames nobody acknowledged (alone on the bus) so they never block newer ones
  for (int i = 0; i < TXQ_N; i++)
    if (HAL_FDCAN_IsTxBufferMessagePending(&hcan, 1u << i) && now - s_add_t[i] > BUS_TX_STALE_MS) {
      HAL_FDCAN_AbortTxRequest(&hcan, 1u << i); s_st.tx_aborted++;
    }
  for (int k = 0; k < 4; k++) {                // a few frames per pass; the rest wait in ybus' queue
    if (HAL_FDCAN_GetTxFifoFreeLevel(&hcan) == 0) break;
    if (!ybus_tx_pop(&s_bus, &f)) break;
    if (!send(&f, now)) { s_st.tx_dropped++; break; }
  }
  if (now - s_stat_t >= 250) {
    s_stat_t = now;
    FDCAN_ProtocolStatusTypeDef ps; FDCAN_ErrorCountersTypeDef ec;
    HAL_FDCAN_GetProtocolStatus(&hcan, &ps); HAL_FDCAN_GetErrorCounters(&hcan, &ec);
    if (ps.LastErrorCode != FDCAN_PROTOCOL_ERROR_NO_CHANGE && ps.LastErrorCode != FDCAN_PROTOCOL_ERROR_NONE) st.can_lec = (uint8_t)ps.LastErrorCode;
    if (ps.LastErrorCode != FDCAN_PROTOCOL_ERROR_NO_CHANGE && ps.LastErrorCode != FDCAN_PROTOCOL_ERROR_NONE) s_st.lec = (uint8_t)ps.LastErrorCode;
    if (ps.DataLastErrorCode != FDCAN_PROTOCOL_ERROR_NO_CHANGE && ps.DataLastErrorCode != FDCAN_PROTOCOL_ERROR_NONE) s_st.dlec = (uint8_t)ps.DataLastErrorCode;
    s_st.tec = (uint8_t)ec.TxErrorCnt; s_st.rec = (uint8_t)ec.RxErrorCnt;
    s_st.error_passive = ps.ErrorPassive != 0;
    st.can_busoff = ps.BusOff;
    if (ps.BusOff) {                           // restart; the protocol carries on where it was
      s_st.busoff++;
      HAL_FDCAN_Stop(&hcan); HAL_FDCAN_Start(&hcan);
    }
    st.can = ybus_peer_count(&s_bus) > 0 ? T_OK : (ps.BusOff ? T_FAIL : T_WARN);
    s_st.peers = (uint8_t)ybus_peer_count(&s_bus);
  }
}

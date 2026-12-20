#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef enum { T_NOTRUN = 0, T_OK, T_FAIL, T_WARN } tres_t;

typedef struct {
  // microSD
  tres_t sd; uint32_t sd_err; float sd_gb; float sd_mbs; bool sd_mbr; bool sd_cd_low;
  // accelerometer
  tres_t acc; uint8_t acc_who; int16_t ax, ay, az; bool acc_int;
  // DAC / tone
  tres_t dac; bool tone_on; float tone_hz; uint32_t audio_blocks;
  // CAN
  tres_t can; uint8_t can_lec; uint32_t can_tx, can_rx; uint32_t can_peer; bool can_busoff;
  // analog + digital inputs
  uint16_t adc[5];
  uint8_t jacks;         // bit n = JACK_DET_(n+1) level (1 = plugged)
  bool shh, chatperf;
  bool led;              // SHH LED drive state (PD6)    // true = pressed / toggled to GND
  bool gate, clk;
  uint32_t gate_edges, clk_edges;
  bool sd_cd;            // raw PD3 level
} status_t;

extern status_t st;

void inputs_init(void);
void inputs_poll(void);
void sd_test(void);
void acc_init_test(void);
void acc_poll(void);
void audio_init(void);
void audio_set(bool on, float hz);
void adc_init(void);
void adc_poll(void);
uint32_t adc_vref_mv(uint16_t* raw_out, uint16_t* cal_out);   // real VREF+ via VREFINT
void can_init_test(void);
void can_poll(uint32_t now_ms);

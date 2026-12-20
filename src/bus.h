// Yuna: band bus driver (bus.c). The protocol itself is ybus.h.
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "ybus.h"

typedef struct { uint32_t tx, rx, rx_ignored, tx_aborted, tx_dropped, busoff; uint8_t tec, rec, peers, lec, dlec; bool error_passive; } bus_stats_t;   // lec/dlec: last error, arbitration/data phase (0 none)

void bus_init(uint32_t fw_version);     // FDCAN2 up, joins the bus as "YUNA"
void bus_poll(uint32_t now);            // main loop: receive, protocol timers, send
ybus_t* bus_get(void);                  // NULL if the controller did not start
const bus_stats_t* bus_stats(void);

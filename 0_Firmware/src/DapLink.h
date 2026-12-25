#ifndef __DAP_LINK_H__
#define __DAP_LINK_H__

#include "DAP_config.h"
#include "DAP.h"

int getUSBDeviceState();

void initDapLink(bool blocked = true);

// The HID report callbacks that were here went with the transport on 2026-12-25. CMSIS-DAP v2 has
// no reports: a packet arrives on a bulk endpoint and TinyUSB calls tud_vendor_rx_cb, which is a
// callback of the stack's own and is not declared by this header.

#endif

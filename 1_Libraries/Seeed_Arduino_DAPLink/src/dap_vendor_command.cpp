/* CMSIS-DAP Interface Firmware
 * Copyright (c) 2009-2013 ARM Limited
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
//#include <RTL.h>
#include <stdint.h>
#include <string.h>

//#include "rl_usb.h"
// #include "version.h"
#include "DAP_config.h"
#include "uart.h"
#include "DAP.h"

// One current reading from the probe's own meter, with the time it was taken.
//
// **Declared here and defined in the firmware**, because the chip, the pins and the units are the
// board's business and this file is the transport's. Weak and answering nothing, so that a build
// without that firmware still links and the command answers as an unknown command rather than
// failing to build.
//
// `DAP.cpp` cannot be the place for this: `DAP_config.h` defines `__weak` to nothing, so both
// `DAP_ProcessVendorCommand` and `DAP_ProcessVendorCommandEx` are strong definitions and neither
// can be replaced from outside this library. That is why the command is added here instead of
// overridden from the sketch.
extern "C" __attribute__((weak)) uint32_t currentReading(const uint8_t *request,
                                                         uint8_t *response) {
    (void)request;
    (void)response;
    return 0;
}

// Process DAP Vendor command and prepare response
// Default function (can be overridden)
//   request:  pointer to request data
//   response: pointer to response data
//   return:   number of bytes in response
// this function is declared as __weak in DAP.c
uint32_t DAP_ProcessVendorCommand(const uint8_t *request, uint8_t *response) {

   // get unique ID command
   if (*request == 0) {
#define FOO "900900000fbc497b0000000000000000"
       *response++ = ID_DAP_Vendor0;
       *response++ = strlen(FOO);
       strcpy((char *)response, FOO);
       return (strlen(FOO) + 2);
   }

   // One reading from the current meter on the board, for a host that wants to put it on a time
   // axis beside what it reads from the target. Added for the XIAO Debug Mate on 2026-12-26; see
   // `CurrentCommand.cpp` in the firmware for the answer's shape and for why this is a vendor
   // command rather than a line over the USB serial.
   if (*request == ID_DAP_Vendor1) {
       const uint32_t answered = currentReading(request, response);
       if (answered > 0) {
           // Two bytes of request: the command and how long it may wait. Said in the high half,
           // which is what DAP_ProcessCommand's callers use to find the next command in a packet.
           return ((2U << 16) | answered);
       }
       *response = ID_DAP_Invalid;
       return (1);
   }

   // else return invalid command
   else {
       *response = ID_DAP_Invalid;
   }
   return (1);
}




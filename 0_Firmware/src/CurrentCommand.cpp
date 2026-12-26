// A CMSIS-DAP vendor command that answers with one current reading and the time it was taken.
//
// **Why a vendor command and not the USB serial.** The firmware already prints voltage, current and
// power over the CDC interface behind `POWER_DEBUG`, and that path cannot serve a host that wants
// to put the reading on a time axis beside what it reads from the target. Three reasons, in the
// order they matter:
//
//   1. The print carries no time. A host's receive time is not the conversion's time, and the gap
//      between them is the display task's scheduling and the CDC's buffering, neither of which is
//      constant and neither of which the host can see.
//   2. The CDC interface is the UART bridge. `FunctionUartState` reads bytes from it and forwards
//      them to the target's UART, so a command sent that way would take bytes the bridge is for.
//   3. CMSIS-DAP reserves 0x80 to 0x9F for exactly this, and the host is already talking to the
//      probe over it. One connection, one clock to relate things to.
//
// **What it answers with is the chip's own reading and the range it was in, not the firmware's
// corrected figure.** `Tool.cpp` applies a fitted polynomial per range whose coefficients are
// decimal literals with no reference and no stated residual, so a host given only the corrected
// number is given a figure carrying a systematic nobody has quantified. Given the shunt voltage and
// the two MOSFET states, a host can reproduce that correction, replace it, or characterise it.
//
// The I2C bus is shared with the display task, which reads the same chip while the power screen is
// up. The ESP32 Arduino core locks each I2C port inside the HAL, so two tasks' transactions are
// serialised rather than interleaved; nothing here adds a lock of its own because a second lock
// over the first would only hide which one is doing the work.

#include <Arduino.h>
#include <Adafruit_INA228.h>
#include <esp_timer.h>

#include "DAP_config.h"
#include "DAP.h"
#include "Global.h"

// Vendor command 1: one current reading, with the probe's own time for it. The dispatch is in the
// library's `dap_vendor_command.cpp`, which calls `currentReading` below: `DAP_config.h` defines
// `__weak` to nothing, so neither of DAP.cpp's two vendor hooks can be replaced from outside the
// library and the case had to be added there.
#define ID_DAP_VendorCurrentNow ID_DAP_Vendor1

// How long to wait for the chip to finish a conversion before answering with what it last had.
//
// One averaged reading is 16 conversions of 280 us for current and 150 us for voltage, so about
// 6.9 ms, and a request arriving just after a conversion started waits most of that. Ten is that
// with room; a request is answered either way, and whether the reading was fresh is in the status
// byte rather than in a timeout the host cannot see.
static const uint32_t WAIT_FOR_A_CONVERSION_MS = 10;

// The chip, handed over at startup. Null until then, which the status byte says rather than the
// command faulting.
static Adafruit_INA228 *the_chip = nullptr;

void currentCommandUses(Adafruit_INA228 *chip) { the_chip = chip; }

// What the status byte says.
enum : uint8_t {
    // The reading is from a conversion that finished after the request arrived.
    READING_IS_FRESH = 0,
    // The chip did not report a new conversion in time; the reading is whatever its registers last
    // held. Said rather than hidden, because a host averaging over these would otherwise count one
    // conversion twice without knowing.
    READING_IS_THE_LAST_ONE = 1,
    // No chip. Nothing was read and the fields that follow are zero.
    THERE_IS_NO_CHIP = 2,
};

// Little-endian, because every host this speaks to is, and because saying so once here is cheaper
// than a conversion on both sides.
static uint8_t *put32(uint8_t *into, int32_t value) {
    const uint32_t bits = (uint32_t)value;
    *into++ = (uint8_t)(bits & 0xFF);
    *into++ = (uint8_t)((bits >> 8) & 0xFF);
    *into++ = (uint8_t)((bits >> 16) & 0xFF);
    *into++ = (uint8_t)((bits >> 24) & 0xFF);
    return into;
}

static uint8_t *put64(uint8_t *into, int64_t value) {
    const uint64_t bits = (uint64_t)value;
    for (int which = 0; which < 8; which++) {
        *into++ = (uint8_t)((bits >> (8 * which)) & 0xFF);
    }
    return into;
}

// One reading: 0x81, a status byte, the time, three values and the range.
//
//   [0]      0x81
//   [1]      status, as above
//   [2..9]   the time of the reading, microseconds since the probe booted, signed 64-bit
//   [10..13] bus voltage, microvolts, signed 32-bit
//   [14..17] shunt voltage, nanovolts, signed 32-bit
//   [18..21] current as the chip reports it, microamperes, signed 32-bit, no correction applied
//   [22]     MOS1, [23] MOS2: which of the three ranges the hardware is in
//
// Twenty-four bytes, which fits one packet of any CMSIS-DAP transport.
//
// **The time is read after the conversion is known to be done and before the registers are read.**
// It is therefore the time of the first register read and not of the conversion itself; the two are
// one I2C transaction apart, which at 400 kHz is tens of microseconds. That is the resolution this
// answer actually has, and a host should not read more into the microsecond field than that.
extern "C" uint32_t currentReading(uint8_t *response) {
    uint8_t *at = response;
    *at++ = ID_DAP_VendorCurrentNow;

    if (the_chip == nullptr) {
        *at++ = THERE_IS_NO_CHIP;
        at = put64(at, 0);
        at = put32(at, 0);
        at = put32(at, 0);
        at = put32(at, 0);
        *at++ = 0;
        *at++ = 0;
        return (uint32_t)(at - response);
    }

    // Waited for rather than assumed: `conversionReady` clears when read, so a host polling faster
    // than the chip converts gets the same reading twice and is told which of the two it has.
    const uint32_t until = millis() + WAIT_FOR_A_CONVERSION_MS;
    bool fresh = false;
    while (millis() < until) {
        if (the_chip->conversionReady()) {
            fresh = true;
            break;
        }
    }
    *at++ = fresh ? READING_IS_FRESH : READING_IS_THE_LAST_ONE;

    const int64_t when = esp_timer_get_time();
    const float bus_mV = the_chip->readBusVoltage();
    const float shunt_mV = the_chip->readShuntVoltage();
    const float current_mA = the_chip->readCurrent();

    at = put64(at, when);
    at = put32(at, (int32_t)lrintf(bus_mV * 1000.0f));
    at = put32(at, (int32_t)lrintf(shunt_mV * 1000000.0f));
    at = put32(at, (int32_t)lrintf(current_mA * 1000.0f));
    *at++ = (uint8_t)digitalRead(MOS1_PIN);
    *at++ = (uint8_t)digitalRead(MOS2_PIN);

    return (uint32_t)(at - response);
}

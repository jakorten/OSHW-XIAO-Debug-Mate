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

// The longest a request may ask this to wait for a fresh conversion.
//
// One averaged reading is 16 conversions of 280 us for current and 150 us for voltage, so about
// 6.9 ms. A request may ask for less, including none, and a cap is here so that a host asking for
// a second does not hold the DAP thread for a second: debugging goes through the same thread.
static const uint8_t THE_LONGEST_WAIT_MS = 50;

// The chip, handed over at startup. Null until then, which the status byte says rather than the
// command faulting.
static Adafruit_INA228 *the_chip = nullptr;

// Which shunt full-scale range the chip was configured for, read once.
//
// It decides the shunt voltage's own scale, 312.5 nV a count against 78.125 nV, and a host reading
// nanovolts has no way to ask. Read at startup and not per reading, because it is set once in
// `initINA228` and reading it again would be an I2C transaction per sample for an answer that
// cannot have changed.
static uint8_t the_adc_range = 0;

void currentCommandUses(Adafruit_INA228 *chip) {
    the_chip = chip;
    the_adc_range = (chip != nullptr && chip->getADCRange()) ? 1 : 0;
}

// What the status byte says.
//
// **The flag this reads is not a reliable mark of a new conversion while something else is reading
// the chip.** The INA228 clears its conversion-ready flag when the register carrying it is read,
// and the display task reads the same chip about thirty times a second whenever the power screen is
// up. So `READING_IS_THE_LAST_ONE` means this command did not see the flag, which is a weaker
// statement than "this is a repeat": the display may have taken it. Measured on 2026-12-26: with a
// 10 ms wait, 2 of 20 readings saw the flag while the gaps on the probe's own clock averaged
// 12.8 ms, which is the round trip plus the wait rather than the chip's 6.9 ms conversion.
//
// A host that needs to know whether two readings are the same conversion should compare the shunt
// counts, which this answer carries, rather than trust this byte.
enum : uint8_t {
    // The reading is from a conversion whose flag this command saw.
    READING_IS_FRESH = 0,
    // The flag was not seen within the time the request allowed. The reading is whatever the
    // registers held.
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

// One reading: 0x81, a status byte, the time, three values, the range and the shunt scale.
//
// **The request is two bytes**, `0x81` and how many milliseconds this may wait for the chip's
// conversion-ready flag, capped at 50. Zero means answer at once with whatever the registers hold,
// which is what a host measuring the path's own rate asks for; a host wanting one conversion per
// answer asks for ten. The second byte is required rather than optional because the dispatch is
// handed a pointer and not a length, so a byte the host did not send would be whatever the endpoint
// buffer held last.
//
//   [0]      0x81
//   [1]      status, as above
//   [2..9]   the time of the reading, microseconds since the probe booted, signed 64-bit
//   [10..13] bus voltage, microvolts, signed 32-bit
//   [14..17] shunt voltage, nanovolts, signed 32-bit
//   [18..21] current as the chip reports it, microamperes, signed 32-bit, no correction applied
//   [22]     MOS1, [23] MOS2: which of the three ranges the hardware is in
//   [24]     the shunt full-scale range: 0 is 312.5 nV a count, 1 is 78.125 nV
//
// Twenty-five bytes, which fits one packet of any CMSIS-DAP transport.
//
// **The time is read before the registers and after any wait.** It is therefore the time of the
// first register read and not of the conversion itself; the two are one I2C transaction apart,
// which at 400 kHz is tens of microseconds. That is the resolution this answer has, and a host
// should not read more into the microsecond field than that.
extern "C" uint32_t currentReading(const uint8_t *request, uint8_t *response) {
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
        *at++ = 0;
        return (uint32_t)(at - response);
    }

    uint8_t wait_ms = request[1];
    if (wait_ms > THE_LONGEST_WAIT_MS) {
        wait_ms = THE_LONGEST_WAIT_MS;
    }

    bool fresh = false;
    if (wait_ms > 0) {
        const uint32_t until = millis() + wait_ms;
        while (millis() < until) {
            if (the_chip->conversionReady()) {
                fresh = true;
                break;
            }
        }
    } else {
        fresh = the_chip->conversionReady();
    }
    *at++ = fresh ? READING_IS_FRESH : READING_IS_THE_LAST_ONE;

    const int64_t when = esp_timer_get_time();
    // Already microvolts: the library's `readBusVoltage` multiplies the register by the 195.3125 uV
    // the datasheet gives per count, whatever its own comment says about volts. Multiplying by a
    // thousand here saturated the field at 2147.4836 V, which is what 2^31 microvolts is, and that
    // is how the mistake showed on the first run.
    const float bus_uV = the_chip->readBusVoltage();
    // Millivolts, so nanovolts is a thousand times it.
    const float shunt_mV = the_chip->readShuntVoltage();
    // Milliamperes, from the chip's CURRENT register and its own calibration, with none of the
    // firmware's fitted correction applied.
    const float current_mA = the_chip->readCurrent();

    at = put64(at, when);
    at = put32(at, (int32_t)lrintf(bus_uV));
    at = put32(at, (int32_t)lrintf(shunt_mV * 1000000.0f));
    at = put32(at, (int32_t)lrintf(current_mA * 1000.0f));
    *at++ = (uint8_t)digitalRead(MOS1_PIN);
    *at++ = (uint8_t)digitalRead(MOS2_PIN);
    *at++ = the_adc_range;

    return (uint32_t)(at - response);
}

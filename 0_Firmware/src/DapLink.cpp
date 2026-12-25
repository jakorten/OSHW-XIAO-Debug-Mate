// The USB side of the debugger: CMSIS-DAP v2 over bulk endpoints.
//
// This was CMSIS-DAP v1 over USB HID until 2026-12-25. Both carry the same packets, and the
// difference is what the host has to do to move one: HID is an interrupt transfer the host polls
// for on a fixed interval, which this firmware set to 2 ms, so every command cost at least that
// however small it was. Bulk has no interval. The DAP layer below is untouched, because it never
// knew which transport it was on: DAP_ExecuteCommand takes a request and fills a response.
//
// What makes it v2 rather than a bulk interface that happens to carry DAP packets is two things a
// host looks for, and both are below:
//
//   * an interface of the vendor class whose string is "CMSIS-DAP v2 Interface". probe-rs and
//     OpenOCD both find a probe by that string and both prefer v2 where they find it.
//   * a Microsoft OS 2.0 descriptor naming the WinUSB driver and the GUID Arm specifies for
//     CMSIS-DAP v2, so that Windows binds a driver without an INF file.
//
// Only v2 is built. DAPLink ships firmware carrying both, and that is worth adding the day a host
// turns up that cannot do v2; it is not free here, because the ESP32-S3 has five IN endpoints
// including endpoint 0, and EP0 with the CDC pair and one bulk IN already uses four.

#include "DapLink.h"
#include "USB.h"

// For the vendor class, the BOS helpers and Adafruit_USBD_Interface. It arrived indirectly while
// this file used Adafruit_USBD_HID; now that it does not, it is asked for by name.
#include <Adafruit_TinyUSB.h>

#include "Global.h"

#include <stdint.h>

#define USBDevice TinyUSBDevice

// Full speed on this part, so 64 bytes. The gain over HID is not the packet size, which is the
// same, but that a bulk transfer waits for nothing.
#define BULK_PACKET_SIZE 64

// **Windows is not solved here, and this says so rather than looking as if it were.** A host on
// Windows binds the WinUSB driver by reading a Microsoft OS 2.0 descriptor, which a device offers
// through its BOS descriptor, and Arm specifies the interface GUID
// {CDB3B5AD-293B-4663-AA36-1AAE46463776} for CMSIS-DAP v2.
//
// This build cannot supply either. The ESP32 Arduino core defines `tud_descriptor_bos_cb` and
// `tud_vendor_control_xfer_cb` itself, in `cores/esp32/esp32-hal-tinyusb.c`, and its Microsoft
// descriptor is a `static const` array carrying WebUSB's GUID with no hook to replace it. A
// definition written here is dropped by the linker, which is how this was found: both were in the
// map file at address zero while the core's was the one placed.
//
// What that costs is Windows and nothing else. probe-rs, OpenOCD and pyOCD all find a probe by the
// interface string below, which every platform reads; the GUID only decides how Windows binds a
// driver, and a Windows user can bind WinUSB by hand. Solving it properly means a hook in the
// Arduino core rather than a change here.

//--------------------------------------------------------------------------------------------
// The interface
//--------------------------------------------------------------------------------------------

// A vendor-class interface that is nothing but CMSIS-DAP v2: two bulk endpoints and the name a
// host looks for. Written here rather than borrowed from Adafruit's WebUSB class for the reason
// given above, and because an interface that does one thing is one thing to read.
class CmsisDapV2 : public Adafruit_USBD_Interface {
public:
    CmsisDapV2() {
        setStringDescriptor("CMSIS-DAP v2 Interface");
    }

    bool begin() {
        if (!USBDevice.addInterface(*this)) {
            return false;
        }
        // USB 2.1, which is what a host reads before it asks for a BOS descriptor at all. It is
        // set even though this build's BOS is the core's, because the version is what a host uses
        // to decide whether to ask, and the day the core grows a hook it should already be asking.
        USBDevice.setVersion(0x0210);
        return true;
    }

    uint16_t getInterfaceDescriptor(uint8_t itfnum_unused, uint8_t *buf, uint16_t bufsize) {
        (void)itfnum_unused;

        if (!buf) {
            return TUD_VENDOR_DESC_LEN;
        }

        uint8_t const itfnum = USBDevice.allocInterface(1);
        uint8_t const ep_in = USBDevice.allocEndpoint(TUSB_DIR_IN);
        uint8_t const ep_out = USBDevice.allocEndpoint(TUSB_DIR_OUT);

        uint8_t desc[] = {
            TUD_VENDOR_DESCRIPTOR(itfnum, _strid, ep_out, ep_in, BULK_PACKET_SIZE)};
        uint16_t const len = sizeof(desc);

        if (bufsize < len) {
            return 0;
        }
        memcpy(buf, desc, len);

        return len;
    }
};

static CmsisDapV2 usb_dap;

static uint8_t dap_response[DAP_PACKET_SIZE];
bool daplinkStatus = true;

int getUSBDeviceState() {
    if (!USBDevice.isInitialized()) {
        return -1;
    }

    if (USBDevice.mounted() && tud_vendor_mounted()) {
        return 1;
    }

    return 0;
}

void initDapLink(bool blocked) {
    delay(200);

    ESPUSB USB;
    USB.begin();

    USBDevice.setProductDescriptor("CMSIS-DAP");
    USBDevice.setID(0x0D28, 0x0204);

    if (!USBDevice.isInitialized()) {
        USBDevice.begin(0);
    }

    if (!usb_dap.begin()) {
        ShowSerial.println("CMSIS-DAP v2 interface could not be added");
    }

    if (USBDevice.mounted()) {
        ShowSerial.println("DAPLink reattach");
        USBDevice.detach();
        delay(10);
        USBDevice.attach();
    }

    if (blocked) {
        // wait until device mounted
        int cnt = 0;
        while (!USBDevice.mounted()) {
            delay(10);
            if (++cnt >= 300) {
                daplinkStatus = false;
                break;
            }
        }
    }

    DAP_Setup();
}

//--------------------------------------------------------------------------------------------
// Moving the packets
//--------------------------------------------------------------------------------------------

// One command in, one answer out. The buffer handed in is the endpoint's own, so the packet is
// used from there and what the stack also put in the receive queue is dropped: keeping both would
// mean the queue filling and the host being made to wait for room that nothing was reading.
//
// **The answer is as long as the answer is.** The HID transport this replaces always sent 64 bytes
// because a HID report has one size; a bulk reply is not padded, and DAP_ExecuteCommand says how
// long it is in the low half of what it returns. Sending 64 every time would have the host reading
// a reply with trailing bytes that mean nothing.
extern "C" void tud_vendor_rx_cb(uint8_t itf, uint8_t const *buffer, uint16_t bufsize) {
    if (bufsize == 0) {
        tud_vendor_n_read_flush(itf);
        return;
    }

    if (buffer[0] == ID_DAP_TransferAbort) {
        DAP_TransferAbort = 1;
        tud_vendor_n_read_flush(itf);
        return;
    }

    uint32_t const result = DAP_ExecuteCommand(buffer, dap_response);
    uint16_t const answered = (uint16_t)(result & 0xFFFFU);

    if (answered > 0) {
        tud_vendor_n_write(itf, dap_response, answered);
        tud_vendor_n_flush(itf);
    }

    tud_vendor_n_read_flush(itf);
}

#include "usb_gamepad.hpp"

#include <cstdio>
#include <cstring>

#ifndef HOST_UNIT_TEST
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <usb/usb_host.h>
#endif

namespace hw {

uint8_t UsbGamepadDecoder::decodeHatSwitch(uint8_t hat) {
    switch (hat & 0x0F) {
        case 0: return kBtnUp;
        case 1: return kBtnUp | kBtnRight;
        case 2: return kBtnRight;
        case 3: return kBtnDown | kBtnRight;
        case 4: return kBtnDown;
        case 5: return kBtnDown | kBtnLeft;
        case 6: return kBtnLeft;
        case 7: return kBtnUp | kBtnLeft;
        default: return 0;
    }
}

uint8_t UsbGamepadDecoder::decodeHidGamepad(const uint8_t* data, size_t len) {
    if (!data || len < 4) {
        return 0;
    }

    uint8_t mask = 0;

    // Case 0: Compact 4..7-byte USB NES/SNES HID gamepad (e.g. Buffalo BSGP815 / iBuffalo / Retro USB pads)
    // Layout: [0]=X (00=L, 80=center, FF=R), [1]=Y (00=U, 80=center, FF=D), [2]=unused/Z, [3]=buttons
    // Observed on hardware: bit0=A, bit1=B, bit2=X(alias B), bit3=Y(alias A), bit6=SELECT, bit7=START
    if (len >= 4 && len < 8) {
        uint8_t lx = data[0];
        uint8_t ly = data[1];
        if (lx < 0x40) mask |= kBtnLeft;
        else if (lx > 0xC0) mask |= kBtnRight;
        if (ly < 0x40) mask |= kBtnUp;
        else if (ly > 0xC0) mask |= kBtnDown;

        uint8_t btn = data[3];
        if (btn & 0x01) mask |= kBtnA;
        if (btn & 0x02) mask |= kBtnB;
        if (btn & 0x04) mask |= kBtnB;      // X -> alias B
        if (btn & 0x08) mask |= kBtnA;      // Y -> alias A
        if (btn & 0x40) mask |= kBtnSelect;
        if (btn & 0x80) mask |= kBtnStart;
        return mask;
    }

    // Case 1: Standard 8-byte generic USB NES/SNES/DirectInput gamepad (e.g., DragonRise, 8BitDo D-Input)
    // Common layouts:
    //   [0]=X (00/7F/FF), [1]=Y (00/7F/FF), ... [5]=hat+btns, [6]=btns
    //   or [0]=0x01 (report id), [1]=X, [2]=Y, [3]=Z, [4]=Rz, [5]=hat+btns, [6]=btns
    if (len == 8) {
        // Detect whether byte 0 is a fixed Report ID (0x01) followed by X/Y around 0x7F/0x80
        bool has_report_id = (data[0] == 0x01 &&
                              (data[1] == 0x7F || data[1] == 0x80 || data[1] == 0x00 || data[1] == 0xFF) &&
                              (data[2] == 0x7F || data[2] == 0x80 || data[2] == 0x00 || data[2] == 0xFF) &&
                              !(data[0] == 0x7F || data[0] == 0x80));
        int off = has_report_id ? 1 : 0;
        uint8_t lx = data[off + 0];
        uint8_t ly = data[off + 1];

        // Some 8-byte DragonRise pads put X/Y at bytes 3 & 4 (with 0,1,2 idle at 0x7F/0x80)
        if (!has_report_id && (lx == 0x7F || lx == 0x80) && (ly == 0x7F || ly == 0x80)) {
            if (data[3] < 0x40 || data[3] > 0xC0 || data[4] < 0x40 || data[4] > 0xC0) {
                lx = data[3];
                ly = data[4];
            }
        }

        if (lx < 0x40) mask |= kBtnLeft;
        else if (lx > 0xC0) mask |= kBtnRight;

        if (ly < 0x40) mask |= kBtnUp;
        else if (ly > 0xC0) mask |= kBtnDown;

        uint8_t b5 = data[5];
        uint8_t b6 = data[6];
        // Lower nibble of byte 5 is often HAT switch (0..7, 8 or 0x0F = neutral)
        if ((b5 & 0x0F) <= 7) {
            mask |= decodeHatSwitch(b5 & 0x0F);
        }
        // Upper nibble of byte 5: buttons 1..4 (bit4=Y/Tri, bit5=B/Cir, bit6=A/Cross, bit7=X/Sqr)
        if (b5 & 0x20) mask |= kBtnA;      // Button 2 (East / A on Nintendo, Circle)
        if (b5 & 0x40) mask |= kBtnB;      // Button 3 (South / B on Nintendo, Cross)
        if (b5 & 0x10) mask |= kBtnB;      // Button 1 (North / X) -> alias B
        if (b5 & 0x80) mask |= kBtnA;      // Button 4 (West / Y) -> alias A

        // Byte 6: L/R/Select/Start (bit4=Select, bit5=Start)
        if (b6 & 0x10) mask |= kBtnSelect;
        if (b6 & 0x20) mask |= kBtnStart;
        return mask;
    }

    // Case 2: DualShock 4 / DualSense / Switch Pro / larger HID gamepads (len >= 10)
    // Usually data[0] = Report ID (0x01), data[1]=LX, data[2]=LY, data[5]=hat(lo4)+btns(hi4), data[6]=btns
    int off = (data[0] == 0x01 || data[0] == 0x30) ? 1 : 0;
    if (static_cast<size_t>(off + 6) < len) {
        uint8_t lx = data[off + 0];
        uint8_t ly = data[off + 1];
        if (lx < 0x40) mask |= kBtnLeft;
        else if (lx > 0xC0) mask |= kBtnRight;
        if (ly < 0x40) mask |= kBtnUp;
        else if (ly > 0xC0) mask |= kBtnDown;

        uint8_t b5 = data[off + 4];
        uint8_t b6 = data[off + 5];
        if ((b5 & 0x0F) <= 7) {
            mask |= decodeHatSwitch(b5 & 0x0F);
        }
        if (b5 & 0x20) mask |= kBtnB;      // Cross / South
        if (b5 & 0x40) mask |= kBtnA;      // Circle / East
        if (b5 & 0x10) mask |= kBtnB;      // Square / West
        if (b5 & 0x80) mask |= kBtnA;      // Triangle / North
        if (b6 & 0x10) mask |= kBtnSelect; // Share / Minus
        if (b6 & 0x20) mask |= kBtnStart;  // Options / Plus
    }
    return mask;
}

uint8_t UsbGamepadDecoder::decodeHidKeyboard(const uint8_t* data, size_t len) {
    if (!data || len < 8) {
        return 0;
    }
    uint8_t mask = 0;
    // Modifier byte: Right Shift -> SELECT
    if (data[0] & 0x20) {
        mask |= kBtnSelect;
    }
    for (int i = 2; i < 8; ++i) {
        switch (data[i]) {
            case 0x52: mask |= kBtnUp; break;     // Up Arrow
            case 0x51: mask |= kBtnDown; break;   // Down Arrow
            case 0x50: mask |= kBtnLeft; break;   // Left Arrow
            case 0x4F: mask |= kBtnRight; break;  // Right Arrow
            case 0x1B: mask |= kBtnA; break;      // 'X'
            case 0x1D: mask |= kBtnB; break;      // 'Z'
            case 0x28: mask |= kBtnStart; break;  // Enter
            case 0x2B: mask |= kBtnSelect; break; // Tab
            default: break;
        }
    }
    return mask;
}

uint8_t UsbGamepadDecoder::decodeXInput(const uint8_t* data, size_t len) {
    // Standard Xbox 360 / XInput 20-byte report: [0]=0x00, [1]=0x14, [2]=dpad/start/back, [3]=A/B/X/Y, [6..9]=LStick
    if (!data || len < 14 || data[0] != 0x00 || data[1] != 0x14) {
        return 0;
    }
    uint8_t mask = 0;
    uint8_t b2 = data[2];
    uint8_t b3 = data[3];

    if (b2 & 0x01) mask |= kBtnUp;
    if (b2 & 0x02) mask |= kBtnDown;
    if (b2 & 0x04) mask |= kBtnLeft;
    if (b2 & 0x08) mask |= kBtnRight;
    if (b2 & 0x10) mask |= kBtnStart;
    if (b2 & 0x20) mask |= kBtnSelect;

    if (b3 & 0x10) mask |= kBtnB; // Xbox A (South) -> NES B
    if (b3 & 0x20) mask |= kBtnA; // Xbox B (East)  -> NES A
    if (b3 & 0x40) mask |= kBtnB; // Xbox X -> NES B
    if (b3 & 0x80) mask |= kBtnA; // Xbox Y -> NES A

    int16_t lx = static_cast<int16_t>(data[6] | (data[7] << 8));
    int16_t ly = static_cast<int16_t>(data[8] | (data[9] << 8));
    if (lx < -12000) mask |= kBtnLeft;
    else if (lx > 12000) mask |= kBtnRight;
    if (ly > 12000) mask |= kBtnUp;
    else if (ly < -12000) mask |= kBtnDown;

    return mask;
}

#ifndef HOST_UNIT_TEST

namespace {
const char* TAG = "usb_gamepad";

struct UsbHostCtx {
    std::atomic<bool>* connected = nullptr;
    std::atomic<uint8_t>* raw_mask = nullptr;
    usb_host_client_handle_t client_hdl = nullptr;
    usb_device_handle_t dev_hdl = nullptr;
    uint8_t dev_addr = 0;
    uint8_t iface_num = 0;
    uint8_t ep_in = 0;
    uint16_t ep_mps = 8;
    UsbPadProtocol proto = UsbPadProtocol::kUnknown;
    usb_transfer_t* xfer = nullptr;
    bool dev_open = false;
    volatile bool need_open = false;
    volatile bool need_close = false;
};

UsbHostCtx s_ctx;

void usbHostLibTask(void* arg) {
    (void)arg;
    while (true) {
        uint32_t event_flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

void onInterruptInComplete(usb_transfer_t* transfer) {
    if (!transfer || !s_ctx.dev_open) {
        return;
    }

    if (transfer->status == USB_TRANSFER_STATUS_COMPLETED && transfer->actual_num_bytes > 0) {
        uint8_t mask = 0;
        switch (s_ctx.proto) {
            case UsbPadProtocol::kHidGamepad:
                mask = UsbGamepadDecoder::decodeHidGamepad(transfer->data_buffer, transfer->actual_num_bytes);
                break;
            case UsbPadProtocol::kHidKeyboard:
                mask = UsbGamepadDecoder::decodeHidKeyboard(transfer->data_buffer, transfer->actual_num_bytes);
                break;
            case UsbPadProtocol::kXInput:
                mask = UsbGamepadDecoder::decodeXInput(transfer->data_buffer, transfer->actual_num_bytes);
                break;
            default:
                break;
        }
        s_ctx.raw_mask->store(mask, std::memory_order_relaxed);
    }

    // Re-submit interrupt IN transfer while device stays connected
    if (s_ctx.dev_open && transfer->status != USB_TRANSFER_STATUS_NO_DEVICE &&
        transfer->status != USB_TRANSFER_STATUS_CANCELED) {
        usb_host_transfer_submit(transfer);
    }
}

void onClientEvent(const usb_host_client_event_msg_t* event_msg, void* arg) {
    (void)arg;
    if (!event_msg) return;

    if (event_msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        if (!s_ctx.dev_open) {
            s_ctx.dev_addr = event_msg->new_dev.address;
            s_ctx.need_open = true;
        }
    } else if (event_msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        if (s_ctx.dev_open && event_msg->dev_gone.dev_hdl == s_ctx.dev_hdl) {
            s_ctx.need_close = true;
        }
    }
}

bool findPadEndpoint(const usb_config_desc_t* cfg,
                     uint8_t* out_iface, uint8_t* out_ep, uint16_t* out_mps,
                     UsbPadProtocol* out_proto) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(cfg);
    const uint8_t* end = p + cfg->wTotalLength;
    bool in_target_iface = false;
    uint8_t cur_iface = 0;
    UsbPadProtocol cur_proto = UsbPadProtocol::kUnknown;

    while (p + 2 <= end) {
        uint8_t len = p[0];
        uint8_t type = p[1];
        if (len < 2 || p + len > end) break;

        if (type == USB_B_DESCRIPTOR_TYPE_INTERFACE && len >= sizeof(usb_intf_desc_t)) {
            const auto* intf = reinterpret_cast<const usb_intf_desc_t*>(p);
            in_target_iface = false;
            if (intf->bInterfaceClass == 0x03) { // HID
                if (intf->bInterfaceProtocol == 0x01) {
                    cur_proto = UsbPadProtocol::kHidKeyboard;
                    cur_iface = intf->bInterfaceNumber;
                    in_target_iface = true;
                } else if (intf->bInterfaceProtocol != 0x02) { // Exclude mouse (0x02)
                    cur_proto = UsbPadProtocol::kHidGamepad;
                    cur_iface = intf->bInterfaceNumber;
                    in_target_iface = true;
                }
            } else if (intf->bInterfaceClass == 0xFF && intf->bInterfaceSubClass == 0x5D &&
                       intf->bInterfaceProtocol == 0x01) { // XInput
                cur_proto = UsbPadProtocol::kXInput;
                cur_iface = intf->bInterfaceNumber;
                in_target_iface = true;
            }
        } else if (in_target_iface && type == USB_B_DESCRIPTOR_TYPE_ENDPOINT && len >= sizeof(usb_ep_desc_t)) {
            const auto* ep = reinterpret_cast<const usb_ep_desc_t*>(p);
            bool is_in = (ep->bEndpointAddress & 0x80) != 0;
            bool is_int = (ep->bmAttributes & 0x03) == 0x03;
            if (is_in && is_int) {
                *out_iface = cur_iface;
                *out_ep = ep->bEndpointAddress;
                *out_mps = ep->wMaxPacketSize;
                *out_proto = cur_proto;
                return true;
            }
        }
        p += len;
    }
    return false;
}

void openConnectedDevice() {
    if (usb_host_device_open(s_ctx.client_hdl, s_ctx.dev_addr, &s_ctx.dev_hdl) != ESP_OK) {
        return;
    }

    const usb_config_desc_t* cfg = nullptr;
    if (usb_host_get_active_config_descriptor(s_ctx.dev_hdl, &cfg) != ESP_OK || !cfg) {
        usb_host_device_close(s_ctx.client_hdl, s_ctx.dev_hdl);
        s_ctx.dev_hdl = nullptr;
        return;
    }

    if (!findPadEndpoint(cfg, &s_ctx.iface_num, &s_ctx.ep_in, &s_ctx.ep_mps, &s_ctx.proto)) {
        ESP_LOGI(TAG, "USB device addr=%u is not a supported HID/XInput gamepad", s_ctx.dev_addr);
        usb_host_device_close(s_ctx.client_hdl, s_ctx.dev_hdl);
        s_ctx.dev_hdl = nullptr;
        return;
    }

    if (usb_host_interface_claim(s_ctx.client_hdl, s_ctx.dev_hdl, s_ctx.iface_num, 0) != ESP_OK) {
        usb_host_device_close(s_ctx.client_hdl, s_ctx.dev_hdl);
        s_ctx.dev_hdl = nullptr;
        return;
    }

    // ESP-IDF USBH requires IN transfer num_bytes to be an exact integer multiple of ep_mps.
    size_t buf_sz = s_ctx.ep_mps;
    if (buf_sz == 0) buf_sz = 8;
    if (buf_sz > 64) buf_sz = 64;

    if (usb_host_transfer_alloc(buf_sz, 0, &s_ctx.xfer) != ESP_OK) {
        usb_host_interface_release(s_ctx.client_hdl, s_ctx.dev_hdl, s_ctx.iface_num);
        usb_host_device_close(s_ctx.client_hdl, s_ctx.dev_hdl);
        s_ctx.dev_hdl = nullptr;
        return;
    }

    s_ctx.xfer->device_handle = s_ctx.dev_hdl;
    s_ctx.xfer->bEndpointAddress = s_ctx.ep_in;
    s_ctx.xfer->callback = onInterruptInComplete;
    s_ctx.xfer->context = &s_ctx;
    s_ctx.xfer->num_bytes = buf_sz;

    s_ctx.dev_open = true;
    s_ctx.connected->store(true, std::memory_order_relaxed);
    s_ctx.raw_mask->store(0, std::memory_order_relaxed);

    esp_err_t rc = usb_host_transfer_submit(s_ctx.xfer);
    ESP_LOGI(TAG, "USB-A gamepad connected (addr=%u, proto=%d, ep=0x%02X, mps=%u, submit=%s)",
             s_ctx.dev_addr, static_cast<int>(s_ctx.proto), s_ctx.ep_in, s_ctx.ep_mps,
             esp_err_to_name(rc));
}

void closeDisconnectedDevice() {
    s_ctx.dev_open = false;
    s_ctx.connected->store(false, std::memory_order_relaxed);
    s_ctx.raw_mask->store(0, std::memory_order_relaxed);

    if (s_ctx.dev_hdl) {
        usb_host_endpoint_halt(s_ctx.dev_hdl, s_ctx.ep_in);
        usb_host_endpoint_flush(s_ctx.dev_hdl, s_ctx.ep_in);
        usb_host_interface_release(s_ctx.client_hdl, s_ctx.dev_hdl, s_ctx.iface_num);
        usb_host_device_close(s_ctx.client_hdl, s_ctx.dev_hdl);
        s_ctx.dev_hdl = nullptr;
    }
    if (s_ctx.xfer) {
        usb_host_transfer_free(s_ctx.xfer);
        s_ctx.xfer = nullptr;
    }
    ESP_LOGI(TAG, "USB-A gamepad disconnected");
}

void usbClientTask(void* arg) {
    (void)arg;
    usb_host_client_config_t client_cfg = {};
    client_cfg.is_synchronous = false;
    client_cfg.max_num_event_msg = 5;
    client_cfg.async.client_event_callback = onClientEvent;
    client_cfg.async.callback_arg = &s_ctx;

    if (usb_host_client_register(&client_cfg, &s_ctx.client_hdl) != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_client_register failed");
        vTaskDelete(nullptr);
        return;
    }

    while (true) {
        usb_host_client_handle_events(s_ctx.client_hdl, pdMS_TO_TICKS(50));
        if (s_ctx.need_close) {
            s_ctx.need_close = false;
            closeDisconnectedDevice();
        }
        if (s_ctx.need_open) {
            s_ctx.need_open = false;
            openConnectedDevice();
        }
    }
}

} // namespace

bool UsbGamepad::init() {
    state_.reset();
    connected_.store(false, std::memory_order_relaxed);
    raw_mask_.store(0, std::memory_order_relaxed);

    s_ctx.connected = &connected_;
    s_ctx.raw_mask = &raw_mask_;

    usb_host_config_t host_cfg = {};
    host_cfg.skip_phy_setup = false;
    host_cfg.intr_flags = ESP_INTR_FLAG_LEVEL1;

    esp_err_t rc = usb_host_install(&host_cfg);
    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "usb_host_install failed: %s (USB-A gamepad disabled)", esp_err_to_name(rc));
        return false;
    }

    xTaskCreatePinnedToCore(usbHostLibTask, "usb_lib", 4096, nullptr, 3, nullptr, 0);
    xTaskCreatePinnedToCore(usbClientTask, "usb_pad", 4096, nullptr, 3, nullptr, 0);
    ESP_LOGI(TAG, "USB-A HID/XInput gamepad host initialized");
    return true;
}

void UsbGamepad::update(uint32_t now_ms) {
    if (!connected_.load(std::memory_order_relaxed)) {
        state_.updateFromRaw(false, 0xFF, now_ms);
        return;
    }
    uint8_t active_high = raw_mask_.load(std::memory_order_relaxed);
    state_.updateFromRaw(true, static_cast<uint8_t>(~active_high), now_ms);
}

#endif // !HOST_UNIT_TEST

} // namespace hw

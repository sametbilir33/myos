#ifndef MYOS_USB_HID_KEYBOARD_H
#define MYOS_USB_HID_KEYBOARD_H

#include <stdbool.h>
#include <stdint.h>

#define USB_HID_KBD_MAX_DEVICES 32
#define USB_HID_KBD_MAX_SLOTS   256

#define USB_KBD_MOD_LCTRL   (1u << 0)
#define USB_KBD_MOD_LSHIFT  (1u << 1)
#define USB_KBD_MOD_LALT    (1u << 2)
#define USB_KBD_MOD_LGUI    (1u << 3)
#define USB_KBD_MOD_RCTRL   (1u << 4)
#define USB_KBD_MOD_RSHIFT  (1u << 5)
#define USB_KBD_MOD_ALTGR   (1u << 6)
#define USB_KBD_MOD_RGUI    (1u << 7)

#define USB_KEY_ENTER     0x28u
#define USB_KEY_ESCAPE    0x29u
#define USB_KEY_BACKSPACE 0x2Au
#define USB_KEY_TAB       0x2Bu
#define USB_KEY_SPACE     0x2Cu
#define USB_KEY_CAPSLOCK  0x39u
#define USB_KEY_RIGHT     0x4Fu
#define USB_KEY_LEFT      0x50u
#define USB_KEY_DOWN      0x51u
#define USB_KEY_UP        0x52u

struct usb_hid_kbd_endpoint_info {
    uint8_t interface_number;
    uint8_t endpoint_address;
    uint8_t interval;
    uint16_t max_packet_size;
};

struct usb_key_event {
    bool pressed;
    uint8_t keycode;
    uint8_t modifiers;
    uint32_t codepoint;
    char utf8[5];
};

bool usb_hid_keyboard_init(uint8_t slot_id, uint8_t speed);
bool usb_hid_keyboard_poll_event(uint8_t slot_id, struct usb_key_event *out);
uint32_t usb_hid_tr_q_translate(uint8_t keycode, uint8_t modifiers, bool caps_lock);
void usb_hid_codepoint_to_utf8(uint32_t cp, char out[5]);

#endif

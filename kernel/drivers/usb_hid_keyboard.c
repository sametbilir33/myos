#include <drivers/usb_hid_keyboard.h>
#include <drivers/xhci.h>
#include <memory/dma.h>
#include <runtime/serial.h>

#include <stddef.h>

#define USB_HID_DESCRIPTOR_BUFFER_SIZE 4096u
#define KBD_EVENT_QUEUE_SIZE 32u

struct usb_hid_keyboard {
    bool active;
    uint8_t slot_id;
    uint8_t speed;
    bool caps_lock;
    uint8_t prev_modifiers;
    uint8_t prev_keys[6];

    uint8_t *descriptor_buffer;
    uint64_t descriptor_buffer_phys;

    uint8_t *report_buffer;
    uint64_t report_buffer_phys;

    struct usb_key_event queue[KBD_EVENT_QUEUE_SIZE];
    uint8_t queue_head;
    uint8_t queue_tail;
};

static struct usb_hid_keyboard usb_keyboards[USB_HID_KBD_MAX_SLOTS];

void usb_hid_codepoint_to_utf8(uint32_t cp, char out[5])
{
    if (!out)
        return;

    if (cp == 0) {
        out[0] = '\0';
        return;
    }

    if (cp < 0x80u) {
        out[0] = (char)cp;
        out[1] = '\0';
    } else if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        out[2] = '\0';
    } else if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        out[3] = '\0';
    } else {
        out[0] = (char)(0xF0u | (cp >> 18));
        out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
        out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[3] = (char)(0x80u | (cp & 0x3Fu));
        out[4] = '\0';
    }
}

uint32_t usb_hid_tr_q_translate(uint8_t keycode, uint8_t modifiers, bool caps_lock)
{
    bool shift = (modifiers & (USB_KBD_MOD_LSHIFT | USB_KBD_MOD_RSHIFT)) != 0;
    bool altgr = (modifiers & USB_KBD_MOD_ALTGR) != 0;
    bool upper = shift ^ caps_lock;

    /* AltGr combinations (Turkish Q) */
    if (altgr) {
        switch (keycode) {
        case 0x08: return 0x20ACu; /* E -> € */
        case 0x14: return '@';     /* Q -> @ */
        case 0x1E: return '>';     /* 1 -> > */
        case 0x1F: return 0x00A3u; /* 2 -> £ */
        case 0x20: return '#';     /* 3 -> # */
        case 0x21: return '$';     /* 4 -> $ */
        case 0x22: return 0x00BDu; /* 5 -> ½ */
        case 0x24: return '{';     /* 7 -> { */
        case 0x25: return '[';     /* 8 -> [ */
        case 0x26: return ']';     /* 9 -> ] */
        case 0x27: return '}';     /* 0 -> } */
        case 0x2D: return '\\';    /* * -> \ */
        case 0x2E: return '|';     /* - -> | */
        case 0x30: return '~';     /* ü -> ~ */
        case 0x31: return '`';     /* , -> ` */
        case 0x35: return '<';     /* " -> < */
        case 0x64: return '|';     /* <> -> | */
        default: break;
        }
    }

    /* Letters (A-Z physical keys mapped to Turkish Q) */
    switch (keycode) {
    case 0x04: return upper ? 'A' : 'a';
    case 0x05: return upper ? 'B' : 'b';
    case 0x06: return upper ? 'C' : 'c';
    case 0x07: return upper ? 'D' : 'd';
    case 0x08: return upper ? 'E' : 'e';
    case 0x09: return upper ? 'F' : 'f';
    case 0x0A: return upper ? 'G' : 'g';
    case 0x0B: return upper ? 'H' : 'h';
    case 0x0C: return upper ? 'I' : 0x0131u;     /* I -> ı / I */
    case 0x0D: return upper ? 'J' : 'j';
    case 0x0E: return upper ? 'K' : 'k';
    case 0x0F: return upper ? 'L' : 'l';
    case 0x10: return upper ? 'M' : 'm';
    case 0x11: return upper ? 'N' : 'n';
    case 0x12: return upper ? 'O' : 'o';
    case 0x13: return upper ? 'P' : 'p';
    case 0x14: return upper ? 'Q' : 'q';
    case 0x15: return upper ? 'R' : 'r';
    case 0x16: return upper ? 'S' : 's';
    case 0x17: return upper ? 'T' : 't';
    case 0x18: return upper ? 'U' : 'u';
    case 0x19: return upper ? 'V' : 'v';
    case 0x1A: return upper ? 'W' : 'w';
    case 0x1B: return upper ? 'X' : 'x';
    case 0x1C: return upper ? 'Y' : 'y';
    case 0x1D: return upper ? 'Z' : 'z';

    /* Turkish Q specific letter keys */
    case 0x2F: return upper ? 0x011Eu : 0x011Fu; /* Ğ / ğ */
    case 0x30: return upper ? 0x00DCu : 0x00FCu; /* Ü / ü */
    case 0x33: return upper ? 0x015Eu : 0x015Fu; /* Ş / ş */
    case 0x34: return upper ? 0x0130u : 'i';     /* İ / i */
    case 0x36: return upper ? 0x00D6u : 0x00F6u; /* Ö / ö */
    case 0x37: return upper ? 0x00C7u : 0x00E7u; /* Ç / ç */

    /* Number row */
    case 0x1E: return shift ? '!' : '1';
    case 0x1F: return shift ? '\'' : '2';
    case 0x20: return shift ? '^' : '3';
    case 0x21: return shift ? '+' : '4';
    case 0x22: return shift ? '%' : '5';
    case 0x23: return shift ? '&' : '6';
    case 0x24: return shift ? '/' : '7';
    case 0x25: return shift ? '(' : '8';
    case 0x26: return shift ? ')' : '9';
    case 0x27: return shift ? '=' : '0';

    /* Punctuation & control */
    case 0x28: return '\n';
    case 0x2A: return '\b';
    case 0x2B: return '\t';
    case 0x2C: return ' ';
    case 0x2D: return shift ? '?' : '*';
    case 0x2E: return shift ? '_' : '-';
    case 0x31: return shift ? ';' : ',';
    case 0x35: return shift ? 0x00E9u : '"';     /* " / é */
    case 0x38: return shift ? ':' : '.';
    case 0x64: return shift ? '>' : '<';
    default:   return 0;
    }
}

static bool find_boot_keyboard_endpoint(
    const uint8_t *descriptors,
    uint16_t length,
    struct usb_hid_kbd_endpoint_info *info
)
{
    if (!descriptors || !info || length < 9)
        return false;

    bool matching_interface = false;

    for (uint32_t offset = 0; offset + 2 <= length;) {
        uint8_t desc_len = descriptors[offset];
        uint8_t desc_type = descriptors[offset + 1];

        if (desc_len < 2 || offset + desc_len > length)
            return false;

        if (desc_type == 4 && desc_len >= 9) {
            /* HID Class (3), Boot SubClass (1), Keyboard Protocol (1) */
            matching_interface =
                descriptors[offset + 5] == 3 &&
                descriptors[offset + 6] == 1 &&
                descriptors[offset + 7] == 1;

            if (matching_interface)
                info->interface_number = descriptors[offset + 2];
        } else if (desc_type == 5 && desc_len >= 7 && matching_interface) {
            uint8_t address = descriptors[offset + 2];
            uint8_t attributes = descriptors[offset + 3];
            uint16_t packet_size =
                (uint16_t)descriptors[offset + 4] |
                ((uint16_t)descriptors[offset + 5] << 8);
            packet_size &= 0x07FFu;

            bool is_in = (address & 0x80u) != 0;
            bool is_interrupt = (attributes & 0x03u) == 3u;

            if (is_in && is_interrupt && packet_size >= 8 && packet_size <= 255) {
                info->endpoint_address = address;
                info->max_packet_size = packet_size;
                info->interval = descriptors[offset + 6];
                return true;
            }
        }

        offset += desc_len;
    }

    return false;
}

static void queue_push(struct usb_hid_keyboard *kbd, struct usb_key_event ev)
{
    uint8_t next = (uint8_t)((kbd->queue_tail + 1u) % KBD_EVENT_QUEUE_SIZE);
    if (next == kbd->queue_head)
        return;
    kbd->queue[kbd->queue_tail] = ev;
    kbd->queue_tail = next;
}

static bool queue_pop(struct usb_hid_keyboard *kbd, struct usb_key_event *out)
{
    if (kbd->queue_head == kbd->queue_tail)
        return false;
    *out = kbd->queue[kbd->queue_head];
    kbd->queue_head = (uint8_t)((kbd->queue_head + 1u) % KBD_EVENT_QUEUE_SIZE);
    return true;
}

static bool key_in_array(uint8_t key, const uint8_t arr[6])
{
    if (key == 0)
        return true;
    for (int i = 0; i < 6; i++) {
        if (arr[i] == key)
            return true;
    }
    return false;
}

bool usb_hid_keyboard_init(uint8_t slot_id, uint8_t speed)
{
    if (slot_id == 0)
        return false;

    struct usb_hid_keyboard *kbd = &usb_keyboards[slot_id];
    if (kbd->active)
        return true;

    kbd->slot_id = slot_id;
    kbd->speed = speed;
    kbd->caps_lock = false;
    kbd->prev_modifiers = 0;
    kbd->queue_head = 0;
    kbd->queue_tail = 0;
    for (int i = 0; i < 6; i++)
        kbd->prev_keys[i] = 0;

    kbd->descriptor_buffer = dma_alloc(
        USB_HID_DESCRIPTOR_BUFFER_SIZE,
        &kbd->descriptor_buffer_phys
    );
    kbd->report_buffer = dma_alloc(
        USB_HID_DESCRIPTOR_BUFFER_SIZE,
        &kbd->report_buffer_phys
    );

    if (!kbd->descriptor_buffer || !kbd->report_buffer)
        return false;

    if (!xhci_control_transfer(
            slot_id, 0x80, 0x06, 0x0100, 0, 18, kbd->descriptor_buffer_phys))
        return false;

    if (kbd->descriptor_buffer[0] != 18 || kbd->descriptor_buffer[1] != 1)
        return false;

    if (!xhci_control_transfer(
            slot_id, 0x80, 0x06, 0x0200, 0, 9, kbd->descriptor_buffer_phys))
        return false;

    if (kbd->descriptor_buffer[0] < 9 || kbd->descriptor_buffer[1] != 2)
        return false;

    uint16_t total_length =
        (uint16_t)kbd->descriptor_buffer[2] |
        ((uint16_t)kbd->descriptor_buffer[3] << 8);
    uint8_t configuration_value = kbd->descriptor_buffer[5];

    if (total_length < 9 || total_length > USB_HID_DESCRIPTOR_BUFFER_SIZE)
        return false;

    if (!xhci_control_transfer(
            slot_id, 0x80, 0x06, 0x0200, 0, total_length, kbd->descriptor_buffer_phys))
        return false;

    struct usb_hid_kbd_endpoint_info ep = {0};
    if (!find_boot_keyboard_endpoint(kbd->descriptor_buffer, total_length, &ep))
        return false;

    if (!xhci_interrupt_in_configure(
            slot_id,
            ep.endpoint_address,
            ep.max_packet_size,
            ep.interval,
            speed,
            kbd->report_buffer,
            kbd->report_buffer_phys))
        return false;

    if (!xhci_control_transfer(
            slot_id, 0x00, 0x09, configuration_value, 0, 0, 0))
        return false;

    if (!xhci_control_transfer(
            slot_id, 0x21, 0x0B, 0, ep.interface_number, 0, 0))
        return false;

    /* SET_IDLE (0 = report only on change), ignore if device stalls. */
    (void)xhci_control_transfer(
        slot_id, 0x21, 0x0A, 0, ep.interface_number, 0, 0);

    if (!xhci_interrupt_in_start(slot_id))
        return false;

    kbd->active = true;

    serial_write("[USB HID] Boot Keyboard (TR-Q) initialized, slot=");
    serial_write_dec(slot_id);
    serial_write("\n");

    return true;
}

bool usb_hid_keyboard_poll_event(uint8_t slot_id, struct usb_key_event *out)
{
    if (slot_id == 0 || !out)
        return false;

    struct usb_hid_keyboard *kbd = &usb_keyboards[slot_id];
    if (!kbd->active)
        return false;

    if (queue_pop(kbd, out))
        return true;

    uint8_t report[64];
    uint16_t length = 0;

    if (!xhci_interrupt_in_read(slot_id, report, sizeof(report), &length))
        return false;

    if (length < 8)
        return false;

    uint8_t mods = report[0];
    const uint8_t *keys = &report[2];

    /* Check released keys */
    for (int i = 0; i < 6; i++) {
        uint8_t old_key = kbd->prev_keys[i];
        if (old_key != 0 && !key_in_array(old_key, keys)) {
            struct usb_key_event ev = {
                .pressed = false,
                .keycode = old_key,
                .modifiers = mods,
                .codepoint = 0,
                .utf8 = {0}
            };
            queue_push(kbd, ev);
        }
    }

    /* Check newly pressed keys */
    for (int i = 0; i < 6; i++) {
        uint8_t new_key = keys[i];
        if (new_key != 0 && new_key != 1 && !key_in_array(new_key, kbd->prev_keys)) {
            if (new_key == USB_KEY_CAPSLOCK) {
                kbd->caps_lock = !kbd->caps_lock;
            }

            uint32_t cp = usb_hid_tr_q_translate(new_key, mods, kbd->caps_lock);
            struct usb_key_event ev = {
                .pressed = true,
                .keycode = new_key,
                .modifiers = mods,
                .codepoint = cp,
                .utf8 = {0}
            };
            usb_hid_codepoint_to_utf8(cp, ev.utf8);
            queue_push(kbd, ev);
        }
    }

    kbd->prev_modifiers = mods;
    for (int i = 0; i < 6; i++)
        kbd->prev_keys[i] = keys[i];

    return queue_pop(kbd, out);
}

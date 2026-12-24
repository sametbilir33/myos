#include <stdint.h>
#include <stdbool.h>
#include <boot/limine.h>
#include <graphics/graphics.h>
#include <core/process.h>
#include <core/scheduler.h>
#include <core/syscall.h>
#include <core/elf64.h>
#include <gui/compositor.h>
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/smp.h>
#include <runtime/serial.h>
#include <gui/cursor.h>
#include <gui/events.h>
#include <arch/x86_64/interrupts.h>
#include <drivers/pci.h>
#include <drivers/xhci.h>
#include <memory/pmm.h>
#include <memory/vmm.h>
#include <memory/kheap.h>
#include <memory/dma.h>
#include <drivers/usb_hid_mouse.h>
#include <drivers/usb_hid_keyboard.h>

__attribute__((used, section(".limine_requests_start"))) static volatile uint64_t limine_requests_start_marker[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests"))) static volatile struct limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0};

__attribute__((used, section(".limine_requests"))) static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID,
    .revision = 0};

__attribute__((used, section(".limine_requests"))) static volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST_ID,
    .revision = 0,
    .response = 0};

__attribute__((used, section(".limine_requests"))) static volatile struct limine_mp_request mp_request = {
    .id = LIMINE_MP_REQUEST_ID,
    .revision = 0,
    .response = 0,
    .flags = 0};

__attribute__((used, section(".limine_requests"))) static volatile struct limine_module_request module_request = {
    .id = LIMINE_MODULE_REQUEST_ID,
    .revision = 0,
    .response = 0};

__attribute__((used, section(".limine_requests_end"))) static volatile uint64_t limine_requests_end_marker[] = LIMINE_REQUESTS_END_MARKER;

#define RGB(r, g, b) framebuffer_rgb((r), (g), (b))
#define SCREEN_BAR_HEIGHT 38
#define MENU_X 8
#define MENU_Y 42
#define MENU_W 176
#define MENU_H 217
#define CURSOR_W 16
#define CURSOR_H 20
#define WINDOW_W 420
#define WINDOW_H 240
#define MAX_WINDOWS 8
#define USB_MOUSE_LIMIT 32
#define NOTEPAD_RAM_CAP 4096

static const uint32_t COLOR_BACKGROUND = 0x00213B60;
static const uint32_t COLOR_BAR = 0x00132642;
static const uint32_t COLOR_ACCENT = 0x0044CDDC;
static const uint32_t COLOR_TEXT = 0x00F0F6FF;
static const uint32_t COLOR_MUTED = 0x009CB1C9;
static const uint32_t COLOR_PANEL = 0x00202E43;
static const uint32_t COLOR_PANEL_DARK = 0x00172233;
static const uint32_t COLOR_HOVER = 0x00334D6B;
static const uint32_t COLOR_BORDER = 0x00445B78;

struct app_window
{
    uint32_t comp_id;
    pid_t pid;
    int app;
    int x;
    int y;
    char *note_buf;
    int note_cap;
    char text[256];
    int text_len;
    char term_out[96];
};

static uint8_t usb_slot_ids[USB_MOUSE_LIMIT];
static uint8_t usb_speeds[USB_MOUSE_LIMIT];
static uint8_t usb_mouse_count;
static uint8_t usb_kbd_slots[USB_MOUSE_LIMIT];
static uint8_t usb_kbd_count;

static struct app_window windows[MAX_WINDOWS];
static int window_count;
static int next_window_offset;
static bool menu_open;
static int cursor_x = 100;
static int cursor_y = 100;
static char clock_text[9] = "00:00:00";
static int last_clock_second = -1;

static bool dragging;
static int drag_index = -1;
static int drag_start_x, drag_start_y;
static int drag_original_x, drag_original_y;

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outw(uint16_t port, uint16_t value)
{
    __asm__ volatile("outw %0, %1" : : "a"(value), "Nd"(port));
}

static uint8_t cmos_read(uint8_t reg)
{
    outb(0x70, reg);
    return inb(0x71);
}

static uint8_t bcd_to_binary(uint8_t value)
{
    return (uint8_t)(((value >> 4) * 10) + (value & 0x0F));
}

static uint8_t rtc_get_time(char output[9])
{
    uint8_t second = 0, minute = 0, hour = 0, mode = 0;

    for (int attempt = 0; attempt < 1000; attempt++)
    {
        if (cmos_read(0x0A) & 0x80)
            continue;

        second = cmos_read(0x00);
        minute = cmos_read(0x02);
        hour = cmos_read(0x04);
        mode = cmos_read(0x0B);

        if (!(cmos_read(0x0A) & 0x80))
            break;
    }

    bool binary_mode = (mode & 0x04) != 0;
    bool hour24_mode = (mode & 0x02) != 0;
    bool pm = (hour & 0x80) != 0;
    hour &= 0x7F;

    if (!binary_mode)
    {
        second = bcd_to_binary(second);
        minute = bcd_to_binary(minute);
        hour = bcd_to_binary(hour);
    }

    if (!hour24_mode)
    {
        hour %= 12;
        if (pm)
            hour += 12;
    }

    hour %= 24;
    minute %= 60;
    second %= 60;

    output[0] = '0' + hour / 10;
    output[1] = '0' + hour % 10;
    output[2] = ':';
    output[3] = '0' + minute / 10;
    output[4] = '0' + minute % 10;
    output[5] = ':';
    output[6] = '0' + second / 10;
    output[7] = '0' + second % 10;
    output[8] = '\0';

    return second;
}

static bool inside(int px, int py, int x, int y, int w, int h)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}

static void fill_rect(int x, int y, int w, int h, uint32_t color)
{
    graphics_fill_rect(x, y, w, h, color);
}

static void draw_text(int x, int y, const char *text, uint32_t color, int scale)
{
    graphics_draw_text(x, y, text, color, scale);
}

static const char *app_title(int app)
{
    switch (app)
    {
    case 1:
        return "About MyOS";
    case 2:
        return "Notepad";
    case 3:
        return "File Manager";
    case 4:
        return "Terminal";
    default:
        return "Application";
    }
}

static void draw_status_bar(void)
{
    fill_rect(0, 0, (int)framebuffer_width(), SCREEN_BAR_HEIGHT, COLOR_BAR);
    fill_rect(0, SCREEN_BAR_HEIGHT - 1, (int)framebuffer_width(), 1, COLOR_ACCENT);
    fill_rect(8, 5, 92, 27, menu_open ? COLOR_HOVER : COLOR_PANEL);
    fill_rect(8, 5, 3, 27, COLOR_ACCENT);
    draw_text(19, 11, "MyOS", COLOR_TEXT, 1);
    draw_text(57, 11, "[v]", COLOR_MUTED, 1);

    int clock_x = (int)framebuffer_width() - 80;
    fill_rect(clock_x, 0, 80, SCREEN_BAR_HEIGHT, COLOR_BAR);
    draw_text(clock_x + 8, 12, clock_text, COLOR_TEXT, 1);
}

static void draw_desktop_background(void)
{
    fill_rect(0, 0, (int)framebuffer_width(), (int)framebuffer_height(), COLOR_BACKGROUND);
    fill_rect(40, 100, 180, 2, RGB(53, 100, 148));
    draw_text(40, 112, "Welcome to MyOS", COLOR_TEXT, 2);
    draw_text(40, 150, "A small desktop operating system", COLOR_MUTED, 1);
}

static void draw_menu_item(int y, const char *label)
{
    draw_text(MENU_X + 14, y + 5, label, COLOR_TEXT, 1);
}

static void draw_menu(void)
{
    fill_rect(MENU_X, MENU_Y, MENU_W, MENU_H, COLOR_PANEL);
    fill_rect(MENU_X, MENU_Y, MENU_W, 1, COLOR_BORDER);
    fill_rect(MENU_X, MENU_Y + MENU_H - 1, MENU_W, 1, COLOR_BORDER);
    fill_rect(MENU_X, MENU_Y, 1, MENU_H, COLOR_BORDER);
    fill_rect(MENU_X + MENU_W - 1, MENU_Y, 1, MENU_H, COLOR_BORDER);

    draw_menu_item(47, "About");
    draw_menu_item(70, "Notepad");
    draw_menu_item(93, "File Manager");
    draw_menu_item(116, "Terminal");
    draw_menu_item(139, "Run hello.elf");

    fill_rect(MENU_X + 10, 164, MENU_W - 20, 1, COLOR_BORDER);
    draw_menu_item(171, "Shutdown");
    draw_menu_item(194, "Reboot");
}

static void draw_overlay(void)
{
    draw_status_bar();
    if (menu_open)
        draw_menu();
}

static void draw_cursor_layer(void)
{
    cursor_draw_overlay(cursor_x, cursor_y);
}

static void draw_notepad_content(struct gfx_surface *s, const struct app_window *awin, int w, int h)
{
    const int box_x = 12;
    const int box_y = 42;
    const int box_w = w - 24;
    const int box_h = h - 72;
    const int pad_x = 8;
    const int pad_y = 8;
    const int max_cols = (box_w - pad_x * 2) / 8;
    const int max_rows = (box_h - pad_y * 2) / 16;

    graphics_surface_fill_rect(s, box_x, box_y, box_w, box_h, RGB(15, 22, 34));
    graphics_surface_fill_rect(s, box_x, box_y, box_w, 1, COLOR_BORDER);
    graphics_surface_fill_rect(s, box_x, box_y + box_h - 1, box_w, 1, COLOR_BORDER);

    const char *buf = awin->note_buf ? awin->note_buf : awin->text;
    int len = awin->text_len;

    /* Pass 1: count total wrapped lines to compute scroll offset. */
    int total_rows = 1;
    int col = 0;
    for (int i = 0; i < len;)
    {
        uint8_t c = (uint8_t)buf[i];
        int char_bytes = 1;
        if ((c & 0xE0u) == 0xC0u) char_bytes = 2;
        else if ((c & 0xF0u) == 0xE0u) char_bytes = 3;
        else if ((c & 0xF8u) == 0xF0u) char_bytes = 4;

        if (c == '\n')
        {
            total_rows++;
            col = 0;
        }
        else
        {
            if (col >= max_cols)
            {
                total_rows++;
                col = 0;
            }
            col++;
        }
        i += char_bytes;
    }

    int scroll_row = total_rows > max_rows ? (total_rows - max_rows) : 0;

    if (len == 0)
    {
        graphics_surface_draw_text(s, box_x + pad_x, box_y + pad_y, "Klavye ile yazabilirsiniz...", COLOR_MUTED, 1);
    }

    /* Pass 2: render visible lines. */
    int row = 0;
    col = 0;
    for (int i = 0; i < len;)
    {
        uint8_t c = (uint8_t)buf[i];
        int char_bytes = 1;
        if ((c & 0xE0u) == 0xC0u) char_bytes = 2;
        else if ((c & 0xF0u) == 0xE0u) char_bytes = 3;
        else if ((c & 0xF8u) == 0xF0u) char_bytes = 4;

        if (c == '\n')
        {
            row++;
            col = 0;
        }
        else
        {
            if (col >= max_cols)
            {
                row++;
                col = 0;
            }

            if (row >= scroll_row && row < scroll_row + max_rows)
            {
                char ch_utf8[5] = {0, 0, 0, 0, 0};
                for (int b = 0; b < char_bytes && i + b < len; b++)
                    ch_utf8[b] = buf[i + b];

                int draw_x = box_x + pad_x + col * 8;
                int draw_y = box_y + pad_y + (row - scroll_row) * 16;
                graphics_surface_draw_text(s, draw_x, draw_y, ch_utf8, COLOR_TEXT, 1);
            }
            col++;
        }
        i += char_bytes;
    }

    /* Draw cursor bar at current (row, col). */
    if (col >= max_cols)
    {
        row++;
        col = 0;
    }
    if (row >= scroll_row && row < scroll_row + max_rows)
    {
        int cur_x = box_x + pad_x + col * 8;
        int cur_y = box_y + pad_y + (row - scroll_row) * 16;
        graphics_surface_fill_rect(s, cur_x, cur_y + 1, 2, 14, COLOR_ACCENT);
    }

    /* Footer bar */
    graphics_surface_draw_text(s, box_x, h - 22, "Not Defteri", COLOR_MUTED, 1);
}

static void draw_window_surface(struct comp_window *cwin, const struct app_window *awin)
{
    if (!cwin || !cwin->surface.pixels || !awin)
        return;

    int app = awin->app;
    struct gfx_surface *s = &cwin->surface;
    int w = cwin->width;
    int h = cwin->height;

    graphics_surface_fill_rect(s, 0, 0, w, h, COLOR_PANEL_DARK);
    graphics_surface_fill_rect(s, 0, 0, w, 30, COLOR_BAR);
    graphics_surface_fill_rect(s, 0, 0, w, 2, COLOR_ACCENT);
    graphics_surface_fill_rect(s, 0, h - 1, w, 1, COLOR_BORDER);
    graphics_surface_fill_rect(s, 0, 0, 1, h, COLOR_BORDER);
    graphics_surface_fill_rect(s, w - 1, 0, 1, h, COLOR_BORDER);
    graphics_surface_draw_text(s, 12, 9, app_title(app), COLOR_TEXT, 1);
    graphics_surface_fill_rect(s, w - 28, 4, 22, 22, RGB(130, 45, 55));
    graphics_surface_draw_text(s, w - 21, 11, "X", COLOR_TEXT, 1);

    switch (app)
    {
    case 1:
        graphics_surface_draw_text(s, 18, 55, "MyOS", COLOR_ACCENT, 2);
        graphics_surface_draw_text(s, 18, 92, "64-bit experimental desktop", COLOR_TEXT, 1);
        graphics_surface_draw_text(s, 18, 116, "Built from scratch in C.", COLOR_MUTED, 1);
        graphics_surface_draw_text(s, 18, 174, "Version 0.1", COLOR_MUTED, 1);
        break;
    case 2:
        draw_notepad_content(s, awin, w, h);
        break;
    case 3:
        graphics_surface_draw_text(s, 18, 48, "File Manager", COLOR_TEXT, 1);
        graphics_surface_draw_text(s, 18, 72, "Filesystem support is not ready.", COLOR_MUTED, 1);
        break;
    case 4:
        graphics_surface_fill_rect(s, 12, 43, w - 24, h - 55, RGB(5, 12, 20));
        graphics_surface_draw_text(s, 22, 54, "MyOS terminal (TR-Q) - 'help'", COLOR_ACCENT, 1);
        graphics_surface_draw_text(s, 22, 78, ">", COLOR_ACCENT, 1);
        if (awin->text_len > 0)
            graphics_surface_draw_text(s, 36, 78, awin->text, COLOR_TEXT, 1);
        else
            graphics_surface_draw_text(s, 36, 78, "_", COLOR_TEXT, 1);
        if (awin->term_out[0] != '\0')
            graphics_surface_draw_text(s, 22, 108, awin->term_out, COLOR_MUTED, 1);
        break;
    }
}

static void bring_to_front(int index)
{
    if (index < 0 || index >= window_count || index == window_count - 1)
        return;

    struct app_window win = windows[index];

    for (int i = index; i < window_count - 1; i++)
        windows[i] = windows[i + 1];

    windows[window_count - 1] = win;
}

static void remove_window(int index)
{
    if (index < 0 || index >= window_count)
        return;

    if (windows[index].note_buf)
    {
        kfree(windows[index].note_buf);
        windows[index].note_buf = NULL;
        windows[index].note_cap = 0;
    }

    for (int i = index; i < window_count - 1; i++)
        windows[i] = windows[i + 1];

    window_count--;
}

static void open_app(int app)
{
    if (window_count >= MAX_WINDOWS)
    {
        serial_write("[GUI] Window limit reached\n");
        return;
    }

    int x = 80 + (next_window_offset % 6) * 28;
    int y = 64 + (next_window_offset % 6) * 24;
    next_window_offset++;

    int max_x = (int)framebuffer_width() - WINDOW_W;
    int max_y = (int)framebuffer_height() - WINDOW_H;

    if (max_x < 0)
        max_x = 0;
    if (max_y < SCREEN_BAR_HEIGHT + 2)
        max_y = SCREEN_BAR_HEIGHT + 2;
    if (x > max_x)
        x = max_x;
    if (y > max_y)
        y = max_y;

    pid_t pid = process_create(app_title(app), false);
    if (pid == PID_INVALID)
    {
        serial_write("[GUI] Failed to create process for app\n");
        return;
    }

    struct comp_window *cwin = compositor_create_window(
        pid, x, y, WINDOW_W, WINDOW_H, app_title(app));
    if (!cwin)
    {
        process_kill(pid, -1);
        serial_write("[GUI] Failed to create compositor window\n");
        return;
    }

    struct app_window *awin = &windows[window_count++];
    awin->comp_id = cwin->id;
    awin->pid = pid;
    awin->app = app;
    awin->x = x;
    awin->y = y;
    awin->text[0] = '\0';
    awin->text_len = 0;
    awin->term_out[0] = '\0';
    awin->note_buf = NULL;
    awin->note_cap = 0;

    if (app == 2)
    {
        awin->note_buf = (char *)kmalloc(NOTEPAD_RAM_CAP);
        if (awin->note_buf)
        {
            awin->note_buf[0] = '\0';
            awin->note_cap = NOTEPAD_RAM_CAP;
        }
    }

    draw_window_surface(cwin, awin);

    compositor_render_region(x, y, WINDOW_W, WINDOW_H);
}

static void system_shutdown(void)
{
    serial_write("[POWER] Shutdown requested\n");
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);

    for (;;)
        __asm__ volatile("hlt");
}

static void system_reboot(void)
{
    serial_write("[POWER] Reboot requested\n");

    for (int i = 0; i < 100000; i++)
    {
        if ((inb(0x64) & 0x02) == 0)
            break;
    }

    outb(0x64, 0xFE);

    for (;;)
        __asm__ volatile("hlt");
}

static int find_window_at(int x, int y)
{
    for (int i = window_count - 1; i >= 0; i--)
    {
        if (inside(x, y, windows[i].x, windows[i].y, WINDOW_W, WINDOW_H))
            return i;
    }

    return -1;
}

static bool str_eq_local(const char *a, const char *b)
{
    while (*a && *b) {
        if (*a != *b) return false;
        a++;
        b++;
    }
    return *a == *b;
}

static void str_set_local(char *dst, int cap, const char *src)
{
    int i = 0;
    while (i < cap - 1 && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static pid_t run_hello_elf_module(void)
{
    if (!module_request.response || module_request.response->module_count == 0) {
        serial_write("[ELF64] No Limine modules loaded\n");
        return PID_INVALID;
    }

    struct limine_file *mod = module_request.response->modules[0];
    if (!mod || !mod->address || mod->size == 0)
        return PID_INVALID;

    return elf64_spawn("hello.elf", mod->address, (size_t)mod->size);
}

static void terminal_exec_command(struct app_window *win)
{
    const char *cmd = win->text;

    if (str_eq_local(cmd, "help")) {
        str_set_local(win->term_out, sizeof(win->term_out), "ls, run, cpu, mem, clear");
    } else if (str_eq_local(cmd, "clear")) {
        win->term_out[0] = '\0';
    } else if (str_eq_local(cmd, "ls")) {
        if (module_request.response && module_request.response->module_count > 0)
            str_set_local(win->term_out, sizeof(win->term_out), "hello.elf (Limine module)");
        else
            str_set_local(win->term_out, sizeof(win->term_out), "(no modules)");
    } else if (str_eq_local(cmd, "run") || str_eq_local(cmd, "run hello.elf") || str_eq_local(cmd, "./hello.elf")) {
        pid_t p = run_hello_elf_module();
        if (p != PID_INVALID)
            str_set_local(win->term_out, sizeof(win->term_out), "Spawned hello.elf in Ring 3!");
        else
            str_set_local(win->term_out, sizeof(win->term_out), "Failed to spawn hello.elf");
    } else if (str_eq_local(cmd, "cpu")) {
        uint32_t on = smp_online_count();
        char msg[32] = "Online CPUs: 00";
        msg[13] = (char)('0' + (on / 10) % 10);
        msg[14] = (char)('0' + (on % 10));
        str_set_local(win->term_out, sizeof(win->term_out), msg);
    } else if (str_eq_local(cmd, "mem")) {
        uint64_t free_mb = pmm_free_bytes() / (1024 * 1024);
        char msg[32] = "Free RAM: 0000 MiB";
        msg[10] = (char)('0' + (free_mb / 1000) % 10);
        msg[11] = (char)('0' + (free_mb / 100) % 10);
        msg[12] = (char)('0' + (free_mb / 10) % 10);
        msg[13] = (char)('0' + (free_mb % 10));
        str_set_local(win->term_out, sizeof(win->term_out), msg);
    } else if (win->text_len > 0) {
        str_set_local(win->term_out, sizeof(win->term_out), "Unknown command. Try 'help'");
    }

    win->text_len = 0;
    win->text[0] = '\0';
}

static void handle_click(int x, int y)
{
    if (inside(x, y, 8, 5, 92, 27))
    {
        menu_open = !menu_open;
        compositor_render_region(MENU_X, MENU_Y, MENU_W, MENU_H);
        compositor_render_region(8, 5, 92, 27);
        return;
    }

    if (menu_open)
    {
        if (inside(x, y, MENU_X, MENU_Y, MENU_W, MENU_H))
        {
            int app = 0;

            if (inside(x, y, MENU_X, 47, MENU_W, 22))
                app = 1;
            else if (inside(x, y, MENU_X, 70, MENU_W, 22))
                app = 2;
            else if (inside(x, y, MENU_X, 93, MENU_W, 22))
                app = 3;
            else if (inside(x, y, MENU_X, 116, MENU_W, 22))
                app = 4;
            else if (inside(x, y, MENU_X, 139, MENU_W, 22))
            {
                menu_open = false;
                compositor_render_region(MENU_X, MENU_Y, MENU_W, MENU_H);
                compositor_render_region(8, 5, 92, 27);
                run_hello_elf_module();
                return;
            }
            else if (inside(x, y, MENU_X, 171, MENU_W, 22))
            {
                menu_open = false;
                compositor_render_region(MENU_X, MENU_Y, MENU_W, MENU_H);
                compositor_render_region(8, 5, 92, 27);
                system_shutdown();
            }
            else if (inside(x, y, MENU_X, 194, MENU_W, 22))
            {
                menu_open = false;
                compositor_render_region(MENU_X, MENU_Y, MENU_W, MENU_H);
                compositor_render_region(8, 5, 92, 27);
                system_reboot();
            }

            menu_open = false;
            compositor_render_region(MENU_X, MENU_Y, MENU_W, MENU_H);
            compositor_render_region(8, 5, 92, 27);

            if (app)
                open_app(app);

            return;
        }

        menu_open = false;
        compositor_render_region(MENU_X, MENU_Y, MENU_W, MENU_H);
        compositor_render_region(8, 5, 92, 27);
    }

    int index = find_window_at(x, y);

    if (index < 0)
        return;

    int old_x = windows[index].x;
    int old_y = windows[index].y;

    if (inside(x, y, old_x + WINDOW_W - 28, old_y + 4, 22, 22))
    {
        pid_t target_pid = windows[index].pid;
        remove_window(index);
        process_exit(target_pid, 0);
        return;
    }

    if (index != window_count - 1)
    {
        bring_to_front(index);
        index = window_count - 1;
        compositor_raise_window(windows[index].comp_id);
        compositor_render_region(old_x, old_y, WINDOW_W, WINDOW_H);
    }

    if (inside(x, y, windows[index].x, windows[index].y, WINDOW_W, 30))
    {
        dragging = true;
        drag_index = index;
        drag_start_x = x;
        drag_start_y = y;
        drag_original_x = windows[index].x;
        drag_original_y = windows[index].y;
    }
}

static void update_drag(int mouse_x, int mouse_y)
{
    if (!dragging || drag_index < 0 || drag_index >= window_count)
        return;

    int new_x = drag_original_x + mouse_x - drag_start_x;
    int new_y = drag_original_y + mouse_y - drag_start_y;
    int max_x = (int)framebuffer_width() - WINDOW_W;
    int max_y = (int)framebuffer_height() - WINDOW_H;

    if (max_x < 0)
        max_x = 0;
    if (max_y < SCREEN_BAR_HEIGHT + 2)
        max_y = SCREEN_BAR_HEIGHT + 2;

    if (new_x < 0)
        new_x = 0;
    if (new_y < SCREEN_BAR_HEIGHT + 2)
        new_y = SCREEN_BAR_HEIGHT + 2;
    if (new_x > max_x)
        new_x = max_x;
    if (new_y > max_y)
        new_y = max_y;

    if (new_x != windows[drag_index].x || new_y != windows[drag_index].y)
    {
        windows[drag_index].x = new_x;
        windows[drag_index].y = new_y;
        compositor_move_window(windows[drag_index].comp_id, new_x, new_y);
    }
}

static void finish_drag(void)
{
    dragging = false;
    drag_index = -1;
}

static void window_append_str(struct app_window *win, const char *str)
{
    char *buf = win->note_buf ? win->note_buf : win->text;
    int cap = win->note_buf ? win->note_cap : (int)sizeof(win->text);

    for (int i = 0; str[i] != '\0'; i++)
    {
        if (win->text_len < cap - 1)
        {
            buf[win->text_len++] = str[i];
            buf[win->text_len] = '\0';
        }
    }
}

static void handle_key_down(const struct gui_event *event)
{
    if (window_count <= 0)
        return;

    struct app_window *win = &windows[window_count - 1];
    if (win->app != 2 && win->app != 4)
        return;

    char *buf = win->note_buf ? win->note_buf : win->text;

    if (event->keycode == USB_KEY_BACKSPACE)
    {
        while (win->text_len > 0)
        {
            uint8_t c = (uint8_t)buf[win->text_len - 1];
            win->text_len--;
            buf[win->text_len] = '\0';
            if ((c & 0xC0u) != 0x80u)
                break;
        }
    }
    else if (event->keycode == USB_KEY_ENTER)
    {
        if (win->app == 2)
        {
            window_append_str(win, "\n");
        }
        else if (win->app == 4)
        {
            terminal_exec_command(win);
        }
    }
    else if (event->keycode == USB_KEY_TAB)
    {
        window_append_str(win, "    ");
    }
    else if (event->utf8[0] != '\0')
    {
        window_append_str(win, event->utf8);
    }

    struct comp_window *cwin = compositor_get_window(win->comp_id);
    if (cwin)
    {
        draw_window_surface(cwin, win);
        compositor_render_region(win->x, win->y, WINDOW_W, WINDOW_H);
    }
}

static void handle_gui_event(const struct gui_event *event)
{
    switch (event->type)
    {
    case GUI_EVENT_MOUSE_MOVE:
        if (dragging)
            update_drag(event->x, event->y);
        break;

    case GUI_EVENT_MOUSE_BUTTON_DOWN:
        if (event->button == 1 && !dragging)
            handle_click(event->x, event->y);
        break;

    case GUI_EVENT_MOUSE_BUTTON_UP:
        if (event->button == 1 && dragging)
            finish_drag();
        break;

    case GUI_EVENT_KEY_DOWN:
        handle_key_down(event);
        break;

    case GUI_EVENT_KEY_UP:
        break;
    }
}

static void update_clock(void)
{
    char new_time[9];
    uint8_t second = rtc_get_time(new_time);

    if ((int)second == last_clock_second)
        return;

    last_clock_second = (int)second;

    for (int i = 0; i < 9; i++)
        clock_text[i] = new_time[i];

    compositor_render_region((int)framebuffer_width() - 80, 0, 80, SCREEN_BAR_HEIGHT);
}

static void stop_with_error(const char *message)
{
    serial_write("[FATAL] ");
    serial_write(message);
    serial_write("\n");

    for (;;)
        __asm__ volatile("hlt");
}

void kernel_main(void)
{
    serial_init();

    if (!framebuffer_request.response ||
        framebuffer_request.response->framebuffer_count == 0)
    {
        stop_with_error("No Limine framebuffer available");
    }

    struct limine_framebuffer *fb =
        framebuffer_request.response->framebuffers[0];

    if (!framebuffer_init(fb))
        stop_with_error("Framebuffer initialization failed");

    framebuffer_console_init();

    serial_write("[BOOT] MyOS kernel starting\n");
    process_system_init();
    serial_write("[BOOT] Limine framebuffer initialized\n");
    serial_write("[BOOT] Initializing interrupts\n");

    __asm__ volatile("cli" ::: "memory");
    gdt_init_cpu(0);
    interrupts_init();

    struct pci_device xhci;
    bool xhci_found = pci_init(&xhci);
    bool xhci_enabled = false;
    bool usb_mouse_available = false;

    if (xhci_found)
    {
        xhci_enabled = pci_enable_bus_mastering(&xhci);

        if (!xhci_enabled)
        {
            serial_write(
                "[USB] Failed to enable PCI bus mastering\n");
        }
        else
        {
            serial_write(
                "[USB] PCI memory space and bus mastering enabled\n");
        }
    }
    else
    {
        serial_write("[USB] xHCI controller not found\n");
    }

    if (hhdm_request.response != NULL)
    {
        uint64_t hhdm_offset = hhdm_request.response->offset;

        serial_write("[xHCI] HHDM offset: ");
        serial_write_hex(hhdm_offset);
        serial_write("\n");

        bool dma_ready = false;

        if (memmap_request.response != NULL)
        {
            if (pmm_init(
                    (struct limine_memmap_response *)
                        memmap_request.response,
                    hhdm_offset))
            {
                vmm_init(hhdm_offset);
                kheap_init();
            }

            syscall_init_cpu(0);

            dma_ready = dma_init(
                (struct limine_memmap_response *)
                    memmap_request.response,
                hhdm_offset);
        }

        if (!dma_ready)
        {
            serial_write("[DMA] Initialization failed\n");
        }
        else
        {
            scheduler_init();
            smp_init((struct limine_mp_response *)mp_request.response, hhdm_offset);

            if (graphics_enable_backbuffer())
            {
                serial_write("[BOOT] Graphics engine double buffering ready\n");
            }
            else
            {
                serial_write("[WARN] Graphics engine running without backbuffer\n");
            }

            compositor_init();
            compositor_set_background_hook(draw_desktop_background);
            compositor_set_overlay_hook(draw_overlay);
            compositor_set_cursor_hook(draw_cursor_layer);
            process_set_current(PID_COMPOSITOR);

            uint64_t test_phys = 0;
            void *test_virt = dma_alloc(4096, &test_phys);

            if (test_virt != NULL)
            {
                serial_write("[DMA] Test page virtual: ");
                serial_write_hex((uintptr_t)test_virt);
                serial_write("\n");

                serial_write("[DMA] Test page physical: ");
                serial_write_hex(test_phys);
                serial_write("\n");
            }
            else
            {
                serial_write("[DMA] Test allocation failed\n");
            }

            if (xhci_enabled)
            {
                if (xhci_probe_all(
                        xhci.bar0,
                        hhdm_offset,
                        usb_slot_ids,
                        usb_speeds,
                        USB_MOUSE_LIMIT,
                        &usb_mouse_count))
                {

                    usb_mouse_available = false;
                    usb_kbd_count = 0;

                    for (uint8_t i = 0; i < usb_mouse_count; i++)
                    {
                        if (usb_hid_mouse_init(
                                usb_slot_ids[i],
                                usb_speeds[i]))
                        {
                            usb_mouse_available = true;
                        }
                        else if (usb_hid_keyboard_init(
                                     usb_slot_ids[i],
                                     usb_speeds[i]))
                        {
                            if (usb_kbd_count < USB_MOUSE_LIMIT)
                                usb_kbd_slots[usb_kbd_count++] = usb_slot_ids[i];
                        }
                    }
                }
            }
        }
    }
    else
    {
        serial_write("[xHCI] Limine HHDM response missing\n");
    }

    serial_write("[IRQ] IDT, PIC and PIT initialized\n");

    if (usb_mouse_available)
    {
        serial_write("[BOOT] USB HID mouse ready\n");
    }
    else
    {
        serial_write("[WARN] USB mouse unavailable\n");
    }

    bool mouse_available = usb_mouse_available;

    gui_events_init();
    gui_events_set_handler(handle_gui_event);

    serial_write("[BOOT] Hardware initialization complete\n");
    serial_write("[BOOT] Desktop starts in 1 second...\n");

    interrupts_enable();
    serial_write("[IRQ] Interrupts enabled\n");

    uint64_t boot_wait_start = interrupts_ticks();

    while (interrupts_ticks() - boot_wait_start < 100)
    {
        __asm__ volatile("hlt" ::: "memory");
    }

    framebuffer_console_stop();

    rtc_get_time(clock_text);

    cursor_x = (int)framebuffer_width() / 2;
    cursor_y = (int)framebuffer_height() / 2;

    if (cursor_x > (int)framebuffer_width() - CURSOR_W)
        cursor_x = (int)framebuffer_width() - CURSOR_W;

    if (cursor_y > (int)framebuffer_height() - CURSOR_H)
        cursor_y = (int)framebuffer_height() - CURSOR_H;

    if (compositor_is_running())
        compositor_render_all();
    else
        process_panic("Compositor (PID 1) not running at desktop start", PID_COMPOSITOR, -1);

    serial_write("[BOOT] Desktop ready\n");

    static uint8_t mouse_buttons[USB_MOUSE_LIMIT] = {0};

    uint8_t previous_buttons = 0;
    uint64_t last_clock_tick = 0;

    for (;;)
    {
        uint64_t now = interrupts_ticks();

        if (now - last_clock_tick >= 100)
        {
            last_clock_tick = now - (now % 100);
            update_clock();
        }

        if (!mouse_available && usb_kbd_count == 0)
        {
            __asm__ volatile("sti\n\t"
                             "hlt"
                             :
                             :
                             : "memory");
            continue;
        }

        bool got_kbd_event = false;
        for (uint8_t i = 0; i < usb_kbd_count; i++)
        {
            struct usb_key_event kev;
            while (usb_hid_keyboard_poll_event(usb_kbd_slots[i], &kev))
            {
                struct gui_event gev = {
                    .type = kev.pressed ? GUI_EVENT_KEY_DOWN : GUI_EVENT_KEY_UP,
                    .x = cursor_x,
                    .y = cursor_y,
                    .button = 0,
                    .keycode = kev.keycode,
                    .modifiers = kev.modifiers,
                    .codepoint = kev.codepoint,
                    .utf8 = {0}
                };
                for (int k = 0; k < 5; k++)
                    gev.utf8[k] = kev.utf8[k];

                gui_event_push(gev);
                got_kbd_event = true;
            }
        }

        if (got_kbd_event)
            gui_events_dispatch();

        int dx = 0;
        int dy = 0;
        uint8_t buttons = 0;
        bool got_packet = false;

        if (mouse_available)
        {
            for (uint8_t i = 0; i < usb_mouse_count; i++)
            {
                int device_dx = 0;
                int device_dy = 0;
                uint8_t device_buttons = mouse_buttons[i];

                if (usb_hid_mouse_read_packet(
                        usb_slot_ids[i],
                        &device_dx,
                        &device_dy,
                        &device_buttons))
                {
                    dx += device_dx;
                    dy += device_dy;
                    mouse_buttons[i] = device_buttons;
                    got_packet = true;
                }

                buttons |= mouse_buttons[i];
            }
        }

        if (!got_packet)
        {
            if (!got_kbd_event)
            {
                scheduler_yield();
                __asm__ volatile("sti\n\t"
                                 "hlt"
                                 :
                                 :
                                 : "memory");
            }
            continue;
        }

        int max_x = (int)framebuffer_width() - CURSOR_W;
        int max_y = (int)framebuffer_height() - CURSOR_H;

        int new_x = cursor_x + dx;
        int new_y = cursor_y + dy;

        if (new_x < 0)
            new_x = 0;
        if (new_y < 0)
            new_y = 0;
        if (new_x > max_x)
            new_x = max_x;
        if (new_y > max_y)
            new_y = max_y;

        bool moved = new_x != cursor_x || new_y != cursor_y;
        bool left_down = (buttons & 1u) && !(previous_buttons & 1u);
        bool left_up = !(buttons & 1u) && (previous_buttons & 1u);

        if (moved || left_down || left_up)
        {
            int old_cx = cursor_x;
            int old_cy = cursor_y;

            cursor_x = new_x;
            cursor_y = new_y;

            if (moved)
            {
                compositor_render_region(old_cx, old_cy, CURSOR_W + 2, CURSOR_H + 2);
                compositor_render_region(cursor_x, cursor_y, CURSOR_W + 2, CURSOR_H + 2);

                gui_event_push((struct gui_event){
                    .type = GUI_EVENT_MOUSE_MOVE,
                    .x = cursor_x,
                    .y = cursor_y,
                    .button = 0});
            }

            if (left_down)
            {
                gui_event_push((struct gui_event){
                    .type = GUI_EVENT_MOUSE_BUTTON_DOWN,
                    .x = cursor_x,
                    .y = cursor_y,
                    .button = 1});
            }

            if (left_up)
            {
                gui_event_push((struct gui_event){
                    .type = GUI_EVENT_MOUSE_BUTTON_UP,
                    .x = cursor_x,
                    .y = cursor_y,
                    .button = 1});
            }

            gui_events_dispatch();
        }

        previous_buttons = buttons;
    }
}
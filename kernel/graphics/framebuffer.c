#include <graphics/graphics.h>
#include <graphics/font8x16.h>
#include <memory/dma.h>
#include <runtime/serial.h>

#define MAX_DIRTY_RECTS 64

static struct limine_framebuffer *framebuffer;
static uint32_t screen_width;
static uint32_t screen_height;
static uint64_t fb_pitch_bytes;

static uint32_t *backbuffer;
static uint32_t backbuffer_stride; /* in pixels */
static bool backbuffer_enabled;

static bool clip_enabled;
static int clip_x1, clip_y1, clip_x2, clip_y2;

static struct gfx_rect dirty_rects[MAX_DIRTY_RECTS];
static size_t dirty_count;
static bool dirty_all;

#define CONSOLE_MAX_COLS 256
#define CONSOLE_MAX_ROWS 128

static bool console_active;
static int console_cols;
static int console_rows;
static int console_x;
static int console_y;
static char console_lines[CONSOLE_MAX_ROWS][CONSOLE_MAX_COLS];

static inline uint32_t *fb_row_ptr(int y)
{
    return (uint32_t *)((uint8_t *)framebuffer->address + (uint64_t)y * fb_pitch_bytes);
}

static inline uint32_t *target_row_ptr(int y)
{
    if (backbuffer_enabled && backbuffer)
        return backbuffer + (uint64_t)y * backbuffer_stride;

    return fb_row_ptr(y);
}

static bool clamp_rect_to_screen(int *x1, int *y1, int *x2, int *y2)
{
    int sw = (int)screen_width;
    int sh = (int)screen_height;

    if (*x1 < 0) *x1 = 0;
    if (*y1 < 0) *y1 = 0;
    if (*x2 > sw) *x2 = sw;
    if (*y2 > sh) *y2 = sh;

    return (*x1 < *x2 && *y1 < *y2);
}

static bool rects_overlap_or_touch(const struct gfx_rect *a, int bx1, int by1, int bx2, int by2)
{
    int ax1 = a->x;
    int ay1 = a->y;
    int ax2 = a->x + a->width;
    int ay2 = a->y + a->height;

    return !(bx2 < ax1 || bx1 > ax2 || by2 < ay1 || by1 > ay2);
}

static void copy_rect_to_frontbuffer(int x1, int y1, int x2, int y2)
{
    if (!framebuffer || !backbuffer_enabled || !backbuffer)
        return;

    if (!clamp_rect_to_screen(&x1, &y1, &x2, &y2))
        return;

    int copy_w = x2 - x1;

    for (int py = y1; py < y2; py++) {
        const uint32_t *src = backbuffer + (uint64_t)py * backbuffer_stride + x1;
        volatile uint32_t *dst = fb_row_ptr(py) + x1;
        int i = 0;

        /* Use 64-bit (2-pixel) writes when source and destination share 8-byte alignment. */
        if (copy_w >= 2 && (((uintptr_t)src & 7u) == ((uintptr_t)dst & 7u))) {
            if (((uintptr_t)dst & 7u) != 0) {
                dst[0] = src[0];
                i = 1;
            }

            const uint64_t *src64 = (const uint64_t *)(src + i);
            volatile uint64_t *dst64 = (volatile uint64_t *)(dst + i);
            int pairs = (copy_w - i) / 2;

            for (int p = 0; p < pairs; p++)
                dst64[p] = src64[p];

            i += pairs * 2;
        }

        for (; i < copy_w; i++)
            dst[i] = src[i];
    }
}

void graphics_mark_dirty(int x, int y, int width, int height)
{
    if (!backbuffer_enabled || width <= 0 || height <= 0 || dirty_all)
        return;

    int x1 = x;
    int y1 = y;
    int x2 = x + width;
    int y2 = y + height;

    if (x2 < x1 || y2 < y1)
        return;

    if (!clamp_rect_to_screen(&x1, &y1, &x2, &y2))
        return;

    /* If the dirty region covers the whole screen, just flag dirty_all. */
    if (x1 == 0 && y1 == 0 && x2 == (int)screen_width && y2 == (int)screen_height) {
        dirty_all = true;
        dirty_count = 0;
        return;
    }

    /* Merge with an existing overlapping/adjacent dirty rectangle when possible. */
    for (size_t i = 0; i < dirty_count; i++) {
        struct gfx_rect *r = &dirty_rects[i];
        if (rects_overlap_or_touch(r, x1, y1, x2, y2)) {
            int nx1 = r->x < x1 ? r->x : x1;
            int ny1 = r->y < y1 ? r->y : y1;
            int nx2 = (r->x + r->width) > x2 ? (r->x + r->width) : x2;
            int ny2 = (r->y + r->height) > y2 ? (r->y + r->height) : y2;

            r->x = nx1;
            r->y = ny1;
            r->width = nx2 - nx1;
            r->height = ny2 - ny1;
            return;
        }
    }

    if (dirty_count < MAX_DIRTY_RECTS) {
        dirty_rects[dirty_count].x = x1;
        dirty_rects[dirty_count].y = y1;
        dirty_rects[dirty_count].width = x2 - x1;
        dirty_rects[dirty_count].height = y2 - y1;
        dirty_count++;
    } else {
        dirty_all = true;
        dirty_count = 0;
    }
}

void graphics_mark_dirty_all(void)
{
    if (!backbuffer_enabled)
        return;

    dirty_all = true;
    dirty_count = 0;
}

void graphics_clear_dirty(void)
{
    dirty_all = false;
    dirty_count = 0;
}

size_t graphics_dirty_count(void)
{
    return dirty_all ? 1 : dirty_count;
}

void graphics_present(void)
{
    if (!framebuffer || !backbuffer_enabled || !backbuffer)
        return;

    if (dirty_all) {
        copy_rect_to_frontbuffer(0, 0, (int)screen_width, (int)screen_height);
        dirty_all = false;
        dirty_count = 0;
        return;
    }

    for (size_t i = 0; i < dirty_count; i++) {
        const struct gfx_rect *r = &dirty_rects[i];
        copy_rect_to_frontbuffer(r->x, r->y, r->x + r->width, r->y + r->height);
    }

    dirty_count = 0;
}

void graphics_present_rect(int x, int y, int width, int height)
{
    if (!framebuffer || !backbuffer_enabled || !backbuffer || width <= 0 || height <= 0)
        return;

    copy_rect_to_frontbuffer(x, y, x + width, y + height);
}

bool graphics_init(struct limine_framebuffer *fb)
{
    if (!fb || !fb->address || fb->bpp != 32)
        return false;

    if (fb->width == 0 || fb->height == 0 || fb->pitch < fb->width * 4)
        return false;

    framebuffer = fb;
    screen_width = (uint32_t)fb->width;
    screen_height = (uint32_t)fb->height;
    fb_pitch_bytes = fb->pitch;
    backbuffer = NULL;
    backbuffer_stride = 0;
    backbuffer_enabled = false;
    clip_enabled = false;
    dirty_all = false;
    dirty_count = 0;

    return true;
}

bool graphics_enable_backbuffer(void)
{
    if (!framebuffer || screen_width == 0 || screen_height == 0)
        return false;

    if (backbuffer_enabled && backbuffer)
        return true;

    uint64_t pixel_count = (uint64_t)screen_width * (uint64_t)screen_height;
    if (pixel_count > UINT64_MAX / sizeof(uint32_t))
        return false;

    size_t buffer_bytes = (size_t)(pixel_count * sizeof(uint32_t));
    uint32_t *mem = (uint32_t *)dma_alloc(buffer_bytes, NULL);
    if (!mem) {
        serial_write("[GFX] Backbuffer allocation failed, using direct framebuffer\n");
        return false;
    }

    backbuffer = mem;
    backbuffer_stride = screen_width;

    /* Sync initial contents from hardware framebuffer so existing boot console isn't lost. */
    for (uint32_t y = 0; y < screen_height; y++) {
        volatile uint32_t *src = fb_row_ptr((int)y);
        uint32_t *dst = backbuffer + (uint64_t)y * backbuffer_stride;
        for (uint32_t x = 0; x < screen_width; x++)
            dst[x] = src[x];
    }

    backbuffer_enabled = true;
    dirty_all = false;
    dirty_count = 0;

    serial_write("[GFX] RAM backbuffer enabled (bytes: ");
    serial_write_dec(buffer_bytes);
    serial_write(")\n");

    return true;
}

bool graphics_has_backbuffer(void)
{
    return backbuffer_enabled && backbuffer != NULL;
}

struct gfx_surface graphics_backbuffer_surface(void)
{
    struct gfx_surface surf = {
        .pixels = backbuffer_enabled ? backbuffer : NULL,
        .width = screen_width,
        .height = screen_height,
        .stride = backbuffer_enabled ? backbuffer_stride : 0
    };
    return surf;
}

static void console_redraw(void)
{
    framebuffer_draw_rect(
        0, 0,
        (int)screen_width, (int)screen_height,
        framebuffer_rgb(12, 16, 22)
    );

    for (int row = 0; row < console_rows; row++) {
        char line[CONSOLE_MAX_COLS + 1];

        for (int col = 0; col < console_cols; col++)
            line[col] = console_lines[row][col];

        line[console_cols] = '\0';

        framebuffer_draw_text(
            8, row * 16, line,
            framebuffer_rgb(210, 225, 235), 1
        );
    }

    graphics_present();
}

static void console_newline(void)
{
    console_x = 0;
    console_y++;

    if (console_y >= console_rows) {
        for (int row = 1; row < console_rows; row++) {
            for (int col = 0; col < console_cols; col++)
                console_lines[row - 1][col] = console_lines[row][col];
        }

        for (int col = 0; col < console_cols; col++)
            console_lines[console_rows - 1][col] = ' ';

        console_y = console_rows - 1;
        console_redraw();
    } else {
        framebuffer_draw_rect(
            0, console_y * 16,
            (int)screen_width, 16,
            framebuffer_rgb(12, 16, 22)
        );
        graphics_present();
    }
}

void framebuffer_console_init(void)
{
    if (!framebuffer || screen_width < 16 || screen_height < 16)
        return;

    console_cols = (int)(screen_width / 8);
    console_rows = (int)(screen_height / 16);

    if (console_cols > CONSOLE_MAX_COLS)
        console_cols = CONSOLE_MAX_COLS;

    if (console_rows > CONSOLE_MAX_ROWS)
        console_rows = CONSOLE_MAX_ROWS;

    if (console_cols < 1 || console_rows < 1)
        return;

    for (int row = 0; row < console_rows; row++) {
        for (int col = 0; col < console_cols; col++)
            console_lines[row][col] = ' ';
    }

    console_x = 0;
    console_y = 0;
    console_active = true;

    console_redraw();
}

void framebuffer_console_putc(char c)
{
    if (!console_active)
        return;

    if (c == '\r')
        return;

    if (c == '\n') {
        console_newline();
        return;
    }

    if (c == '\t') {
        for (int i = 0; i < 4; i++)
            framebuffer_console_putc(' ');
        return;
    }

    if ((unsigned char)c < 32)
        return;

    if (console_x >= console_cols)
        console_newline();

    console_lines[console_y][console_x] = c;

    char text[2] = { c, '\0' };

    framebuffer_draw_text(
        8 + console_x * 8,
        console_y * 16,
        text,
        framebuffer_rgb(210, 225, 235),
        1
    );

    if (backbuffer_enabled)
        graphics_present_rect(8 + console_x * 8, console_y * 16, 8, 16);

    console_x++;
}

void framebuffer_console_stop(void)
{
    console_active = false;
}

bool framebuffer_init(struct limine_framebuffer *fb)
{
    return graphics_init(fb);
}

uint32_t framebuffer_width(void)
{
    return screen_width;
}

uint32_t framebuffer_height(void)
{
    return screen_height;
}

uint32_t graphics_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    if (!framebuffer)
        return 0;

    uint32_t red = ((uint32_t)r >> (8 - framebuffer->red_mask_size)) << framebuffer->red_mask_shift;
    uint32_t green = ((uint32_t)g >> (8 - framebuffer->green_mask_size)) << framebuffer->green_mask_shift;
    uint32_t blue = ((uint32_t)b >> (8 - framebuffer->blue_mask_size)) << framebuffer->blue_mask_shift;
    return red | green | blue;
}

uint32_t graphics_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    return ((uint32_t)a << 24) | graphics_rgb(r, g, b);
}

uint32_t framebuffer_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return graphics_rgb(r, g, b);
}

void graphics_set_clip(int x, int y, int width, int height)
{
    if (width <= 0 || height <= 0) {
        clip_x1 = 0;
        clip_y1 = 0;
        clip_x2 = 0;
        clip_y2 = 0;
        clip_enabled = true;
        return;
    }

    int x1 = x;
    int y1 = y;
    int x2 = x + width;
    int y2 = y + height;

    if (x2 < x1) x2 = x1;
    if (y2 < y1) y2 = y1;

    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > (int)screen_width) x2 = (int)screen_width;
    if (y2 > (int)screen_height) y2 = (int)screen_height;

    clip_x1 = x1;
    clip_y1 = y1;
    clip_x2 = x2;
    clip_y2 = y2;
    clip_enabled = true;
}

void graphics_reset_clip(void)
{
    clip_enabled = false;
}

bool graphics_get_clip(struct gfx_rect *out)
{
    if (!out)
        return false;

    if (!clip_enabled) {
        out->x = 0;
        out->y = 0;
        out->width = (int)screen_width;
        out->height = (int)screen_height;
        return false;
    }

    out->x = clip_x1;
    out->y = clip_y1;
    out->width = clip_x2 - clip_x1;
    out->height = clip_y2 - clip_y1;
    return true;
}

void framebuffer_set_clip(int x, int y, int width, int height)
{
    graphics_set_clip(x, y, width, height);
}

void framebuffer_reset_clip(void)
{
    graphics_reset_clip();
}

void graphics_set_pixel(int x, int y, uint32_t color)
{
    if (!framebuffer || x < 0 || y < 0 || (uint32_t)x >= screen_width || (uint32_t)y >= screen_height)
        return;

    if (clip_enabled && (x < clip_x1 || x >= clip_x2 || y < clip_y1 || y >= clip_y2))
        return;

    uint32_t *row = target_row_ptr(y);
    row[x] = color;

    if (backbuffer_enabled)
        graphics_mark_dirty(x, y, 1, 1);
}

void framebuffer_set_pixel(int x, int y, uint32_t color)
{
    graphics_set_pixel(x, y, color);
}

uint32_t graphics_get_pixel(int x, int y)
{
    if (!framebuffer || x < 0 || y < 0 || (uint32_t)x >= screen_width || (uint32_t)y >= screen_height)
        return 0;

    uint32_t *row = target_row_ptr(y);
    return row[x];
}

uint32_t framebuffer_get_pixel(int x, int y)
{
    return graphics_get_pixel(x, y);
}

void graphics_fill_rect(int x, int y, int width, int height, uint32_t color)
{
    if (!framebuffer || width <= 0 || height <= 0)
        return;

    int x1 = x;
    int y1 = y;
    int x2 = x + width;
    int y2 = y + height;

    if (x2 < x1 || y2 < y1)
        return;

    if (!clamp_rect_to_screen(&x1, &y1, &x2, &y2))
        return;

    if (clip_enabled) {
        if (x1 < clip_x1) x1 = clip_x1;
        if (y1 < clip_y1) y1 = clip_y1;
        if (x2 > clip_x2) x2 = clip_x2;
        if (y2 > clip_y2) y2 = clip_y2;
    }

    if (x1 >= x2 || y1 >= y2)
        return;

    for (int py = y1; py < y2; py++) {
        uint32_t *row = target_row_ptr(py);
        for (int px = x1; px < x2; px++)
            row[px] = color;
    }

    if (backbuffer_enabled)
        graphics_mark_dirty(x1, y1, x2 - x1, y2 - y1);
}

void framebuffer_draw_rect(int x, int y, int width, int height, uint32_t color)
{
    graphics_fill_rect(x, y, width, height, color);
}

static uint32_t utf8_next(const char **text)
{
    const uint8_t *s = (const uint8_t *)*text;

    if (s[0] < 0x80) {
        *text += 1;
        return s[0];
    }

    if ((s[0] & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(s[0] & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
        *text += 2;
        return cp;
    }

    if ((s[0] & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (uint32_t)(s[2] & 0x3F);
        *text += 3;
        return cp;
    }

    if ((s[0] & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) | ((uint32_t)(s[2] & 0x3F) << 6) | (uint32_t)(s[3] & 0x3F);
        *text += 4;
        return cp;
    }

    *text += 1;
    return '?';
}

void graphics_draw_text(int x, int y, const char *text, uint32_t color, int scale)
{
    if (!text || scale < 1)
        return;

    int start_x = x;

    while (*text) {
        uint32_t cp = utf8_next(&text);
        const uint8_t *rows = font8x16_get(cp);

        if (!rows)
            rows = font8x16_get('?');

        if (rows) {
            for (int row = 0; row < 16; row++) {
                uint8_t bits = rows[row];

                for (int col = 0; col < 8; col++) {
                    if (bits & (0x80u >> col))
                        graphics_fill_rect(x + col * scale, y + row * scale, scale, scale, color);
                }
            }
        }

        x += 8 * scale;

        if (x - start_x > (int)screen_width)
            break;
    }
}

void framebuffer_draw_text(int x, int y, const char *text, uint32_t color, int scale)
{
    graphics_draw_text(x, y, text, color, scale);
}

void graphics_clear(uint32_t color)
{
    graphics_fill_rect(0, 0, (int)screen_width, (int)screen_height, color);
}

void framebuffer_clear(uint32_t color)
{
    graphics_clear(color);
}

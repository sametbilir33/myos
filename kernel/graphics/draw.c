#include <graphics/graphics.h>
#include <graphics/font8x16.h>

static inline int gfx_abs(int v)
{
    return v < 0 ? -v : v;
}

uint32_t graphics_blend_pixel(uint32_t dst, uint32_t src, uint8_t alpha)
{
    if (alpha == 0)
        return dst;
    if (alpha == 255)
        return src;

    uint32_t inv = 255u - (uint32_t)alpha;

    uint32_t dst_r = (dst >> 16) & 0xFFu;
    uint32_t dst_g = (dst >> 8) & 0xFFu;
    uint32_t dst_b = dst & 0xFFu;

    uint32_t src_r = (src >> 16) & 0xFFu;
    uint32_t src_g = (src >> 8) & 0xFFu;
    uint32_t src_b = src & 0xFFu;

    uint32_t out_r = (src_r * (uint32_t)alpha + dst_r * inv) / 255u;
    uint32_t out_g = (src_g * (uint32_t)alpha + dst_g * inv) / 255u;
    uint32_t out_b = (src_b * (uint32_t)alpha + dst_b * inv) / 255u;

    return (out_r << 16) | (out_g << 8) | out_b;
}

uint32_t graphics_blend_argb(uint32_t dst, uint32_t src_argb)
{
    uint8_t alpha = (uint8_t)((src_argb >> 24) & 0xFFu);
    return graphics_blend_pixel(dst, src_argb & 0x00FFFFFFu, alpha);
}

void graphics_set_pixel_alpha(int x, int y, uint32_t color, uint8_t alpha)
{
    if (alpha == 0)
        return;

    if (alpha == 255) {
        graphics_set_pixel(x, y, color);
        return;
    }

    int sw = (int)framebuffer_width();
    int sh = (int)framebuffer_height();
    if (x < 0 || y < 0 || x >= sw || y >= sh)
        return;

    struct gfx_rect clip;
    if (graphics_get_clip(&clip)) {
        if (x < clip.x || x >= clip.x + clip.width ||
            y < clip.y || y >= clip.y + clip.height)
            return;
    }

    uint32_t dst = graphics_get_pixel(x, y);
    graphics_set_pixel(x, y, graphics_blend_pixel(dst, color, alpha));
}

void graphics_draw_line(int x0, int y0, int x1, int y1, uint32_t color)
{
    int dx = gfx_abs(x1 - x0);
    int dy = -gfx_abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;

    for (;;) {
        graphics_set_pixel(x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;

        int e2 = err * 2;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void graphics_draw_rect(int x, int y, int width, int height, uint32_t color)
{
    if (width <= 0 || height <= 0)
        return;

    graphics_fill_rect(x, y, width, 1, color);
    if (height > 1)
        graphics_fill_rect(x, y + height - 1, width, 1, color);

    if (height > 2) {
        graphics_fill_rect(x, y + 1, 1, height - 2, color);
        if (width > 1)
            graphics_fill_rect(x + width - 1, y + 1, 1, height - 2, color);
    }
}

void graphics_fill_rect_alpha(int x, int y, int width, int height, uint32_t color, uint8_t alpha)
{
    if (width <= 0 || height <= 0 || alpha == 0)
        return;

    if (alpha == 255) {
        graphics_fill_rect(x, y, width, height, color);
        return;
    }

    int x1 = x;
    int y1 = y;
    int x2 = x + width;
    int y2 = y + height;

    if (x2 < x1 || y2 < y1)
        return;

    int sw = (int)framebuffer_width();
    int sh = (int)framebuffer_height();
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > sw) x2 = sw;
    if (y2 > sh) y2 = sh;

    struct gfx_rect clip;
    if (graphics_get_clip(&clip)) {
        if (x1 < clip.x) x1 = clip.x;
        if (y1 < clip.y) y1 = clip.y;
        if (x2 > clip.x + clip.width) x2 = clip.x + clip.width;
        if (y2 > clip.y + clip.height) y2 = clip.y + clip.height;
    }

    if (x1 >= x2 || y1 >= y2)
        return;

    for (int py = y1; py < y2; py++) {
        for (int px = x1; px < x2; px++) {
            uint32_t dst = graphics_get_pixel(px, py);
            graphics_set_pixel(px, py, graphics_blend_pixel(dst, color, alpha));
        }
    }
}

void graphics_draw_circle(int cx, int cy, int radius, uint32_t color)
{
    if (radius < 0)
        return;

    int x = radius;
    int y = 0;
    int err = 1 - x;

    while (x >= y) {
        graphics_set_pixel(cx + x, cy + y, color);
        graphics_set_pixel(cx + y, cy + x, color);
        graphics_set_pixel(cx - y, cy + x, color);
        graphics_set_pixel(cx - x, cy + y, color);
        graphics_set_pixel(cx - x, cy - y, color);
        graphics_set_pixel(cx - y, cy - x, color);
        graphics_set_pixel(cx + y, cy - x, color);
        graphics_set_pixel(cx + x, cy - y, color);

        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x + 1);
        }
    }
}

void graphics_fill_circle(int cx, int cy, int radius, uint32_t color)
{
    if (radius < 0)
        return;

    if (radius == 0) {
        graphics_set_pixel(cx, cy, color);
        return;
    }

    int x = radius;
    int y = 0;
    int err = 1 - x;

    while (x >= y) {
        graphics_fill_rect(cx - x, cy + y, 2 * x + 1, 1, color);
        graphics_fill_rect(cx - x, cy - y, 2 * x + 1, 1, color);
        graphics_fill_rect(cx - y, cy + x, 2 * y + 1, 1, color);
        graphics_fill_rect(cx - y, cy - x, 2 * y + 1, 1, color);

        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x + 1);
        }
    }
}

void graphics_blit(int x, int y, const struct gfx_bitmap *bitmap)
{
    if (!bitmap || !bitmap->pixels || bitmap->width == 0 || bitmap->height == 0)
        return;

    for (uint32_t by = 0; by < bitmap->height; by++) {
        const uint32_t *row = bitmap->pixels + (uint64_t)by * bitmap->width;
        for (uint32_t bx = 0; bx < bitmap->width; bx++) {
            uint32_t src = row[bx];
            if (bitmap->has_alpha) {
                uint8_t a = (uint8_t)((src >> 24) & 0xFFu);
                if (a == 0)
                    continue;
                if (a == 255)
                    graphics_set_pixel(x + (int)bx, y + (int)by, src & 0x00FFFFFFu);
                else
                    graphics_set_pixel_alpha(x + (int)bx, y + (int)by, src & 0x00FFFFFFu, a);
            } else {
                graphics_set_pixel(x + (int)bx, y + (int)by, src);
            }
        }
    }
}

void graphics_blit_alpha(int x, int y, const struct gfx_bitmap *bitmap, uint8_t alpha)
{
    if (!bitmap || !bitmap->pixels || bitmap->width == 0 || bitmap->height == 0 || alpha == 0)
        return;

    if (alpha == 255 && !bitmap->has_alpha) {
        graphics_blit(x, y, bitmap);
        return;
    }

    for (uint32_t by = 0; by < bitmap->height; by++) {
        const uint32_t *row = bitmap->pixels + (uint64_t)by * bitmap->width;
        for (uint32_t bx = 0; bx < bitmap->width; bx++) {
            uint32_t src = row[bx];
            uint32_t a = alpha;
            if (bitmap->has_alpha)
                a = ((uint32_t)((src >> 24) & 0xFFu) * (uint32_t)alpha) / 255u;

            if (a == 0)
                continue;
            if (a == 255)
                graphics_set_pixel(x + (int)bx, y + (int)by, src & 0x00FFFFFFu);
            else
                graphics_set_pixel_alpha(x + (int)bx, y + (int)by, src & 0x00FFFFFFu, (uint8_t)a);
        }
    }
}

void graphics_blit_region(int dst_x, int dst_y, const struct gfx_surface *src, int src_x, int src_y, int width, int height)
{
    if (!src || !src->pixels || width <= 0 || height <= 0 || src->stride == 0)
        return;

    if (src_x < 0) {
        width += src_x;
        dst_x -= src_x;
        src_x = 0;
    }
    if (src_y < 0) {
        height += src_y;
        dst_y -= src_y;
        src_y = 0;
    }
    if (src_x + width > (int)src->width)
        width = (int)src->width - src_x;
    if (src_y + height > (int)src->height)
        height = (int)src->height - src_y;

    if (width <= 0 || height <= 0)
        return;

    struct gfx_surface screen = graphics_backbuffer_surface();
    if (!screen.pixels) {
        for (int sy = 0; sy < height; sy++) {
            const uint32_t *srow = src->pixels + (uint64_t)(src_y + sy) * src->stride + src_x;
            for (int sx = 0; sx < width; sx++)
                graphics_set_pixel(dst_x + sx, dst_y + sy, srow[sx]);
        }
        return;
    }

    /* Kirpmayi bir kez yap (ekran + clip), sonra satirlari dogrudan kopyala. */
    struct gfx_rect clip;
    graphics_get_clip(&clip);

    int x1 = dst_x > clip.x ? dst_x : clip.x;
    int y1 = dst_y > clip.y ? dst_y : clip.y;
    int x2 = dst_x + width < clip.x + clip.width ? dst_x + width : clip.x + clip.width;
    int y2 = dst_y + height < clip.y + clip.height ? dst_y + height : clip.y + clip.height;

    if (x1 >= x2 || y1 >= y2)
        return;

    for (int y = y1; y < y2; y++) {
        const uint32_t *s = src->pixels + (uint64_t)(src_y + y - dst_y) * src->stride
                            + src_x + (x1 - dst_x);
        uint32_t *d = screen.pixels + (uint64_t)y * screen.stride + x1;
        size_t n = (size_t)(x2 - x1);
        __asm__ volatile("rep movsl" : "+D"(d), "+S"(s), "+c"(n) :: "memory");
    }

    graphics_mark_dirty(x1, y1, x2 - x1, y2 - y1);
}

void graphics_blit_surface_alpha(int dst_x, int dst_y, const struct gfx_surface *src, int src_x, int src_y, int width, int height, uint8_t alpha)
{
    if (!src || !src->pixels || width <= 0 || height <= 0 || src->stride == 0 || alpha == 0)
        return;

    if (alpha == 255) {
        graphics_blit_region(dst_x, dst_y, src, src_x, src_y, width, height);
        return;
    }

    if (src_x < 0) {
        width += src_x;
        dst_x -= src_x;
        src_x = 0;
    }
    if (src_y < 0) {
        height += src_y;
        dst_y -= src_y;
        src_y = 0;
    }
    if (src_x + width > (int)src->width)
        width = (int)src->width - src_x;
    if (src_y + height > (int)src->height)
        height = (int)src->height - src_y;

    if (width <= 0 || height <= 0)
        return;

    for (int sy = 0; sy < height; sy++) {
        const uint32_t *srow = src->pixels + (uint64_t)(src_y + sy) * src->stride + src_x;
        for (int sx = 0; sx < width; sx++) {
            graphics_set_pixel_alpha(dst_x + sx, dst_y + sy, srow[sx], alpha);
        }
    }
}

void graphics_surface_fill_rect(struct gfx_surface *surf, int x, int y, int width, int height, uint32_t color)
{
    if (!surf || !surf->pixels || surf->stride == 0 || width <= 0 || height <= 0)
        return;

    int x1 = x < 0 ? 0 : x;
    int y1 = y < 0 ? 0 : y;
    int x2 = x + width;
    int y2 = y + height;

    if (x2 < x1 || y2 < y1)
        return;
    if (x2 > (int)surf->width)
        x2 = (int)surf->width;
    if (y2 > (int)surf->height)
        y2 = (int)surf->height;

    if (x1 >= x2 || y1 >= y2)
        return;

    for (int py = y1; py < y2; py++) {
        uint32_t *row = surf->pixels + (uint64_t)py * surf->stride;
        for (int px = x1; px < x2; px++)
            row[px] = color;
    }
}

static uint32_t surface_utf8_next(const char **text)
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

void graphics_surface_draw_text(struct gfx_surface *surf, int x, int y, const char *text, uint32_t color, int scale)
{
    if (!surf || !surf->pixels || !text || scale < 1)
        return;

    int start_x = x;

    while (*text) {
        uint32_t cp = surface_utf8_next(&text);
        const uint8_t *rows = font8x16_get(cp);

        if (!rows)
            rows = font8x16_get('?');

        if (rows) {
            for (int row = 0; row < 16; row++) {
                uint8_t bits = rows[row];

                for (int col = 0; col < 8; col++) {
                    if (bits & (0x80u >> col))
                        graphics_surface_fill_rect(surf, x + col * scale, y + row * scale, scale, scale, color);
                }
            }
        }

        x += 8 * scale;

        if (x - start_x > (int)surf->width)
            break;
    }
}

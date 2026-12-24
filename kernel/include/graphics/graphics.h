#ifndef MYOS_GRAPHICS_H
#define MYOS_GRAPHICS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <boot/limine.h>

struct gfx_rect {
    int x;
    int y;
    int width;
    int height;
};

struct gfx_surface {
    uint32_t *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t stride; /* row stride in pixels */
};

struct gfx_bitmap {
    const uint32_t *pixels;
    uint32_t width;
    uint32_t height;
    bool has_alpha;
};

/* --- Backward-compatible framebuffer API --- */
bool framebuffer_init(struct limine_framebuffer *fb);
uint32_t framebuffer_width(void);
uint32_t framebuffer_height(void);
uint32_t framebuffer_rgb(uint8_t r, uint8_t g, uint8_t b);
void framebuffer_clear(uint32_t color);
void framebuffer_draw_rect(int x, int y, int width, int height, uint32_t color);
void framebuffer_draw_text(int x, int y, const char *text, uint32_t color, int scale);
uint32_t framebuffer_get_pixel(int x, int y);
void framebuffer_set_pixel(int x, int y, uint32_t color);
void framebuffer_set_clip(int x, int y, int width, int height);
void framebuffer_reset_clip(void);
void framebuffer_console_init(void);
void framebuffer_console_putc(char c);
void framebuffer_console_stop(void);

/* --- Graphics Engine lifecycle & double buffering --- */
bool graphics_init(struct limine_framebuffer *fb);
bool graphics_enable_backbuffer(void);
bool graphics_has_backbuffer(void);
struct gfx_surface graphics_backbuffer_surface(void);
void graphics_present(void);
void graphics_present_rect(int x, int y, int width, int height);

/* --- Dirty rectangle tracking --- */
void graphics_mark_dirty(int x, int y, int width, int height);
void graphics_mark_dirty_all(void);
void graphics_clear_dirty(void);
size_t graphics_dirty_count(void);

/* --- Clipping --- */
void graphics_set_clip(int x, int y, int width, int height);
void graphics_reset_clip(void);
bool graphics_get_clip(struct gfx_rect *out);

/* --- Color & alpha blending --- */
uint32_t graphics_rgb(uint8_t r, uint8_t g, uint8_t b);
uint32_t graphics_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a);
uint32_t graphics_blend_pixel(uint32_t dst, uint32_t src, uint8_t alpha);
uint32_t graphics_blend_argb(uint32_t dst, uint32_t src_argb);

/* --- Primitives --- */
void graphics_clear(uint32_t color);
void graphics_set_pixel(int x, int y, uint32_t color);
void graphics_set_pixel_alpha(int x, int y, uint32_t color, uint8_t alpha);
uint32_t graphics_get_pixel(int x, int y);
void graphics_draw_line(int x0, int y0, int x1, int y1, uint32_t color);
void graphics_draw_rect(int x, int y, int width, int height, uint32_t color);
void graphics_fill_rect(int x, int y, int width, int height, uint32_t color);
void graphics_fill_rect_alpha(int x, int y, int width, int height, uint32_t color, uint8_t alpha);
void graphics_draw_circle(int cx, int cy, int radius, uint32_t color);
void graphics_fill_circle(int cx, int cy, int radius, uint32_t color);

/* --- Bitmap rendering & surface blitting --- */
void graphics_blit(int x, int y, const struct gfx_bitmap *bitmap);
void graphics_blit_alpha(int x, int y, const struct gfx_bitmap *bitmap, uint8_t alpha);
void graphics_blit_region(int dst_x, int dst_y, const struct gfx_surface *src, int src_x, int src_y, int width, int height);
void graphics_blit_surface_alpha(int dst_x, int dst_y, const struct gfx_surface *src, int src_x, int src_y, int width, int height, uint8_t alpha);

/* --- Text --- */
void graphics_draw_text(int x, int y, const char *text, uint32_t color, int scale);

/* --- Offscreen surface drawing (for compositor windows) --- */
void graphics_surface_fill_rect(struct gfx_surface *surf, int x, int y, int width, int height, uint32_t color);
void graphics_surface_draw_text(struct gfx_surface *surf, int x, int y, const char *text, uint32_t color, int scale);

#endif

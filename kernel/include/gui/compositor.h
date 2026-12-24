#ifndef MYOS_COMPOSITOR_H
#define MYOS_COMPOSITOR_H

#include <stdbool.h>
#include <stdint.h>
#include <core/process.h>
#include <graphics/graphics.h>

#define COMP_MAX_WINDOWS 16
#define COMP_TITLE_MAX   32

struct comp_window {
    uint32_t id;
    pid_t owner_pid;
    int x;
    int y;
    int width;
    int height;
    bool visible;
    bool active;
    struct gfx_surface surface;
    char title[COMP_TITLE_MAX];
};

typedef void (*compositor_draw_hook_t)(void);

bool compositor_init(void);
pid_t compositor_pid(void);
bool compositor_is_running(void);
void compositor_terminate(int exit_code);

void compositor_set_background_hook(compositor_draw_hook_t fn);
void compositor_set_overlay_hook(compositor_draw_hook_t fn);
void compositor_set_cursor_hook(compositor_draw_hook_t fn);

struct comp_window *compositor_create_window(
    pid_t owner_pid,
    int x,
    int y,
    int width,
    int height,
    const char *title
);
struct comp_window *compositor_get_window(uint32_t id);
struct comp_window *compositor_window_at(int x, int y);
void compositor_destroy_window(uint32_t id);
void compositor_destroy_windows_by_pid(pid_t pid);
void compositor_move_window(uint32_t id, int x, int y);
void compositor_raise_window(uint32_t id);

void compositor_render_all(void);
void compositor_render_region(int x, int y, int width, int height);

#endif

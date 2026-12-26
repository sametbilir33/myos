#include <gui/compositor.h>
#include <memory/kheap.h>
#include <runtime/serial.h>

static struct comp_window comp_windows[COMP_MAX_WINDOWS];
static uint32_t z_order[COMP_MAX_WINDOWS];
static size_t z_count;
static uint32_t next_window_id = 1;
static bool compositor_started;

static compositor_draw_hook_t background_hook;
static compositor_draw_hook_t overlay_hook;
static compositor_draw_hook_t cursor_hook;

static void copy_title(char dst[COMP_TITLE_MAX], const char *src)
{
    size_t i = 0;
    if (src) {
        while (i < COMP_TITLE_MAX - 1 && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void compositor_assert_alive(void)
{
    if (!compositor_started)
        return;

    if (!process_is_alive(PID_COMPOSITOR)) {
        process_panic("Compositor (PID 1) is no longer alive!", PID_COMPOSITOR, -1);
    }
}

bool compositor_init(void)
{
    pid_t pid = process_create_with_pid(PID_COMPOSITOR, "compositor", true);
    if (pid != PID_COMPOSITOR) {
        serial_write("[COMP] Failed to register PID 1 for compositor!\n");
        process_panic("Failed to start compositor as PID 1", PID_COMPOSITOR, -1);
        return false;
    }

    for (size_t i = 0; i < COMP_MAX_WINDOWS; i++) {
        comp_windows[i].id = 0;
        comp_windows[i].owner_pid = PID_INVALID;
        comp_windows[i].active = false;
        comp_windows[i].visible = false;
        comp_windows[i].surface.pixels = NULL;
        comp_windows[i].surface.width = 0;
        comp_windows[i].surface.height = 0;
        comp_windows[i].surface.stride = 0;
        comp_windows[i].title[0] = '\0';
    }

    z_count = 0;
    next_window_id = 1;
    compositor_started = true;

    process_set_cleanup_hook(compositor_destroy_windows_by_pid);

    serial_write("[COMP] Window compositor initialized as PID 1 [CRITICAL]\n");
    return true;
}

pid_t compositor_pid(void)
{
    return PID_COMPOSITOR;
}

bool compositor_is_running(void)
{
    return compositor_started && process_is_alive(PID_COMPOSITOR);
}

void compositor_terminate(int exit_code)
{
    serial_write("[COMP] Compositor termination requested\n");
    process_exit(PID_COMPOSITOR, exit_code);
}

void compositor_set_background_hook(compositor_draw_hook_t fn)
{
    background_hook = fn;
}

void compositor_set_overlay_hook(compositor_draw_hook_t fn)
{
    overlay_hook = fn;
}

void compositor_set_cursor_hook(compositor_draw_hook_t fn)
{
    cursor_hook = fn;
}

struct comp_window *compositor_get_window(uint32_t id)
{
    if (id == 0)
        return NULL;

    for (size_t i = 0; i < COMP_MAX_WINDOWS; i++) {
        if (comp_windows[i].active && comp_windows[i].id == id)
            return &comp_windows[i];
    }
    return NULL;
}

struct comp_window *compositor_window_at(int x, int y)
{
    for (size_t i = z_count; i > 0; i--) {
        struct comp_window *win = compositor_get_window(z_order[i - 1]);
        if (!win || !win->visible)
            continue;

        if (x >= win->x && x < win->x + win->width &&
            y >= win->y && y < win->y + win->height) {
            return win;
        }
    }
    return NULL;
}

struct comp_window *compositor_create_window(
    pid_t owner_pid,
    int x,
    int y,
    int width,
    int height,
    const char *title
)
{
    compositor_assert_alive();

    if (width <= 0 || height <= 0)
        return NULL;

    struct comp_window *slot = NULL;
    for (size_t i = 0; i < COMP_MAX_WINDOWS; i++) {
        if (!comp_windows[i].active) {
            slot = &comp_windows[i];
            break;
        }
    }

    if (!slot || z_count >= COMP_MAX_WINDOWS)
        return NULL;

    uint64_t pixel_count = (uint64_t)(uint32_t)width * (uint64_t)(uint32_t)height;
    if (pixel_count > UINT64_MAX / sizeof(uint32_t))
        return NULL;

    size_t bytes = (size_t)(pixel_count * sizeof(uint32_t));
    uint32_t *pixels = (uint32_t *)kmalloc(bytes);
    if (!pixels) {
        serial_write("[COMP] Failed to allocate window surface\n");
        return NULL;
    }

    slot->id = next_window_id++;
    slot->owner_pid = owner_pid;
    slot->x = x;
    slot->y = y;
    slot->width = width;
    slot->height = height;
    slot->visible = true;
    slot->active = true;
    slot->surface.pixels = pixels;
    slot->surface.width = (uint32_t)width;
    slot->surface.height = (uint32_t)height;
    slot->surface.stride = (uint32_t)width;
    copy_title(slot->title, title);

    z_order[z_count++] = slot->id;
    return slot;
}

void compositor_destroy_window(uint32_t id)
{
    compositor_assert_alive();

    struct comp_window *win = compositor_get_window(id);
    if (!win)
        return;

    int rx = win->x;
    int ry = win->y;
    int rw = win->width;
    int rh = win->height;

    win->active = false;
    win->visible = false;
    win->id = 0;

    if (win->surface.pixels) {
        kfree(win->surface.pixels);
        win->surface.pixels = NULL;
    }
    win->surface.width = 0;
    win->surface.height = 0;
    win->surface.stride = 0;

    for (size_t i = 0; i < z_count; i++) {
        if (z_order[i] == id) {
            for (size_t j = i; j + 1 < z_count; j++)
                z_order[j] = z_order[j + 1];
            z_count--;
            break;
        }
    }

    compositor_render_region(rx, ry, rw, rh);
}

void compositor_destroy_windows_by_pid(pid_t pid)
{
    if (!compositor_started || !process_is_alive(PID_COMPOSITOR) || pid < 0)
        return;

    for (size_t i = 0; i < COMP_MAX_WINDOWS; i++) {
        if (comp_windows[i].active && comp_windows[i].owner_pid == pid) {
            compositor_destroy_window(comp_windows[i].id);
        }
    }
}

void compositor_move_window(uint32_t id, int x, int y)
{
    compositor_assert_alive();

    struct comp_window *win = compositor_get_window(id);
    if (!win)
        return;

    int old_x = win->x;
    int old_y = win->y;
    win->x = x;
    win->y = y;

    /* Eski ve yeni konumu kapsayan tek dikdortgeni bir kez ciz. */
    int left = old_x < x ? old_x : x;
    int top = old_y < y ? old_y : y;
    int right = (old_x > x ? old_x : x) + win->width;
    int bottom = (old_y > y ? old_y : y) + win->height;

    compositor_render_region(left, top, right - left, bottom - top);
}

void compositor_raise_window(uint32_t id)
{
    compositor_assert_alive();

    for (size_t i = 0; i < z_count; i++) {
        if (z_order[i] == id) {
            for (size_t j = i; j + 1 < z_count; j++)
                z_order[j] = z_order[j + 1];
            z_order[z_count - 1] = id;
            return;
        }
    }
}

void compositor_render_all(void)
{
    compositor_assert_alive();

    graphics_reset_clip();

    if (background_hook)
        background_hook();

    for (size_t i = 0; i < z_count; i++) {
        struct comp_window *win = compositor_get_window(z_order[i]);
        if (!win || !win->visible || !win->surface.pixels)
            continue;

        graphics_blit_region(
            win->x, win->y,
            &win->surface,
            0, 0,
            win->width, win->height
        );
    }

    if (overlay_hook)
        overlay_hook();

    if (cursor_hook)
        cursor_hook();

    graphics_present();
}

void compositor_render_region(int x, int y, int width, int height)
{
    compositor_assert_alive();

    if (width <= 0 || height <= 0)
        return;

    graphics_set_clip(x, y, width, height);

    if (background_hook)
        background_hook();

    for (size_t i = 0; i < z_count; i++) {
        struct comp_window *win = compositor_get_window(z_order[i]);
        if (!win || !win->visible || !win->surface.pixels)
            continue;

        graphics_blit_region(
            win->x, win->y,
            &win->surface,
            0, 0,
            win->width, win->height
        );
    }

    if (overlay_hook)
        overlay_hook();

    if (cursor_hook)
        cursor_hook();

    graphics_reset_clip();
    graphics_present();
}

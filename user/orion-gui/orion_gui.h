#ifndef ORION_GUI_H
#define ORION_GUI_H
#include <stddef.h>
#include <stdint.h>
#include "orion_gui_proto.h"
#define ORION_GUI_EVENT_KEY 1
#define ORION_GUI_EVENT_MOUSE 2
#define ORION_GUI_IMAGE_MAGIC 0x3149524F
#define ORION_GUI_IMAGE_VERSION 1
#define ORION_GUI_IMAGE_RGB32 1
struct orion_gui_image_header {
    uint32_t magic;
    uint16_t version;
    uint16_t format;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
};
struct orion_gui_event {
    uint64_t ticks;
    uint16_t type;
    uint16_t code;
    int32_t value;
    int32_t x;
    int32_t y;
    uint32_t buttons;
};
struct orion_gui_context {
    uint64_t server_pid;
    int64_t shm_handle;
    struct orion_gui_shared *shared;
    uint32_t *pixels;
    uint32_t surface_width;
    uint32_t surface_height;
    uint32_t stride;
    uint32_t window_width;
    uint32_t window_height;
    uint32_t next_sequence;
    int32_t mouse_x;
    int32_t mouse_y;
    uint32_t mouse_buttons;
    uint8_t click_pending;
    uint8_t fullscreen;
    uint8_t minimized;
    uint8_t connected;
    uint8_t slider_dragging;
};
int orion_gui_connect_from_args(struct orion_gui_context *context, int argc, char **argv);
int orion_gui_create_window(struct orion_gui_context *context, const char *title, uint32_t width, uint32_t height);
int orion_gui_resize_window(struct orion_gui_context *context, uint32_t width, uint32_t height);
int orion_gui_minimize(struct orion_gui_context *context);
int orion_gui_restore(struct orion_gui_context *context);
int orion_gui_set_fullscreen(struct orion_gui_context *context, int enabled);
int orion_gui_present(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, uint32_t height);
int orion_gui_close(struct orion_gui_context *context);
int orion_gui_set_restart(struct orion_gui_context *context, int enabled);
int orion_gui_poll_event(struct orion_gui_context *context, struct orion_gui_event *event);
void orion_gui_clear(struct orion_gui_context *context, uint32_t color);
void orion_gui_fill_rect(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t color);
void orion_gui_draw_rect(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t color);
void orion_gui_draw_line(struct orion_gui_context *context, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color);
void orion_gui_draw_bitmap_text(struct orion_gui_context *context, int32_t x, int32_t y, const char *text, uint32_t color, uint32_t scale);
int orion_gui_draw_image_blob(struct orion_gui_context *context, int32_t x, int32_t y, const void *data, size_t size);
int orion_gui_button(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, uint32_t height, const char *label, int active);
int orion_gui_slider(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, int minimum, int maximum, int value, uint32_t color);
#endif

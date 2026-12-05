#include "orion_gui.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <unistd.h>
#include "../../kernel/x64/font8x16.h"
#define GUI_EVENT_QUEUE_SIZE 16
static struct orion_gui_event event_queue[GUI_EVENT_QUEUE_SIZE];
static uint8_t event_head;
static uint8_t event_tail;
static int parse_u64(const char **cursor, uint64_t *value) {
    const char *position = *cursor;
    while (*position == ' ' || *position == '\t') ++position;
    if (*position < '0' || *position > '9') return -1;
    uint64_t result = 0;
    while (*position >= '0' && *position <= '9') {
        uint32_t digit = (uint32_t)(*position - '0');
        if (result > (UINT64_MAX - digit) / 10) return -1;
        result = result * 10 + digit;
        ++position;
    }
    *cursor = position;
    *value = result;
    return 0;
}
static size_t append_text(char *output, size_t capacity, size_t used, const char *text) {
    while (*text && used + 1 < capacity) output[used++] = *text++;
    output[used] = 0;
    return used;
}
static size_t append_number(char *output, size_t capacity, size_t used, uint64_t value) {
    char reverse[24];
    size_t count = 0;
    do {
        reverse[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value && count < sizeof(reverse));
    while (count && used + 1 < capacity) output[used++] = reverse[--count];
    output[used] = 0;
    return used;
}
static int parse_token(const char **cursor, char *token, size_t capacity) {
    const char *position = *cursor;
    while (*position == ' ' || *position == '\t' || *position == '\r' || *position == '\n') ++position;
    if (!*position) return 0;
    size_t used = 0;
    while (*position && *position != ' ' && *position != '\t' && *position != '\r' && *position != '\n') {
        if (used + 1 < capacity) token[used++] = *position;
        ++position;
    }
    token[used] = 0;
    *cursor = position;
    return 1;
}
static int token_number(const char *token, uint64_t *value) {
    const char *position = token;
    if (parse_u64(&position, value) != 0 || *position) return -1;
    return 0;
}
static int enqueue_event(struct orion_gui_context *context, const struct orion_gui_event *event) {
    uint8_t next = (uint8_t)((event_head + 1) % GUI_EVENT_QUEUE_SIZE);
    if (next == event_tail) return -1;
    event_queue[event_head] = *event;
    event_head = next;
    if (event->type == ORION_GUI_EVENT_MOUSE) {
        uint32_t old_buttons = context->mouse_buttons;
        context->mouse_buttons = event->buttons;
        context->click_pending = (uint8_t)((event->buttons & 1) && !(old_buttons & 1));
        int32_t origin_x = context->fullscreen ? 0 : (int32_t)((context->surface_width - context->window_width) / 2);
        int32_t origin_y = context->fullscreen ? 0 : (int32_t)((context->surface_height - context->window_height) / 2);
        context->mouse_x = event->x - origin_x;
        context->mouse_y = event->y - origin_y;
        if (!(event->buttons & 1)) context->slider_dragging = 0;
    }
    return 0;
}
static int decode_event(struct orion_gui_context *context, const char *message) {
    const char *cursor = message;
    char first[16];
    char kind[16];
    if (!parse_token(&cursor, first, sizeof(first)) || strcmp(first, "E") != 0 ||
        !parse_token(&cursor, kind, sizeof(kind))) return -1;
    struct orion_gui_event event;
    memset(&event, 0, sizeof(event));
    uint64_t value;
    if (strcmp(kind, "KEY") == 0) {
        if (parse_u64(&cursor, &event.ticks) != 0 || parse_u64(&cursor, &value) != 0 || value > UINT16_MAX) return -1;
        event.type = ORION_GUI_EVENT_KEY;
        event.code = (uint16_t)value;
        if (parse_u64(&cursor, &value) != 0 || value > 1) return -1;
        event.value = (int32_t)value;
        return enqueue_event(context, &event);
    }
    if (strcmp(kind, "MOUSE") == 0) {
        if (parse_u64(&cursor, &event.ticks) != 0 || parse_u64(&cursor, &value) != 0 || value > INT32_MAX) return -1;
        event.type = ORION_GUI_EVENT_MOUSE;
        event.x = (int32_t)value;
        if (parse_u64(&cursor, &value) != 0 || value > INT32_MAX) return -1;
        event.y = (int32_t)value;
        if (parse_u64(&cursor, &value) != 0 || value > UINT32_MAX) return -1;
        event.buttons = (uint32_t)value;
        return enqueue_event(context, &event);
    }
    return -1;
}
static int gui_rpc(struct orion_gui_context *context, const char *operation, const uint64_t *arguments, size_t argument_count, uint64_t *result_a, uint64_t *result_b) {
    if (!context || !context->connected || argument_count > 4) return -1;
    char message[ORION_GUI_MAX_MESSAGE];
    size_t used = 0;
    uint32_t sequence = ++context->next_sequence;
    if (!sequence) sequence = ++context->next_sequence;
    message[0] = 0;
    used = append_text(message, sizeof(message), used, "C");
    used = append_number(message, sizeof(message), used, sequence);
    used = append_text(message, sizeof(message), used, " ");
    used = append_text(message, sizeof(message), used, operation);
    for (size_t i = 0; i < argument_count; ++i) {
        used = append_text(message, sizeof(message), used, " ");
        used = append_number(message, sizeof(message), used, arguments[i]);
    }
    if (orion_ipc_send(context->server_pid, message, used + 1) < 0) return -1;
    for (;;) {
        char response[ORION_GUI_MAX_MESSAGE];
        uint64_t sender = 0;
        long amount = orion_ipc_receive(context->server_pid, response, sizeof(response), &sender);
        if (amount <= 0 || sender != context->server_pid) return -1;
        response[sizeof(response) - 1] = 0;
        if (response[0] == 'E') {
            (void)decode_event(context, response);
            continue;
        }
        const char *cursor = response;
        char reply_token[32];
        char status[16];
        uint64_t reply_sequence;
        if (!parse_token(&cursor, reply_token, sizeof(reply_token)) || reply_token[0] != 'R' ||
            token_number(reply_token + 1, &reply_sequence) != 0 || reply_sequence != sequence ||
            !parse_token(&cursor, status, sizeof(status))) continue;
        if (strcmp(status, "ERR") == 0) return -1;
        if (strcmp(status, "OK") != 0) return -1;
        uint64_t first = 0;
        uint64_t second = 0;
        (void)parse_u64(&cursor, &first);
        (void)parse_u64(&cursor, &second);
        if (result_a) *result_a = first;
        if (result_b) *result_b = second;
        return 0;
    }
}
int orion_gui_connect_from_args(struct orion_gui_context *context, int argc, char **argv) {
    if (!context || !argv) return -1;
    memset(context, 0, sizeof(*context));
    event_head = 0;
    event_tail = 0;
    const char *prefix = "--orion-gui=";
    size_t prefix_length = strlen(prefix);
    for (int i = 1; i < argc; ++i) {
        if (strncmp(argv[i], prefix, prefix_length) != 0) continue;
        const char *cursor = argv[i] + prefix_length;
        uint64_t server_pid = 0;
        uint64_t handle = 0;
        if (parse_u64(&cursor, &server_pid) != 0 || *cursor++ != ',' || parse_u64(&cursor, &handle) != 0 || *cursor || !server_pid || !handle) return -1;
        void *mapping = shm_map((orion_shm_handle_t)handle);
        if (mapping == MAP_FAILED) return -1;
        struct orion_gui_shared *shared = (struct orion_gui_shared *)mapping;
        if (shared->magic != ORION_GUI_SHARED_MAGIC || shared->version != ORION_GUI_SHARED_VERSION ||
            !shared->surface_width || !shared->surface_height || shared->stride < shared->surface_width) return -1;
        context->server_pid = server_pid;
        context->shm_handle = (int64_t)handle;
        context->shared = shared;
        context->pixels = shared->pixels;
        context->surface_width = shared->surface_width;
        context->surface_height = shared->surface_height;
        context->stride = shared->stride;
        context->connected = 1;
        return 0;
    }
    return -1;
}
int orion_gui_create_window(struct orion_gui_context *context, const char *title, uint32_t width, uint32_t height) {
    (void)title;
    if (!context || !context->connected || !width || !height || width > context->surface_width || height > context->surface_height) return -1;
    uint64_t arguments[2] = {width, height};
    uint64_t actual_width = 0;
    uint64_t actual_height = 0;
    if (gui_rpc(context, "CREATE", arguments, 2, &actual_width, &actual_height) != 0 || !actual_width || !actual_height) return -1;
    context->window_width = (uint32_t)actual_width;
    context->window_height = (uint32_t)actual_height;
    context->shared->window_width = context->window_width;
    context->shared->window_height = context->window_height;
    return 0;
}
int orion_gui_resize_window(struct orion_gui_context *context, uint32_t width, uint32_t height) {
    if (!context || !width || !height || width > context->surface_width || height > context->surface_height) return -1;
    uint64_t arguments[2] = {width, height};
    uint64_t actual_width = 0;
    uint64_t actual_height = 0;
    if (gui_rpc(context, "RESIZE", arguments, 2, &actual_width, &actual_height) != 0 || !actual_width || !actual_height) return -1;
    context->window_width = (uint32_t)actual_width;
    context->window_height = (uint32_t)actual_height;
    context->shared->window_width = context->window_width;
    context->shared->window_height = context->window_height;
    context->fullscreen = 0;
    return 0;
}
int orion_gui_minimize(struct orion_gui_context *context) {
    if (gui_rpc(context, "MINIMIZE", NULL, 0, NULL, NULL) != 0) return -1;
    context->minimized = 1;
    return 0;
}
int orion_gui_restore(struct orion_gui_context *context) {
    if (gui_rpc(context, "RESTORE", NULL, 0, NULL, NULL) != 0) return -1;
    context->minimized = 0;
    return 0;
}
int orion_gui_set_fullscreen(struct orion_gui_context *context, int enabled) {
    uint64_t arguments[1] = {enabled != 0};
    uint64_t width = 0;
    uint64_t height = 0;
    if (gui_rpc(context, "FULLSCREEN", arguments, 1, &width, &height) != 0 || !width || !height) return -1;
    context->window_width = (uint32_t)width;
    context->window_height = (uint32_t)height;
    context->shared->window_width = context->window_width;
    context->shared->window_height = context->window_height;
    context->fullscreen = enabled != 0;
    return 0;
}
int orion_gui_present(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, uint32_t height) {
    if (!context || x < 0 || y < 0 || !width || !height) return -1;
    __asm__ volatile("" : : : "memory");
    uint64_t arguments[4] = {(uint32_t)x, (uint32_t)y, width, height};
    return gui_rpc(context, "PRESENT", arguments, 4, NULL, NULL);
}
int orion_gui_close(struct orion_gui_context *context) {
    if (!context || !context->connected) return -1;
    int result = gui_rpc(context, "CLOSE", NULL, 0, NULL, NULL);
    context->connected = 0;
    return result;
}
int orion_gui_set_restart(struct orion_gui_context *context, int enabled) {
    return gui_rpc(context, enabled ? "RESTART" : "NO_RESTART", NULL, 0, NULL, NULL);
}
int orion_gui_poll_event(struct orion_gui_context *context, struct orion_gui_event *event) {
    if (!context || !context->connected || !event) return -1;
    if (event_tail != event_head) {
        *event = event_queue[event_tail];
        event_tail = (uint8_t)((event_tail + 1) % GUI_EVENT_QUEUE_SIZE);
        return 1;
    }
    char message[ORION_GUI_MAX_MESSAGE];
    uint64_t sender = 0;
    long amount = orion_ipc_try_receive(context->server_pid, message, sizeof(message), &sender);
    if (amount <= 0) return amount < 0 ? -1 : 0;
    if (sender != context->server_pid) return 0;
    message[sizeof(message) - 1] = 0;
    if (decode_event(context, message) != 0 || event_tail == event_head) return 0;
    *event = event_queue[event_tail];
    event_tail = (uint8_t)((event_tail + 1) % GUI_EVENT_QUEUE_SIZE);
    return 1;
}
static void put_pixel(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t color) {
    if (!context || !context->pixels || x < 0 || y < 0 || (uint32_t)x >= context->window_width || (uint32_t)y >= context->window_height) return;
    context->pixels[(size_t)y * context->stride + (uint32_t)x] = color & 0x00FFFFFF;
}
void orion_gui_clear(struct orion_gui_context *context, uint32_t color) {
    orion_gui_fill_rect(context, 0, 0, context ? context->window_width : 0, context ? context->window_height : 0, color);
}
void orion_gui_fill_rect(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t color) {
    if (!context || !context->pixels || !width || !height) return;
    int64_t x0 = x;
    int64_t y0 = y;
    int64_t x1 = x0 + width;
    int64_t y1 = y0 + height;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > context->window_width) x1 = context->window_width;
    if (y1 > context->window_height) y1 = context->window_height;
    if (x0 >= x1 || y0 >= y1) return;
    color &= 0x00FFFFFF;
    for (int64_t row = y0; row < y1; ++row) {
        uint32_t *destination = context->pixels + (size_t)row * context->stride + (size_t)x0;
        for (int64_t column = x0; column < x1; ++column) *destination++ = color;
    }
}
void orion_gui_draw_rect(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, uint32_t height, uint32_t color) {
    if (!width || !height) return;
    orion_gui_fill_rect(context, x, y, width, 1, color);
    if (height > 1) orion_gui_fill_rect(context, x, y + (int32_t)height - 1, width, 1, color);
    if (height > 2) {
        orion_gui_fill_rect(context, x, y + 1, 1, height - 2, color);
        if (width > 1) orion_gui_fill_rect(context, x + (int32_t)width - 1, y + 1, 1, height - 2, color);
    }
}
void orion_gui_draw_line(struct orion_gui_context *context, int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint32_t color) {
    int64_t dx = x1 >= x0 ? (int64_t)x1 - x0 : (int64_t)x0 - x1;
    int64_t dy = y1 >= y0 ? (int64_t)y1 - y0 : (int64_t)y0 - y1;
    if (dx + dy > 200000) return;
    int64_t sx = x0 < x1 ? 1 : -1;
    int64_t sy = y0 < y1 ? 1 : -1;
    int64_t error = dx - dy;
    for (uint32_t count = 0; count < 200001; ++count) {
        put_pixel(context, x0, y0, color);
        if (x0 == x1 && y0 == y1) break;
        int64_t twice = error * 2;
        if (twice > -dy) { error -= dy; x0 = (int32_t)(x0 + sx); }
        if (twice < dx) { error += dx; y0 = (int32_t)(y0 + sy); }
    }
}
void orion_gui_draw_bitmap_text(struct orion_gui_context *context, int32_t x, int32_t y, const char *text, uint32_t color, uint32_t scale) {
    if (!context || !text) return;
    if (!scale) scale = 1;
    if (scale > 4) scale = 4;
    int32_t origin_x = x;
    while (*text) {
        uint8_t character = (uint8_t)*text++;
        for (uint32_t row = 0; row < 16; ++row) {
            uint8_t bits = orion_font_8x16[character][row];
            for (uint32_t column = 0; column < 8; ++column) {
                if (!(bits & (0x80u >> column))) continue;
                orion_gui_fill_rect(context, x + (int32_t)(column * scale), y + (int32_t)(row * scale), scale, scale, color);
            }
        }
        x += (int32_t)(8 * scale);
        if ((uint32_t)(x - origin_x) > context->window_width) break;
    }
}
int orion_gui_draw_image_blob(struct orion_gui_context *context, int32_t x, int32_t y, const void *data, size_t size) {
    if (!context || !data || size < sizeof(struct orion_gui_image_header)) return -1;
    const struct orion_gui_image_header *header = (const struct orion_gui_image_header *)data;
    if (header->magic != ORION_GUI_IMAGE_MAGIC || header->version != ORION_GUI_IMAGE_VERSION ||
        header->format != ORION_GUI_IMAGE_RGB32 || !header->width || !header->height || header->stride < header->width ||
        (uint64_t)header->stride > UINT64_MAX / header->height / sizeof(uint32_t)) return -1;
    size_t pixel_bytes = (size_t)header->stride * header->height * sizeof(uint32_t);
    if (pixel_bytes > size - sizeof(*header)) return -1;
    const uint32_t *pixels = (const uint32_t *)((const uint8_t *)data + sizeof(*header));
    for (uint32_t row = 0; row < header->height; ++row) {
        for (uint32_t column = 0; column < header->width; ++column) {
            int64_t destination_x = (int64_t)x + column;
            int64_t destination_y = (int64_t)y + row;
            if (destination_x >= 0 && destination_y >= 0 && destination_x < context->window_width && destination_y < context->window_height)
                put_pixel(context, (int32_t)destination_x, (int32_t)destination_y, pixels[(size_t)row * header->stride + column]);
        }
    }
    return 0;
}
int orion_gui_button(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, uint32_t height, const char *label, int active) {
    if (!context || !label || width < 8 || height < 20) return 0;
    uint32_t fill = active ? 0x00345B79 : 0x00232D38;
    orion_gui_fill_rect(context, x, y, width, height, fill);
    orion_gui_draw_rect(context, x, y, width, height, active ? 0x006EA8D4 : 0x0046525E);
    orion_gui_draw_bitmap_text(context, x + 8, y + (int32_t)(height - 16) / 2, label, 0x00E6EDF3, 1);
    int clicked = context->click_pending && context->mouse_x >= x && context->mouse_y >= y &&
                  context->mouse_x < x + (int32_t)width && context->mouse_y < y + (int32_t)height;
    if (clicked) context->click_pending = 0;
    return clicked;
}
int orion_gui_slider(struct orion_gui_context *context, int32_t x, int32_t y, uint32_t width, int minimum, int maximum, int value, uint32_t color) {
    if (!context || !width || maximum <= minimum) return value;
    int32_t track_y = y + 9;
    int32_t track_x = x + 6;
    uint32_t track_width = width > 12 ? width - 12 : width;
    int inside = context->mouse_x >= track_x && context->mouse_x < track_x + (int32_t)track_width &&
                 context->mouse_y >= y && context->mouse_y < y + 24;
    if (inside && (context->mouse_buttons & 1)) context->slider_dragging = 1;
    if (context->slider_dragging && (context->mouse_buttons & 1)) {
        int32_t position = context->mouse_x - track_x;
        if (position < 0) position = 0;
        if (position > (int32_t)track_width) position = (int32_t)track_width;
        value = minimum + (int)(((int64_t)position * (maximum - minimum) + track_width / 2) / track_width);
    }
    if (value < minimum) value = minimum;
    if (value > maximum) value = maximum;
    orion_gui_fill_rect(context, track_x, track_y, track_width, 6, 0x00313B45);
    uint32_t filled = (uint32_t)(((uint64_t)(value - minimum) * track_width) / (uint32_t)(maximum - minimum));
    if (filled) orion_gui_fill_rect(context, track_x, track_y, filled, 6, color);
    int32_t knob_x = track_x + (int32_t)filled - 4;
    orion_gui_fill_rect(context, knob_x, track_y - 4, 9, 14, 0x00E7EDF2);
    return value;
}

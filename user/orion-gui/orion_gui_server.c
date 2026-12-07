#include "orion_gui_proto.h"
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/framebuffer.h>
#include <sys/input.h>
#include <sys/ioctl.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <unistd.h>
#define GUI_MAX_LINE_BYTES 65536
#define GUI_MAX_CLIENT_ARGUMENTS 16
static struct orion_fb_info screen;
static int framebuffer_fd = -1;
static int keyboard_fd = -1;
static int mouse_fd = -1;
static struct orion_gui_shared *surface;
static int64_t surface_handle;
static uint64_t client_pid;
static uint32_t window_width;
static uint32_t window_height;
static uint32_t restore_width;
static uint32_t restore_height;
static uint32_t pointer_x;
static uint32_t pointer_y;
static uint32_t pointer_buttons;
static int window_created;
static int window_minimized;
static int window_fullscreen;
static int close_requested;
static int restart_client;
static uint8_t line_buffer[GUI_MAX_LINE_BYTES];
static const uint16_t cursor_outline[16] = {
    0x8000, 0xC000, 0xE000, 0xF000, 0xF800, 0xFC00, 0xFE00, 0xFF00,
    0xFF80, 0xFFC0, 0xFE00, 0xDC00, 0x8E00, 0x0600, 0x0700, 0x0300
};
static const uint16_t cursor_fill[16] = {
    0x0000, 0x4000, 0x6000, 0x7000, 0x7800, 0x7C00, 0x7E00, 0x7F00,
    0x7F80, 0x7FC0, 0x7C00, 0x5C00, 0x0C00, 0x0400, 0x0000, 0x0000
};
static size_t text_length(const char *text) {
    size_t length = 0;
    while (text[length]) ++length;
    return length;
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
static int parse_number(const char **cursor, uint64_t *value) {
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
static int send_text(uint64_t receiver, const char *message) {
    size_t length = text_length(message) + 1;
    return orion_ipc_send(receiver, message, length) == (long)length ? 0 : -1;
}
static int send_reply(uint64_t sequence, int success) {
    if (!client_pid) return -1;
    char message[64];
    size_t used = 0;
    message[0] = 0;
    used = append_text(message, sizeof(message), used, "R");
    used = append_number(message, sizeof(message), used, sequence);
    used = append_text(message, sizeof(message), used, success ? " OK " : " ERR");
    if (success) {
        used = append_number(message, sizeof(message), used, window_width);
        used = append_text(message, sizeof(message), used, " ");
        used = append_number(message, sizeof(message), used, window_height);
    }
    message[used] = 0;
    return send_text(client_pid, message);
}
static uint32_t component_value(uint32_t value, uint32_t mask_size) {
    if (!mask_size) return 0;
    uint64_t maximum = mask_size >= 32 ? UINT32_MAX : ((1ULL << mask_size) - 1);
    return (uint32_t)(((uint64_t)value * maximum + 127) / 255);
}
static uint32_t encode_pixel(uint32_t pixel) {
    uint32_t red = (pixel >> 16) & 255;
    uint32_t green = (pixel >> 8) & 255;
    uint32_t blue = pixel & 255;
    if (!screen.type) return ((red >> 5) << 5) | ((green >> 5) << 2) | (blue >> 6);
    return (component_value(red, screen.red_mask_size) << screen.red_field_position) |
           (component_value(green, screen.green_mask_size) << screen.green_field_position) |
           (component_value(blue, screen.blue_mask_size) << screen.blue_field_position);
}
static void write_encoded_pixel(uint8_t *destination, uint32_t pixel, uint32_t bytes_per_pixel) {
    uint32_t encoded = encode_pixel(pixel);
    for (uint32_t byte = 0; byte < bytes_per_pixel; ++byte) destination[byte] = (uint8_t)(encoded >> (byte * 8));
}
static void window_origin(uint32_t *x, uint32_t *y) {
    if (window_fullscreen) {
        *x = 0;
        *y = 0;
    } else {
        *x = (screen.width - window_width) / 2;
        *y = (screen.height - window_height) / 2;
    }
}
static int cursor_pixel(uint32_t x, uint32_t y, uint32_t *color) {
    if (x < pointer_x || y < pointer_y) return 0;
    uint32_t local_x = x - pointer_x;
    uint32_t local_y = y - pointer_y;
    if (local_x >= 16 || local_y >= 16) return 0;
    uint16_t bit = (uint16_t)(0x8000u >> local_x);
    if (!(cursor_outline[local_y] & bit)) return 0;
    *color = cursor_fill[local_y] & bit ? 0x00FFFFFF : 0x00000000;
    return 1;
}
static uint32_t screen_pixel_color(uint32_t x, uint32_t y, uint32_t window_x, uint32_t window_y) {
    uint32_t color = ORION_GUI_DEFAULT_BACKGROUND;
    if (window_created && !window_minimized && x >= window_x && y >= window_y &&
        x - window_x < window_width && y - window_y < window_height) {
        uint32_t local_x = x - window_x;
        uint32_t local_y = y - window_y;
        color = surface->pixels[(size_t)local_y * surface->stride + local_x];
    }
    uint32_t cursor_color;
    if (cursor_pixel(x, y, &cursor_color)) color = cursor_color;
    return color;
}
static int render_screen_region(uint32_t x0, uint32_t y0, uint32_t width, uint32_t height) {
    if (framebuffer_fd < 0 || !screen.width || !screen.height || !width || !height) return -1;
    if (x0 >= screen.width || y0 >= screen.height) return 0;
    if (width > screen.width - x0) width = screen.width - x0;
    if (height > screen.height - y0) height = screen.height - y0;
    uint32_t bytes_per_pixel = (screen.bits_per_pixel + 7) / 8;
    if (!bytes_per_pixel || (uint64_t)screen.width * bytes_per_pixel > sizeof(line_buffer)) return -1;
    uint32_t window_x = 0;
    uint32_t window_y = 0;
    if (window_created) window_origin(&window_x, &window_y);
    uint32_t x1 = x0 + width;
    uint32_t y1 = y0 + height;
    uint64_t visible_row_bytes = (uint64_t)screen.width * bytes_per_pixel;
    if (x0 == 0 && x1 == screen.width && screen.pitch >= visible_row_bytes &&
        screen.pitch <= sizeof(line_buffer)) {
        uint32_t rows_per_batch = (uint32_t)(sizeof(line_buffer) / screen.pitch);
        uint32_t row = y0;
        while (row < y1) {
            uint32_t rows = y1 - row;
            if (rows > rows_per_batch) rows = rows_per_batch;
            for (uint32_t row_index = 0; row_index < rows; ++row_index) {
                uint32_t screen_y = row + row_index;
                uint8_t *row_buffer = line_buffer + (size_t)row_index * screen.pitch;
                for (uint32_t screen_x = 0; screen_x < screen.width; ++screen_x) {
                    uint32_t color = screen_pixel_color(screen_x, screen_y, window_x, window_y);
                    write_encoded_pixel(row_buffer + (size_t)screen_x * bytes_per_pixel, color, bytes_per_pixel);
                }
                for (uint64_t padding = visible_row_bytes; padding < screen.pitch; ++padding)
                    row_buffer[padding] = 0;
            }
            uint64_t offset = (uint64_t)row * screen.pitch;
            size_t bytes = (size_t)rows * screen.pitch;
            if (lseek(framebuffer_fd, (off_t)offset, SEEK_SET) < 0) return -1;
            ssize_t written = write(framebuffer_fd, line_buffer, bytes);
            if (written != (ssize_t)bytes) return -1;
            row += rows;
        }
        return 0;
    }
    for (uint32_t y = y0; y < y1; ++y) {
        uint32_t x = x0;
        while (x < x1) {
            uint32_t count = x1 - x;
            uint32_t maximum_pixels = (uint32_t)(sizeof(line_buffer) / bytes_per_pixel);
            if (count > maximum_pixels) count = maximum_pixels;
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t screen_x = x + i;
                uint32_t color = screen_pixel_color(screen_x, y, window_x, window_y);
                write_encoded_pixel(line_buffer + (size_t)i * bytes_per_pixel, color, bytes_per_pixel);
            }
            uint64_t offset = (uint64_t)y * screen.pitch + (uint64_t)x * bytes_per_pixel;
            if (lseek(framebuffer_fd, (off_t)offset, SEEK_SET) < 0) return -1;
            size_t bytes = (size_t)count * bytes_per_pixel;
            ssize_t written = write(framebuffer_fd, line_buffer, bytes);
            if (written != (ssize_t)bytes) return -1;
            x += count;
        }
    }
    return 0;
}
static int render_region(uint32_t dirty_x, uint32_t dirty_y, uint32_t dirty_width, uint32_t dirty_height, int full) {
    if (framebuffer_fd < 0 || !screen.width || !screen.height || !dirty_width || !dirty_height) return -1;
    if (full || !window_created || window_minimized)
        return render_screen_region(0, 0, screen.width, screen.height);
    if (dirty_x >= window_width || dirty_y >= window_height) return 0;
    if (dirty_width > window_width - dirty_x) dirty_width = window_width - dirty_x;
    if (dirty_height > window_height - dirty_y) dirty_height = window_height - dirty_y;
    uint32_t window_x = 0;
    uint32_t window_y = 0;
    window_origin(&window_x, &window_y);
    if (dirty_width >= screen.width / 4)
        return render_screen_region(0, window_y + dirty_y, screen.width, dirty_height);
    return render_screen_region(window_x + dirty_x, window_y + dirty_y, dirty_width, dirty_height);
}
static void send_key_event(const struct orion_input_event *event) {
    if (!client_pid) return;
    char message[96];
    size_t used = 0;
    message[0] = 0;
    used = append_text(message, sizeof(message), used, "E KEY ");
    used = append_number(message, sizeof(message), used, event->ticks);
    used = append_text(message, sizeof(message), used, " ");
    used = append_number(message, sizeof(message), used, event->code);
    used = append_text(message, sizeof(message), used, " ");
    used = append_number(message, sizeof(message), used, event->value != 0);
    message[used] = 0;
    (void)send_text(client_pid, message);
}
static void send_mouse_event(void) {
    if (!client_pid) return;
    char message[96];
    size_t used = 0;
    message[0] = 0;
    used = append_text(message, sizeof(message), used, "E MOUSE ");
    used = append_number(message, sizeof(message), used, getticks());
    used = append_text(message, sizeof(message), used, " ");
    used = append_number(message, sizeof(message), used, pointer_x);
    used = append_text(message, sizeof(message), used, " ");
    used = append_number(message, sizeof(message), used, pointer_y);
    used = append_text(message, sizeof(message), used, " ");
    used = append_number(message, sizeof(message), used, pointer_buttons);
    message[used] = 0;
    (void)send_text(client_pid, message);
}
static void poll_input(void) {
    struct orion_input_event events[64];
    if (keyboard_fd >= 0) {
        ssize_t amount;
        while ((amount = read(keyboard_fd, events, sizeof(events))) > 0) {
            size_t count = (size_t)amount / sizeof(events[0]);
            for (size_t i = 0; i < count; ++i) {
                if (client_pid) send_key_event(&events[i]);
                else if (events[i].type == ORION_INPUT_EVENT_KEY && events[i].value && events[i].code == 1) close_requested = 1;
            }
        }
    }
    if (mouse_fd >= 0) {
        uint32_t old_x = pointer_x;
        uint32_t old_y = pointer_y;
        uint32_t last_sent_x = pointer_x;
        uint32_t last_sent_y = pointer_y;
        uint32_t last_sent_buttons = pointer_buttons;
        int sent_button_change = 0;
        ssize_t amount;
        while ((amount = read(mouse_fd, events, sizeof(events))) > 0) {
            size_t count = (size_t)amount / sizeof(events[0]);
            for (size_t i = 0; i < count; ++i) {
                if (events[i].type != ORION_INPUT_EVENT_MOUSE) continue;
                int64_t next_x = (int64_t)pointer_x + events[i].x;
                int64_t next_y = (int64_t)pointer_y + events[i].y;
                if (next_x < 0) next_x = 0;
                if (next_y < 0) next_y = 0;
                if (next_x >= screen.width) next_x = screen.width - 1;
                if (next_y >= screen.height) next_y = screen.height - 1;
                pointer_x = (uint32_t)next_x;
                pointer_y = (uint32_t)next_y;
                int buttons_changed = events[i].buttons != pointer_buttons;
                pointer_buttons = events[i].buttons;
                if (buttons_changed) {
                    send_mouse_event();
                    last_sent_x = pointer_x;
                    last_sent_y = pointer_y;
                    last_sent_buttons = pointer_buttons;
                    sent_button_change = 1;
                }
            }
        }
        int moved = pointer_x != old_x || pointer_y != old_y;
        if (moved) {
            uint32_t vertical_distance = pointer_y > old_y ? pointer_y - old_y : old_y - pointer_y;
            if (vertical_distance <= 16) {
                uint32_t top = pointer_y < old_y ? pointer_y : old_y;
                uint32_t bottom = pointer_y > old_y ? pointer_y : old_y;
                uint64_t height = (uint64_t)bottom - top + 16;
                (void)render_screen_region(0, top, screen.width, height > UINT32_MAX ? UINT32_MAX : (uint32_t)height);
            } else {
                (void)render_screen_region(0, old_y, screen.width, 16);
                (void)render_screen_region(0, pointer_y, screen.width, 16);
            }
            if (!sent_button_change || pointer_x != last_sent_x || pointer_y != last_sent_y ||
                pointer_buttons != last_sent_buttons) send_mouse_event();
        }
    }
}
static void reply_error(uint64_t sequence) {
    (void)send_reply(sequence, 0);
}
static void handle_command(uint64_t sender, char *message) {
    if (sender != client_pid || !client_pid) return;
    const char *cursor = message;
    char sequence_token[32];
    char command[32];
    if (!parse_token(&cursor, sequence_token, sizeof(sequence_token)) || sequence_token[0] != 'C') return;
    const char *sequence_cursor = sequence_token + 1;
    uint64_t sequence = 0;
    if (parse_number(&sequence_cursor, &sequence) != 0 || *sequence_cursor ||
        !parse_token(&cursor, command, sizeof(command))) return;
    uint64_t first = 0;
    uint64_t second = 0;
    uint64_t third = 0;
    uint64_t fourth = 0;
    if (strcmp(command, "CREATE") == 0) {
        if (parse_number(&cursor, &first) != 0 || parse_number(&cursor, &second) != 0 ||
            !first || !second || first > screen.width || second > screen.height || first > surface->surface_width || second > surface->surface_height) {
            reply_error(sequence);
            return;
        }
        window_width = (uint32_t)first;
        window_height = (uint32_t)second;
        restore_width = window_width;
        restore_height = window_height;
        window_created = 1;
        window_minimized = 0;
        window_fullscreen = 0;
        surface->window_width = window_width;
        surface->window_height = window_height;
        (void)render_region(0, 0, screen.width, screen.height, 1);
        (void)send_reply(sequence, 1);
        return;
    }
    if (!window_created) {
        reply_error(sequence);
        return;
    }
    if (strcmp(command, "RESIZE") == 0) {
        if (parse_number(&cursor, &first) != 0 || parse_number(&cursor, &second) != 0 ||
            !first || !second || first > screen.width || second > screen.height || first > surface->surface_width || second > surface->surface_height) {
            reply_error(sequence);
            return;
        }
        window_width = restore_width = (uint32_t)first;
        window_height = restore_height = (uint32_t)second;
        window_minimized = 0;
        window_fullscreen = 0;
        surface->window_width = window_width;
        surface->window_height = window_height;
        (void)render_region(0, 0, screen.width, screen.height, 1);
        (void)send_reply(sequence, 1);
        return;
    }
    if (strcmp(command, "MINIMIZE") == 0) {
        window_minimized = 1;
        (void)render_region(0, 0, screen.width, screen.height, 1);
        (void)send_reply(sequence, 1);
        return;
    }
    if (strcmp(command, "RESTORE") == 0) {
        window_minimized = 0;
        (void)render_region(0, 0, screen.width, screen.height, 1);
        (void)send_reply(sequence, 1);
        return;
    }
    if (strcmp(command, "FULLSCREEN") == 0) {
        if (parse_number(&cursor, &first) != 0 || first > 1) {
            reply_error(sequence);
            return;
        }
        if (first && !window_fullscreen) {
            restore_width = window_width;
            restore_height = window_height;
            window_width = screen.width;
            window_height = screen.height;
            window_fullscreen = 1;
        } else if (!first && window_fullscreen) {
            window_width = restore_width;
            window_height = restore_height;
            window_fullscreen = 0;
        }
        window_minimized = 0;
        surface->window_width = window_width;
        surface->window_height = window_height;
        (void)render_region(0, 0, screen.width, screen.height, 1);
        (void)send_reply(sequence, 1);
        return;
    }
    if (strcmp(command, "PRESENT") == 0) {
        if (parse_number(&cursor, &first) != 0 || parse_number(&cursor, &second) != 0 ||
            parse_number(&cursor, &third) != 0 || parse_number(&cursor, &fourth) != 0 ||
            first > UINT32_MAX || second > UINT32_MAX || third > UINT32_MAX || fourth > UINT32_MAX || !third || !fourth) {
            reply_error(sequence);
            return;
        }
        if (!window_minimized) (void)render_region((uint32_t)first, (uint32_t)second, (uint32_t)third, (uint32_t)fourth, 0);
        (void)send_reply(sequence, 1);
        return;
    }
    if (strcmp(command, "CLOSE") == 0) {
        close_requested = 1;
        (void)send_reply(sequence, 1);
        return;
    }
    if (strcmp(command, "RESTART") == 0) {
        restart_client = 1;
        (void)send_reply(sequence, 1);
        return;
    }
    if (strcmp(command, "NO_RESTART") == 0) {
        restart_client = 0;
        (void)send_reply(sequence, 1);
        return;
    }
    reply_error(sequence);
}
static int setup_surface(void) {
    uint64_t pixel_count = (uint64_t)screen.width * screen.height;
    if (!screen.width || !screen.height || pixel_count > (UINT64_MAX - sizeof(struct orion_gui_shared)) / sizeof(uint32_t)) return -1;
    uint64_t bytes = sizeof(struct orion_gui_shared) + pixel_count * sizeof(uint32_t);
    surface_handle = shm_create((size_t)bytes);
    if (surface_handle <= 0) return -1;
    void *mapping = shm_map((orion_shm_handle_t)surface_handle);
    if (mapping == MAP_FAILED) return -1;
    surface = (struct orion_gui_shared *)mapping;
    surface->magic = ORION_GUI_SHARED_MAGIC;
    surface->version = ORION_GUI_SHARED_VERSION;
    surface->surface_width = screen.width;
    surface->surface_height = screen.height;
    surface->stride = screen.width;
    surface->window_width = 0;
    surface->window_height = 0;
    surface->flags = 0;
    return 0;
}
static size_t format_decimal(char *output, size_t capacity, size_t used, uint64_t value) {
    return append_number(output, capacity, used, value);
}
static int launch_client(const char *path, int argc, char **argv) {
    if (!path || !*path) return 0;
    char marker[64];
    size_t used = 0;
    marker[0] = 0;
    used = append_text(marker, sizeof(marker), used, "--orion-gui=");
    used = format_decimal(marker, sizeof(marker), used, (uint64_t)getpid());
    used = append_text(marker, sizeof(marker), used, ",");
    used = format_decimal(marker, sizeof(marker), used, (uint64_t)surface_handle);
    char *arguments[GUI_MAX_CLIENT_ARGUMENTS];
    size_t count = 0;
    arguments[count++] = (char *)path;
    for (int i = 2; i < argc; ++i) {
        if (count + 2 >= GUI_MAX_CLIENT_ARGUMENTS) return -1;
        arguments[count++] = argv[i];
    }
    arguments[count++] = marker;
    arguments[count] = NULL;
    pid_t child = fork();
    if (child < 0) return -1;
    if (child == 0) {
        execve(path, arguments, NULL);
        puts("orion-gui: cannot execute client process");
        exit(127);
    }
    client_pid = (uint64_t)child;
    return 0;
}
static void drain_input(void) {
    struct orion_input_event events[16];
    if (keyboard_fd >= 0) while (read(keyboard_fd, events, sizeof(events)) > 0) { }
    if (mouse_fd >= 0) while (read(mouse_fd, events, sizeof(events)) > 0) { }
}
static void cleanup(void) {
    (void)ioctl(framebuffer_fd, ORION_FB_IOCTL_ENABLE, NULL);
    if (keyboard_fd >= 0) close(keyboard_fd);
    if (mouse_fd >= 0) close(mouse_fd);
    if (framebuffer_fd >= 0) close(framebuffer_fd);
    if (surface_handle > 0) (void)shm_close((orion_shm_handle_t)surface_handle);
}
int main(int argc, char **argv) {
    if (argc > 1 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        puts("orion-gui - minimal graphics server\nUsage: orion-gui [client-path [arguments...]]");
        return 0;
    }
    if (argc > 1 && argv[1][0] != '/') {
        puts("orion-gui: client path must be absolute");
        return 1;
    }
    if (geteuid() == 0 || getegid() != ORION_VIDEO_GID) {
        puts("orion-gui: requires a non-root process in the video group");
        return 1;
    }
    framebuffer_fd = open("/dev/fb0", O_RDWR);
    if (framebuffer_fd < 0 || ioctl(framebuffer_fd, ORION_FB_IOCTL_GET_INFO, &screen) != 0) {
        puts("orion-gui: framebuffer is unavailable");
        cleanup();
        return 1;
    }
    if (!screen.width || !screen.height || !screen.pitch ||
        (screen.bits_per_pixel != 8 && screen.bits_per_pixel != 15 && screen.bits_per_pixel != 16 &&
         screen.bits_per_pixel != 24 && screen.bits_per_pixel != 32)) {
        puts("orion-gui: unsupported framebuffer format");
        cleanup();
        return 1;
    }
    keyboard_fd = open(ORION_INPUT_KEYBOARD_PATH, O_RDONLY | O_NONBLOCK);
    mouse_fd = open(ORION_INPUT_MOUSE_PATH, O_RDONLY | O_NONBLOCK);
    pointer_x = screen.width / 2;
    pointer_y = screen.height / 2;
    if (ioctl(framebuffer_fd, ORION_FB_IOCTL_DISABLE, NULL) != 0 || setup_surface() != 0) {
        puts("orion-gui: cannot initialize graphics resources");
        cleanup();
        return 1;
    }
    (void)render_region(0, 0, screen.width, screen.height, 1);
    drain_input();
    if (argc > 1 && launch_client(argv[1], argc, argv) != 0) {
        puts("orion-gui: cannot start client process");
        cleanup();
        return 1;
    }
    for (;;) {
        poll_input();
        char message[ORION_GUI_MAX_MESSAGE];
        uint64_t sender = 0;
        long amount = orion_ipc_try_receive(0, message, sizeof(message), &sender);
        if (amount > 0) {
            message[sizeof(message) - 1] = 0;
            handle_command(sender, message);
        }
        if (client_pid) {
            int status = 0;
            pid_t waited = wait4((pid_t)client_pid, &status, 1, NULL);
            if (waited == (pid_t)client_pid) {
                if (restart_client && argc > 1) {
                    restart_client = 0;
                    close_requested = 0;
                    window_created = 0;
                    window_minimized = 0;
                    window_fullscreen = 0;
                    client_pid = 0;
                    (void)render_region(0, 0, screen.width, screen.height, 1);
                    if (launch_client(argv[1], argc, argv) != 0) break;
                } else break;
            }
        } else if (close_requested) {
            break;
        }
        sched_yield();
    }
    if (client_pid) {
        int status = 0;
        (void)wait4((pid_t)client_pid, &status, 0, NULL);
    }
    cleanup();
    return 0;
}

#include "framebuffer.h"
#include "font8x16.h"
#include "mb2.h"
#include "paging.h"
#include "../mm/vmm.h"
#include <stdint.h>
#define FRAMEBUFFER_KERNEL_BASE 0xFFFF800000000000ULL
#define CONSOLE_FONT_WIDTH 8
#define CONSOLE_FONT_HEIGHT 16
static struct orion_fb_info framebuffer_info;
static volatile uint8_t *framebuffer_memory;
static uint64_t framebuffer_size;
static int framebuffer_ready;
static int display_active;
static uint32_t console_column;
static uint32_t console_row;
static int supported_bpp(uint8_t bpp) {
    return bpp == 8 || bpp == 15 || bpp == 16 || bpp == 24 || bpp == 32;
}
static uint32_t scale_component(uint8_t value, uint32_t size) {
    if (!size) return 0;
    uint64_t maximum = (1ULL << size) - 1;
    return (uint32_t)(((uint64_t)value * maximum + 127) / 255);
}
static uint32_t console_color(uint8_t red, uint8_t green, uint8_t blue) {
    if (!framebuffer_info.type) return (red || green || blue) ? 0x0F : 0;
    return (scale_component(red, framebuffer_info.red_mask_size) << framebuffer_info.red_field_position) |
           (scale_component(green, framebuffer_info.green_mask_size) << framebuffer_info.green_field_position) |
           (scale_component(blue, framebuffer_info.blue_mask_size) << framebuffer_info.blue_field_position);
}
static void console_pixel(uint32_t x, uint32_t y, uint32_t color) {
    if (x >= framebuffer_info.width || y >= framebuffer_info.height) return;
    uint32_t bytes_per_pixel = (framebuffer_info.bits_per_pixel + 7) / 8;
    uint64_t offset = (uint64_t)y * framebuffer_info.pitch + (uint64_t)x * bytes_per_pixel;
    for (uint32_t i = 0; i < bytes_per_pixel; ++i)
        framebuffer_memory[offset + i] = (uint8_t)(color >> (i * 8));
}
static void console_draw_glyph(uint8_t character) {
    uint32_t origin_x = console_column * CONSOLE_FONT_WIDTH;
    uint32_t origin_y = console_row * CONSOLE_FONT_HEIGHT;
    uint32_t foreground = console_color(255, 255, 255);
    uint32_t background = console_color(0, 0, 0);
    for (uint32_t y = 0; y < CONSOLE_FONT_HEIGHT; ++y) {
        uint8_t bits = orion_font_8x16[character][y];
        for (uint32_t x = 0; x < CONSOLE_FONT_WIDTH; ++x)
            console_pixel(origin_x + x, origin_y + y,
                          (bits & (0x80u >> x)) ? foreground : background);
    }
}
void framebuffer_console_clear(void) {
    if (!framebuffer_ready) return;
    for (uint64_t i = 0; i < framebuffer_size; ++i) framebuffer_memory[i] = 0;
    console_column = 0;
    console_row = 0;
}
static void console_scroll(void) {
    uint32_t visible_height = (framebuffer_info.height / CONSOLE_FONT_HEIGHT) * CONSOLE_FONT_HEIGHT;
    uint32_t rows = framebuffer_info.height / CONSOLE_FONT_HEIGHT;
    if (visible_height <= CONSOLE_FONT_HEIGHT || !rows) {
        framebuffer_console_clear();
        return;
    }
    uint32_t bytes_per_pixel = (framebuffer_info.bits_per_pixel + 7) / 8;
    uint64_t row_bytes = (uint64_t)framebuffer_info.width * bytes_per_pixel;
    for (uint32_t y = CONSOLE_FONT_HEIGHT; y < visible_height; ++y) {
        uint64_t destination = (uint64_t)(y - CONSOLE_FONT_HEIGHT) * framebuffer_info.pitch;
        uint64_t source = (uint64_t)y * framebuffer_info.pitch;
        for (uint64_t x = 0; x < row_bytes; ++x)
            framebuffer_memory[destination + x] = framebuffer_memory[source + x];
    }
    uint32_t background = console_color(0, 0, 0);
    for (uint32_t y = visible_height - CONSOLE_FONT_HEIGHT; y < visible_height; ++y)
        for (uint32_t x = 0; x < framebuffer_info.width; ++x)
            console_pixel(x, y, background);
    console_row = rows - 1;
}
static void console_newline(void) {
    uint32_t rows = framebuffer_info.height / CONSOLE_FONT_HEIGHT;
    console_column = 0;
    ++console_row;
    if (console_row >= rows) console_scroll();
}
static void console_put_visible(uint8_t character) {
    uint32_t columns = framebuffer_info.width / CONSOLE_FONT_WIDTH;
    console_draw_glyph(character);
    ++console_column;
    if (console_column >= columns) console_newline();
}
int framebuffer_init(uint32_t magic, uint32_t info_ptr) {
    struct mb2_framebuffer detected;
    if (mb2_find_framebuffer(magic, info_ptr, &detected) != 1) return -1;
    if (!detected.address || !detected.width || !detected.height || !detected.pitch ||
        !supported_bpp(detected.bits_per_pixel) || detected.type > 1) return -1;
    if (detected.type == 1 && (!detected.red_mask_size || !detected.green_mask_size || !detected.blue_mask_size)) return -1;
    uint64_t minimum_pitch = (uint64_t)detected.width * ((detected.bits_per_pixel + 7) / 8);
    if (detected.pitch < minimum_pitch) return -1;
    if (detected.type == 1 &&
        ((uint16_t)detected.red_field_position + detected.red_mask_size > detected.bits_per_pixel ||
         (uint16_t)detected.green_field_position + detected.green_mask_size > detected.bits_per_pixel ||
         (uint16_t)detected.blue_field_position + detected.blue_mask_size > detected.bits_per_pixel)) return -1;
    framebuffer_size = (uint64_t)detected.pitch * detected.height;
    uint64_t max_physical = PTE_ADDR_MASK | (PAGE_SIZE - 1);
    if (!framebuffer_size || detected.address > max_physical ||
        framebuffer_size - 1 > max_physical - detected.address) return -1;
    uint64_t page_base = detected.address & PAGE_MASK;
    uint64_t page_offset = detected.address - page_base;
    if (framebuffer_size > UINT64_MAX - page_offset) return -1;
    uint64_t map_span = page_offset + framebuffer_size;
    if (map_span > UINT64_MAX - (PAGE_SIZE - 1)) return -1;
    uint64_t mapped_size = (map_span + PAGE_SIZE - 1) & PAGE_MASK;
    if (!mapped_size || mapped_size > 0x0000008000000000ULL) return -1;
    if (vmm_map(FRAMEBUFFER_KERNEL_BASE, page_base, mapped_size,
                PTE_PRESENT | PTE_WRITE | PTE_PCD | PTE_PWT) != 0) return -1;
    framebuffer_memory = (volatile uint8_t *)(FRAMEBUFFER_KERNEL_BASE + page_offset);
    framebuffer_info.width = detected.width;
    framebuffer_info.height = detected.height;
    framebuffer_info.pitch = detected.pitch;
    framebuffer_info.bits_per_pixel = detected.bits_per_pixel;
    framebuffer_info.type = detected.type;
    framebuffer_info.red_field_position = detected.red_field_position;
    framebuffer_info.red_mask_size = detected.red_mask_size;
    framebuffer_info.green_field_position = detected.green_field_position;
    framebuffer_info.green_mask_size = detected.green_mask_size;
    framebuffer_info.blue_field_position = detected.blue_field_position;
    framebuffer_info.blue_mask_size = detected.blue_mask_size;
    framebuffer_info.reserved = 0;
    framebuffer_info.size = framebuffer_size;
    framebuffer_ready = 1;
    display_active = 1;
    framebuffer_console_clear();
    return 0;
}
int framebuffer_available(void) { return framebuffer_ready; }
int framebuffer_get_info(struct orion_fb_info *info) {
    if (!framebuffer_ready || !info) return -1;
    *info = framebuffer_info;
    return 0;
}
int framebuffer_set_active(int enabled) {
    if (!framebuffer_ready) return -1;
    display_active = enabled != 0;
    return 0;
}
int framebuffer_active(void) { return display_active; }
void framebuffer_console_putc(char value) {
    if (!framebuffer_ready || !display_active) return;
    uint32_t columns = framebuffer_info.width / CONSOLE_FONT_WIDTH;
    uint32_t rows = framebuffer_info.height / CONSOLE_FONT_HEIGHT;
    if (!columns || !rows) return;
    uint8_t character = (uint8_t)value;
    if (character == '\n') {
        console_newline();
        return;
    }
    if (character == '\r') {
        console_column = 0;
        return;
    }
    if (character == '\b') {
        if (console_column) --console_column;
        else if (console_row) {
            --console_row;
            console_column = columns - 1;
        } else return;
        console_draw_glyph(' ');
        return;
    }
    if (character == '\t') {
        uint32_t spaces = 4 - (console_column % 4);
        while (spaces--) console_put_visible(' ');
        return;
    }
    console_put_visible(character);
}
int64_t framebuffer_read(uint64_t offset, void *buffer, size_t size) {
    if (!framebuffer_ready || (!buffer && size) || offset > framebuffer_size || size > framebuffer_size - offset) return -1;
    uint8_t *destination = (uint8_t *)buffer;
    for (size_t i = 0; i < size; ++i) destination[i] = framebuffer_memory[offset + i];
    return (int64_t)size;
}
int64_t framebuffer_write(uint64_t offset, const void *buffer, size_t size) {
    if (!framebuffer_ready || (!buffer && size) || offset > framebuffer_size || size > framebuffer_size - offset) return -1;
    const uint8_t *source = (const uint8_t *)buffer;
    for (size_t i = 0; i < size; ++i) framebuffer_memory[offset + i] = source[i];
    return (int64_t)size;
}
int framebuffer_ioctl(unsigned long request, void *argument) {
    if (!framebuffer_ready) return -1;
    if (request == ORION_FB_IOCTL_ENABLE) return framebuffer_set_active(1);
    if (request == ORION_FB_IOCTL_DISABLE) return framebuffer_set_active(0);
    if (request == ORION_FB_IOCTL_GET_INFO) return framebuffer_get_info((struct orion_fb_info *)argument);
    return -1;
}

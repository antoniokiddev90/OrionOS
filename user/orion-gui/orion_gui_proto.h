#ifndef ORION_GUI_PROTO_H
#define ORION_GUI_PROTO_H
#include <stdint.h>
#define ORION_GUI_SHARED_MAGIC 0x4F52474E
#define ORION_GUI_SHARED_VERSION 1
#define ORION_GUI_MAX_MESSAGE 512
#define ORION_GUI_DEFAULT_BACKGROUND 0x0012171D
struct orion_gui_shared {
    uint32_t magic;
    uint32_t version;
    uint32_t surface_width;
    uint32_t surface_height;
    uint32_t stride;
    uint32_t window_width;
    uint32_t window_height;
    uint32_t flags;
    uint32_t pixels[];
};
#endif

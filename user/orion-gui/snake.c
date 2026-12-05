#include "orion_gui.h"
#include <stdio.h>
#include <string.h>
#include <sys/input.h>
#include <unistd.h>
#define SNAKE_CELL 24
#define SNAKE_MAX_CELLS 2048
#define KEY_UP 0x148
#define KEY_DOWN 0x150
#define KEY_LEFT 0x14B
#define KEY_RIGHT 0x14D
struct snake_game {
    int32_t x[SNAKE_MAX_CELLS];
    int32_t y[SNAKE_MAX_CELLS];
    uint32_t length;
    int32_t food_x;
    int32_t food_y;
    int direction;
    int paused;
    int game_over;
    int fullscreen;
    uint32_t columns;
    uint32_t rows;
    uint32_t speed;
    uint32_t score;
    uint64_t random_state;
};
static uint32_t random_next(struct snake_game *game) {
    uint64_t value = game->random_state;
    if (!value) value = 0x9E3779B97F4A7C15ULL;
    value ^= value << 13;
    value ^= value >> 7;
    value ^= value << 17;
    game->random_state = value;
    return (uint32_t)(value >> 16);
}
static void choose_food(struct snake_game *game) {
    for (uint32_t attempt = 0; attempt < 1000; ++attempt) {
        int32_t x = (int32_t)(random_next(game) % game->columns);
        int32_t y = (int32_t)(random_next(game) % game->rows);
        int occupied = 0;
        for (uint32_t i = 0; i < game->length; ++i) {
            if (game->x[i] == x && game->y[i] == y) { occupied = 1; break; }
        }
        if (!occupied) {
            game->food_x = x;
            game->food_y = y;
            return;
        }
    }
    game->food_x = 0;
    game->food_y = 0;
}
static void start_game(struct snake_game *game, uint32_t columns, uint32_t rows) {
    game->columns = columns;
    game->rows = rows;
    game->length = 4;
    game->direction = 0;
    game->paused = 0;
    game->game_over = 0;
    game->score = 0;
    int32_t center_x = (int32_t)(columns / 2);
    int32_t center_y = (int32_t)(rows / 2);
    for (uint32_t i = 0; i < game->length; ++i) {
        game->x[i] = center_x - (int32_t)i;
        game->y[i] = center_y;
    }
    choose_food(game);
}
static void move_snake(struct snake_game *game) {
    if (game->paused || game->game_over) return;
    int32_t next_x = game->x[0];
    int32_t next_y = game->y[0];
    if (game->direction == 0) ++next_x;
    else if (game->direction == 1) ++next_y;
    else if (game->direction == 2) --next_x;
    else --next_y;
    if (next_x < 0 || next_y < 0 || next_x >= (int32_t)game->columns || next_y >= (int32_t)game->rows) {
        game->game_over = 1;
        return;
    }
    int eating = next_x == game->food_x && next_y == game->food_y;
    uint32_t body_length = game->length - (eating ? 0 : 1);
    for (uint32_t i = 0; i < body_length; ++i) {
        if (game->x[i] == next_x && game->y[i] == next_y) {
            game->game_over = 1;
            return;
        }
    }
    if (eating && game->length < SNAKE_MAX_CELLS) ++game->length;
    for (uint32_t i = game->length - 1; i > 0; --i) {
        game->x[i] = game->x[i - 1];
        game->y[i] = game->y[i - 1];
    }
    game->x[0] = next_x;
    game->y[0] = next_y;
    if (eating) {
        ++game->score;
        choose_food(game);
        if (game->length >= game->columns * game->rows) game->game_over = 1;
    }
}
static size_t number_text(char *output, uint32_t value) {
    char reverse[16];
    size_t count = 0;
    do {
        reverse[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value);
    for (size_t i = 0; i < count; ++i) output[i] = reverse[count - 1 - i];
    output[count] = 0;
    return count;
}
static void draw_scene(struct orion_gui_context *gui, struct snake_game *game, uint64_t ticks, int *action) {
    const uint32_t background = 0x0012171D;
    const uint32_t panel = 0x001B242D;
    const uint32_t board = 0x000C1116;
    const uint32_t grid = 0x00172129;
    const uint32_t text = 0x00E8EEF3;
    *action = 0;
    orion_gui_clear(gui, background);
    orion_gui_fill_rect(gui, 0, 0, gui->window_width, 58, panel);
    orion_gui_draw_bitmap_text(gui, 20, 19, "SNAKE", text, 2);
    char score_text[32] = "SCORE ";
    number_text(score_text + 6, game->score);
    orion_gui_draw_bitmap_text(gui, 142, 22, score_text, 0x008EABB9, 1);
    int32_t button_y = 13;
    int32_t button_x = (int32_t)gui->window_width - 244;
    if (orion_gui_button(gui, button_x, button_y, 74, 32, game->paused ? "RESUME" : "PAUSE", game->paused)) *action = 1;
    if (orion_gui_button(gui, button_x + 80, button_y, 74, 32, "NEW", 0) && !*action) *action = 2;
    if (orion_gui_button(gui, button_x + 160, button_y, 70, 32, "QUIT", 0) && !*action) *action = 3;
    uint32_t board_x = 20;
    uint32_t board_y = 70;
    uint32_t board_width = game->columns * SNAKE_CELL;
    uint32_t board_height = game->rows * SNAKE_CELL;
    orion_gui_fill_rect(gui, (int32_t)board_x, (int32_t)board_y, board_width, board_height, board);
    for (uint32_t column = 0; column <= game->columns; ++column) {
        int32_t x = (int32_t)(board_x + column * SNAKE_CELL);
        orion_gui_draw_line(gui, x, (int32_t)board_y, x, (int32_t)(board_y + board_height), grid);
    }
    for (uint32_t row = 0; row <= game->rows; ++row) {
        int32_t y = (int32_t)(board_y + row * SNAKE_CELL);
        orion_gui_draw_line(gui, (int32_t)board_x, y, (int32_t)(board_x + board_width), y, grid);
    }
    orion_gui_draw_rect(gui, (int32_t)board_x - 1, (int32_t)board_y - 1, board_width + 2, board_height + 2, 0x0035414C);
    uint32_t food_x = board_x + (uint32_t)game->food_x * SNAKE_CELL;
    uint32_t food_y = board_y + (uint32_t)game->food_y * SNAKE_CELL;
    orion_gui_fill_rect(gui, (int32_t)food_x + 5, (int32_t)food_y + 5, SNAKE_CELL - 10, SNAKE_CELL - 10, 0x00F16E65);
    orion_gui_fill_rect(gui, (int32_t)food_x + 9, (int32_t)food_y + 3, 6, 3, 0x00F7B66D);
    for (uint32_t i = game->length; i > 0; --i) {
        uint32_t segment_x = board_x + (uint32_t)game->x[i - 1] * SNAKE_CELL;
        uint32_t segment_y = board_y + (uint32_t)game->y[i - 1] * SNAKE_CELL;
        uint32_t color = i == 1 ? 0x00B9F2D3 : 0x005CCF9A;
        orion_gui_fill_rect(gui, (int32_t)segment_x + 3, (int32_t)segment_y + 3, SNAKE_CELL - 6, SNAKE_CELL - 6, color);
    }
    uint32_t footer_y = gui->window_height - 44;
    if (orion_gui_button(gui, 20, (int32_t)footer_y, 84, 30, game->paused ? "RESUME" : "PAUSE", game->paused) && !*action) *action = 1;
    if (orion_gui_button(gui, 112, (int32_t)footer_y, 76, 30, "RESTART", 0) && !*action) *action = 2;
    if (orion_gui_button(gui, 196, (int32_t)footer_y, 70, 30, "QUIT", 0) && !*action) *action = 3;
    orion_gui_draw_bitmap_text(gui, 286, (int32_t)footer_y + 8, "SPEED", 0x008EABB9, 1);
    game->speed = (uint32_t)orion_gui_slider(gui, 344, (int32_t)footer_y + 3, 140, 4, 18, (int)game->speed, 0x005CCF9A);
    orion_gui_draw_bitmap_text(gui, 496, (int32_t)footer_y + 8, "ARROWS / WASD", 0x008EABB9, 1);
    if (game->game_over) {
        uint32_t box_width = 260;
        uint32_t box_height = 88;
        int32_t box_x = (int32_t)(gui->window_width - box_width) / 2;
        int32_t box_y = (int32_t)(gui->window_height - box_height) / 2;
        orion_gui_fill_rect(gui, box_x, box_y, box_width, box_height, 0x00232D38);
        orion_gui_draw_rect(gui, box_x, box_y, box_width, box_height, 0x0046525E);
        orion_gui_draw_bitmap_text(gui, box_x + 30, box_y + 18, "GAME OVER", 0x00F16E65, 2);
        orion_gui_draw_bitmap_text(gui, box_x + 30, box_y + 56, "PRESS NEW OR SPACE", text, 1);
    } else if (game->paused) {
        orion_gui_draw_bitmap_text(gui, 24, 60, "PAUSED", 0x008EABB9, 1);
    }
    (void)ticks;
    (void)orion_gui_present(gui, 0, 0, gui->window_width, gui->window_height);
}
static void update_direction(struct snake_game *game, uint16_t key) {
    if ((key == KEY_UP || key == 17) && game->direction != 1) game->direction = 3;
    else if ((key == KEY_DOWN || key == 31) && game->direction != 3) game->direction = 1;
    else if ((key == KEY_LEFT || key == 30) && game->direction != 0) game->direction = 2;
    else if ((key == KEY_RIGHT || key == 32) && game->direction != 2) game->direction = 0;
}
int main(int argc, char **argv) {
    struct orion_gui_context gui;
    if (orion_gui_connect_from_args(&gui, argc, argv) != 0) {
        puts("snake: cannot connect to the graphics server");
        return 1;
    }
    if (gui.surface_width < 480 || gui.surface_height < 360) {
        puts("snake: display is too small");
        (void)orion_gui_close(&gui);
        return 1;
    }
    uint32_t window_width = gui.surface_width < 720 ? gui.surface_width : 720;
    uint32_t window_height = gui.surface_height < 560 ? gui.surface_height : 560;
    if (orion_gui_create_window(&gui, "Snake", window_width, window_height) != 0) {
        puts("snake: cannot create a window");
        (void)orion_gui_close(&gui);
        return 1;
    }
    struct snake_game game;
    memset(&game, 0, sizeof(game));
    game.speed = 10;
    game.random_state = getticks() ^ ((uint64_t)getpid() << 32);
    uint32_t columns = (gui.window_width - 40) / SNAKE_CELL;
    uint32_t rows = (gui.window_height - 140) / SNAKE_CELL;
    if (columns * rows > SNAKE_MAX_CELLS) rows = SNAKE_MAX_CELLS / columns;
    start_game(&game, columns, rows);
    uint64_t last_step = getticks();
    int redraw = 1;
    while (gui.connected) {
        struct orion_gui_event event;
        int event_result;
        while ((event_result = orion_gui_poll_event(&gui, &event)) > 0) {
            if (event.type == ORION_GUI_EVENT_KEY && event.value) {
                if (event.code == 1) {
                    (void)orion_gui_close(&gui);
                    return 0;
                }
                if (event.code == 57) {
                    if (game.game_over) start_game(&game, game.columns, game.rows);
                    else game.paused = !game.paused;
                    redraw = 1;
                } else if (event.code == 0x57) {
                    game.fullscreen = !game.fullscreen;
                    if (orion_gui_set_fullscreen(&gui, game.fullscreen) == 0) {
                        columns = (gui.window_width - 40) / SNAKE_CELL;
                        rows = (gui.window_height - 140) / SNAKE_CELL;
                        if (columns * rows > SNAKE_MAX_CELLS) rows = SNAKE_MAX_CELLS / columns;
                        start_game(&game, columns, rows);
                        redraw = 1;
                    }
                } else {
                    int previous_direction = game.direction;
                    update_direction(&game, event.code);
                    if (previous_direction != game.direction) redraw = 1;
                    if (event.code == 25 && !game.game_over) { game.paused = !game.paused; redraw = 1; }
                }
            }
        }
        uint64_t now = getticks();
        if (now - last_step >= game.speed) {
            last_step = now;
            if (!game.paused && !game.game_over) {
                move_snake(&game);
                redraw = 1;
            }
        }
        if (redraw) {
            int action = 0;
            draw_scene(&gui, &game, now, &action);
            if (action == 1) game.paused = !game.paused;
            else if (action == 2) start_game(&game, game.columns, game.rows);
            else if (action == 3) {
                (void)orion_gui_close(&gui);
                return 0;
            }
            redraw = 0;
        }
        sched_yield();
    }
    return 0;
}

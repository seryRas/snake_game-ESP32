#include "snake.h"
#include "display.h"

#include "esp_random.h"
#include "esp_log.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "snake";

#define GRID_W              DISPLAY_WIDTH
#define GRID_H              DISPLAY_HEIGHT
#define MAX_SNAKE_LEN       (GRID_W * GRID_H)

#define SNAKE_MIN_LEN       5
#define SNAKE_START_LEN     5

#define POISON_RELOCATE_STEPS   22

#define NUM_SPEED_LEVELS    4
static const uint32_t SPEED_STEP_MS[NUM_SPEED_LEVELS] = { 290, 220, 160, 110 };

typedef enum {
    DIR_UP = 0,
    DIR_RIGHT = 1,
    DIR_DOWN = 2,
    DIR_LEFT = 3
} dir_t;

typedef struct {
    int8_t x;
    int8_t y;
} point_t;

typedef enum {
    STATE_MENU = 0,
    STATE_READY,
    STATE_PLAYING,
    STATE_PAUSED,
    STATE_GAME_OVER,
    STATE_VICTORY
} game_state_t;

typedef struct {
    game_state_t state;
    uint32_t state_time_ms;
    uint32_t global_time_ms;

    int speed_idx;

    point_t body[MAX_SNAKE_LEN];
    int len;
    dir_t dir;

    dir_t dir_queue[2];
    int dir_queue_len;

    point_t good_apple;
    bool has_good_apple;

    point_t poison_apple;
    bool has_poison_apple;
    int poison_step_cnt;

    int score;
    uint32_t step_accum_ms;

    uint32_t eat_fx_ms;
    uint32_t poison_fx_ms;
    point_t last_fx_pos;
} snake_game_t;

static snake_game_t g;

static uint8_t tri_wave(uint32_t time_ms, uint32_t period_ms, uint8_t min_val, uint8_t max_val) {
    if (period_ms == 0 || max_val <= min_val) return max_val;
    uint32_t phase = time_ms % period_ms;
    uint32_t half = period_ms / 2;
    uint32_t num = (phase < half) ? phase : (period_ms - phase);
    uint32_t span = (uint32_t)(max_val - min_val);
    return (uint8_t)(min_val + (num * span) / half);
}

static rgb12_t hsv_to_rgb12(uint8_t h, uint8_t s, uint8_t v) {
    if (s == 0) {
        return display_rgb8(v, v, v);
    }
    uint8_t region = h / 43;
    uint8_t rem = (uint8_t)((h - (region * 43)) * 6);

    uint8_t p = (uint8_t)(((uint16_t)v * (255 - s)) >> 8);
    uint8_t q = (uint8_t)(((uint16_t)v * (255 - (((uint16_t)s * rem) >> 8))) >> 8);
    uint8_t t = (uint8_t)(((uint16_t)v * (255 - (((uint16_t)s * (255 - rem)) >> 8))) >> 8);

    switch (region) {
        case 0:  return display_rgb8(v, t, p);
        case 1:  return display_rgb8(q, v, p);
        case 2:  return display_rgb8(p, v, t);
        case 3:  return display_rgb8(p, q, v);
        case 4:  return display_rgb8(t, p, v);
        default: return display_rgb8(v, p, q);
    }
}

static dir_t turn_left(dir_t d) {
    return (dir_t)(((int)d + 3) & 3);
}

static dir_t turn_right(dir_t d) {
    return (dir_t)(((int)d + 1) & 3);
}

static point_t step_point(point_t p, dir_t d) {
    switch (d) {
        case DIR_UP:    p.y -= 1; break;
        case DIR_DOWN:  p.y += 1; break;
        case DIR_LEFT:  p.x -= 1; break;
        case DIR_RIGHT: p.x += 1; break;
    }
    return p;
}

static bool is_cell_on_snake(int x, int y, int check_len) {
    for (int i = 0; i < check_len; ++i) {
        if (g.body[i].x == x && g.body[i].y == y) {
            return true;
        }
    }
    return false;
}

static bool spawn_item(point_t *out, bool avoid_front_of_head) {
    point_t free_cells[MAX_SNAKE_LEN];
    int count = 0;

    point_t ahead1 = step_point(g.body[0], g.dir);
    point_t ahead2 = step_point(ahead1, g.dir);

    for (int y = 0; y < GRID_H; ++y) {
        for (int x = 0; x < GRID_W; ++x) {
            if (is_cell_on_snake(x, y, g.len)) continue;
            if (g.has_good_apple && g.good_apple.x == x && g.good_apple.y == y) continue;
            if (g.has_poison_apple && g.poison_apple.x == x && g.poison_apple.y == y) continue;

            if (avoid_front_of_head) {
                if ((x == ahead1.x && y == ahead1.y) || (x == ahead2.x && y == ahead2.y)) {
                    continue;
                }
            }
            free_cells[count++] = (point_t){ (int8_t)x, (int8_t)y };
        }
    }

    if (count == 0) {

        if (avoid_front_of_head) {
            return spawn_item(out, false);
        }
        return false;
    }

    uint32_t idx = esp_random() % (uint32_t)count;
    *out = free_cells[idx];
    return true;
}

static void queue_relative_turn(bool right) {
    if (g.dir_queue_len >= 2) {
        return;
    }
    dir_t last_planned = (g.dir_queue_len > 0) ? g.dir_queue[g.dir_queue_len - 1] : g.dir;
    g.dir_queue[g.dir_queue_len++] = right ? turn_right(last_planned) : turn_left(last_planned);
}

static void update_score_from_len(void) {
    g.score = (g.len > SNAKE_START_LEN) ? (g.len - SNAKE_START_LEN) : 0;
}

static void enter_state(game_state_t next) {
    g.state = next;
    g.state_time_ms = 0;
}

static void start_new_game(void) {
    g.len = SNAKE_START_LEN;
    g.dir = DIR_RIGHT;
    g.dir_queue_len = 0;
    g.score = 0;
    g.step_accum_ms = 0;
    g.eat_fx_ms = 0;
    g.poison_fx_ms = 0;

    for (int i = 0; i < g.len; ++i) {
        g.body[i] = (point_t){ (int8_t)(5 - i), 3 };
    }

    g.has_good_apple = false;
    g.has_poison_apple = false;
    g.has_good_apple = spawn_item(&g.good_apple, false);
    g.has_poison_apple = spawn_item(&g.poison_apple, true);
    g.poison_step_cnt = 0;

    ESP_LOGI(TAG, "New game started (speed=%d, step=%lums)",
             g.speed_idx + 1, (unsigned long)SPEED_STEP_MS[g.speed_idx]);
    enter_state(STATE_READY);
}

static void handle_turn_buttons(uint8_t pressed_mask) {
    bool left  = (pressed_mask & BTN_BIT(BTN_LEFT)) != 0;
    bool right = (pressed_mask & BTN_BIT(BTN_RIGHT)) != 0;
    if (left && !right) {
        queue_relative_turn(false);
    } else if (right && !left) {
        queue_relative_turn(true);
    }
}

static void step_snake(void) {

    if (g.dir_queue_len > 0) {
        g.dir = g.dir_queue[0];
        g.dir_queue[0] = g.dir_queue[1];
        g.dir_queue_len--;
    }

    point_t next_head = step_point(g.body[0], g.dir);

    if (next_head.x < 0 || next_head.x >= GRID_W || next_head.y < 0 || next_head.y >= GRID_H) {
        update_score_from_len();
        ESP_LOGI(TAG, "Wall collision! Score=%d, len=%d", g.score, g.len);
        enter_state(STATE_GAME_OVER);
        return;
    }

    bool eating_good   = g.has_good_apple   && (next_head.x == g.good_apple.x   && next_head.y == g.good_apple.y);
    bool eating_poison = g.has_poison_apple && (next_head.x == g.poison_apple.x && next_head.y == g.poison_apple.y);

    int check_len = eating_good ? g.len : (g.len - 1);
    if (is_cell_on_snake(next_head.x, next_head.y, check_len)) {
        update_score_from_len();
        ESP_LOGI(TAG, "Self collision! Score=%d, len=%d", g.score, g.len);
        enter_state(STATE_GAME_OVER);
        return;
    }

    int new_len = g.len;
    if (eating_good && new_len < MAX_SNAKE_LEN) {
        new_len++;
    }
    for (int i = new_len - 1; i > 0; --i) {
        g.body[i] = g.body[i - 1];
    }
    g.body[0] = next_head;
    g.len = new_len;

    if (eating_good) {
        update_score_from_len();
        g.eat_fx_ms = 360;
        g.last_fx_pos = next_head;
        g.has_good_apple = false;

        ESP_LOGI(TAG, "Ate blue apple! Score=%d, len=%d", g.score, g.len);

        if (g.len >= MAX_SNAKE_LEN) {
            enter_state(STATE_VICTORY);
            return;
        }
        g.has_good_apple = spawn_item(&g.good_apple, false);
        if (!g.has_good_apple) {
            enter_state(STATE_VICTORY);
            return;
        }

        if (!g.has_poison_apple) {
            g.has_poison_apple = spawn_item(&g.poison_apple, true);
            g.poison_step_cnt = 0;
        }
    } else if (eating_poison) {
        g.len--;
        update_score_from_len();
        g.poison_fx_ms = 420;
        g.last_fx_pos = next_head;
        g.has_poison_apple = false;
        g.poison_step_cnt = 0;

        ESP_LOGI(TAG, "Ate red poisoned apple! Score=%d, len=%d", g.score, g.len);

        if (g.len < SNAKE_MIN_LEN) {
            ESP_LOGI(TAG, "Length dropped below %d -> Game Over! Score=%d", SNAKE_MIN_LEN, g.score);
            enter_state(STATE_GAME_OVER);
            return;
        }
        g.has_poison_apple = spawn_item(&g.poison_apple, true);
    } else {

        g.poison_step_cnt++;
        if (g.poison_step_cnt >= POISON_RELOCATE_STEPS) {
            g.poison_step_cnt = 0;
            g.has_poison_apple = false;
            g.has_poison_apple = spawn_item(&g.poison_apple, true);
        }
    }
}

static void render_board(bool dimmed) {
    uint8_t dim_div = dimmed ? 4 : 1;

    if (!dimmed && (g.eat_fx_ms > 0 || g.poison_fx_ms > 0)) {
        bool is_poison = (g.poison_fx_ms > 0);
        uint32_t fx_t = is_poison ? g.poison_fx_ms : g.eat_fx_ms;
        uint8_t intensity = (uint8_t)((fx_t * 110u) / (is_poison ? 420u : 360u));
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0) continue;
                rgb12_t glow = is_poison
                    ? display_rgb8(intensity, 0, 0)
                    : display_rgb8(0, intensity / 3, intensity);
                display_set_pixel(g.last_fx_pos.x + dx, g.last_fx_pos.y + dy, glow);
            }
        }
    }

    if (g.has_good_apple) {
        uint8_t pulse = tri_wave(g.global_time_ms, 900, 110, 255);
        uint8_t b = (uint8_t)(pulse / dim_div);
        uint8_t gr = (uint8_t)(((uint16_t)pulse * 35u / 255u) / dim_div);
        display_set_pixel(g.good_apple.x, g.good_apple.y, display_rgb8(0, gr, b));
    }

    if (g.has_poison_apple) {
        uint8_t pulse = tri_wave(g.global_time_ms, 460, 70, 255);
        uint8_t r = (uint8_t)(pulse / dim_div);
        display_set_pixel(g.poison_apple.x, g.poison_apple.y, display_rgb8(r, 0, 0));
    }

    for (int i = g.len - 1; i >= 0; --i) {
        uint8_t r, gr, b;
        if (i == 0) {

            if (!dimmed && g.poison_fx_ms > 200) {
                r = 255; gr = 50; b = 30;
            } else if (!dimmed && g.eat_fx_ms > 180) {
                r = 120; gr = 255; b = 255;
            } else {
                r = 150; gr = 255; b = 90;
            }
        } else {

            int denom = (g.len > 2) ? (g.len - 1) : 1;
            uint16_t pos = (uint16_t)((i * 255) / denom);
            r  = (uint8_t)(25 - (pos * 25) / 255);
            gr = (uint8_t)(245 - (pos * 170) / 255);
            b  = 0;

            if (!dimmed && g.eat_fx_ms > 0) {
                int wave_idx = (int)(((360 - g.eat_fx_ms) * (uint32_t)g.len) / 360u);
                if (i == wave_idx || i == wave_idx + 1) {
                    gr = 255;
                    b  = 190;
                }
            }
        }
        display_set_pixel(g.body[i].x, g.body[i].y,
                          display_rgb8(r / dim_div, gr / dim_div, b / dim_div));
    }
}

static void render_menu(void) {
    display_clear();

    rgb12_t spd_color;
    switch (g.speed_idx) {
        case 0:  spd_color = display_rgb8(40, 255, 80);  break;
        case 1:  spd_color = display_rgb8(255, 220, 0);  break;
        case 2:  spd_color = display_rgb8(255, 95, 0);   break;
        default: spd_color = display_rgb8(255, 20, 20);  break;
    }

    uint8_t arr_v = tri_wave(g.global_time_ms, 800, 50, 180);
    rgb12_t arr_col = display_rgb8(arr_v, arr_v, arr_v);
    display_set_pixel(2, 3, arr_col);
    display_set_pixel(3, 2, arr_col);
    display_set_pixel(3, 4, arr_col);

    display_set_pixel(13, 3, arr_col);
    display_set_pixel(12, 2, arr_col);
    display_set_pixel(12, 4, arr_col);

    display_draw_digit4x5(6, 1, g.speed_idx + 1, spd_color);

    for (int i = 0; i < NUM_SPEED_LEVELS; ++i) {
        rgb12_t dot = (i <= g.speed_idx) ? spd_color : display_rgb8(35, 35, 45);
        display_set_pixel(3 + i * 3, GRID_H - 1, dot);
    }
}

static void render_paused(void) {
    display_clear();
    render_board(true);

    uint8_t v = tri_wave(g.global_time_ms, 900, 90, 255);
    rgb12_t col = display_rgb8(v, v, 255);
    for (int y = 2; y <= 5; ++y) {
        display_set_pixel(5, y, col);
        display_set_pixel(6, y, col);
        display_set_pixel(9, y, col);
        display_set_pixel(10, y, col);
    }
}

static void render_game_over(void) {
    display_clear();

    if (g.state_time_ms < 1100) {
        bool flash = ((g.state_time_ms / 110) % 2) == 0;
        int vanished = (int)((g.state_time_ms * (uint32_t)(g.len + 1)) / 1100u);

        for (int i = vanished; i < g.len; ++i) {
            rgb12_t c = flash ? display_rgb8(255, 25, 0) : display_rgb8(160, 40, 0);
            display_set_pixel(g.body[i].x, g.body[i].y, c);
        }

        if (g.state_time_ms < 350) {
            uint8_t br = (uint8_t)(((350 - g.state_time_ms) * 180u) / 350u);
            rgb12_t border = display_rgb8(br, 0, 0);
            for (int x = 0; x < GRID_W; ++x) {
                display_set_pixel(x, 0, border);
                display_set_pixel(x, GRID_H - 1, border);
            }
            for (int y = 0; y < GRID_H; ++y) {
                display_set_pixel(0, y, border);
                display_set_pixel(GRID_W - 1, y, border);
            }
        }
        return;
    }

    uint8_t num_v = tri_wave(g.global_time_ms, 1000, 170, 255);
    display_draw_number_centered(2, g.score, display_rgb8(num_v, (uint8_t)(num_v * 200 / 255), 40));
}

static void render_victory(void) {
    display_clear();
    if (g.state_time_ms < 2000) {
        for (int y = 0; y < GRID_H; ++y) {
            for (int x = 0; x < GRID_W; ++x) {
                uint8_t hue = (uint8_t)((g.global_time_ms / 8 + (uint32_t)(x * 12 + y * 16)) & 0xFF);
                display_set_pixel(x, y, hsv_to_rgb12(hue, 240, 220));
            }
        }
    } else {
        display_draw_number_centered(2, g.score, display_rgb8(80, 255, 160));
    }
}

void snake_init(void) {
    memset(&g, 0, sizeof(g));
    g.speed_idx = 1;
    enter_state(STATE_MENU);
    ESP_LOGI(TAG, "Snake initialized -> MENU");
}

void snake_tick(uint32_t dt_ms, const button_events_t *ev) {
    g.global_time_ms += dt_ms;
    g.state_time_ms  += dt_ms;

    if (g.eat_fx_ms > dt_ms)    g.eat_fx_ms -= dt_ms;    else g.eat_fx_ms = 0;
    if (g.poison_fx_ms > dt_ms) g.poison_fx_ms -= dt_ms; else g.poison_fx_ms = 0;

    switch (g.state) {
        case STATE_MENU:
            if (ev->pressed_mask & BTN_BIT(BTN_LEFT)) {
                g.speed_idx = (g.speed_idx + NUM_SPEED_LEVELS - 1) % NUM_SPEED_LEVELS;
                ESP_LOGI(TAG, "Menu speed -> %d", g.speed_idx + 1);
            } else if (ev->pressed_mask & BTN_BIT(BTN_RIGHT)) {
                g.speed_idx = (g.speed_idx + 1) % NUM_SPEED_LEVELS;
                ESP_LOGI(TAG, "Menu speed -> %d", g.speed_idx + 1);
            } else if (ev->pressed_mask & BTN_BIT(BTN_PAUSE)) {
                start_new_game();
            }
            render_menu();
            break;

        case STATE_READY:
            if (ev->pressed_mask & BTN_BIT(BTN_MENU)) {
                enter_state(STATE_MENU);
                render_menu();
                break;
            }

            handle_turn_buttons(ev->pressed_mask);
            if (g.state_time_ms >= 650 || (ev->pressed_mask & (BTN_BIT(BTN_LEFT) | BTN_BIT(BTN_RIGHT)))) {
                enter_state(STATE_PLAYING);
            }
            display_clear();
            render_board(false);

            if (((g.state_time_ms / 120) % 2) == 0) {
                display_set_pixel(g.body[0].x, g.body[0].y, display_rgb8(255, 255, 255));
            }
            break;

        case STATE_PLAYING:
            if (ev->pressed_mask & BTN_BIT(BTN_MENU)) {
                ESP_LOGI(TAG, "Back to MENU");
                enter_state(STATE_MENU);
                render_menu();
                break;
            }
            if (ev->pressed_mask & BTN_BIT(BTN_PAUSE)) {
                enter_state(STATE_PAUSED);
                ESP_LOGI(TAG, "Game paused");
                render_paused();
                break;
            }

            handle_turn_buttons(ev->pressed_mask);

            g.step_accum_ms += dt_ms;
            uint32_t step_ms = SPEED_STEP_MS[g.speed_idx];
            if (g.step_accum_ms >= step_ms) {
                g.step_accum_ms -= step_ms;
                step_snake();
            }

            if (g.state == STATE_PLAYING) {
                display_clear();
                render_board(false);
            } else if (g.state == STATE_GAME_OVER) {
                render_game_over();
            } else if (g.state == STATE_VICTORY) {
                render_victory();
            }
            break;

        case STATE_PAUSED:
            if (ev->pressed_mask & BTN_BIT(BTN_MENU)) {
                ESP_LOGI(TAG, "Pause -> MENU");
                enter_state(STATE_MENU);
                render_menu();
            } else if (ev->pressed_mask & BTN_BIT(BTN_PAUSE)) {
                ESP_LOGI(TAG, "Game resumed");
                enter_state(STATE_PLAYING);
                display_clear();
                render_board(false);
            } else {
                render_paused();
            }
            break;

        case STATE_GAME_OVER:

            if (g.state_time_ms >= 300 && (ev->pressed_mask & BTN_BIT(BTN_MENU))) {
                enter_state(STATE_MENU);
                render_menu();
            } else if (g.state_time_ms >= 1300 && (ev->pressed_mask & BTN_BIT(BTN_PAUSE))) {
                start_new_game();
                display_clear();
                render_board(false);
            } else {
                render_game_over();
            }
            break;

        case STATE_VICTORY:
            if (g.state_time_ms >= 300 && (ev->pressed_mask & BTN_BIT(BTN_MENU))) {
                enter_state(STATE_MENU);
                render_menu();
            } else if (g.state_time_ms >= 2200 && (ev->pressed_mask & BTN_BIT(BTN_PAUSE))) {
                start_new_game();
                display_clear();
                render_board(false);
            } else {
                render_victory();
            }
            break;
    }

    display_present();
}

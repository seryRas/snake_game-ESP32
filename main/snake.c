#include "snake.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "display.h"
#include "esp_log.h"
#include "esp_random.h"

static const char* TAG = "snake";

#define BOARD_W MATRIX_WIDTH
#define BOARD_H MATRIX_HEIGHT
#define MAX_CELLS (BOARD_W * BOARD_H)

#define MIN_SNAKE_LEN 5
#define START_SNAKE_LEN 5
#define POISON_MOVE_INTERVAL 22

// effect and state timings in ms
#define EAT_EFFECT_MS 360u
#define POISON_EFFECT_MS 420u
#define EAT_GLOW_MAX 110u
#define READY_DURATION_MS 650u
#define DEATH_ANIM_MS 1100u
#define DEATH_EDGE_FLASH_MS 350u
#define VICTORY_ANIM_MS 2000u
#define MENU_LOCKOUT_MS 300u
#define RESTART_LOCKOUT_MS (DEATH_ANIM_MS + 200u)
#define VICTORY_RESTART_MS (VICTORY_ANIM_MS + 200u)

#define BLUE_APPLE_PULSE_MS 900u
#define RED_APPLE_PULSE_MS 460u

#define DIFFICULTY_COUNT 4
static const uint32_t stepIntervalMs[DIFFICULTY_COUNT] = {360, 280, 200, 140};

typedef enum {
    DIR_UP = 0,
    DIR_RIGHT = 1,
    DIR_DOWN = 2,
    DIR_LEFT = 3
} Direction;

typedef struct {
    int8_t x;
    int8_t y;
} Point;

typedef enum {
    STATE_MENU = 0,
    STATE_READY,
    STATE_PLAYING,
    STATE_PAUSED,
    STATE_GAME_OVER,
    STATE_VICTORY
} GameState;

typedef struct {
    GameState state;
    uint32_t stateTimeMs;
    uint32_t uptimeMs;

    int difficultyIdx;

    Point body[MAX_CELLS];
    int snakeLen;
    Direction currentDir;

    Direction turnQueue[2];
    int turnQueueCount;

    Point blueApple;
    bool hasBlueApple;

    Point redApple;
    bool hasRedApple;
    int poisonStepCounter;

    int score;
    uint32_t stepTimerMs;

    uint32_t eatEffectMs;
    uint32_t poisonEffectMs;
    Point effectOrigin;
} SnakeGame;

static SnakeGame game;

static uint8_t pulseEffect(uint32_t timeMs, uint32_t periodMs, uint8_t low,
                           uint8_t high) {
    if (periodMs == 0 || high <= low) return high;
    uint32_t phase = timeMs % periodMs;
    uint32_t half = periodMs / 2;
    uint32_t pos = (phase < half) ? phase : (periodMs - phase);
    return (uint8_t)(low + (pos * (uint32_t)(high - low)) / half);
}

static Rgb12 hsvToRgb12(uint8_t h, uint8_t s, uint8_t v) {
    if (s == 0) {
        return rgb8To12(v, v, v);
    }
    uint8_t sector = h / 43;
    uint8_t rem = (uint8_t)((h - (sector * 43)) * 6);

    uint8_t p = (uint8_t)(((uint16_t)v * (255 - s)) >> 8);
    uint8_t q =
        (uint8_t)(((uint16_t)v * (255 - (((uint16_t)s * rem) >> 8))) >> 8);
    uint8_t t =
        (uint8_t)(((uint16_t)v * (255 - (((uint16_t)s * (255 - rem)) >> 8))) >>
                  8);

    switch (sector) {
        case 0:
            return rgb8To12(v, t, p);
        case 1:
            return rgb8To12(q, v, p);
        case 2:
            return rgb8To12(p, v, t);
        case 3:
            return rgb8To12(p, q, v);
        case 4:
            return rgb8To12(t, p, v);
        default:
            return rgb8To12(v, p, q);
    }
}

static Direction rotateLeft(Direction dir) {
    return (Direction)(((int)dir + 3) % 4);
}

static Direction rotateRight(Direction dir) {
    return (Direction)(((int)dir + 1) % 4);
}

static Point nextCell(Point pt, Direction dir) {
    switch (dir) {
        case DIR_UP:
            pt.y -= 1;
            break;
        case DIR_DOWN:
            pt.y += 1;
            break;
        case DIR_LEFT:
            pt.x -= 1;
            break;
        case DIR_RIGHT:
            pt.x += 1;
            break;
    }
    return pt;
}

static bool isSnakeAt(int x, int y, int lengthToCheck) {
    for (int i = 0; i < lengthToCheck; i++) {
        if (game.body[i].x == x && game.body[i].y == y) {
            return true;
        }
    }
    return false;
}

static bool pickFreeCell(Point* out, bool keepAwayFromHead) {
    Point freeCells[MAX_CELLS];
    int freeCount = 0;

    Point front1 = nextCell(game.body[0], game.currentDir);
    Point front2 = nextCell(front1, game.currentDir);

    for (int y = 0; y < BOARD_H; y++) {
        for (int x = 0; x < BOARD_W; x++) {
            if (isSnakeAt(x, y, game.snakeLen)) continue;
            if (game.hasBlueApple && game.blueApple.x == x &&
                game.blueApple.y == y)
                continue;
            if (game.hasRedApple && game.redApple.x == x &&
                game.redApple.y == y)
                continue;

            if (keepAwayFromHead) {
                if ((x == front1.x && y == front1.y) ||
                    (x == front2.x && y == front2.y)) {
                    continue;
                }
            }
            freeCells[freeCount++] = (Point){(int8_t)x, (int8_t)y};
        }
    }

    if (freeCount == 0) {
        return keepAwayFromHead ? pickFreeCell(out, false) : false;
    }

    *out = freeCells[esp_random() % (uint32_t)freeCount];
    return true;
}

// store up to 2 turns
static void enqueueTurn(bool toRight) {
    if (game.turnQueueCount >= 2) return;
    Direction baseDir = (game.turnQueueCount > 0)
                            ? game.turnQueue[game.turnQueueCount - 1]
                            : game.currentDir;
    game.turnQueue[game.turnQueueCount++] =
        toRight ? rotateRight(baseDir) : rotateLeft(baseDir);
}

static void recalculateScore(void) {
    game.score = (game.snakeLen > START_SNAKE_LEN)
                     ? (game.snakeLen - START_SNAKE_LEN)
                     : 0;
}

static void setState(GameState next) {
    game.state = next;
    game.stateTimeMs = 0;
}

static void startMatch(void) {
    game.snakeLen = START_SNAKE_LEN;
    game.currentDir = DIR_RIGHT;
    game.turnQueueCount = 0;
    game.score = 0;
    game.stepTimerMs = 0;
    game.eatEffectMs = 0;
    game.poisonEffectMs = 0;

    for (int i = 0; i < game.snakeLen; i++) {
        game.body[i] = (Point){(int8_t)(5 - i), 3};
    }

    game.hasBlueApple = false;
    game.hasRedApple = false;
    game.hasBlueApple = pickFreeCell(&game.blueApple, false);
    game.hasRedApple = pickFreeCell(&game.redApple, true);
    game.poisonStepCounter = 0;

    ESP_LOGI(TAG, "Match started (difficulty=%d, step=%lums)",
             game.difficultyIdx + 1,
             (unsigned long)stepIntervalMs[game.difficultyIdx]);
    setState(STATE_READY);
}

static void processTurnInput(uint8_t pressedMask) {
    bool left = (pressedMask & BTN_MASK(BTN_LEFT)) != 0;
    bool right = (pressedMask & BTN_MASK(BTN_RIGHT)) != 0;
    if (left && !right) {
        enqueueTurn(false);
    } else if (right && !left) {
        enqueueTurn(true);
    }
}

static void advanceSnake(void) {
    if (game.turnQueueCount > 0) {
        game.currentDir = game.turnQueue[0];
        game.turnQueue[0] = game.turnQueue[1];
        game.turnQueueCount--;
    }

    Point nextHead = nextCell(game.body[0], game.currentDir);

    // wall collision
    if (nextHead.x < 0 || nextHead.x >= BOARD_W || nextHead.y < 0 ||
        nextHead.y >= BOARD_H) {
        recalculateScore();
        ESP_LOGI(TAG, "Wall hit (score=%d, len=%d)", game.score, game.snakeLen);
        setState(STATE_GAME_OVER);
        return;
    }

    bool hitBlue = game.hasBlueApple && (nextHead.x == game.blueApple.x &&
                                         nextHead.y == game.blueApple.y);
    bool hitRed = game.hasRedApple && (nextHead.x == game.redApple.x &&
                                       nextHead.y == game.redApple.y);

    // self collision
    int bodyCheckLen = hitBlue ? game.snakeLen : (game.snakeLen - 1);
    if (isSnakeAt(nextHead.x, nextHead.y, bodyCheckLen)) {
        recalculateScore();
        ESP_LOGI(TAG, "Self hit (score=%d, len=%d)", game.score, game.snakeLen);
        setState(STATE_GAME_OVER);
        return;
    }

    // shift body segments forward
    int targetLen = game.snakeLen;
    if (hitBlue && targetLen < MAX_CELLS) {
        targetLen++;
    }
    for (int i = targetLen - 1; i > 0; i--) {
        game.body[i] = game.body[i - 1];
    }
    game.body[0] = nextHead;
    game.snakeLen = targetLen;

    // handle apples
    if (hitBlue) {
        recalculateScore();
        game.eatEffectMs = EAT_EFFECT_MS;
        game.effectOrigin = nextHead;
        game.hasBlueApple = false;

        ESP_LOGI(TAG, "Blue apple eaten (score=%d, len=%d)", game.score,
                 game.snakeLen);

        if (game.snakeLen >= MAX_CELLS) {
            setState(STATE_VICTORY);
            return;
        }
        game.hasBlueApple = pickFreeCell(&game.blueApple, false);
        if (!game.hasBlueApple) {
            setState(STATE_VICTORY);
            return;
        }
        if (!game.hasRedApple) {
            game.hasRedApple = pickFreeCell(&game.redApple, true);
            game.poisonStepCounter = 0;
        }
    } else if (hitRed) {
        game.snakeLen--;
        recalculateScore();
        game.poisonEffectMs = POISON_EFFECT_MS;
        game.effectOrigin = nextHead;
        game.hasRedApple = false;
        game.poisonStepCounter = 0;

        ESP_LOGI(TAG, "Red apple eaten (score=%d, len=%d)", game.score,
                 game.snakeLen);

        // snake dies below 5 segments
        if (game.snakeLen < MIN_SNAKE_LEN) {
            ESP_LOGI(TAG, "Snake died below min length %d", MIN_SNAKE_LEN);
            setState(STATE_GAME_OVER);
            return;
        }
        game.hasRedApple = pickFreeCell(&game.redApple, true);
    } else {
        // move red apple every 22 moves
        game.poisonStepCounter++;
        if (game.poisonStepCounter >= POISON_MOVE_INTERVAL) {
            game.poisonStepCounter = 0;
            game.hasRedApple = false;
            game.hasRedApple = pickFreeCell(&game.redApple, true);
        }
    }
}

static void drawBoard(bool paused) {
    uint8_t dimFactor = paused ? 4 : 1;

    // eaten apple effect
    if (!paused && (game.eatEffectMs > 0 || game.poisonEffectMs > 0)) {
        bool poisoned = (game.poisonEffectMs > 0);
        uint32_t remMs = poisoned ? game.poisonEffectMs : game.eatEffectMs;
        uint32_t totalMs = poisoned ? POISON_EFFECT_MS : EAT_EFFECT_MS;
        uint8_t glowLevel = (uint8_t)((remMs * EAT_GLOW_MAX) / totalMs);

        for (int dy = -1; dy <= 1; dy++) {
            for (int dx = -1; dx <= 1; dx++) {
                if (dx == 0 && dy == 0) continue;
                Rgb12 glow = poisoned ? rgb8To12(glowLevel, 0, 0)
                                      : rgb8To12(0, glowLevel / 3, glowLevel);
                drawPixel(game.effectOrigin.x + dx, game.effectOrigin.y + dy,
                          glow);
            }
        }
    }

    if (game.hasBlueApple) {
        uint8_t pulse =
            pulseEffect(game.uptimeMs, BLUE_APPLE_PULSE_MS, 110, 255);
        uint8_t b = (uint8_t)(pulse / dimFactor);
        uint8_t g = (uint8_t)(((uint16_t)pulse * 35u / 255u) / dimFactor);
        drawPixel(game.blueApple.x, game.blueApple.y, rgb8To12(0, g, b));
    }

    if (game.hasRedApple) {
        uint8_t pulse = pulseEffect(game.uptimeMs, RED_APPLE_PULSE_MS, 70, 255);
        uint8_t r = (uint8_t)(pulse / dimFactor);
        drawPixel(game.redApple.x, game.redApple.y, rgb8To12(r, 0, 0));
    }

    for (int i = game.snakeLen - 1; i >= 0; i--) {
        uint8_t r, g, b;
        if (i == 0) {
            if (!paused && game.poisonEffectMs >
                               POISON_EFFECT_MS / 2) {  // bad apple eaten
                r = 255;
                g = 50;
                b = 30;
            } else if (!paused && game.eatEffectMs >
                                      EAT_EFFECT_MS / 2) {  // good apple eaten
                r = 120;
                g = 255;
                b = 255;
            } else {
                // head
                r = 0;
                g = 255;
                b = 150;
            }
        } else {
            // body
            r = 0;
            g = 220;
            b = 0;

            // effect of apple going through body
            if (!paused && game.eatEffectMs > 0) {
                int wavePos = (int)(((EAT_EFFECT_MS - game.eatEffectMs) *
                                     (uint32_t)game.snakeLen) /
                                    EAT_EFFECT_MS);
                if (i == wavePos || i == wavePos + 1) {
                    g = 255;
                    b = 190;
                }
            }
        }
        drawPixel(game.body[i].x, game.body[i].y,
                  rgb8To12(r / dimFactor, g / dimFactor, b / dimFactor));
    }
}

static void drawMenu(void) {
    clearScreen();

    Rgb12 levelColor;
    switch (game.difficultyIdx) {
        case 0:
            levelColor = rgb8To12(40, 255, 80);
            break;
        case 1:
            levelColor = rgb8To12(255, 220, 0);
            break;
        case 2:
            levelColor = rgb8To12(255, 95, 0);
            break;
        default:
            levelColor = rgb8To12(255, 20, 20);
            break;
    }

    uint8_t arrowVal = pulseEffect(game.uptimeMs, 800, 50, 180);
    Rgb12 arrowColor = rgb8To12(arrowVal, arrowVal, arrowVal);

    drawPixel(2, 3, arrowColor);
    drawPixel(3, 2, arrowColor);
    drawPixel(3, 4, arrowColor);

    drawPixel(13, 3, arrowColor);
    drawPixel(12, 2, arrowColor);
    drawPixel(12, 4, arrowColor);

    drawDigit4x5(6, 1, game.difficultyIdx + 1, levelColor);

    for (int i = 0; i < DIFFICULTY_COUNT; i++) {
        Rgb12 dot =
            (i <= game.difficultyIdx) ? levelColor : rgb8To12(35, 35, 45);
        drawPixel(3 + i * 3, BOARD_H - 1, dot);
    }
}

static void drawPauseOverlay(void) {
    clearScreen();
    drawBoard(true);

    uint8_t val = pulseEffect(game.uptimeMs, 900, 90, 255);
    Rgb12 iconColor = rgb8To12(val, val, 255);
    for (int y = 2; y <= 5; y++) {
        drawPixel(5, y, iconColor);
        drawPixel(6, y, iconColor);
        drawPixel(9, y, iconColor);
        drawPixel(10, y, iconColor);
    }
}

static void drawGameOver(void) {
    clearScreen();

    if (game.stateTimeMs < DEATH_ANIM_MS) {
        bool flash = ((game.stateTimeMs / 110) % 2) == 0;
        int dissolved =
            (int)((game.stateTimeMs * (uint32_t)(game.snakeLen + 1)) /
                  DEATH_ANIM_MS);
        // dissolving snake
        for (int i = dissolved; i < game.snakeLen; i++) {
            Rgb12 segColor =
                flash ? rgb8To12(255, 25, 0) : rgb8To12(160, 40, 0);
            drawPixel(game.body[i].x, game.body[i].y, segColor);
        }
        // red border around screen
        if (game.stateTimeMs < DEATH_EDGE_FLASH_MS) {
            uint8_t edgeVal =
                (uint8_t)(((DEATH_EDGE_FLASH_MS - game.stateTimeMs) * 180u) /
                          DEATH_EDGE_FLASH_MS);
            Rgb12 edgeColor = rgb8To12(edgeVal, 0, 0);
            for (int x = 0; x < BOARD_W; x++) {
                drawPixel(x, 0, edgeColor);
                drawPixel(x, BOARD_H - 1, edgeColor);
            }
            for (int y = 0; y < BOARD_H; y++) {
                drawPixel(0, y, edgeColor);
                drawPixel(BOARD_W - 1, y, edgeColor);
            }
        }
        return;
    }

    uint8_t scoreVal = pulseEffect(game.uptimeMs, 1000, 170, 255);
    drawCenteredScore(2, game.score,
                      rgb8To12(scoreVal, (uint8_t)(scoreVal * 200 / 255), 40));
}

static void drawVictory(void) {
    clearScreen();
    if (game.stateTimeMs < VICTORY_ANIM_MS) {
        for (int y = 0; y < BOARD_H; y++) {
            for (int x = 0; x < BOARD_W; x++) {
                uint8_t hue = (uint8_t)((game.uptimeMs / 8 +
                                         (uint32_t)(x * 12 + y * 16)) &
                                        0xFF);
                drawPixel(x, y, hsvToRgb12(hue, 240, 220));
            }
        }
    } else {
        drawCenteredScore(2, game.score, rgb8To12(80, 255, 160));
    }
}

void initGame(void) {
    memset(&game, 0, sizeof(game));
    game.difficultyIdx = 1;
    setState(STATE_MENU);
}

// main game state
void updateGame(uint32_t dtMs, const ButtonInput* input) {
    game.uptimeMs += dtMs;
    game.stateTimeMs += dtMs;

    if (game.eatEffectMs > dtMs)
        game.eatEffectMs -= dtMs;
    else
        game.eatEffectMs = 0;
    if (game.poisonEffectMs > dtMs)
        game.poisonEffectMs -= dtMs;
    else
        game.poisonEffectMs = 0;

    uint8_t pressed = input->justPressed;

    switch (game.state) {
        case STATE_MENU:
            if (pressed & BTN_MASK(BTN_LEFT)) {
                game.difficultyIdx =
                    (game.difficultyIdx + DIFFICULTY_COUNT - 1) %
                    DIFFICULTY_COUNT;
            } else if (pressed & BTN_MASK(BTN_RIGHT)) {
                game.difficultyIdx =
                    (game.difficultyIdx + 1) % DIFFICULTY_COUNT;
            } else if (pressed & BTN_MASK(BTN_PAUSE)) {
                startMatch();
            }
            drawMenu();
            break;

        case STATE_READY:
            if (pressed & BTN_MASK(BTN_MENU)) {
                setState(STATE_MENU);
                drawMenu();
                break;
            }
            processTurnInput(pressed);
            if (game.stateTimeMs >= READY_DURATION_MS ||
                (pressed & (BTN_MASK(BTN_LEFT) | BTN_MASK(BTN_RIGHT)))) {
                setState(STATE_PLAYING);
            }
            clearScreen();
            drawBoard(false);
            if (((game.stateTimeMs / 120) % 2) == 0) {
                drawPixel(game.body[0].x, game.body[0].y,
                          rgb8To12(255, 255, 255));
            }
            break;

        case STATE_PLAYING:
            if (pressed & BTN_MASK(BTN_MENU)) {
                setState(STATE_MENU);
                drawMenu();
                break;
            }
            if (pressed & BTN_MASK(BTN_PAUSE)) {
                setState(STATE_PAUSED);
                drawPauseOverlay();
                break;
            }

            processTurnInput(pressed);

            game.stepTimerMs += dtMs;
            uint32_t stepMs = stepIntervalMs[game.difficultyIdx];
            if (game.stepTimerMs >= stepMs) {
                game.stepTimerMs -= stepMs;
                advanceSnake();
            }

            if (game.state == STATE_PLAYING) {
                clearScreen();
                drawBoard(false);
            } else if (game.state == STATE_GAME_OVER) {
                drawGameOver();
            } else if (game.state == STATE_VICTORY) {
                drawVictory();
            }
            break;

        case STATE_PAUSED:
            if (pressed & BTN_MASK(BTN_MENU)) {
                setState(STATE_MENU);
                drawMenu();
            } else if (pressed & BTN_MASK(BTN_PAUSE)) {
                setState(STATE_PLAYING);
                clearScreen();
                drawBoard(false);
            } else {
                drawPauseOverlay();
            }
            break;

        case STATE_GAME_OVER:
            if (game.stateTimeMs >= MENU_LOCKOUT_MS &&
                (pressed & BTN_MASK(BTN_MENU))) {
                setState(STATE_MENU);
                drawMenu();
            } else if (game.stateTimeMs >= RESTART_LOCKOUT_MS &&
                       (pressed & BTN_MASK(BTN_PAUSE))) {
                startMatch();
                clearScreen();
                drawBoard(false);
            } else {
                drawGameOver();
            }
            break;

        case STATE_VICTORY:
            if (game.stateTimeMs >= MENU_LOCKOUT_MS &&
                (pressed & BTN_MASK(BTN_MENU))) {
                setState(STATE_MENU);
                drawMenu();
            } else if (game.stateTimeMs >= VICTORY_RESTART_MS &&
                       (pressed & BTN_MASK(BTN_PAUSE))) {
                startMatch();
                clearScreen();
                drawBoard(false);
            } else {
                drawVictory();
            }
            break;
    }

    swapBuffers();
}

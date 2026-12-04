#include <stdint.h>
#include <stdio.h>
#include "main.h"
#include "stm32h533xx.h"
#include "stm32h5xx_it.h"
#include "graphics/Adafruit_ST7735_Macros.h"
#include "graphics/Adafruit_TFTShield18_Macros.h"
#include "dwt_module.h"
#include "graphics/Adafruit_TFTShield18_API.h"
#include "graphics/Adafruit_ST7735_API.h"
#include "stm32h5xx_hal.h"

#include "stopwatch.h"
#include "buzzer.h"
#include "stm32h5xx_hal_tim.h"
#include <stdbool.h>

#include "pacman.h"

// defining GPIO fields
#define MODER_MASK(n) (GPIO_MODER_MODE0   << (2 * (n))) //2-bit mode field for pin n
#define MODER_OUT(n) (GPIO_MODER_MODE0_0 << (2 * (n))) //that field set to 01 = output
#define PUPDR_MASK(n) (GPIO_PUPDR_PUPD0   << (2 * (n))) //2-bit pull field for pin n
#define PUPDR_PU(n) (GPIO_PUPDR_PUPD0_0 << (2 * (n))) //that field set to 01 = pull-up
#define PIN_NUM(mask) (__builtin_ctz(mask)) //pin n's bit in ODR or IDR

// DEFINE BUTTON PORTS AND PINS
// display:
// left port middle row -> 9th pin from the right in the top row of CN10
// right port middle row -> 2nd pin from the right in the top row of CN7

// C -> BUTTON_RED
// D, E -> BUTTON_YELLOW
// F, G -> BUTTON_GREEN
// A -> BUTTON_BLUE

// BUTTONS: PC3, PC5, PC11, PB8
#define BUTTON_YELLOW_PIN GPIO_PIN_3 
#define BUTTON_YELLOW_PORT GPIOC

#define BUTTON_BLUE_PIN GPIO_PIN_5 
#define BUTTON_BLUE_PORT GPIOC

#define BUTTON_RED_PIN GPIO_PIN_11 
#define BUTTON_RED_PORT GPIOC

#define BUTTON_GREEN_PIN GPIO_PIN_8 
#define BUTTON_GREEN_PORT GPIOB

// BUZZER: PA8
#define BUZZER_PIN GPIO_PIN_8
#define BUZZER_PORT GPIOA

// ============= PACMAN GAME LOGIC =============
// display wrapers
#define GFX_FILL_RECT(x, y, w, h, c)   /* e.g. fillRect(x, y, w, h, c) */
#define GFX_HLINE(x, y, w, c)          /* e.g. drawFastHLine(x, y, w, c) */
#define GFX_VLINE(x, y, h, c)          /* e.g. drawFastVLine(x, y, h, c) */

//colors
#define COL_BLACK  0x0000
#define COL_BLUE   0x001F
#define COL_WHITE  0xFFFF
#define COL_CYAN   0x07FF
#define COL_BROWN  0x8200
#define COL_YELLOW 0xFFE0

Game_t game;

//map
// #=wall  .=dot  ' '=empty  i=ice(+dot)  m=mud(+dot)
// ^ v < >=conveyor  P=Pacman start  G=ghost start
static const char MAP_1[MAZE_H][MAZE_W + 1] = {
    "################",
    "#......##......#",
    "#.####.##.####.#",
    "#..............#",
    "#.####.##.####.#",
    "#......##......#",
    "######.##.######",
    "#.....mmmm.....#",
    "#>>>>>.GG.<<<<<#",
    "#.####.##.####.#",
    "#......##......#",
    "######.##.######",
    "#iiiii......iii#",
    "#.####.##.####.#",
    "#.####.##.####.#",
    "#......P.......#",
    "#..............#",
    "################"
};

// tuneable parameters
#define PAC_MAX_SPEED       320     // Q8 px/tick (1.25 px/tick)
#define PAC_ACCEL           24      // Q8 px/tick^2
#define GHOST_BASE_SPEED    154     // Q8 px/tick at level 1 (~0.6 px/tick)
#define GHOST_LEVEL_STEP    25      // added per level
#define FRUIT_SPAWN_TICKS   300     // ~10 s at 30 Hz

static inline int32_t tileCenterQ(int t) {
    return ((t * TILE_PX) + TILE_PX / 2) << Q;
}

void Game_Init(uint8_t level) {
    if (level < 1) level = 1;
    if (level > 10) level = 10;

    memset(&game, 0, sizeof(game));
    game.level = level;
    game.score = 0;
    game.dotsLeft = 0;

    for (int y = 0; y < MAZE_H; y++) {
        for (int x = 0; x < MAZE_W; x++) {
            char c = MAP_1[y][x];
            Tile_t t = EMPTY;

            switch (c) {
                case '#': t = WALL;                         break;
                case '.': game.dots[y][x] = 1;              break;
                case 'i': t = ICE;  game.dots[y][x] = 1;    break;
                case 'm': t = MUD;  game.dots[y][x] = 1;    break;
                case '^': t = BELT_UP;                      break;
                case 'v': t = BELT_DOWN;                    break;
                case '<': t = BELT_LEFT;                    break;
                case '>': t = BELT_RIGHT;                   break;
                case 'P':
                    game.pacman.x = tileCenterQ(x);
                    game.pacman.y = tileCenterQ(y);
                    break;
                case 'G':
                    if (ghostCount < MAX_GHOSTS) {
                        game.ghosts[ghostCount].x = tileCenterQ(x);
                        game.ghosts[ghostCount].y = tileCenterQ(y);
                        ghostCount++;
                    }
                    break;
                default: break; // ' ' = empty
            }

            game.maze[y][x] = t;
            if (game.dots[y][x]) game.dotsLeft++;
        }
    }

    // Pacman
    game.pacman.dir = NONE;
    game.pacman.next_dir = NONE;
    game.pacman.speed = 0;
    game.pacman.max_speed = PAC_MAX_SPEED;
    game.pacman.acceleration = PAC_ACCEL;

    // ghost: speed w scale (level 1 slowest, level 10 fastest)
    int16_t gSpeed = GHOST_BASE_SPEED + (level - 1) * GHOST_LEVEL_STEP;
    for (int i = 0; i < MAX_GHOSTS; i++) {
        game.ghosts[i].dir = NONE;
        game.ghosts[i].speed = gSpeed;
        game.ghosts[i].chasing = false;
        game.ghosts[i].frozen = false;
        game.ghosts[i].phasing = false;
    }

    // fruit/power ups
    game.powerUp.fruit.is_active = false;
    game.powerUp.fruit.type = FRUIT_NONE;
    game.powerUp.active = FRUIT_NONE;
    game.powerUp.spawnTimer = FRUIT_SPAWN_TICKS;
    game.powerUp.activeTimer = 0;
}

// =============================================



void Pacman_State_Machine(void){
    // tracks if select ever gets pressed during the run of the state machine
    bool selectPressed = !(TFTShield18_readButtons() & TFTSHIELD_BUTTON_IN);
    
    // switch state for each possible guitar hero state
    switch(currentState){
        case IDLE:
        // TODO: Welcome screen with the word "PacMan" on the display and instructions to “press the joystick to begin”
        // resets everything and starts the game when select is pressed in the IDLE state
        break;

        case COUNTDOWN:
        // The system should show a countdown from 3 before starting the game. T
        // when update display is true, reset it and then display 3-2-1 depending on the amount of ticks that has passed
        break;

        case PLAY_SEQUENCE:
        // TODO: While in play, the game should show pacman in a maze.
        // TODO: the ghost must randomly move until they lock into pacman.
        break;

        case GAME_WIN:
        // TODO: Screen should display a winning message
        // TODO: Screens should display the final score.
        // if select is pressed reset everything and return to IDLE
        break;

        case GAME_LOSE:
        // TODO: Screen should display a losing message
        // TODO: Screens should display the final score.
        // if select is pressed reset everything and return to IDLE
        break;

        // defualt catchall to set unforseen behavior to IDLE
        default:
            currentState = IDLE;
        break;
    }
    return;
}
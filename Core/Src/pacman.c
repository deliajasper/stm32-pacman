#include "pacman.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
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

// ======================================================================
// GPIO fields
// ======================================================================
#define MODER_MASK(n) (GPIO_MODER_MODE0   << (2 * (n))) // 2-bit mode field for pin n
#define MODER_OUT(n)  (GPIO_MODER_MODE0_0 << (2 * (n))) // that field set to 01 = output
#define PUPDR_MASK(n) (GPIO_PUPDR_PUPD0   << (2 * (n))) // 2-bit pull field for pin n
#define PUPDR_PU(n)   (GPIO_PUPDR_PUPD0_0 << (2 * (n))) // that field set to 01 = pull-up
#define PIN_NUM(mask) (__builtin_ctz(mask))             // pin n's bit in ODR or IDR
 
// display:
// left port middle row -> 9th pin from the right in the top row of CN10
// right port middle row -> 2nd pin from the right in the top row of CN7

// CHASE LED: PC2 (on while any ghost is chasing)
#define CHASE_LED_PIN    GPIO_PIN_2
#define CHASE_LED_PORT   GPIOC
 
// BUZZER: PA8
#define BUZZER_PIN  GPIO_PIN_8
#define BUZZER_PORT GPIOA

// SET BUTTON: PC3 (CN7 pin 37), other side to GND; same job as pressing the joystick in
#define SET_BUTTON_PIN   GPIO_PIN_3
#define SET_BUTTON_PORT  GPIOC

#define BLACK   0x0000
#define WHITE   0xFFFF
#define YELLOW  0xFFE0
#define BLUE    0x001F
#define RED     0xF800
#define PINK    0xF81F
#define CYAN    0x07FF
#define GREEN   0x07E0
#define ORANGE   0xFD20
#define SLUDGE   0x0320
#define ICE_BLUE 0x867F
#define SAND     0xD5A6
#define GRAY     0x8410
#define PEACH    0xFED7

// POWERUP COLORS
#define FX_ICE_DARK      0x249F
#define FX_ICE_LIGHT     0x867F
#define FX_ICE_HIGHLIGHT 0xDFFF
#define FX_PHASE         0xF81F
#define FX_SLUDGE_NEW    0x05E0
#define FX_SLUDGE_MID    0x03E0
#define FX_SLUDGE_OLD    0x01E0
#define FX_MAGNET        0xF800

// Power-up graphics dimensions
#define PHASE_RADIUS     5
#define ICE_BLOCK_RADIUS 4
#define MAGNET_ICON_SIZE 7

// BUZZER object lives in main.c
extern Buzzer buzzer1;

// ======================================================================
// PACMAN PERIPHERAL SETUP
// ======================================================================
void Pacman_GPIO_Init(void)
{
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOCEN;
    (void)RCC->AHB2ENR;
 
    // PC2 uses Simon's output setup and starts off.
    GPIOC->ODR &= ~CHASE_LED_PIN;
    GPIOC->MODER &= ~MODER_MASK(2);
    GPIOC->MODER |= MODER_OUT(2);
    GPIOC->PUPDR &= ~PUPDR_MASK(2);

    // PC3 = set button: input (MODER 00) with pull-up, so it reads 0 while pressed.
    GPIOC->MODER &= ~MODER_MASK(3);
    GPIOC->PUPDR &= ~PUPDR_MASK(3);
    GPIOC->PUPDR |= PUPDR_PU(3);
}
 
static void ChaseLed_Set(bool on)
{
    // BSRR: low half sets, high half resets
    CHASE_LED_PORT->BSRR = on ? (uint32_t)CHASE_LED_PIN : ((uint32_t)CHASE_LED_PIN << 16);
}
 
// ======================================================================
// ADC (difficulty knob) SETUP
// ======================================================================
static ADC_HandleTypeDef hadc1;
static uint8_t selectedLevel = 1U;  // Difficulty locked in when Select is pressed.
 
void Pacman_ADC_Init(void)
{
    // The potentiometer wiper connects to A1 (PA1 / ADC1 channel 1).
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_ADC_CLK_ENABLE();
 
    GPIO_InitTypeDef pot = {
        .Pin = GPIO_PIN_1,
        .Mode = GPIO_MODE_ANALOG,
        .Pull = GPIO_NOPULL,
    };
    HAL_GPIO_Init(GPIOA, &pot);
 
    // Take one 12-bit ADC reading each time software requests it.
    hadc1.Instance = ADC1;
    hadc1.Init = (ADC_InitTypeDef) {
        .ClockPrescaler = ADC_CLOCK_SYNC_PCLK_DIV1,
        .Resolution = ADC_RESOLUTION_12B,
        .DataAlign = ADC_DATAALIGN_RIGHT,
        .ScanConvMode = ADC_SCAN_DISABLE,
        .EOCSelection = ADC_EOC_SINGLE_CONV,
        .NbrOfConversion = 1U,
        .ExternalTrigConv = ADC_SOFTWARE_START,
    };
 
    ADC_ChannelConfTypeDef channel = {
        .Channel = ADC_CHANNEL_1,
        .Rank = ADC_REGULAR_RANK_1,
        .SamplingTime = ADC_SAMPLETIME_92CYCLES_5,
        .SingleDiff = ADC_SINGLE_ENDED,
        .OffsetNumber = ADC_OFFSET_NONE,
    };
 
    // Configure and calibrate ADC1 before the first reading.
    if (HAL_ADC_Init(&hadc1) != HAL_OK ||
        HAL_ADC_ConfigChannel(&hadc1, &channel) != HAL_OK ||
        HAL_ADCEx_Calibration_Start(&hadc1, ADC_SINGLE_ENDED) != HAL_OK) {
        Error_Handler();
    }
}
 
static bool ReadDifficulty(uint8_t *level)
{
    if (HAL_ADC_Start(&hadc1) != HAL_OK) {
        return false;
    }
 
    // Give the conversion up to 2 ms. The menu can retry after a timeout.
    if (HAL_ADC_PollForConversion(&hadc1, 2U) != HAL_OK) {
        HAL_ADC_Stop(&hadc1);
        return false;
    }
 
    uint32_t raw = HAL_ADC_GetValue(&hadc1);
 
    // Split the 12-bit ADC range into three difficulty levels.
    // Level 1: 0-1365, level 2: 1366-2730, level 3: 2731-4095.
    *level = (uint8_t)(1U + (raw * 3U) / 4096U);
    return true;
}
 
uint8_t Pacman_GetDifficulty(void) { 
    return selectedLevel; 
}

// ======================================================================
// MAPS
// ======================================================================
// wall: #
// dot: .
// empty: ' '
// ice: i (+dot)
// quicksand: m or q (+dot)
// conveyor: ^ v < >
// pacman start: P
// ghost start: G

static const char MAP_DATA_STANDARD[MAZE_H][MAZE_W + 1] = {
    "################",
    "#......##......#",
    "#.####.##.####.#",
    "#..............#",
    "#.####.##.####.#",
    "#......##......#",
    "######.##.######",
    "#.....mmmm.....#",
    "#>>>...GG...<<<#",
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
 
// Jungle: lots of conveyor belts (horizontal rows + vertical lanes)
static const char MAP_DATA_JUNGLE[MAZE_H][MAZE_W + 1] = {
    "################",
    "#......##......#",
    "#.##.#....#.##.#",
    "#>>>>......<<<<#",
    "#.##.#.##.#.##.#",
    "#..............#",
    "###.##.##.##.###",
    "#..mm......mm..#",
    "#......GG......#",
    "#.##.#.##.#.##.#",
    "#>>>>......<<<<#",
    "###.##.##.##.###",
    "#..............#",
    "#v##.#....#.##v#",
    "#v##.#.##.#.##v#",
    "#......P.......#",
    "#..............#",
    "################"
};
 
// Desert: lots of quicksand
static const char MAP_DATA_DESERT[MAZE_H][MAZE_W + 1] = {
    "################",
    "#......##......#",
    "#.####.##.####.#",
    "#..qqq....qqq..#",
    "#.####.##.####.#",
    "#..q...##...q..#",
    "######.##.######",
    "#.....qqqq.....#",
    "#......GG......#",
    "#.####.##.####.#",
    "#..qq..##..qq..#",
    "######.##.######",
    "#.qqq......qqq.#",
    "#.#..#.##.#..#.#",
    "#.#..#.##.#..#.#",
    "#......P.......#",
    "#..............#",
    "################"
};
 
// Tundra: lots of ice
static const char MAP_DATA_TUNDRA[MAZE_H][MAZE_W + 1] = {
    "################",
    "#......##......#",
    "#.####.##.####.#",
    "#iiiiii..iiiiii#",
    "#.#..#.##.#..#.#",
    "#......##......#",
    "######.##.######",
    "#.iiii....iiii.#",
    "#......GG......#",
    "#.####.##.####.#",
    "#iiiii.##.iiiii#",
    "######.##.######",
    "#iiiii....iiiii#",
    "#.####.##.####.#",
    "#.####.##.####.#",
    "#......P.......#",
    "#..iiiiiiiiii..#",
    "################"
};
 
static const char (* const MAPS[MAP_COUNT])[MAZE_W + 1] = {
    MAP_DATA_STANDARD,
    MAP_DATA_JUNGLE,
    MAP_DATA_DESERT,
    MAP_DATA_TUNDRA,
};

// ======================================================================
// GLOBAL VARS  (positions/speeds are Q8 pixels; one tick ~ 30 ms)
// ======================================================================
// --- Pacman ---
#define PAC_MAX_SPEED       320     // Q8 px/tick (1.25 px/tick)
#define PAC_ACCEL           24      // Q8 px/tick^2
#define PAC_BRAKE           48      // how fast speed falls back to a lower cap
#define TURN_WINDOW_Q       (3 << Q)// may start a turn within 3 px of tile center
#define LANE_PULL_Q         224     // off-axis easing per tick (no snapping)
#define HEADING_STEP        12      // brads/tick the drawing angle can rotate (256 brads = 360 deg)
 
// --- Terrain ---
#define ICE_SPEED_PCT           140     // max-speed multiplier on ice
#define BELT_SPEED_PCT          160     // max-speed multiplier on belts (and direction is forced)
#define SAND_INITIAL_SLOW_PCT   25      // slowdown the moment he enters quicksand
#define SAND_EXTRA_SLOW_PCT     45      // extra slowdown reached after SAND_RAMP_TICKS
#define SAND_RAMP_TICKS         45      // ~1.5 s to reach full quicksand slowdown
#define SAND_DECAY              3       // sandTicks lost per tick when out of quicksand
 
// --- Ghosts ---
#define GHOST_BASE_SPEED    154     // Q8 px/tick at level 1 (~0.6 px/tick)
#define GHOST_LEVEL_STEP    25      // added per level
#define WANDER_SPEED_PCT    85      // ghosts are a bit slower when not chasing
#define TRAIL_SLOW_PCT      50      // ghost speed on sludge
#define COLLISION_PX        5       // ghost/Pac-Man touch distance
 
// --- Detection & chase ---
#define DETECT_BASE         4       // path-tiles at which a ghost notices Pac-Man (+level, +phase)
#define DETECT_PHASE_STEP   2
 
// --- Dynamic difficulty ---
// speed bonus (% of ghost base speed) = phase * (DYN_SPEED_BASE_PCT + level * DYN_SPEED_LEVEL_PCT)
#define DYN_SPEED_BASE_PCT  6
#define DYN_SPEED_LEVEL_PCT 3
 
// --- Power-ups ---
#define FRUIT_SPAWN_TICKS   300     // ~10 s
#define FRUIT_LIFETIME      300     // sits on the map ~10 s
#define PHASE_TICKS         180
#define TRAIL_TICKS         240
#define MAGNET_TICKS        240
 
#define DOT_SCORE           10
#define FRUIT_SCORE         50

// ======================================================================
// HELPERS
// ======================================================================
Game_t game;
 
static const int8_t DX[5] = { 0,  0, 0, -1, 1 }; // NONE, UP, DOWN, LEFT, RIGHT
static const int8_t DY[5] = { 0, -1, 1,  0, 0 };
static const uint8_t HEADING_OF[5] = { 0, 192, 64, 128, 0 };
 
static uint32_t rngState = 2463534242u;
static uint32_t Rand(void)
{
    rngState ^= rngState << 13;
    rngState ^= rngState >> 17;
    rngState ^= rngState << 5;
    return rngState;
}
 
static inline int32_t tileCenterQ(int t) { 
    return ((t * TILE_PX) + TILE_PX / 2) << Q; 
}
static inline int tileOf(int32_t q) { 
    return (int)(q >> Q) / TILE_PX; 
}
 
static inline bool inBounds(int tx, int ty) { 
    return tx >= 0 && tx < MAZE_W && ty >= 0 && ty < MAZE_H; 
}
static inline bool isWall(int tx, int ty) { 
    return !inBounds(tx, ty) || game.maze[ty][tx] == WALL;
}
 
// Pacman can pass walls while phasing, but NOT the outer border
static inline bool pacSolid(int tx, int ty)
{
    if (game.pacman.phasing && tx > 0 && tx < MAZE_W - 1 && ty > 0 && ty < MAZE_H - 1) {
        return false;
    }
    return isWall(tx, ty);
}
 
static inline bool IsHorizontal(Direction_t d) { 
    return d == LEFT || d == RIGHT; 
}
 
static inline Direction_t Opposite(Direction_t d)
{
    switch (d) {
        case UP:    
            return DOWN;
        case DOWN:  
            return UP;
        case LEFT:  
            return RIGHT;
        case RIGHT: 
            return LEFT;
        default:    
            return NONE;
    }
}
 
static inline Direction_t BeltDir(Tile_t t)
{
    switch (t) {
        case BELT_UP:
            return UP;
        case BELT_DOWN:
            return DOWN;
        case BELT_LEFT:
            return LEFT;
        case BELT_RIGHT:
            return RIGHT;
        default:
            return NONE;
    }
}
 
static int32_t Ease(int32_t v, int32_t target, int32_t step)
{
    int32_t d = target - v;
    if (d >  step) {
        return v + step;
    }
    if (d < -step) {
        return v - step;
    }
    return target;
}

// ======================================================================
// DIFFICULTY (static pot level + dynamic scaling with progress)
// ======================================================================
static uint8_t  detectRange;     // path-tiles
static uint16_t dynSpeedPct;     // % bonus to ghost speed
 
static void Difficulty_Update(void)
{
    uint32_t eaten = (uint32_t)(game.dotsTotal - game.dotsLeft);
    uint32_t total = game.dotsTotal ? game.dotsTotal : 1U;
 
    if (eaten * 3U >= total * 2U) {
        game.phase = 2;   // over 2/3 done
    } else if (eaten * 3U >= total) {
        game.phase = 1;   // 1/3 done
    } else {
        game.phase = 0;
    }
 
    dynSpeedPct = (uint16_t)(game.phase * (DYN_SPEED_BASE_PCT + game.level * DYN_SPEED_LEVEL_PCT));
    detectRange = (uint8_t)(DETECT_BASE + game.level + game.phase * DETECT_PHASE_STEP);
}

// ======================================================================
// PATH DISTANCE FIELD (BFS from Pac-Man)
// ======================================================================
static uint8_t dist[MAZE_H][MAZE_W];   // path steps to Pac-Man, 0xFF = unreachable
static int srcTx = -1, srcTy = -1;     // tile the field was built from
static int openTx = 1, openTy = 1;     // last non-wall tile Pac-Man occupied
 
static void Dist_Rebuild(int sx, int sy)
{
    uint8_t qx[MAZE_W * MAZE_H];
    uint8_t qy[MAZE_W * MAZE_H];
    uint16_t head = 0;
    uint16_t tail = 0;
 
    memset(dist, 0xFF, sizeof(dist));
    dist[sy][sx] = 0;
    qx[tail] = (uint8_t)sx; 
    qy[tail] = (uint8_t)sy; 
    tail++;
 
    while (head < tail) {
        int cx = qx[head], cy = qy[head];
        head++;

        uint8_t nd = (uint8_t)(dist[cy][cx] + 1U);
        if (nd == 0xFF) {
            continue;
        }
        for (int d = UP; d <= RIGHT; d++) {
            int nx = cx + DX[d], ny = cy + DY[d];
            if (isWall(nx, ny) || dist[ny][nx] != 0xFF) {
                continue;
            }

            dist[ny][nx] = nd;
            qx[tail] = (uint8_t)nx; qy[tail] = (uint8_t)ny; tail++;
        }
    }
    srcTx = sx; srcTy = sy;
}
 
static void Dist_Update(void)
{
    int tx = tileOf(game.pacman.x);
    int ty = tileOf(game.pacman.y);
    if (!isWall(tx, ty)) { 
        openTx = tx; 
        openTy = ty; 
    }   // while phasing inside a wall, track last open tile
    if (openTx != srcTx || openTy != srcTy) {
        Dist_Rebuild(openTx, openTy);
    }
}

// ======================================================================
// GAME INIT
// ======================================================================
void Game_Init(uint8_t level, MapId_t map)
{
    if (level < 1) {
        level = 1;
    }
    if (level > 10) {
        level = 10;
    }
    if ((unsigned)map >= MAP_COUNT) {
        map = MAP_STANDARD;
    }

    memset(&game, 0, sizeof(game));
    game.level = level;
    game.map = map;
    game.score = 0;
    game.dotsLeft = 0;
 
    // Seed RNG from the free-running timer (button press timing makes it unpredictable)
    rngState = (uint32_t)(timer * 2654435761u) ^ 0xA5A5A5A5u;
    if (rngState == 0) {
        rngState = 1;
    }

    uint8_t ghostCount = 0;
 
    for (int y = 0; y < MAZE_H; y++) {
        for (int x = 0; x < MAZE_W; x++) {
            char c = MAPS[map][y][x];
            Tile_t t = EMPTY;
 
            switch (c) {
                case '#': 
                    t = WALL;
                    break;
                case '.': 
                    game.dots[y][x] = 1;               
                    break;
                case 'i': 
                    t = ICE;       
                    game.dots[y][x] = 1; 
                    break;
                case 'm':
                    t = QUICKSAND; 
                    game.dots[y][x] = 1;
                    break;
                case 'q': 
                    t = QUICKSAND; 
                    game.dots[y][x] = 1;
                    break;
                case '^': 
                    t = BELT_UP;                       
                    break;
                case 'v': 
                    t = BELT_DOWN;                     
                    break;
                case '<': 
                    t = BELT_LEFT;                     
                    break;
                case '>': 
                    t = BELT_RIGHT;                    
                    break;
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
                default: 
                    break; // ' ' = empty
            }
 
            game.maze[y][x] = t;
            if (game.dots[y][x]) {
                game.dotsLeft++;
            }
        }
    }
    game.dotsTotal = game.dotsLeft;
 
    // Maps with fewer 'G' than MAX_GHOSTS: stack the extras on the first ghost start
    for (uint8_t i = ghostCount; i < MAX_GHOSTS; i++) {
        game.ghosts[i].x = game.ghosts[0].x;
        game.ghosts[i].y = game.ghosts[0].y;
    }
 
    // Pacman
    game.pacman.dir = NONE;
    game.pacman.next_dir = NONE;
    game.pacman.speed = 0;
    game.pacman.max_speed = PAC_MAX_SPEED;
    game.pacman.acceleration = PAC_ACCEL;
    game.pacman.heading = 0;
    game.pacman.phasing = false;
    game.pacman.sandTicks = 0;
 
    // Ghosts: base speed scales with level (level 1 slowest)
    int16_t gSpeed = (int16_t)(GHOST_BASE_SPEED + (level - 1) * GHOST_LEVEL_STEP);
    for (int i = 0; i < MAX_GHOSTS; i++) {
        game.ghosts[i].dir = NONE;
        game.ghosts[i].speed = gSpeed;
        game.ghosts[i].chasing = false;
        game.ghosts[i].frozen = false;
        game.ghosts[i].haltTimer = 0;
    }
 
    // Fruit / power-ups
    game.powerUp.fruit.is_active = false;
    game.powerUp.fruit.type = FRUIT_NONE;
    game.powerUp.active = FRUIT_NONE;
    game.powerUp.spawnTimer = FRUIT_SPAWN_TICKS;
    game.powerUp.activeTimer = 0;
 
    srcTx = srcTy = -1;
    openTx = tileOf(game.pacman.x);
    openTy = tileOf(game.pacman.y);
    Difficulty_Update();
    Dist_Update();
}

// ======================================================================
// POWER-UPS
// ======================================================================
static uint16_t Fruit_NextDelay(void)
{
    return (uint16_t)(FRUIT_SPAWN_TICKS / 2U + (Rand() % FRUIT_SPAWN_TICKS));
}
 
static void Fruit_Spawn(void)
{
    int ptx = tileOf(game.pacman.x), pty = tileOf(game.pacman.y);
 
    for (int attempt = 0; attempt < 50; attempt++) {
        int tx = (int)(Rand() % MAZE_W);
        int ty = (int)(Rand() % MAZE_H);
        if (isWall(tx, ty)) continue;
        // keep it at least 3 tiles away from Pac-Man so it isn't a freebie
        int md = (tx > ptx ? tx - ptx : ptx - tx) + (ty > pty ? ty - pty : pty - ty);
        if (md < 3) continue;
 
        Fruit_t *f = &game.powerUp.fruit;
        f->tx = (uint8_t)tx;
        f->ty = (uint8_t)ty;
        f->type = (FruitType_t)(FRUIT_FREEZE + (Rand() % (FRUIT_TYPE_COUNT - FRUIT_FREEZE)));
        f->is_active = true;
        f->ttl = FRUIT_LIFETIME;
        return;
    }
    game.powerUp.spawnTimer = 30;   // nothing found, try again shortly
}
 
static void PowerUp_Activate(FruitType_t type)
{
    PowerUp_t *pu = &game.powerUp;
 
    pu->active = type;
 
    switch (type) {
        case FRUIT_FREEZE:
            pu->activeTimer = FREEZE_TICKS;
            for (int i = 0; i < MAX_GHOSTS; i++) {
                game.ghosts[i].frozen = true;
                game.ghosts[i].haltTimer = FREEZE_TICKS;
            }
            break;
        case FRUIT_PHASE:      
            pu->activeTimer = PHASE_TICKS;  
            game.pacman.phasing = true; 
            break;
        case FRUIT_TRAIL:      
            pu->activeTimer = TRAIL_TICKS;  
            break;
        case FRUIT_MAGNET:     
            pu->activeTimer = MAGNET_TICKS; 
            break;
        default:               
            pu->active = FRUIT_NONE; 
            pu->activeTimer = 0; 
            break;
    }
}
 
static void PowerUp_Update(void)
{
    PowerUp_t *pu = &game.powerUp;
    Pacman_t *p = &game.pacman;
    int ptx = tileOf(p->x);
    int pty = tileOf(p->y);
 
    // --- fruit lifecycle ---
    if (!pu->fruit.is_active) {
        if (pu->spawnTimer > 0) {
            pu->spawnTimer--;
        } else {
            Fruit_Spawn();
        }
    } else {
        if (pu->fruit.tx == ptx && pu->fruit.ty == pty) {
            game.score += FRUIT_SCORE;
            PowerUp_Activate(pu->fruit.type);
            pu->fruit.is_active = false;
            pu->fruit.type = FRUIT_NONE;
            pu->spawnTimer = Fruit_NextDelay();
        } else if (pu->fruit.ttl > 0 && --pu->fruit.ttl == 0) {
            pu->fruit.is_active = false;
            pu->fruit.type = FRUIT_NONE;
            pu->spawnTimer = Fruit_NextDelay();
        }
    }
 
    // --- running effect ---
    switch (pu->active) {
        case FRUIT_TRAIL:
            if (!isWall(ptx, pty)) {
                game.trail[pty][ptx] = TRAIL_LIFETIME;
            }
            break;
 
        case FRUIT_MAGNET: {
            const int r = MAGNET_RADIUS_PX;
            int span = r / TILE_PX + 1;
            for (int y = pty - span; y <= pty + span; y++) {
                for (int x = ptx - span; x <= ptx + span; x++) {
                    if (!inBounds(x, y) || !game.dots[y][x]) {
                        continue;
                    }
                    int32_t dx = (tileCenterQ(x) - p->x) >> Q;
                    int32_t dy = (tileCenterQ(y) - p->y) >> Q;
                    if (dx * dx + dy * dy <= r * r) {
                        game.dots[y][x] = 0;
                        game.dotsLeft--;
                        game.score += DOT_SCORE;
                    }
                }
            }
            break;
        }
 
        default: break;
    }
 
    if (pu->active != FRUIT_NONE) {
        if (pu->activeTimer > 0) {
            pu->activeTimer--;
        }
        if (pu->activeTimer == 0) {
            pu->active = FRUIT_NONE;
            // phasing is cleared in Pacman_Update once he is back on an open tile
        }
    }
}
 
// Trail tiles expire in the order they were placed (each has its own countdown).
static void Trail_Update(void)
{
    for (int y = 0; y < MAZE_H; y++)
        for (int x = 0; x < MAZE_W; x++)
            if (game.trail[y][x]) {
                game.trail[y][x]--;
            }
}

// ======================================================================
// PACMAN
// ======================================================================
static void Pacman_Update(void)
{
    Pacman_t *p = &game.pacman;
    int tx = tileOf(p->x), ty = tileOf(p->y);
    Tile_t here = game.maze[ty][tx];
 
    // Phase effect over and standing on an open tile -> walls are solid again
    if (p->phasing && game.powerUp.active != FRUIT_PHASE && here != WALL) p->phasing = false;
 
    // ---- direction ----
    Direction_t belt = BeltDir(here);
    if (belt != NONE) {
        // conveyor carries him -- he cannot turn
        p->dir = belt;
        p->next_dir = belt;
    } else if (p->next_dir != NONE && p->next_dir != p->dir) {
        Direction_t nd = p->next_dir;
        if (!pacSolid(tx + DX[nd], ty + DY[nd])) {
            bool ok;
            if (p->dir == NONE || nd == Opposite(p->dir)) {
                ok = true; // reversing / starting is always fine
            } else {
                int32_t off = IsHorizontal(p->dir) ? (p->x - tileCenterQ(tx)) : (p->y - tileCenterQ(ty));
                ok = (off <= TURN_WINDOW_Q && off >= -TURN_WINDOW_Q); // near a junction center
            }
            if (ok) {
                p->dir = nd;
            }
        }
    }
 
    // ---- terrain speed cap ----
    int32_t cap = p->max_speed;
    if (here == QUICKSAND) {
        if (p->sandTicks < SAND_RAMP_TICKS) {
            p->sandTicks++;
        }
        cap = cap * (100 - SAND_INITIAL_SLOW_PCT - (SAND_EXTRA_SLOW_PCT * p->sandTicks) / SAND_RAMP_TICKS) / 100;
    } else {
        p->sandTicks = (p->sandTicks > SAND_DECAY) ? (uint8_t)(p->sandTicks - SAND_DECAY) : 0;
        if (here == ICE) {
            cap = cap * ICE_SPEED_PCT / 100;
        } else if (belt != NONE) {
            cap = cap * BELT_SPEED_PCT / 100;
        }
    }
 
    if (p->dir == NONE) {
        p->speed = 0;
    } else if (p->speed < cap) {
        p->speed = (int16_t)(p->speed + p->acceleration);
        if (p->speed > cap) p->speed = (int16_t)cap;
    } else if (p->speed > cap) {
        p->speed = (int16_t)(p->speed - PAC_BRAKE);
        if (p->speed < cap) {
            p->speed = (int16_t)cap;
        }
    }
 
    // ---- move ----
    if (p->dir != NONE && p->speed > 0) {
        p->x += DX[p->dir] * p->speed;
        p->y += DY[p->dir] * p->speed;
        tx = tileOf(p->x);
        ty = tileOf(p->y);
 
        // Stop at the tile center if the tile ahead is solid
        if (pacSolid(tx + DX[p->dir], ty + DY[p->dir])) {
            int32_t cx = tileCenterQ(tx), cy = tileCenterQ(ty);
            bool past = (p->dir == RIGHT && p->x >= cx) || (p->dir == LEFT && p->x <= cx) ||
                        (p->dir == DOWN  && p->y >= cy) || (p->dir == UP   && p->y <= cy);
            if (past) {
                if (IsHorizontal(p->dir)) {
                    p->x = cx;
                } else {
                    p->y = cy;
                }
                p->speed = 0;
            }
        }
    }
 
    // ---- smooth cornering: ease the off-axis position back to lane center ----
    if (p->dir != NONE) {
        if (IsHorizontal(p->dir)) {
            p->y = Ease(p->y, tileCenterQ(ty), LANE_PULL_Q);
        } else {
            p->x = Ease(p->x, tileCenterQ(tx), LANE_PULL_Q);
        }

        // ease the facing angle (shortest way round) so the sprite doesn't snap 90 deg
        int8_t diff = (int8_t)(HEADING_OF[p->dir] - p->heading);
        if (diff >  HEADING_STEP) {
            diff =  HEADING_STEP;
        }
        if (diff < -HEADING_STEP) {
            diff = -HEADING_STEP;
        }
        p->heading = (uint8_t)(p->heading + diff);
    }
 
    // ---- dots ----
    if (inBounds(tx, ty) && game.dots[ty][tx]) {
        game.dots[ty][tx] = 0;
        game.dotsLeft--;
        game.score += DOT_SCORE;
    }
}
 
// ======================================================================
// GHOSTS
// ======================================================================
// Called when a ghost reaches a tile center: pick the next direction
static void Ghost_Decide(Ghost_t *g, int tx, int ty)
{
    Direction_t back = Opposite(g->dir);
    bool greedy = g->chasing; // wander randomly until locked on
 
    Direction_t cand[4];
    uint8_t n = 0;
 
    for (int d = UP; d <= RIGHT; d++) {
        if (isWall(tx + DX[d], ty + DY[d])) continue;
        // Wandering ghosts never U-turn
        // chasing ones may if it gets them closer
        if (!greedy && (Direction_t)d == back) continue;
        cand[n++] = (Direction_t)d;
    }
 
    if (n == 0) { // dead end while wandering: turn around
        if (back != NONE && !isWall(tx + DX[back], ty + DY[back])) {
            cand[n++] = back;
        } else { 
            g->dir = NONE; 
            return; 
        }
    }
 
    Direction_t pick = cand[Rand() % n];
 
    if (greedy) {
        // lowest path distance wins
        // non-reverse beats reverse on ties
        // random among equals
        uint16_t bestScore = 0xFFFF;
        uint8_t ties = 0;
        for (uint8_t i = 0; i < n; i++) {
            Direction_t d = cand[i];
            uint8_t dd = dist[ty + DY[d]][tx + DX[d]];
            if (dd == 0xFF) {
                continue;
            }
            uint16_t score = (uint16_t)(dd * 2U + (d == back ? 1U : 0U));
            if (score < bestScore) { 
                bestScore = score; 
                pick = d; 
                ties = 1; 
            }
            else if (score == bestScore && (Rand() % (++ties)) == 0) { 
                pick = d; 
            }
        }
        // if nothing reachable, 'pick' stays the random candidate
    }
 
    g->dir = pick;
}
 
static int32_t Ghost_Speed(const Ghost_t *g, int tx, int ty)
{
    int32_t s = g->speed + ((int32_t)g->speed * dynSpeedPct) / 100;
    if (!g->chasing) {
        s = s * WANDER_SPEED_PCT / 100;
    }
    if (game.trail[ty][tx]) {
        s = s * TRAIL_SLOW_PCT / 100;
    }
    return s;
}
 
static void Ghost_Update(Ghost_t *g)
{
    // frozen: sit still, can't chase
    if (g->haltTimer > 0) {
        g->haltTimer--;
        if (g->haltTimer == 0) { 
            g->frozen = false; 
        }
        else { 
            g->chasing = false; 
            return; 
        }
    }
 
    int tx = tileOf(g->x), ty = tileOf(g->y);
 
    // ---- notice Pacman: chase whenever he is within detectRange path-tiles ----
    g->chasing = (dist[ty][tx] <= detectRange);
 
    // ---- first decision at spawn ----
    if (g->dir == NONE) {
        Ghost_Decide(g, tx, ty);
        if (g->dir == NONE) {
            return;
        }
    }
 
    // ---- move; decide again whenever we cross a tile center ----
    int32_t step = Ghost_Speed(g, tx, ty);
    int s = DX[g->dir] + DY[g->dir]; // +1 or -1 along the travel axis
    int32_t center = IsHorizontal(g->dir) ? tileCenterQ(tx) : tileCenterQ(ty);
    int32_t *axis = IsHorizontal(g->dir) ? &g->x : &g->y;
 
    int32_t before = (*axis - center) * s;
    *axis += s * step;
    int32_t after = (*axis - center) * s;
 
    if (before < 0 && after >= 0) {
        g->x = tileCenterQ(tx);
        g->y = tileCenterQ(ty);
        Ghost_Decide(g, tx, ty);
    }
}
 
bool Game_AnyGhostChasing(void)
{
    for (int i = 0; i < MAX_GHOSTS; i++) {
        if (game.ghosts[i].chasing) {
            return true;
        }
    }
    return false;
}
 
// ======================================================================
// ONE GAME TICK
// ======================================================================
State_t Game_Tick(void)
{
    Difficulty_Update();
    Pacman_Update();
    Dist_Update();
    PowerUp_Update();
    Trail_Update();
 
    for (int i = 0; i < MAX_GHOSTS; i++) {
        Ghost_Update(&game.ghosts[i]);
    }
 
    // all dots eaten wins (checked first so the last dot beats a same-tick touch)
    if (game.dotsLeft == 0) {
        return GAME_WIN;
    }
 
    // ghost contact (frozen ghosts are harmless)
    for (int i = 0; i < MAX_GHOSTS; i++) {
        Ghost_t *g = &game.ghosts[i];
        if (g->haltTimer > 0) {
            continue;
        }
        int32_t dx = (g->x - game.pacman.x) >> Q;
        int32_t dy = (g->y - game.pacman.y) >> Q;
        if (dx * dx + dy * dy < COLLISION_PX * COLLISION_PX) {
            return GAME_LOSE;
        }
    }
 
    return PLAY_SEQUENCE;
}

// ======================================================================
// STATE MACHINE
// ======================================================================
State_t currentState = IDLE;
 
static MapId_t selectedMap = MAP_STANDARD;
static uint32_t countdownStartTick;
static uint8_t  countdownNumber;
static uint8_t  shownCountdown = 0xFF;
static uint32_t lastGameTick;
 
uint8_t Pacman_GetCountdown(void) { 
    return countdownNumber; 
}
MapId_t Pacman_GetMap(void) { 
    return selectedMap; 
}

void Display_Init(void)
{
    Display_setRotation(0);
    Display_fillScreen(BLACK);
}

// -----------------------------------------------------------------------------------------------
//  GAME STATE BASED AND INFO METHODS
// -----------------------------------------------------------------------------------------------

void Display_Level(uint8_t level)
{
    char text[20];

    // Clear previous level
    Display_fillRect(6, 74, 116, 20, BLACK);
    // display current level
    snprintf(text, sizeof(text), "LEVEL: %d", level);
    Display_setTextSize(2, 2);
    Display_setTextColor(WHITE);
    Display_setCursor(16, 76);
    Display_print(text);
}

// array of "strings", has to be pointers because C doesnt have native strings
static const char *MAP_NAMES[MAP_COUNT] = { "STANDARD", "JUNGLE", "DESERT", "TUNDRA" };
static bool mapLocked = false; // true after SET: left/right can't change the map

void Display_Map(MapId_t map)
{
    char text[24];

    // Clear previous map name and show the current one (green with no arrows once it is set)
    Display_fillRect(6, 102, 116, 8, BLACK);
    snprintf(text, sizeof(text), mapLocked ? "MAP: %s" : "< MAP: %s >", MAP_NAMES[map]);
    Display_setTextSize(1, 1);
    Display_setTextColor(mapLocked ? GREEN : CYAN);
    Display_setCursor(64 - 3 * (int)strlen(text), 102);
    Display_print(text);
}

void Display_Welcome(uint8_t level, MapId_t map)
{
    // all screens are drawn in portrait (128 x 160), same as the game
    Display_setRotation(0);
    Display_fillScreen(BLACK);
    // Blue border
    Display_fillRect(2, 2, 124, 2, BLUE);
    Display_fillRect(2, 156, 124, 2, BLUE);
    Display_fillRect(2, 2, 2, 156, BLUE);
    Display_fillRect(124, 2, 2, 156, BLUE);

    // GAME TITLE
    Display_setTextColor(YELLOW);
    Display_setTextSize(3, 3);
    Display_setCursor(10, 14);
    Display_print("PACMAN");

    // PACMAN DECAL
    Display_fillCircle(20, 52, 10, YELLOW);
    Display_fillRect(20, 49, 11, 6, BLACK);

    // DOTS
    Display_fillCircle(38, 52, 2, WHITE);
    Display_fillCircle(48, 52, 2, WHITE);
    Display_fillCircle(58, 52, 2, WHITE);

    // GHOST DECALS
    Display_fillCircle(78, 52, 8, RED);
    Display_fillRect(70, 52, 17, 8, RED);
    Display_fillCircle(102, 52, 8, PINK);
    Display_fillRect(94, 52, 17, 8, PINK);

    // Difficulty and map
    Display_Level(level);
    Display_Map(map);
    // Instructions
    Display_setTextColor(WHITE);
    Display_setTextSize(1, 1);
    Display_setCursor(7, 124);
    Display_print("Knob: LVL  L/R: MAP");
    Display_setCursor(4, 138);
    Display_print("Press Select to play");
}

void Display_Countdown(uint8_t count)
{
    char text[4];
    Display_setRotation(0);
    Display_fillScreen(BLACK);
    // displays countdown text
    Display_setTextSize(2, 2);
    Display_setTextColor(WHITE);
    Display_setCursor(4, 20);
    Display_print("GET READY!");
    // displays the number passed in, may have to reformat with others code
    snprintf(text, sizeof(text), "%d", count);
    // displays the countdown number
    Display_setTextSize(8, 8);
    Display_setTextColor(YELLOW);
    Display_setCursor(40, 60);
    Display_print(text);
}

#define SPEED_UP_SHOW_TICKS 150U // how long the "SPEED UP!" banner stays (150 x 10 ms = 1.5 s)
static uint32_t speedUpEnd;      // timer value when the "SPEED UP!" banner goes away

void Display_Score(uint16_t score, uint8_t level)
{
    char text[20];

        // right after the difficulty goes up, show a red banner instead of the score
    if ((int32_t)(speedUpEnd - timer) > 0) {
        Display_fillRect(0, 0, Display_width(), HUD_H, RED);
        Display_setTextSize(1, 1);
        Display_setTextColor(WHITE);
        Display_setCursor(37, 4);
        Display_print("SPEED UP!");
        return;
    }

    Display_fillRect(0, 0, Display_width(), HUD_H, BLACK);
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);

    snprintf(text, sizeof(text), "Score:%u", (unsigned)score);
    Display_setCursor(2, 4);
    Display_print(text);

    // one '+' for each time the difficulty has gone up this game
    snprintf(text, sizeof(text), "LVL:%u%s", (unsigned)level, (game.phase == 2) ? "++" : ((game.phase == 1) ? "+" : ""));
    Display_setCursor(84, 4);
    Display_print(text);
}

void Display_GameWin(uint16_t score)
{
    char text[20];
    Display_setRotation(0); // back to portrait for the menus
    Display_fillScreen(BLACK);
    // display winning text
    Display_setTextSize(2, 2);
    Display_setTextColor(GREEN);
    Display_setCursor(16, 20);
    Display_print("YOU WIN!");

    // Final score and return text
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);
    Display_setCursor(31, 60);
    Display_print("FINAL SCORE");
    // Display score
    snprintf(text, sizeof(text), "%d", score);
    Display_setTextSize(3, 3);
    Display_setTextColor(YELLOW);
   Display_setCursor(64 - 9 * (int)strlen(text), 76);
    Display_print(text);
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);
    Display_setCursor(22, 130);
    Display_print("Press joystick");
    Display_setCursor(37, 142);
    Display_print("to return");
}

void Display_GameLose(uint16_t score)
{
    char text[20];
    Display_setRotation(0); // back to portrait for the menus
    Display_fillScreen(BLACK);
    // display losing text
    Display_setTextSize(2, 2);
    Display_setTextColor(RED);
    Display_setCursor(10, 20);
    Display_print("GAME OVER");

    // Final score text
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);
    Display_setCursor(31, 60);
    Display_print("FINAL SCORE");
    // Display score
    snprintf(text, sizeof(text), "%d", score);
    Display_setTextSize(3, 3);
    Display_setTextColor(YELLOW);
    Display_setCursor(64 - 9 * (int)strlen(text), 76);
    Display_print(text);
    // Return instructions
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);
    Display_setCursor(22, 130);
    Display_print("Press joystick");
    Display_setCursor(37, 142);
    Display_print("to return");
}


// -----------------------------------------------------------------------------------------------
//  MAZE DRAWING METHODS
// -----------------------------------------------------------------------------------------------

// The game is drawn in portrait (128 x 160): 16 px score bar on top, then the 16 x 18 tile maze.
// Only tiles that changed are redrawn each tick so the display keeps up.

static const uint16_t WALL_COLOR[MAP_COUNT] = { BLUE, GREEN, ORANGE, WHITE };

// what a tile currently looks like (dot, trail, fruit); used to spot tiles that need a redraw
static uint8_t shownTile[MAZE_H][MAZE_W];
static uint16_t shownScore;


static uint8_t TileLook(int tx, int ty)
{
    uint8_t look = game.dots[ty][tx] ? 1U : 0U;
    if (game.trail[ty][tx]) {
        look |= 2U;
    }
    const Fruit_t *f = &game.powerUp.fruit;
    if (f->is_active && f->tx == tx && f->ty == ty) {
        look |= (uint8_t)(f->type << 2);
    }
    return look;
}

// terrain color of a tile (no dot / arrow / fruit)
static uint16_t TileBg(int tx, int ty)
{
    Tile_t t = game.maze[ty][tx];
    if (t == WALL) {
        return WALL_COLOR[game.map];
    } else if (game.trail[ty][tx]) {
        return SLUDGE;
    } else if (t == ICE) {
        return ICE_BLUE;
    } else if (t == QUICKSAND) {
        return SAND;
    } else if (BeltDir(t) != NONE) {
        return GRAY;
    }
    return BLACK;
}

static void Display_Tile(int tx, int ty)
{
    if (!inBounds(tx, ty)) {
        return;
    }
    int x = tx * TILE_PX;
    int y = ty * TILE_PX + HUD_H;
    int cx = x + TILE_PX / 2;
    int cy = y + TILE_PX / 2;
    Tile_t t = game.maze[ty][tx];

    // background (terrain)
    Display_fillRect(x, y, TILE_PX, TILE_PX, TileBg(tx, ty));

    // conveyor arrow
    switch (t) {
        case BELT_UP:
            Display_fillTriangle(cx - 2, cy + 1, cx + 1, cy + 1, cx - 1, cy - 2, BLACK);
            break;
        case BELT_DOWN:
            Display_fillTriangle(cx - 2, cy - 2, cx + 1, cy - 2, cx - 1, cy + 1, BLACK);
            break;
        case BELT_LEFT:
            Display_fillTriangle(cx + 1, cy - 2, cx + 1, cy + 1, cx - 2, cy - 1, BLACK);
            break;
        case BELT_RIGHT:
            Display_fillTriangle(cx - 2, cy - 2, cx - 2, cy + 1, cx + 1, cy - 1, BLACK);
            break;
        default:
            break;
    }

    // dot
    if (game.dots[ty][tx]) {
        Display_fillRect(cx - 1, cy - 1, 2, 2, PEACH);
    }

    // fruit (color shows the power-up)
    const Fruit_t *f = &game.powerUp.fruit;
    if (f->is_active && f->tx == tx && f->ty == ty) {
        static const uint16_t FRUIT_COLOR[FRUIT_TYPE_COUNT] = { BLACK, CYAN, PINK, GREEN, RED };
        Display_fillCircle(cx - 1, cy - 1, 3, FRUIT_COLOR[f->type]);
    }

    shownTile[ty][tx] = TileLook(tx, ty);
}

// redraw the tiles under a sprite's 7x7 box (pixel center px, py in maze space)
static void Display_EraseSprite(int px, int py)
{
    for (int ty = (py - 3) / TILE_PX; ty <= (py + 3) / TILE_PX; ty++) {
        for (int tx = (px - 3) / TILE_PX; tx <= (px + 3) / TILE_PX; tx++) {
            Display_Tile(tx, ty);
        }
    }
}

// -----------------------------------------------------------------------------------------------
//  CHARACTER DRAWING METHODS
// -----------------------------------------------------------------------------------------------

// POSITION_T = X, Y
// DIRECTION_T = UP, DOWN, LEFT, RIGHT
void Display_Pacman(int x, int y,
                    Direction_t direction,
                    bool mouthOpen,
                    uint16_t color)
{
    for (int dy = -3; dy <= 3; dy++)
    {
        for (int dx = -3; dx <= 3; dx++){
            // Outside Pacman's circular body
            if (dx * dx + dy * dy > 10) continue;
            bool mouth = false;
            if (mouthOpen){
                switch (direction){
                    case UP:
                        mouth = dy <= 0 &&
                                dx >= -1 && dx <= 1;
                        break;

                    case DOWN:
                        mouth = dy >= 0 &&
                                dx >= -1 && dx <= 1;
                        break;

                    case LEFT:
                        mouth = dx <= 0 &&
                                dy >= -1 && dy <= 1;
                        break;

                    case RIGHT:
                    default:
                        mouth = dx >= 0 &&
                                dy >= -1 && dy <= 1;
                        break;
                }
            }
            // Leave the background visible in the mouth
            if (!mouth)
            {
                Display_fillRect(x + dx, y + dy, 1, 1, color);
            }
        }
    }
}

void Display_Ghost(int x, int y, uint16_t color, bool chasing)
{
    // Head
    Display_fillCircle(x, y, 3, color);
    // Body
    Display_fillRect(x - 3, y, 7, 4, color);
    // Bottom cutout
    Display_fillRect(x - 1, y + 3, 1, 1, BLACK);
    Display_fillRect(x + 1, y + 3, 1, 1, BLACK);
    // Change eye color if ghost is chasing Pacman
    uint16_t eyeColor = chasing ? YELLOW : WHITE;
    Display_fillRect(x - 2, y - 1, 2, 2, eyeColor);
    Display_fillRect(x + 1, y - 1, 2, 2, eyeColor);
}


// -----------------------------------------------------------------------------------------------
//  FRAME DRAWING (called from the state machine)
// -----------------------------------------------------------------------------------------------
typedef struct {
    int x; // last drawn center, maze pixels
    int y;
    uint8_t look; // last drawn mouth / eyes / color state
} Shown_t;

static Shown_t shownPac;
static Shown_t shownGhost[MAX_GHOSTS];
static const uint16_t GHOST_COLOR[4] = { RED, PINK, CYAN, ORANGE };

static void Display_Sprites(void)
{
    const Pacman_t *p = &game.pacman;
    // facing from the eased heading: 0 right, 1 down, 2 left, 3 up
    static const Direction_t FACING[4] = { RIGHT, DOWN, LEFT, UP };
    bool mouthOpen = (p->speed > 0) && ((timer / 10U) & 1U);
    Display_Pacman(p->x >> Q, (p->y >> Q) + HUD_H, FACING[((p->heading + 32) >> 6) & 3],
                   mouthOpen, p->phasing ? WHITE : YELLOW);

    for (int i = 0; i < MAX_GHOSTS; i++) {
        const Ghost_t *g = &game.ghosts[i];
        Display_Ghost(g->x >> Q, (g->y >> Q) + HUD_H, g->frozen ? ICE_BLUE : GHOST_COLOR[i], g->chasing);
    }
}

static uint8_t PacLook(void)
{
    const Pacman_t *p = &game.pacman;
    bool mouthOpen = (p->speed > 0) && ((timer / 10U) & 1U);
    return (uint8_t)((((p->heading + 32) >> 6) & 3) | (mouthOpen << 2) | (p->phasing << 3));
}

static uint8_t GhostLook(const Ghost_t *g)
{
    return (uint8_t)(g->chasing | (g->frozen << 1));
}

// remember where every sprite was drawn
static void Display_RememberSprites(void)
{
    shownPac = (Shown_t){ game.pacman.x >> Q, game.pacman.y >> Q, PacLook() };
    for (int i = 0; i < MAX_GHOSTS; i++) {
        shownGhost[i] = (Shown_t){ game.ghosts[i].x >> Q, game.ghosts[i].y >> Q, GhostLook(&game.ghosts[i]) };
    }
}

// -----------------------------------------------------------------------------------------------
//  MAGNET RING (shows the magnet's pull radius around Pac-Man)
// -----------------------------------------------------------------------------------------------
static bool shownMagnetOn;
static int shownMagnetX, shownMagnetY; // ring center last drawn, maze pixels
// Draws (or erases) the magnet ring one pixel at a time, centered on cx, cy in maze pixels.
// Clipped to the maze so it never draws over the score bar. Erasing puts back the terrain or dot
// color under each pixel, so nothing else on screen (like Pac-Man or a ghost) gets wiped.
static void Display_MagnetRing(int cx, int cy, bool erase)
{
    const Fruit_t *f = &game.powerUp.fruit;
    int x = MAGNET_RADIUS_PX;
    int y = 0;
    int err = 1 - x;
    while (x >= y) {
        const int px[8] = { cx + x, cx + y, cx - y, cx - x, cx - x, cx - y, cx + y, cx + x };
        const int py[8] = { cy + y, cy + x, cy + x, cy + y, cy - y, cy - x, cy - x, cy - y };
        for (int i = 0; i < 8; i++) {
            if (px[i] < 0 || px[i] >= MAZE_W * TILE_PX || py[i] < 0 || py[i] >= MAZE_H * TILE_PX) {
                continue;
            }
            int tx = px[i] / TILE_PX;
            int ty = py[i] / TILE_PX;
            uint16_t color = FX_MAGNET;

            if (erase) {
                if (BeltDir(game.maze[ty][tx]) != NONE || (f->is_active && f->tx == tx && f->ty == ty)) {
                    shownTile[ty][tx] = 0xFF; // arrow or fruit here: step 2 redraws the whole tile
                    continue;
                }
                // terrain color, or the dot color if the pixel is on the 2x2 dot
                int dx = px[i] - (tx * TILE_PX + TILE_PX / 2);
                int dy = py[i] - (ty * TILE_PX + TILE_PX / 2);
                bool onDot = game.dots[ty][tx] && dx >= -1 && dx <= 0 && dy >= -1 && dy <= 0;
                color = onDot ? PEACH : TileBg(tx, ty);
            }
            Display_drawPixel(px[i], py[i] + HUD_H, color);
        }
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

static bool shownBanner;

void Game_DrawFull(void)
{
    Display_setRotation(0); // portrait: 128 x 160
    Display_fillScreen(BLACK);
    for (int ty = 0; ty < MAZE_H; ty++) {
        for (int tx = 0; tx < MAZE_W; tx++) {
            Display_Tile(tx, ty);
        }
    }
    speedUpEnd = timer; // a new game never starts with the banner
    shownBanner = false;
    shownScore = game.score;
    Display_Score(game.score, game.level);
    shownMagnetOn = false; // the ring is drawn on the next update if the magnet is running
    Display_Sprites();
    Display_RememberSprites();
}

void Game_DrawOnlyChanged(void)
{
    bool changed = false;
    
    // 0. magnet ring: move it first, before the sprites are erased, so they are only blank for a moment
    bool magnetOn = (game.powerUp.active == FRUIT_MAGNET);
    int pacX = game.pacman.x >> Q;
    int pacY = game.pacman.y >> Q;
    if (shownMagnetOn && (!magnetOn || pacX != shownMagnetX || pacY != shownMagnetY)) {
        Display_MagnetRing(shownMagnetX, shownMagnetY, true);
        changed = true;
    }
    if (magnetOn != shownMagnetOn) {
        changed = true;
    }
    shownMagnetOn = magnetOn;
    shownMagnetX = pacX;
    shownMagnetY = pacY;

    // 1. erase sprites that moved or changed look
    if ((game.pacman.x >> Q) != shownPac.x || (game.pacman.y >> Q) != shownPac.y || PacLook() != shownPac.look) {
        Display_EraseSprite(shownPac.x, shownPac.y);
        changed = true;
    }
    for (int i = 0; i < MAX_GHOSTS; i++) {
        const Ghost_t *g = &game.ghosts[i];
        if ((g->x >> Q) != shownGhost[i].x || (g->y >> Q) != shownGhost[i].y || GhostLook(g) != shownGhost[i].look) {
            Display_EraseSprite(shownGhost[i].x, shownGhost[i].y);
            changed = true;
        }
    }

    // 2. tiles whose dot / trail / fruit changed
    for (int ty = 0; ty < MAZE_H; ty++) {
        for (int tx = 0; tx < MAZE_W; tx++) {
            if (TileLook(tx, ty) != shownTile[ty][tx]) {
                Display_Tile(tx, ty);
                changed = true;
            }
        }
    }

    // 3. redraw sprites that moved or changed look
    if (changed) {
        Display_Sprites();
        Display_RememberSprites();
        if (magnetOn) {
            Display_MagnetRing(pacX, pacY, false); // ring last, so sprites are redrawn right after their erase
        }
    }

        // 4. score bar (shows "SPEED UP!" for a moment after the difficulty goes up)
    bool banner = (int32_t)(speedUpEnd - timer) > 0;
    if (banner != shownBanner || game.score != shownScore) {
        shownBanner = banner;
        shownScore = game.score;
        Display_Score(game.score, game.level);
    }

}

// -----------------------------------------------------------------------------------------------
//  BUZZER (plays a tone while a ghost is chasing)
// -----------------------------------------------------------------------------------------------
#define DOT_BEEP_TICKS 4U   // dot blip length in timer ticks (4 x 10 ms = 40 ms)

static uint32_t dotBeepEnd; // timer value when the current dot blip stops
static uint8_t buzzerMode;  // what the buzzer is playing now: 0 off, 1 chase tone, 2 dot blip

// Dot blip wins over the chase tone; the note is only changed when the mode changes.
static void Buzzer_Update(bool chasing)
{
    uint8_t mode = ((int32_t)(dotBeepEnd - timer) > 0) ? 2U : (chasing ? 1U : 0U);
    if (mode == buzzerMode) {
        return;
    }
    buzzerMode = mode;

    if (mode == 0U) {
        buzzerDisable(&buzzer1);
        return;
    }
    if (mode == 2U) {
        buzzerSetNote(&buzzer1, NOTE_E, 2); // short high note for a dot
    } else {
        buzzerSetNote(&buzzer1, NOTE_A, 1); // chase tone
    }
    if (!buzzer1.currBuzzerState) {
        buzzerEnable(&buzzer1);
    }
}

static void Buzzer_Off(void)
{
    dotBeepEnd = timer; // cancel any blip still playing
    Buzzer_Update(false);
}




void Pacman_State_Machine(void){
    // ---- inputs (active low) ----
    uint32_t buttons = TFTShield18_readButtons();
    // the shield's LEFT now points up the screen, RIGHT down, DOWN left and UP right.
    bool selectPressed = (buttons & TFTSHIELD_BUTTON_IN)    == 0;
    bool setPressed    = (SET_BUTTON_PORT->IDR & SET_BUTTON_PIN) == 0;
    bool upPressed     = (buttons & TFTSHIELD_BUTTON_LEFT)  == 0;
    bool downPressed   = (buttons & TFTSHIELD_BUTTON_RIGHT) == 0;
    bool leftPressed   = (buttons & TFTSHIELD_BUTTON_DOWN)  == 0;
    bool rightPressed  = (buttons & TFTSHIELD_BUTTON_UP)    == 0;
 
    static bool wasSelect = false, wasLeft = false, wasRight = false, wasSet = false;
    bool selectJustPressed = selectPressed && !wasSelect;
    bool leftJustPressed   = leftPressed    && !wasLeft;
    bool rightJustPressed  = rightPressed   && !wasRight;
    // map button: ignore a second press within 200 ms (button bounce)
    static uint32_t lastSetTick = 0;
    bool setJustPressed = setPressed && !wasSet && (timer - lastSetTick) >= 20U;
    if (setJustPressed) {
        lastSetTick = timer;
    }
    wasSelect = selectPressed;
    wasSet    = setPressed;
    wasLeft   = leftPressed;
    wasRight  = rightPressed;
 
    // true on the first call after a state change (used to fire UI hooks once)
    static State_t lastState = (State_t)0xFF;
    bool entered = (currentState != lastState);
    lastState = currentState;
    
    // switch state for each possible guitar hero state
    switch (currentState) {
        case IDLE: {
            if (entered) {
                ChaseLed_Set(false);
                Buzzer_Off();
                Display_Welcome(selectedLevel, selectedMap);
            }
 
            // Left/Right picks the map until SET locks it in; SET again unlocks it
            if (setJustPressed) {
                mapLocked = !mapLocked;
                Display_Map(selectedMap);
            } else if (!mapLocked && leftJustPressed) {
                selectedMap = (MapId_t)((selectedMap + MAP_COUNT - 1) % MAP_COUNT);
                Display_Map(selectedMap);
            } else if (!mapLocked && rightJustPressed) {
                selectedMap = (MapId_t)((selectedMap + 1) % MAP_COUNT);
                Display_Map(selectedMap);
            }
 
            // Read the knob once when Select is pressed
            // If the read fails, stay in IDLE so the player can press Select again
            uint8_t level;
            // Read potentiometer and update display
            if (ReadDifficulty(&level)){
                if (level != selectedLevel){
                    selectedLevel = level;
                    Display_Level(selectedLevel);
                }
            }
            if (selectJustPressed) {
                selectedLevel = level;
                Game_Init(selectedLevel, selectedMap); // maze is loaded while the countdown shows
                countdownStartTick = timer;
                countdownNumber = 3U;
                shownCountdown = 0xFF;
                currentState = COUNTDOWN;
            }
            break;
        }
 
        case COUNTDOWN: {
            // TIM2 adds one tick every 10 ms, so 100 ticks equal one second.
            uint32_t elapsedSeconds = (timer - countdownStartTick) / 100U;
 
            if (elapsedSeconds >= 3U) {
                countdownNumber = 0U;
                lastGameTick = timer;
                currentState = PLAY_SEQUENCE;
            } else {
                countdownNumber = (uint8_t)(3U - elapsedSeconds);
                if (countdownNumber != shownCountdown) {
                    shownCountdown = countdownNumber;
                    Display_Countdown(countdownNumber);
                }
            }
            break;
        }
 
        case PLAY_SEQUENCE: {
            if (entered) {
                lastGameTick = timer;
                Game_DrawFull();
            }
 
            // Buffer the requested direction; the game applies it at the next junction
            if (upPressed) {
                game.pacman.next_dir = UP;
            } else if (downPressed) {
                game.pacman.next_dir = DOWN;
            } else if (leftPressed) {
                game.pacman.next_dir = LEFT;
            } else if (rightPressed) {
                game.pacman.next_dir = RIGHT;
            }
 
            // Fixed timestep, with a small catch-up limit so a slow frame can't spiral
            State_t result = PLAY_SEQUENCE;
            uint8_t phaseBefore = game.phase;
            uint16_t dotsBefore = game.dotsLeft;
            bool ticked = false;
            uint8_t steps = 0;
            while (result == PLAY_SEQUENCE && (timer - lastGameTick) >= GAME_TICK_TIMER_TICKS) {
                if (steps++ >= MAX_CATCHUP_TICKS) { 
                    lastGameTick = timer; 
                    break; 
                }
                lastGameTick += GAME_TICK_TIMER_TICKS;
                result = Game_Tick();
                ticked = true;
            }
 
            // LED and buzzer both flag a ghost locked on
            bool chasing = Game_AnyGhostChasing();
            ChaseLed_Set(chasing);
            if (game.dotsLeft < dotsBefore) {
                dotBeepEnd = timer + DOT_BEEP_TICKS; // a dot was eaten: start a short blip
            }
            if (game.phase > phaseBefore) {
                speedUpEnd = timer + SPEED_UP_SHOW_TICKS; // difficulty went up: show the banner
            }
            Buzzer_Update(chasing);
            
            if (ticked) {
                Game_DrawOnlyChanged();
            }
 
            if (result != PLAY_SEQUENCE) {
                ChaseLed_Set(false);
                Buzzer_Off();
                currentState = result;
            }
            break;
        }
 
        case GAME_WIN:
            if (entered) {
                Display_GameWin(game.score);
            }
            if (selectJustPressed) {
                currentState = IDLE;
            }
            break;
 
        case GAME_LOSE:
            if (entered) {
                Display_GameLose(game.score);
            }
            if (selectJustPressed) {
                currentState = IDLE;
            }
            break;
 
        // default catch-all sends unforeseen states back to IDLE
        default:
            currentState = IDLE;
            break;
    }
    return;
}
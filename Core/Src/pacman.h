#ifndef PACMAN_H
#define PACMAN_H

#include <stdint.h>
#include <stdbool.h>
#include "main.h"
#include "stm32h5xx_it.h"

// ---------- Display / maze dimensions ----------
#define TILE_PX 8 // each maze tile is 8x8 pixels
#define MAZE_W 16 // 16 * 8 = 128 px wide
#define MAZE_H 18 // 18 * 8 = 144 px tall
#define HUD_H 16 // pixels reserved at top for score/level
#define Q 8 // fixed-point shift (positions/speeds are pixels * 256)

#define MAX_GHOSTS 2 // can go up to 4 later

// ---------- Timing ----------
// TIM2 ticks every 10 ms
// one game tick = 3 timer ticks = 30 ms (~33 Hz)
#define GAME_TICK_TIMER_TICKS 3U
#define MAX_CATCHUP_TICKS 3U

// ---------- power-up numbers ----------
#define MAGNET_RADIUS_PX 28 // magnet pull radius around Pac-Man
#define FREEZE_TICKS 120 // ghost freeze length (also haltTimer start)
#define TRAIL_LIFETIME 150 // ticks a trail tile lasts (value stored in game.trail)

// ---------- Enums ----------
typedef enum {
    NONE,
    UP,
    DOWN,
    LEFT,
    RIGHT
} Direction_t;

typedef enum {
    EMPTY,
    WALL,
    ICE,
    QUICKSAND,
    BELT_UP,
    BELT_DOWN,
    BELT_LEFT,
    BELT_RIGHT
} Tile_t;

typedef enum {
    MAP_STANDARD, // typical arcade, easiest
    MAP_JUNGLE, // green/red/pink/purple, lots of conveyor belts
    MAP_DESERT, // yellow/green, lots of quicksand
    MAP_TUNDRA, // white/blue, lots of ice
    MAP_COUNT
} MapId_t;

typedef enum {
    FRUIT_NONE,
    FRUIT_FREEZE, // ghosts trapped in ice for a few seconds, then melt
    FRUIT_PHASE, // PAC-MAN walks through (interior) walls
    FRUIT_TRAIL, // PAC-MAN leaves sludge that slows ghosts
    FRUIT_MAGNET, // pulls in dots within MAGNET_RADIUS_PX
    FRUIT_TYPE_COUNT
} FruitType_t;

typedef enum {
    IDLE,
    COUNTDOWN,
    PLAY_SEQUENCE,
    GAME_WIN,
    GAME_LOSE
} State_t;

// ---------- structs ----------
typedef struct {
    int32_t x; // center of sprite, Q8 pixels (maze space, no HUD offset)
    int32_t y;
    Direction_t dir; // current travel direction
    Direction_t next_dir; // requested (buffered) direction
    int16_t speed; // current speed, Q8 px/tick
    int16_t max_speed;
    int16_t acceleration; // Q8 px/tick^2
    uint8_t heading; // eased facing angle for drawing: 0=right 64=down 128=left 192=up
    bool    phasing; // true while allowed to pass through interior walls
    uint8_t sandTicks; // how long he has been stuck in quicksand (affects slowdown)
} Pacman_t;

typedef struct {
    int32_t x; // center of sprite, Q8 pixels
    int32_t y;
    Direction_t dir;
    int16_t speed; // base Q8 px/tick, set from level (dynamic bonus added at runtime)
    bool chasing; // true when locked on (drives the LED / chase buzzer)
    bool frozen; // trapped in ice (freeze power-up)
    uint16_t haltTimer; // ticks left frozen (0 = free); use haltTimer / FREEZE_TICKS for the melt animation
} Ghost_t;

typedef struct {
    FruitType_t type;
    uint8_t tx; // tile coordinates
    uint8_t ty;
    bool is_active; // currently sitting on the map
    uint16_t ttl; // ticks until it despawns
} Fruit_t;

typedef struct {
    Fruit_t fruit; // the fruit currently on the map
    FruitType_t active; // effect currently running (FRUIT_NONE if none)
    uint16_t spawnTimer; // ticks until next fruit spawns
    uint16_t activeTimer; // ticks remaining for the running effect
} PowerUp_t;

typedef struct {
    Tile_t maze[MAZE_H][MAZE_W]; // terrain layer
    uint8_t dots[MAZE_H][MAZE_W]; // 1 = dot present
    uint8_t trail[MAZE_H][MAZE_W]; // ticks of trail remaining (slows ghosts)
    uint16_t dotsLeft;
    uint16_t dotsTotal;
    uint16_t score;
    uint8_t level; // 1..10 (the pot gives 1..3)
    uint8_t phase; // dynamic difficulty: 0, 1 (>=1/3 done), 2 (>=2/3 done)
    MapId_t map;
    Pacman_t pacman;
    Ghost_t ghosts[MAX_GHOSTS];
    PowerUp_t powerUp;
} Game_t;

extern Game_t game;
extern State_t currentState;

// ---------- game logic ----------
void Game_Init(uint8_t level, MapId_t map);
State_t Game_Tick(void);
bool Game_AnyGhostChasing(void);

// ---------- UI hooks (implemented by the UI partner) ----------
void Game_DrawFull(void);
void Game_DrawDirty(void);
void Pacman_UI_ShowIdle(void);
void Pacman_UI_ShowCountdown(uint8_t n);
void Pacman_UI_ShowWin(uint16_t score);
void Pacman_UI_ShowLose(uint16_t score);

void Pacman_State_Machine(void);
void Pacman_GPIO_Init(void);
void Pacman_ADC_Init(void);
uint8_t Pacman_GetDifficulty(void);
uint8_t Pacman_GetCountdown(void);
MapId_t Pacman_GetMap(void);

#endif
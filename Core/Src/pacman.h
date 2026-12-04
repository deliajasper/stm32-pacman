#ifndef PACMAN_H
#define PACMAN_H

#include <stdint.h>
#include <stdbool.h>
#include "main.h"
#include "stm32h5xx_it.h"

// ---------- Display / maze dimensions ----------
#define TILE_PX     8       // each maze tile is 8x8 pixels
#define MAZE_W      16      // 16 * 8 = 128 px wide
#define MAZE_H      18      // 18 * 8 = 144 px tall
#define HUD_H       16      // pixels reserved at top for score/level
#define Q           8       // fixed-point shift (positions/speeds are pixels * 256)

#define MAX_GHOSTS  2       // can go up to 4 later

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
    MUD,
    BELT_UP,
    BELT_DOWN,
    BELT_LEFT,
    BELT_RIGHT
} Tile_t;

typedef enum {
    FRUIT_NONE,
    FRUIT_FREEZE, // ghosts freeze
    FRUIT_PHASE, // ghosts can pass through walls
    FRUIT_TRAIL // pacman leaves a trail that slows ghosts
} FruitType_t;

typedef enum {
    IDLE,
    COUNTDOWN,
    PLAY_SEQUENCE,
    GAME_WIN,
    GAME_LOSE
} State_t;

// ---------- Structs ----------
typedef struct {
    int32_t x; // center of sprite, Q8 pixels (maze space, no HUD offset)
    int32_t y;
    Direction_t dir; // current travel direction
    Direction_t next_dir; // requested direction (written by the button code)
    int16_t speed; // current speed, Q8 px/tick
    int16_t max_speed;
    int16_t acceleration; // Q8 px/tick^2
} Pacman_t;

typedef struct {
    int32_t x; // center of sprite, Q8 pixels
    int32_t y;
    Direction_t dir;
    int16_t speed; // Q8 px/tick, set from level
    bool chasing; // true when locked on (drives the LED and chase buzzer)
    bool frozen; // freeze fruit effect
    bool phasing; // phase fruit effect (ignores walls)
} Ghost_t;

typedef struct {
    FruitType_t type;
    uint8_t tx; // tile coordinates
    uint8_t ty;
    bool is_active; // currently sitting on the map
} Fruit_t;

typedef struct {
    Fruit_t fruit; // the fruit currently on the map
    FruitType_t active; // which effect is currently running (FRUIT_NONE if none)
    uint16_t spawnTimer; // ticks until next fruit spawns
    uint16_t activeTimer; // ticks remaining for the running effect
} PowerUp_t;

typedef struct {
    Tile_t maze[MAZE_H][MAZE_W]; // terrain layer
    uint8_t dots[MAZE_H][MAZE_W]; // 1 = dot present
    uint8_t trail[MAZE_H][MAZE_W]; // ticks of trail remaining (slows ghosts)
    uint16_t dotsLeft;
    uint16_t score;
    uint8_t level; // 1..10, from the ADC
    Pacman_t pacman;
    Ghost_t ghosts[MAX_GHOSTS];
    PowerUp_t powerUp;
} Game_t;

// ---------- Globals ----------
extern Game_t game;
extern State_t currentState; // defined in the state machine .c file

void Game_Init(uint8_t level); // call when COUNTDOWN finishes
State_t Game_Tick(void); // one update; returns PLAY_SEQUENCE, GAME_WIN, or GAME_LOSE
void Game_DrawFull(void); // draw maze + HUD once
void Game_DrawDirty(void); // redraw only what moved

void Ghost_Update(Ghost_t *g);

void Pacman_State_Machine(void);

#endif
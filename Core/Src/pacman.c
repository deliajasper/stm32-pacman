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

// COLORS USED
// base colors selected from: https://upload.vidi-x.org/code/colour_code.html
#define BLACK   0x0000
#define WHITE   0xFFFF
#define YELLOW  0xFFE0
#define BLUE    0x001F
#define RED     0xF800
#define PINK    0xF81F
#define CYAN    0x07FF
#define GREEN   0x07E0

// Define the states of the Guitar Hero game
typedef enum{
    IDLE,
    COUNTDOWN,
    PLAY_SEQUENCE,
    GAME_WIN,
    GAME_LOSE
} State_t;

void Display_Init(void)
{
    Display_setRotation(1);
    Display_fillScreen(BLACK);
}

// -----------------------------------------------------------------------------------------------
//  GAME STATE BASED AND INFO METHODS
// -----------------------------------------------------------------------------------------------

void Display_Level(uint8_t level)
{
    char text[20];

    // Clear previous level
    Display_fillRect(20, 64, 120, 20, BLACK);
    // display current level
    snprintf(text, sizeof(text), "LEVEL: %d", level);
    Display_setTextSize(2, 2);
    Display_setTextColor(WHITE);
    Display_setCursor(26, 67);
    Display_print(text);
}

void Display_Welcome(uint8_t level)
{
    Display_fillScreen(BLACK);
    // Blue border
    Display_fillRect(4, 4, 152, 2, BLUE);
    Display_fillRect(4, 122, 152, 2, BLUE);
    Display_fillRect(4, 4, 2, 120, BLUE);
    Display_fillRect(154, 4, 2, 120, BLUE);

    // GAME TITLE
    Display_setTextColor(YELLOW);
    Display_setTextSize(3, 3);
    Display_setCursor(26, 12);
    Display_print("PACMAN");

    // PACMAN DECAL
    Display_fillCircle(36, 48, 10, YELLOW);
    Display_fillRect(36, 45, 11, 6, BLACK);

    // DOTS
    Display_fillCircle(56, 48, 2, WHITE);
    Display_fillCircle(68, 48, 2, WHITE);
    Display_fillCircle(80, 48, 2, WHITE);

    // GHOST DECALS
    Display_fillCircle(100, 48, 8, RED);
    Display_fillRect(92, 48, 17, 8, RED);
    Display_fillCircle(123, 48, 8, PINK);
    Display_fillRect(115, 48, 17, 8, PINK);

    // STARTING TEXT
    Display_setTextColor(WHITE);
    Display_setTextSize(1, 1);
    Display_setCursor(8, 90);
    Display_print("Turn knob to set level");
    Display_setCursor(12, 108);
    Display_print("Press joystick to begin");
    Display_Level(level);
}

void Display_Countdown(uint8_t count)
{
    char text[4];
    Display_fillScreen(BLACK);
    // displays countdown text
    Display_setTextSize(2, 2);
    Display_setTextColor(WHITE);
    Display_setCursor(20, 15);
    Display_print("GET READY!");
    // displays the number passed in, may have to reformat with others code
    snprintf(text, sizeof(text), "%d", count);
    // displays the countdown number
    Display_setTextSize(8, 8);
    Display_setTextColor(YELLOW);
    Display_setCursor(56, 45);
    Display_print(text);
}

void Display_Score(uint16_t score, uint8_t level)
{
    char text[20];
    // clear top text bar 
    Display_fillRect(0, 0, SCREEN_WIDTH, 16, BLACK);
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);
    // display score and level text
    snprintf(text, sizeof(text), "Score: %d", score);
    Display_setCursor(2, 4);
    Display_print(text);
    snprintf(text, sizeof(text), "Level: %d", level);
    Display_setCursor(100, 4);
    Display_print(text);
}

void Display_GameWin(uint16_t score)
{
    char text[20];
    Display_fillScreen(BLACK);
    // display winning text
    Display_setTextSize(2, 2);
    Display_setTextColor(GREEN);
    Display_setCursor(32, 15);
    Display_print("YOU WIN!");

    // Final score and return text
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);
    Display_setCursor(47, 55);
    Display_print("FINAL SCORE");
    // Display score
    snprintf(text, sizeof(text), "%d", score);
    Display_setTextSize(3, 3);
    Display_setTextColor(YELLOW);
    Display_setCursor(80 - 9 * (int)strlen(text), 70);
    Display_print(text);
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);
    Display_setCursor(8, 110);
    Display_print("Press joystick to return");
}

void Display_GameLose(uint16_t score)
{
    char text[20];
    Display_fillScreen(BLACK);
    // display losing text
    Display_setTextSize(2, 2);
    Display_setTextColor(RED);
    Display_setCursor(26, 15);
    Display_print("GAME OVER");

    // Final score text
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);
    Display_setCursor(47, 55);
    Display_print("FINAL SCORE");
    // Display score
    snprintf(text, sizeof(text), "%d", score);
    Display_setTextSize(3, 3);
    Display_setTextColor(YELLOW);
    Display_setCursor(80 - 9 * (int)strlen(text), 70);
    Display_print(text);
    // Return instructions
    Display_setTextSize(1, 1);
    Display_setTextColor(WHITE);
    Display_setCursor(8, 110);
    Display_print("Press joystick to return");
}


// -----------------------------------------------------------------------------------------------
//  MAZE DRAWING METHODS
// -----------------------------------------------------------------------------------------------

// ADD MAZE CODE


// -----------------------------------------------------------------------------------------------
//  CHARACTER DRAWING METHODS
// -----------------------------------------------------------------------------------------------

// POSITION_T = X, Y
// DIRECTION_T = UP, DOWN, LEFT, RIGHT
// FILL IN TILE SIZE W/ OTHER CODE
void Display_Pacman(Position_t pos, Direction_t direction, bool mouthOpen)
{
    int x = pos.x * TILE_SIZE + TILE_SIZE / 2;
    int y = pos.y * TILE_SIZE + TILE_SIZE / 2 + MAZE_BORDER_OFFSET_Y;

    // Pacman's body
    Display_fillCircle(x, y, 3, YELLOW);
    // if mouth is closed, its just a circle
    if (!mouthOpen)
    { return; }

    // draws mouth based on movement direction
    switch (direction)
    {
        case UP:
            Display_fillRect(x - 1, y - 3, 3, 4, BLACK);
            break;

        case DOWN:
            Display_fillRect(x - 1, y, 3, 4, BLACK);
            break;

        case LEFT:
            Display_fillRect(x - 3, y - 1, 4, 3, BLACK);
            break;

        case RIGHT:
            Display_fillRect(x, y - 1, 4, 3, BLACK);
            break;
    }
}

void Display_Ghost(Position_t pos, uint16_t color, bool chasing)
{
    int x = pos.x * TILE_SIZE + TILE_SIZE / 2;
    int y = pos.y * TILE_SIZE + TILE_SIZE / 2 + MAZE_BORDER_OFFSET_Y;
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
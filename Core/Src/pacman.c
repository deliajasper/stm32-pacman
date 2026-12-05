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

// BUTTONS: PC2
#define CHASE_LED_PIN    GPIO_PIN_2
#define CHASE_LED_PORT GPIOC

//unused push buttons, add back in if we want to use these instead of the ada fruit joystick
//#define BUTTON_BLUE_PIN GPIO_PIN_5 
//#define BUTTON_BLUE_PORT GPIOC

// #define BUTTON_RED_PIN GPIO_PIN_11 
// #define BUTTON_RED_PORT GPIOC

// #define BUTTON_GREEN_PIN GPIO_PIN_8 
// #define BUTTON_GREEN_PORT GPIOB

// #define BUTTON_YELLOW_PIN GPIO_PIN_3 
// #define BUTTON_YELLOW_PORT GPIOC

void Pacman_GPIO_Init(void)
{
    RCC->AHB2ENR |= RCC_AHB2ENR_GPIOCEN;
    (void)RCC->AHB2ENR;

    // PC3 uses Guitar Hero's input with a pull-up. 
    GPIOC->MODER &= ~MODER_MASK(3);
    GPIOC->PUPDR &= ~PUPDR_MASK(3);
    GPIOC->PUPDR |= PUPDR_PU(3);

    // PC2 uses Simon's output setup and starts off. 
    GPIOC->ODR &= ~CHASE_LED_PIN;
    GPIOC->MODER &= ~MODER_MASK(2);
    GPIOC->MODER |= MODER_OUT(2);
    GPIOC->PUPDR &= ~PUPDR_MASK(2);
}

// BUZZER: PA8
#define BUZZER_PIN GPIO_PIN_8
#define BUZZER_PORT GPIOA

// Define the states of the Guitar Hero game
typedef enum{
    IDLE,
    COUNTDOWN,
    PLAY_SEQUENCE,
    GAME_WIN,
    GAME_LOSE
} State_t;

static State_t currentState = IDLE;

void Pacman_TimerTick(void) //taken and repurposed from guitar hero
{
    static bool lastRaw;
    static bool stablePressed;
    static uint8_t sameCount;

    bool rawPressed = (GPIOC->IDR & START_BUTTON_PIN) == 0U;

    if (rawPressed != lastRaw) {
        lastRaw = rawPressed;
        sameCount = 0;
    } else if (sameCount < 2U) {
        ++sameCount;
    }

    if (sameCount == 2U && stablePressed != rawPressed) {
        stablePressed = rawPressed;
        if (stablePressed) {
            ++startPressCount;
        }
    }
}

void Pacman_State_Machine(void){
    // tracks if select ever gets pressed during the run of the state machine
    bool selectPressed = !(TFTShield18_readButtons() & TFTSHIELD_BUTTON_IN);
    //joystick buttons
    //is this what we are using to move pacman or do you want to use the normal push buttons?
    uint32_t buttons = TFTShield18_readButtons();
    bool upPressed = (buttons & TFTSHIELD_BUTTON_UP) == 0;
    bool rightPressed = (buttons & TFTSHIELD_BUTTON_RIGHT) == 0;
    bool leftPressed = (buttons & TFTSHIELD_BUTTON_LEFT) == 0;
    bool downPressed = (buttons & TFTSHIELD_BUTTON_DOWN) == 0;
    bool selectPressed = (buttons & TFTSHIELD_BUTTON_IN) == 0;
    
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
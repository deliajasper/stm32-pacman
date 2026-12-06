#include "pacman.h"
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
    // Level 1: 0–1365, level 2: 1366–2730, level 3: 2731–4095.
    *level = (uint8_t)(1U + (raw * 3U) / 4096U);
    return true;
}

uint8_t Pacman_GetDifficulty(void)
{
    // Gameplay uses this value to set the ghost speed for the round.
    return selectedLevel;
}

static uint32_t countdownStartTick;
static uint8_t countdownNumber;

uint8_t Pacman_GetCountdown(void)
{
    return countdownNumber;
}

void Pacman_State_Machine(void){
    // tracks if select ever gets pressed during the run of the state machine
    
    //joystick buttons
    //is this what we are using to move pacman or do you want to use the normal push buttons?
    uint32_t buttons = TFTShield18_readButtons();
    bool selectPressed = !(TFTShield18_readButtons() & TFTSHIELD_BUTTON_IN);
    bool upPressed = (buttons & TFTSHIELD_BUTTON_UP) == 0;
    bool rightPressed = (buttons & TFTSHIELD_BUTTON_RIGHT) == 0;
    bool leftPressed = (buttons & TFTSHIELD_BUTTON_LEFT) == 0;
    bool downPressed = (buttons & TFTSHIELD_BUTTON_DOWN) == 0;

    static bool wasSelectPressed = false;
    bool selectJustPressed = selectPressed && !wasSelectPressed;
    wasSelectPressed = selectPressed;
    
    // switch state for each possible guitar hero state
    switch(currentState){
        case IDLE:
        // TODO: Welcome screen with the word "PacMan" on the display and instructions to “press the joystick to begin”
        // resets everything and starts the game when select is pressed in the IDLE state
        uint8_t level;

        // Read the knob once when Select is pressed.
        // If the read fails, stay in IDLE so the player can press Select again.
        if (selectJustPressed && ReadDifficulty(&level)) {
            selectedLevel = level;
            countdownStartTick = timer;
            countdownNumber = 3U;
            currentState = COUNTDOWN;
        }
        break;

        case COUNTDOWN:{
        // The system should show a countdown from 3 before starting the game. T
        // when update display is true, reset it and then display 3-2-1 depending on the amount of ticks that has passed
        // TIM2 adds one tick every 10 ms, so 100 ticks equal one second.
        uint32_t elapsedSeconds = (timer - countdownStartTick) / 100U;

        if (elapsedSeconds >= 3U) {
             countdownNumber = 0U;
            currentState = PLAY_SEQUENCE;
        } else {
            countdownNumber = (uint8_t)(3U - elapsedSeconds);
        }
        break;}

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
#ifndef PACMAN_H
#define PACMAN_H

#include <stdint.h>
#include <stdbool.h>
#include "main.h"
#include "stm32h5xx_it.h"

void Pacman_State_Machine(void);
void Pacman_GPIO_Init(void);
void Pacman_ADC_Init(void);
uint8_t Pacman_GetDifficulty(void);
uint8_t Pacman_GetCountdown(void);

#endif
#ifndef PACMAN_H
#define PACMAN_H

#include <stdint.h>
#include <stdbool.h>
#include "main.h"
#include "stm32h5xx_it.h"

void Pacman_State_Machine(void);
void Pacman_GPIO_Init(void);
void Pacman_TimerTick(void);

#endif
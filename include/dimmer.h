#ifndef DIMMER_H
#define DIMMER_H

#include "config.h"

void dimmer_init();
void recalculateDimValue();
void handleZeroCross();
void dimmerLoop();

#endif

#ifndef ACCEL_H
#define ACCEL_H

#include "main.h"

// Driver for the accelerometer on I2C1 (LSM303-style, address 0x19).
// Readings are returned in units of g.

HAL_StatusTypeDef accel_init(void);
HAL_StatusTypeDef accel_read(float *x, float *y, float *z);

#endif

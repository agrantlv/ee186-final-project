#include "accel.h"
#include <stdio.h>

extern I2C_HandleTypeDef hi2c1;

HAL_StatusTypeDef accel_init(void)
{
    // HAL expects the 7-bit I2C address shifted into the upper bits
    uint16_t devAddr = 0x19 << 1;

    // CTRL_REG1_A
    uint16_t ctrlAddr = 0x20;

    // Enable X, Y, Z at 400 Hz in normal mode
    uint8_t ctrlData = 0x77;

    HAL_StatusTypeDef status = HAL_I2C_Mem_Write(&hi2c1, devAddr, ctrlAddr, I2C_MEMADD_SIZE_8BIT, &ctrlData, 1, 100);

    if (status != HAL_OK)
    {
        printf("Failed to configure accelerometer\r\n");
        printf("Status: %d\r\n", status);
        printf("I2C error: 0x%lX\r\n", (unsigned long)HAL_I2C_GetError(&hi2c1));
    }

    return status;
}

HAL_StatusTypeDef accel_read(float *x_g, float *y_g, float *z_g)
{
    uint16_t devAddr = 0x19 << 1;

    // Start at OUT_X_L_A; setting the MSB of the register address makes the
    // sensor auto-increment so all six output registers are read in one go
    uint16_t memAddr = 0x28 | (1 << 7);

    uint8_t accel_data[6];

    HAL_StatusTypeDef status = HAL_I2C_Mem_Read(&hi2c1, devAddr, memAddr, I2C_MEMADD_SIZE_8BIT, accel_data, 6, 10);

    if (status == HAL_OK)
    {
        // Merge low and high bytes
        int16_t x = (int16_t)((accel_data[1] << 8) | accel_data[0]);
        int16_t y = (int16_t)((accel_data[3] << 8) | accel_data[2]);
        int16_t z = (int16_t)((accel_data[5] << 8) | accel_data[4]);

        // In normal mode the data is 10-bit and left-justified, so shift the
        // signed value down to get the raw reading
        int16_t x_raw = x >> 6;
        int16_t y_raw = y >> 6;
        int16_t z_raw = z >> 6;

        // Convert raw measurements to Gs (4 mg per LSB at the +/-2 g range)
        *x_g = x_raw * 0.004f;
        *y_g = y_raw * 0.004f;
        *z_g = z_raw * 0.004f;
    }

    return status;
}

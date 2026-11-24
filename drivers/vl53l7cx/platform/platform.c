/**
  *
  * Copyright (c) 2021 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/sys/util.h>
#include <zephyr/logging/log.h>

#include "platform.h"

#define VL53L7CX_MAX_WRITE_SIZE  32800

static uint8_t tx_buffer[VL53L7CX_MAX_WRITE_SIZE + 2];

LOG_MODULE_REGISTER(vl53_platform, LOG_LEVEL_DBG);

/* Código de retorno ST:
 * 0 = operación correcta
 * 1 = error
 */

/* -------------------------------------------------------
 * Validación del dispositivo
 * ----------------------------------------------------- */

static bool VL53L7CX_PlatformReady(
    VL53L7CX_Platform *p_platform)
{
    if (p_platform == NULL) {
        return false;
    }

    if (p_platform->i2c_dev == NULL) {
        return false;
    }

    if (!device_is_ready(p_platform->i2c_dev)) {
        return false;
    }

    if (p_platform->address > 0x7F) {
        return false;
    }

    return true;
}

uint8_t VL53L7CX_RdByte(
		VL53L7CX_Platform *p_platform,
		uint16_t RegisterAdress,
		uint8_t *p_value)
{
	
	if (p_value == NULL) {
        return 1;
    }

    return VL53L7CX_RdMulti(
        p_platform,
        RegisterAdress,
        p_value,
        1
    );
}

uint8_t VL53L7CX_WrByte(
		VL53L7CX_Platform *p_platform,
		uint16_t RegisterAdress,
		uint8_t value)
{
	return VL53L7CX_WrMulti(
        p_platform,
        RegisterAdress,
        &value,
        1
    );
}

uint8_t VL53L7CX_WrMulti(
    VL53L7CX_Platform *p_platform,
    uint16_t RegisterAdress,
    uint8_t *p_values,
    uint32_t size)
{
    int ret;

    if (!VL53L7CX_PlatformReady(p_platform)) {
        LOG_ERR("I2C Write fail: platform not ready");
        return 1;
    }

    if ((p_values == NULL) && (size > 0)) {
        LOG_ERR("I2C Write fail: NULL data");
        return 1;
    }

    if (size == 0) {
        return 0;
    }

    if (size > VL53L7CX_MAX_WRITE_SIZE) {
        LOG_ERR("I2C Write fail: size too large: %u", size);
        return 1;
    }

    tx_buffer[0] = (uint8_t)(RegisterAdress >> 8);
    tx_buffer[1] = (uint8_t)(RegisterAdress & 0xFF);

    memcpy(&tx_buffer[2], p_values, size);

    // LOG_INF("I2C WRITE: reg=0x%04X size=%u",
    //         RegisterAdress, size);

    ret = i2c_write(
        p_platform->i2c_dev,
        tx_buffer,
        size + 2,
        p_platform->address >> 1
    );

    if (ret != 0) {
        LOG_ERR("I2C WRITE failed: ret=%d", ret);
        return 1;
    }

    return 0;
}

uint8_t VL53L7CX_RdMulti(
		VL53L7CX_Platform *p_platform,
		uint16_t RegisterAdress,
		uint8_t *p_values,
		uint32_t size)
{
	// LOG_INF("VL53L7CX_RdMulti ejecutada");
	int ret;

    if (!VL53L7CX_PlatformReady(p_platform)) {
        LOG_ERR("I2C READ fail 1");
        return 1;
    }

    if ((p_values == NULL) && (size > 0)) {
        LOG_ERR("I2C READ fail 2");
        return 1;
    }

    if (size == 0) {
        return 0;
    }

    /*
     * El registro del VL53L7CX se transmite
     * en formato big-endian.
     */

    uint8_t register_address[2];

    register_address[0] =
        (uint8_t)(RegisterAdress >> 8);

    register_address[1] =
        (uint8_t)(RegisterAdress & 0xFF);

    // uint64_t t0 = k_cycle_get_64();
    /*
     * Escritura de dirección de registro seguida
     * de lectura, con repeated START.
     */

    ret = i2c_write_read(
        p_platform->i2c_dev,
        p_platform->address >> 1,
        register_address,
        sizeof(register_address),
        p_values,
        size
    );

    // if (ret == 0 && size == 1) {
    //     LOG_INF("I2C READ reg=0x%04X value=0x%02X",
    //             RegisterAdress, p_values[0]);
    // }

    // uint32_t elapsed_us = (uint32_t)
    //     k_cyc_to_us_floor64(k_cycle_get_64() - t0);

    // if (size >= 32) {
    //     LOG_INF(
    //         "I2C READ reg=0x%04X size=%u time=%u us ret=%d",
    //         RegisterAdress,
    //         size,
    //         elapsed_us,
    //         ret
    //     );
    // }

    if (ret != 0) {
    LOG_ERR("I2C READ fail: reg=0x%04X size=%u addr=0x%02X ret=%d",
            RegisterAdress, size,
            p_platform->address >> 1, ret);
    }

    return (ret == 0) ? 0 : 1;
}

uint8_t VL53L7CX_Reset_Sensor(
		VL53L7CX_Platform *p_platform)
{

	    if (p_platform == NULL) {
        return 1;
    }

    /*
     * El control de LPn es opcional.
     *
     * Configurar el GPIO con GPIO_ACTIVE_LOW:
     * logical 1 -> nivel físico LOW
     * logical 0 -> nivel físico HIGH
     */

    if (!p_platform->use_lpn) {
        return 0;
    }

    if (!gpio_is_ready_dt(&p_platform->lpn)) {
        return 1;
    }

    if (gpio_pin_configure_dt(
            &p_platform->lpn,
            GPIO_OUTPUT_INACTIVE) != 0) {
        return 1;
    }

    /* LPn LOW: mantener sensor en reset */

    if (gpio_pin_set_dt(
            &p_platform->lpn, 1) != 0) {
        return 1;
    }

    k_msleep(100);

    /* LPn HIGH: liberar reset */

    if (gpio_pin_set_dt(
            &p_platform->lpn, 0) != 0) {
        return 1;
    }

    k_msleep(100);

    return 0;
}

// void VL53L7CX_SwapBuffer(
// 		uint8_t 		*buffer,
// 		uint16_t 	 	 size)
// {
// 	uint32_t i, tmp;
	
// 	/* Example of possible implementation using <string.h> */
// 	for(i = 0; i < size; i = i + 4) 
// 	{
// 		tmp = (
// 		  buffer[i]<<24)
// 		|(buffer[i+1]<<16)
// 		|(buffer[i+2]<<8)
// 		|(buffer[i+3]);
		
// 		memcpy(&(buffer[i]), &tmp, 4);
// 	}
// }

void VL53L7CX_SwapBuffer(uint8_t *buffer, uint16_t size)
{
    if (buffer == NULL || (size % 4U) != 0U) {
        return;
    }

    for (uint32_t i = 0; i < size; i += 4U) {
        uint8_t tmp0 = buffer[i];
        uint8_t tmp1 = buffer[i + 1U];

        buffer[i]     = buffer[i + 3U];
        buffer[i + 1U] = buffer[i + 2U];
        buffer[i + 2U] = tmp1;
        buffer[i + 3U] = tmp0;
    }
}

uint8_t VL53L7CX_WaitMs(
		VL53L7CX_Platform *p_platform,
		uint32_t TimeMs)
{
	ARG_UNUSED(p_platform);
    k_msleep(TimeMs);

    return 0;
}

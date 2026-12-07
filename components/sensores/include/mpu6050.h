#ifndef MPU6050_H
#define MPU6050_H

/* Giroscopio del MPU-6050, por I2C por software (bus_sw.h). Es público solo
 * para main/prueba_giro.c; el resto del firmware usa sensores.h. */

#include <stdint.h>
#include "esp_err.h"

/* Reinicia el chip y lo configura: +/-500 grados/s, filtro de 44 Hz, 100 muestras/s.
 * Devuelve el valor de WHO_AM_I en *id. */
esp_err_t mpu6050_iniciar(uint8_t *id);

/* Velocidad de giro en el eje Z, en grados/s, sin corregir el sesgo.
 * Positivo = antihorario visto desde arriba (chip hacia arriba). */
esp_err_t mpu6050_leer_giro_z(float *dps);

#endif /* MPU6050_H */

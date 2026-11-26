#ifndef BUS_I2C_H
#define BUS_I2C_H

/*
 * Los dos buses I2C de los sensores de luz (el MPU-6050 usa bus_sw.h).
 *   Bus 0 (GPIO 8 y 9):   TSL2591 izquierdo
 *   Bus 1 (GPIO 10 y 11): TSL2591 derecho
 *
 * Lo usa el componente sensores; es público solo para los programas de
 * prueba (main/prueba_luz.c). El resto del firmware usa sensores.h.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

typedef enum {
    BUS_I2C_0 = 0,
    BUS_I2C_1,
    BUS_I2C_CANTIDAD
} bus_i2c_t;

esp_err_t bus_iniciar(bus_i2c_t bus);
esp_err_t bus_agregar(bus_i2c_t bus, uint8_t direccion, i2c_master_dev_handle_t *disp);
bool      bus_responde(bus_i2c_t bus, uint8_t direccion);
void      bus_reiniciar(bus_i2c_t bus);
int       bus_pin_sda(bus_i2c_t bus);
int       bus_pin_scl(bus_i2c_t bus);

/* Escribe [reg, valor] */
esp_err_t bus_escribir(i2c_master_dev_handle_t disp, uint8_t reg, uint8_t valor);

/* Escribe [reg] y lee n bytes */
esp_err_t bus_leer(i2c_master_dev_handle_t disp, uint8_t reg, uint8_t *datos, size_t n);

#endif /* BUS_I2C_H */

#ifndef BUS_SW_H
#define BUS_SW_H

/*
 * I2C por software para el MPU-6050 (GPIO 12 y 13).
 *
 * Los dos controladores I2C de la ESP32-S3 los usan los TSL2591, que por
 * tener la misma dirección no pueden compartir bus. Con su propio par de
 * pines, una falla del MPU-6050 no afecta a los sensores de luz.
 *
 * No es seguro entre tareas: lo usa solo la tarea de sensores (o los
 * programas de prueba main/prueba_luz.c y main/prueba_giro.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

esp_err_t bus_sw_iniciar(void);
bool      bus_sw_responde(uint8_t direccion);

/* Libera a un dispositivo que haya quedado con SDA en bajo */
void      bus_sw_reiniciar(void);

/* Escribe [reg, valor] */
esp_err_t bus_sw_escribir(uint8_t direccion, uint8_t reg, uint8_t valor);

/* Escribe [reg] y lee n bytes */
esp_err_t bus_sw_leer(uint8_t direccion, uint8_t reg, uint8_t *datos, size_t n);

#endif /* BUS_SW_H */

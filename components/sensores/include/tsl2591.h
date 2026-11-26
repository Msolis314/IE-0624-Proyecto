#ifndef TSL2591_H
#define TSL2591_H

/*
 * Sensor de luz TSL2591. Cada sensor es una variable tsl2591_t, porque la
 * plataforma tiene dos (izquierdo y derecho), cada uno en su propio bus.
 *
 * Lo usa el componente sensores; es público solo para los programas de
 * prueba (main/prueba_luz.c). El resto del firmware usa sensores.h.
 */

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"
#include "bus_i2c.h"

#define TSL2591_DIRECCION  0x29     /* fija: no se puede cambiar */

typedef struct {
    bus_i2c_t               bus;
    i2c_master_dev_handle_t disp;
    uint8_t                 ganancia;
    bool                    descartar;
    bool                    automatica;
} tsl2591_t;

typedef struct {
    float    lux;
    uint16_t ch0;        /* visible + infrarrojo */
    uint16_t ch1;        /* infrarrojo */
    uint8_t  ganancia;   /* 0..3 */
    bool     saturado;   /* saturado con la ganancia mínima (o con la fija) */
    bool     nueva;      /* false si la lectura se descartó por cambio de ganancia */
} tsl2591_lectura_t;

typedef struct {
    uint8_t enable;   /* 0x03 = encendido y midiendo */
    uint8_t config;   /* ganancia << 4 | tiempo de integración */
    uint8_t id;       /* 0x50 */
    uint8_t status;   /* bit 0: AVALID */
} tsl2591_registros_t;

/* Verifica el ID (0x50) y lo configura: ganancia media automática, 100 ms.
 * El bus debe estar iniciado. */
esp_err_t tsl2591_iniciar(tsl2591_t *s, bus_i2c_t bus);

/*
 * Lee los dos canales y calcula los lux. Con ganancia automática la baja
 * cerca de la saturación y la sube con poca luz; la lectura siguiente a un
 * cambio se descarta (nueva = false). Llamarla cada 120 ms o más.
 */
esp_err_t tsl2591_leer(tsl2591_t *s, tsl2591_lectura_t *lectura);

/* Solo para pruebas: ganancia fija 0..3, o -1 para volver a la automática */
esp_err_t tsl2591_fijar_ganancia(tsl2591_t *s, int ganancia);

/* Solo para pruebas: registros de configuración y estado */
esp_err_t tsl2591_leer_registros(tsl2591_t *s, tsl2591_registros_t *r);

#endif /* TSL2591_H */

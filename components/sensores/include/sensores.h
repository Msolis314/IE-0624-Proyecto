#ifndef SENSORES_H
#define SENSORES_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/*
 * Sensores:
 *   - dos TSL2591 (luz), izquierdo en el bus I2C 0 (GPIO 8 y 9) y derecho
 *     en el bus I2C 1 (GPIO 10 y 11);
 *   - MPU-6050 (giroscopio Z), por I2C por software (GPIO 12 y 13).
 *
 * Una tarea propia lee el giroscopio cada 10 ms y los dos sensores de luz
 * cada 120 ms, y publica una copia de los datos. Así una lectura I2C lenta
 * nunca atrasa el lazo de control de 20 ms.
 *
 * Quien necesite los datos llama a sensores_obtener() y recibe una copia.
 * Este componente no conoce los motores ni el modo luz.
 *
 * Configuración: make menuconfig, menú "Junior: sensores".
 *
 * Convención del rumbo: en grados, continuo (no se limita a 0..360) y
 * POSITIVO AL GIRAR A LA DERECHA, como una brújula. Al arrancar vale 0.
 *
 * La IMU se calibra al arrancar: la plataforma debe estar QUIETA unos 2 s.
 *
 * Versión sin giroscopio (make fm-sin-giro, JUNIOR_SIN_GIRO): el MPU-6050
 * no se inicia, imu_ok siempre es false y el rumbo siempre vale 0.
 */

typedef enum {
    LUZ_IZQ = 0,
    LUZ_DER,
    LUZ_LADOS
} lado_luz_t;

typedef struct {
    /* Luz (dos TSL2591), indexados con LUZ_IZQ y LUZ_DER */
    bool     luz_ok[LUZ_LADOS];        /* el sensor responde */
    float    lux[LUZ_LADOS];           /* última lectura (el derecho ya corregido) */
    bool     luz_saturada[LUZ_LADOS];  /* saturado aun con la ganancia mínima */
    uint8_t  luz_ganancia[LUZ_LADOS];  /* 0 baja (1x) .. 3 máxima (9876x) */
    uint32_t luz_muestras;             /* aumenta cuando los DOS dan una lectura nueva */
    float    rumbo_luz;                /* rumbo a mitad de la integración de ese par (grados) */

    /* Orientación (MPU-6050) */
    bool     imu_ok;          /* el sensor responde y está calibrado */
    float    rumbo;           /* grados acumulados desde el arranque; + = a la derecha */
    float    giro_dps;        /* velocidad de giro actual (grados/s); + = a la derecha */
    float    sesgo_dps;       /* sesgo medido en la calibración */
} sensores_datos_t;

/* Inicia los buses I2C y crea la tarea. Si un sensor no responde, la tarea
 * lo sigue intentando cada segundo; no es un error de arranque. */
esp_err_t sensores_iniciar(void);

/* Copia de los últimos datos. Se puede llamar desde cualquier tarea. */
void sensores_obtener(sensores_datos_t *datos);

/* Pide recalibrar el giroscopio (la plataforma debe estar quieta).
 * En la versión sin giroscopio no hace nada. */
void sensores_recalibrar_imu(void);

/* Lo que necesita el modo luz: los dos sensores de luz y la IMU
 * (sin giroscopio, solo los dos sensores de luz) */
static inline bool sensores_listos(const sensores_datos_t *d)
{
#ifdef JUNIOR_SIN_GIRO
    return d->luz_ok[LUZ_IZQ] && d->luz_ok[LUZ_DER];
#else
    return d->luz_ok[LUZ_IZQ] && d->luz_ok[LUZ_DER] && d->imu_ok;
#endif
}

#endif /* SENSORES_H */

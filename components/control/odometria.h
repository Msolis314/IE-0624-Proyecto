#ifndef ODOMETRIA_H
#define ODOMETRIA_H

/*
 * Odometría: posición estimada de la plataforma (privado de control).
 *
 * La plataforma no tiene encoders, así que la posición se estima con:
 *   - el rumbo del giroscopio (sensores.c), y
 *   - la salida real de cada motor después de la rampa (motores.c),
 *     convertida a velocidad con una constante medida en el piso.
 *
 * Modelo de cada rueda (u = duty en %, con signo):
 *
 *   |u| <= zona_muerta  ->  v = 0
 *   |u| >  zona_muerta  ->  v = signo(u) * v30 * (|u| - zm) / (30 - zm)
 *
 * donde v30 es la velocidad medida con las dos ruedas al 30 % (cm/s).
 * La velocidad de la plataforma es el promedio de las dos ruedas, así que
 * un giro en el sitio no la desplaza. Con rumbo r (grados desde el reinicio,
 * + = a la derecha):
 *
 *   x += v * sin(r) * dt      (+x = a la derecha de la orientación inicial)
 *   y += v * cos(r) * dt      (+y = hacia adelante)
 *
 * Es una estimación: el resbalamiento de las ruedas, el voltaje de la
 * batería y la deriva del giroscopio la van alejando de la posición real.
 *
 * No usa ESP-IDF: se prueba en la computadora (test/test_odometria.c).
 */

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float v30_cm_s;        /* velocidad con las dos ruedas al 30 % (calibrar) */
    float zona_muerta;     /* % por debajo del cual la rueda no gira (prueba M16) */
    float factor_izq;      /* corrige una rueda más rápida que la otra (1.0 = igual) */
    float factor_der;
} odom_param_t;

typedef struct {
    float    x_cm;
    float    y_cm;
    float    distancia_cm;
    float    v_cm_s;       /* última velocidad estimada, con signo */
    float    rumbo_offset; /* rumbo absoluto en el último reinicio */
    bool     valida;       /* false si se movió sin IMU */
    uint32_t id;           /* aumenta en cada reinicio */
} odometria_t;

/* Parámetros por defecto (los de Kconfig en la ESP32) */
void odometria_param_defecto(odom_param_t *p);

/* Velocidad (cm/s) de una rueda con duty u (%) */
float odometria_velocidad_rueda(const odom_param_t *p, float u);

/* Primer arranque: posición (0, 0), id 0 */
void odometria_iniciar(odometria_t *o, float rumbo_abs);

/* Vuelve a (0, 0); el rumbo actual pasa a ser 0 grados. Aumenta el id. */
void odometria_reiniciar(odometria_t *o, float rumbo_abs);

/* Un paso del lazo de control. salida_* en % con signo, rumbo_abs en grados. */
void odometria_paso(odometria_t *o, const odom_param_t *p,
                    float salida_izq, float salida_der,
                    float rumbo_abs, bool imu_ok, float dt_s);

/* Sin giroscopio: solo la distancia recorrida y la velocidad (x e y no
 * cambian, porque no se sabe hacia dónde se movió) */
void odometria_paso_sin_rumbo(odometria_t *o, const odom_param_t *p,
                              float salida_izq, float salida_der, float dt_s);

/* Rumbo relativo al último reinicio (grados, continuo) */
float odometria_rumbo_rel(const odometria_t *o, float rumbo_abs);

#endif /* ODOMETRIA_H */

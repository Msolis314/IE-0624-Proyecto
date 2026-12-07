#ifndef CONTROL_H
#define CONTROL_H

#include "esp_err.h"

/*
 * Tarea de control: la ÚNICA que escribe en los motores.
 *
 * Cada 20 ms:
 *   1. saca todos los comandos pendientes de la cola (estado.h);
 *   2. revisa el timeout de 500 ms de la web en modo manual;
 *   3. si el modo luz está activo, aplica lo que decide modo_luz.c;
 *   4. llama a motores_actualizar() (rampa y PWM);
 *   5. estima la posición (odometria.c) y copia los datos de los sensores;
 *   6. publica una copia del estado para la telemetría.
 */

esp_err_t control_iniciar(void);

#endif /* CONTROL_H */
#ifndef CONFIG_PINES_H
#define CONFIG_PINES_H

#include "driver/gpio.h"

/* Motor izquierdo (BTS7960) */
#define PIN_MOTOR_IZQ_RPWM   GPIO_NUM_4
#define PIN_MOTOR_IZQ_LPWM   GPIO_NUM_5
#define PIN_MOTOR_IZQ_EN     GPIO_NUM_6

/* Motor derecho (BTS7960) */
#define PIN_MOTOR_DER_RPWM   GPIO_NUM_15
#define PIN_MOTOR_DER_LPWM   GPIO_NUM_16
#define PIN_MOTOR_DER_EN     GPIO_NUM_17

/* Bus I2C 0: TSL2591 izquierdo */
#define PIN_I2C_SDA          GPIO_NUM_8
#define PIN_I2C_SCL          GPIO_NUM_9

/* Bus I2C 1: TSL2591 derecho (el TSL2591 tiene la dirección 0x29 fija,
 * así que los dos sensores de luz no pueden compartir un bus) */
#define PIN_I2C2_SDA         GPIO_NUM_10
#define PIN_I2C2_SCL         GPIO_NUM_11

/* MPU-6050: I2C por software, en su propio par de pines (los dos
 * controladores I2C los usan los sensores de luz) */
#define PIN_MPU_SDA          GPIO_NUM_12
#define PIN_MPU_SCL          GPIO_NUM_13

/* Parámetros del PWM */
#define PWM_FRECUENCIA_HZ    20000   /* 20 kHz, fuera del rango audible */
#define PWM_RESOLUCION_BITS  11      /* máximo posible a 20 kHz con reloj de 80 MHz */

/* Rampa de aceleración */
#define RAMPA_PORCENTAJE_POR_S  200.0f  /* de 0 a 100 % en 0.5 s */

/* Límite de velocidad */
#ifndef MOTOR_LIMITE_PORCENTAJE
#define MOTOR_LIMITE_PORCENTAJE  40.0f
#endif

/* Inversión de sentido por software */
#define MOTOR_IZQ_INVERTIDO  0
#define MOTOR_DER_INVERTIDO  0

#endif /* CONFIG_PINES_H */

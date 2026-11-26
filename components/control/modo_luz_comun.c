/*
 * modo_luz_comun.c
 *
 * Lo que comparten las dos versiones del modo luz (modo_luz.c con
 * giroscopio y modo_luz_sin_giro.c sin él). No usa ESP-IDF.
 */

#include "modo_luz.h"

float modo_luz_diferencia(float lux_izq, float lux_der)
{
    const float suma = lux_izq + lux_der;
    return (suma > 0.01f) ? (lux_izq - lux_der) / suma : 0.0f;
}

const char *modo_luz_nombre_fase(luz_fase_t f)
{
    switch (f) {
    case LUZ_INICIO:      return "inicio";
    case LUZ_BARRIDO:     return "barrido";
    case LUZ_ORIENTAR:    return "orientar";
    case LUZ_MEDIR_REF:   return "medir referencia";
    case LUZ_AVANZAR:     return "avanzar";
    case LUZ_MEDIR_NUEVO: return "medir tramo";
    case LUZ_RETROCEDER:  return "retroceder";
    case LUZ_MEDIA_VUELTA:return "media vuelta";
    case LUZ_ESTACIONADO: return "estacionado";
    case LUZ_ERROR:       return "error";
    default:              return "?";
    }
}

const char *modo_luz_nombre_motivo(luz_motivo_t m)
{
    switch (m) {
    case LUZ_MOTIVO_NINGUNO:         return "-";
    case LUZ_MOTIVO_SIN_MEJORA:      return "sin mejora";
    case LUZ_MOTIVO_VOLVIO_AL_MEJOR: return "volvió al mejor punto";
    case LUZ_MOTIVO_SIN_CONTRASTE:   return "luz sin dirección dominante";
    case LUZ_MOTIVO_SATURADO:        return "sensor saturado (pleno sol)";
    case LUZ_MOTIVO_LIMITE_TRAMOS:   return "límite de tramos";
    case LUZ_MOTIVO_LIMITE_TIEMPO:   return "límite de 60 s";
    case LUZ_MOTIVO_SIN_GIRO:        return "no completó el giro (suba duty_giro)";
    case LUZ_MOTIVO_POCAS_MUESTRAS:  return "giró muy rápido (baje duty_giro)";
    case LUZ_MOTIVO_RUMBO_INVERTIDO: return "rumbo invertido (JUNIOR_IMU_RUMBO_INVERTIDO)";
    case LUZ_MOTIVO_SENSOR:          return "sensor no disponible";
    default:                         return "?";
    }
}

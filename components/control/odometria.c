/*
 * odometria.c
 *
 * Ver el modelo en odometria.h. No usa ESP-IDF.
 */

#include "odometria.h"

#include <math.h>
#include <string.h>

#define GRADOS_A_RAD  (3.14159265358979f / 180.0f)
#define DUTY_REFERENCIA  30.0f   /* v30 se mide a este duty */

void odometria_param_defecto(odom_param_t *p)
{
    p->v30_cm_s    = 20.0f;   /* provisional: se calibra en el piso */
    p->zona_muerta = 8.0f;    /* provisional: prueba M16 */
    p->factor_izq  = 1.0f;
    p->factor_der  = 1.0f;
}

float odometria_velocidad_rueda(const odom_param_t *p, float u)
{
    const float a  = fabsf(u);
    const float zm = p->zona_muerta;
    if (!(a > zm) || zm >= DUTY_REFERENCIA) {
        return 0.0f;
    }
    const float v = p->v30_cm_s * (a - zm) / (DUTY_REFERENCIA - zm);
    return (u < 0.0f) ? -v : v;
}

void odometria_iniciar(odometria_t *o, float rumbo_abs)
{
    memset(o, 0, sizeof(*o));
    o->rumbo_offset = rumbo_abs;
    o->valida = true;
}

void odometria_reiniciar(odometria_t *o, float rumbo_abs)
{
    const uint32_t id = o->id;
    odometria_iniciar(o, rumbo_abs);
    o->id = id + 1;
}

float odometria_rumbo_rel(const odometria_t *o, float rumbo_abs)
{
    return rumbo_abs - o->rumbo_offset;
}

void odometria_paso_sin_rumbo(odometria_t *o, const odom_param_t *p,
                              float salida_izq, float salida_der, float dt_s)
{
    if (!(dt_s > 0.0f) || !isfinite(salida_izq) || !isfinite(salida_der)) {
        return;
    }
    const float v_izq = p->factor_izq * odometria_velocidad_rueda(p, salida_izq);
    const float v_der = p->factor_der * odometria_velocidad_rueda(p, salida_der);
    o->v_cm_s = 0.5f * (v_izq + v_der);
    o->distancia_cm += fabsf(o->v_cm_s) * dt_s;
}

void odometria_paso(odometria_t *o, const odom_param_t *p,
                    float salida_izq, float salida_der,
                    float rumbo_abs, bool imu_ok, float dt_s)
{
    if (!(dt_s > 0.0f) || !isfinite(salida_izq) || !isfinite(salida_der)) {
        return;
    }

    const float v_izq = p->factor_izq * odometria_velocidad_rueda(p, salida_izq);
    const float v_der = p->factor_der * odometria_velocidad_rueda(p, salida_der);
    const float v = 0.5f * (v_izq + v_der);
    o->v_cm_s = v;

    if (v == 0.0f) {
        return;
    }

    /* La distancia no necesita el rumbo */
    o->distancia_cm += fabsf(v) * dt_s;

    if (!imu_ok || !isfinite(rumbo_abs)) {
        /* Sin rumbo no se sabe hacia dónde se movió */
        o->valida = false;
        return;
    }

    const float r = odometria_rumbo_rel(o, rumbo_abs) * GRADOS_A_RAD;
    o->x_cm += v * sinf(r) * dt_s;
    o->y_cm += v * cosf(r) * dt_s;
}

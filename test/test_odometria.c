/*
 * Prueba de la odometría en la computadora (no necesita la ESP32):
 *
 *   gcc -Wall -Wextra -O2 -I components/control test/test_odometria.c \
 *       components/control/odometria.c -lm -o build_test_odom && ./build_test_odom
 */

#include <math.h>
#include <stdio.h>

#include "odometria.h"

static int fallas = 0;

#define VERIFICAR(cond) do { \
    if (!(cond)) { printf("FALLA línea %d: %s\n", __LINE__, #cond); fallas++; } \
} while (0)

#define CERCA(a, b, tol)  (fabsf((float)(a) - (float)(b)) <= (tol))

#define DT  0.02f   /* 20 ms, como el lazo de control */

static odom_param_t P;

/* Corre n ciclos con las salidas y un rumbo que cambia a razón de giro_dps */
static float correr(odometria_t *o, float izq, float der, float rumbo,
                    float giro_dps, float segundos, bool imu_ok)
{
    const int n = (int)lroundf(segundos / DT);
    for (int i = 0; i < n; i++) {
        odometria_paso(o, &P, izq, der, rumbo, imu_ok, DT);
        rumbo += giro_dps * DT;
    }
    return rumbo;
}

int main(void)
{
    odometria_param_defecto(&P);
    P.v30_cm_s = 20.0f;
    P.zona_muerta = 8.0f;
    odometria_t o;

    /* 1. Modelo de cada rueda */
    VERIFICAR(odometria_velocidad_rueda(&P, 0.0f) == 0.0f);
    VERIFICAR(odometria_velocidad_rueda(&P, 8.0f) == 0.0f);          /* en la zona muerta */
    VERIFICAR(odometria_velocidad_rueda(&P, -5.0f) == 0.0f);
    VERIFICAR(CERCA(odometria_velocidad_rueda(&P, 30.0f), 20.0f, 1e-4f));
    VERIFICAR(CERCA(odometria_velocidad_rueda(&P, -30.0f), -20.0f, 1e-4f));
    VERIFICAR(CERCA(odometria_velocidad_rueda(&P, 19.0f), 10.0f, 1e-4f)); /* mitad entre zm y 30 */
    VERIFICAR(odometria_velocidad_rueda(&P, NAN) == 0.0f);

    /* 2. Recta hacia adelante, 1 s al 30 %: 20 cm en +y */
    odometria_iniciar(&o, 0.0f);
    correr(&o, 30, 30, 0.0f, 0, 1.0f, true);
    printf("recta 1 s: x %.2f y %.2f dist %.2f\n", o.x_cm, o.y_cm, o.distancia_cm);
    VERIFICAR(CERCA(o.y_cm, 20.0f, 0.01f));
    VERIFICAR(CERCA(o.x_cm, 0.0f, 0.01f));
    VERIFICAR(CERCA(o.distancia_cm, 20.0f, 0.01f));
    VERIFICAR(o.valida && o.id == 0);

    /* 3. Atrás: y baja y la distancia sigue creciendo */
    correr(&o, -30, -30, 0.0f, 0, 0.5f, true);
    VERIFICAR(CERCA(o.y_cm, 10.0f, 0.01f));
    VERIFICAR(CERCA(o.distancia_cm, 30.0f, 0.01f));
    VERIFICAR(o.v_cm_s < 0.0f);

    /* 4. Giro en el sitio de 360 grados: no se desplaza */
    odometria_iniciar(&o, 0.0f);
    correr(&o, 30, -30, 0.0f, 90.0f, 4.0f, true);
    VERIFICAR(CERCA(o.x_cm, 0.0f, 1e-3f) && CERCA(o.y_cm, 0.0f, 1e-3f));
    VERIFICAR(o.distancia_cm == 0.0f);

    /* 5. Rumbo 90 grados (mirando a la derecha): avanza en +x */
    odometria_iniciar(&o, 0.0f);
    correr(&o, 30, 30, 90.0f, 0, 1.0f, true);
    VERIFICAR(CERCA(o.x_cm, 20.0f, 0.01f) && CERCA(o.y_cm, 0.0f, 0.01f));

    /* 6. Cuadrado de 100 cm a la derecha: vuelve al origen */
    odometria_iniciar(&o, 0.0f);
    float r = 0.0f;
    for (int lado = 0; lado < 4; lado++) {
        correr(&o, 30, 30, r, 0, 5.0f, true);          /* 5 s a 20 cm/s = 100 cm */
        r = correr(&o, 30, -30, r, 90.0f, 1.0f, true); /* +90 grados en el sitio */
    }
    const float cierre = hypotf(o.x_cm, o.y_cm);
    printf("cuadrado: x %.2f y %.2f cierre %.3f cm dist %.1f\n",
           o.x_cm, o.y_cm, cierre, o.distancia_cm);
    VERIFICAR(cierre < 1.0f);
    VERIFICAR(CERCA(o.distancia_cm, 400.0f, 0.5f));

    /* 7. Ruedas desiguales (30 / 20 %): v promedio correcta */
    odometria_iniciar(&o, 0.0f);
    correr(&o, 30, 20, 0.0f, 0, 1.0f, true);
    const float v_esp = 0.5f * (20.0f + odometria_velocidad_rueda(&P, 20.0f));
    VERIFICAR(CERCA(o.y_cm, v_esp, 0.01f));

    /* 8. Debajo de la zona muerta: no se mueve */
    odometria_iniciar(&o, 0.0f);
    correr(&o, 7, 7, 0.0f, 0, 2.0f, true);
    VERIFICAR(o.y_cm == 0.0f && o.distancia_cm == 0.0f);

    /* 9. Reinicio con rumbo absoluto 90 grados: el siguiente avance va en +y */
    odometria_iniciar(&o, 0.0f);
    correr(&o, 30, 30, 0.0f, 0, 1.0f, true);
    odometria_reiniciar(&o, 90.0f);
    VERIFICAR(o.id == 1 && o.x_cm == 0.0f && o.y_cm == 0.0f && o.distancia_cm == 0.0f);
    VERIFICAR(CERCA(odometria_rumbo_rel(&o, 90.0f), 0.0f, 1e-4f));
    correr(&o, 30, 30, 90.0f, 0, 1.0f, true);
    VERIFICAR(CERCA(o.y_cm, 20.0f, 0.01f) && CERCA(o.x_cm, 0.0f, 0.01f));
    odometria_reiniciar(&o, 0.0f);
    VERIFICAR(o.id == 2);

    /* 10. Sin IMU y moviéndose: deja de ser válida y no cambia la posición */
    odometria_iniciar(&o, 0.0f);
    correr(&o, 30, 30, 0.0f, 0, 1.0f, true);
    const float y_antes = o.y_cm;
    correr(&o, 30, 30, 0.0f, 0, 1.0f, false);
    VERIFICAR(!o.valida);
    VERIFICAR(o.y_cm == y_antes);
    VERIFICAR(CERCA(o.distancia_cm, 40.0f, 0.01f));
    odometria_reiniciar(&o, 0.0f);
    VERIFICAR(o.valida);

    /* 11. Sin IMU pero quieta (calibrando): sigue válida */
    odometria_iniciar(&o, 0.0f);
    correr(&o, 0, 0, 0.0f, 0, 3.0f, false);
    VERIFICAR(o.valida);

    /* 12. Rumbo continuo: 750 grados equivale a 30 grados */
    odometria_t a, b;
    odometria_iniciar(&a, 0.0f);
    odometria_iniciar(&b, 0.0f);
    correr(&a, 30, 30, 750.0f, 0, 1.0f, true);
    correr(&b, 30, 30, 30.0f, 0, 1.0f, true);
    VERIFICAR(CERCA(a.x_cm, b.x_cm, 0.01f) && CERCA(a.y_cm, b.y_cm, 0.01f));

    /* 13. Entradas inválidas */
    odometria_iniciar(&o, 0.0f);
    odometria_paso(&o, &P, NAN, 30, 0, true, DT);
    odometria_paso(&o, &P, 30, 30, 0, true, 0.0f);
    odometria_paso(&o, &P, 30, 30, NAN, true, DT);
    VERIFICAR(isfinite(o.x_cm) && isfinite(o.y_cm) && o.y_cm == 0.0f);

    /* 14. Sin giroscopio: solo distancia y velocidad */
    odometria_iniciar(&o, 0.0f);
    for (int i = 0; i < 50; i++) odometria_paso_sin_rumbo(&o, &P, 30, 30, DT);   /* 1 s */
    VERIFICAR(CERCA(o.distancia_cm, 20.0f, 0.01f) && CERCA(o.v_cm_s, 20.0f, 0.01f));
    VERIFICAR(o.x_cm == 0.0f && o.y_cm == 0.0f && o.valida);
    for (int i = 0; i < 50; i++) odometria_paso_sin_rumbo(&o, &P, 30, -30, DT);  /* giro */
    VERIFICAR(CERCA(o.distancia_cm, 20.0f, 0.01f) && o.v_cm_s == 0.0f);
    for (int i = 0; i < 50; i++) odometria_paso_sin_rumbo(&o, &P, -30, -30, DT); /* atrás */
    VERIFICAR(CERCA(o.distancia_cm, 40.0f, 0.01f) && o.v_cm_s < 0.0f);
    odometria_paso_sin_rumbo(&o, &P, NAN, 30, DT);
    VERIFICAR(isfinite(o.distancia_cm));

    printf(fallas ? "\n%d FALLAS\n" : "\nTodo bien\n", fallas);
    return fallas ? 1 : 0;
}

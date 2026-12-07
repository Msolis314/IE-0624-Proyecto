/*
 * Prueba del modo luz SIN giroscopio en la computadora, con la misma
 * plataforma simulada que test_modo_luz.c.
 *
 *   gcc -Wall -Wextra -O2 -I components/control test/test_modo_luz_sin_giro.c \
 *       components/control/modo_luz_sin_giro.c components/control/modo_luz_comun.c \
 *       -lm -o build_test_luz_sg && ./build_test_luz_sg
 *
 * El modo luz no recibe el rumbo (se le pasa 0 siempre). El rumbo real de
 * la planta solo se usa para simular lo que ve cada sensor.
 *
 * Simula:
 *   - tracción diferencial con la rampa de motores.c (200 %/s), zona muerta
 *     en los motores y una rueda más débil que la otra;
 *   - dos TSL2591, izquierdo y derecho, apuntando 35 grados a cada lado del frente:
 *     un par de lecturas cada 120 ms con el rumbo medio, ruido del 2 %, un
 *     3 % de diferencia propia entre sensores y saturación;
 *   - un campo de luz: sombra a la izquierda, sol a la derecha (x > 150 cm);
 *     cada sensor ve más luz cuanto más apunta hacia el sol.
 *
 * Rumbo: 0 grados = +y, 90 grados = +x, positivo a la derecha (igual que el firmware).
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "modo_luz.h"

#define PI 3.14159265358979f

/* ------------------------------------------------------------------------ */
/* Campo de luz                                                              */
/* ------------------------------------------------------------------------ */

typedef struct {
    float sombra, sol;        /* lux */
    float borde_x, ancho;     /* transición sombra-sol en x */
    float c_sombra, c_sol;    /* direccionalidad del sensor en cada zona */
    float rumbo_brillo;       /* hacia dónde se ve más luz */
    float pendiente;          /* != 0: luz que baja hacia donde "se ve" más (reflejo engañoso) */
} campo_t;

static float sigmoide(float z) { return 1.0f / (1.0f + expf(-z)); }

static float ambiente(const campo_t *c, float x)
{
    if (c->pendiente != 0.0f) {
        return fmaxf(50.0f, c->sombra + c->pendiente * x);
    }
    return c->sombra + (c->sol - c->sombra) * sigmoide((x - c->borde_x) / c->ancho);
}

static float lectura_luz(const campo_t *c, float x, float rumbo_real)
{
    const float s = (c->pendiente != 0.0f) ? 0.0f : sigmoide((x - c->borde_x) / c->ancho);
    const float dir = c->c_sombra * (1.0f - s) + c->c_sol * s;
    const float ang = (rumbo_real - c->rumbo_brillo) * PI / 180.0f;
    return ambiente(c, x) * (1.0f + dir * cosf(ang));
}

/* ------------------------------------------------------------------------ */
/* Plataforma                                                                */
/* ------------------------------------------------------------------------ */

typedef struct {
    float x, y;            /* cm */
    float rumbo;           /* real, continuo */
    float sal_izq, sal_der;
    float zona_muerta;     /* % */
    float debil_der;       /* factor de la rueda derecha */
    float limite;          /* % */
} robot_t;

static float rampa(float actual, float objetivo, float dt)
{
    const float paso = 200.0f * dt;
    if (objetivo > actual + paso) return actual + paso;
    if (objetivo < actual - paso) return actual - paso;
    return objetivo;
}

static float velocidad_rueda(float salida, float zona)
{
    if (fabsf(salida) < zona) return 0.0f;
    return salida * 0.8f;                  /* cm/s por % */
}

static void mover(robot_t *r, float obj_izq, float obj_der, float dt)
{
    if (obj_izq >  r->limite) obj_izq =  r->limite;
    if (obj_izq < -r->limite) obj_izq = -r->limite;
    if (obj_der >  r->limite) obj_der =  r->limite;
    if (obj_der < -r->limite) obj_der = -r->limite;
    r->sal_izq = rampa(r->sal_izq, obj_izq, dt);
    r->sal_der = rampa(r->sal_der, obj_der, dt);

    const float vl = velocidad_rueda(r->sal_izq, r->zona_muerta);
    const float vr = velocidad_rueda(r->sal_der, r->zona_muerta) * r->debil_der;
    const float v  = 0.5f * (vl + vr);
    const float w  = (vl - vr) / 30.0f * 180.0f / PI;     /* grados/s, eje de 30 cm */

    const float h = r->rumbo * PI / 180.0f;
    r->x += v * sinf(h) * dt;
    r->y += v * cosf(h) * dt;
    r->rumbo += w * dt;
}

/* ------------------------------------------------------------------------ */
/* Escenarios                                                                */
/* ------------------------------------------------------------------------ */

#define ANGULO_SENSOR  35.0f     /* cada sensor apunta 35 grados a un lado del frente */
#ifndef ERROR_DER
#define ERROR_DER      1.03f     /* diferencia propia del sensor derecho */
#endif

typedef struct {
    const char  *nombre;
    campo_t      campo;
    float        x0, rumbo0;
    float        zona_muerta;
    float        debil_der;
    float        escala_media_vuelta; /* media_vuelta_ms mal calibrado (1 = bien) */
    float        balance_der;         /* calibración del balance de ruedas (0 = sin calibrar) */
    float        t_falla_sensor;      /* s; < 0 sin falla */
    float        t_sensor_congelado;  /* s; < 0 sin falla */
    float        saturacion_lux;
    int          intercambiados;      /* sensores izquierdo y derecho cruzados */
} escenario_t;

typedef struct {
    luz_fase_t   fase;
    luz_motivo_t motivo;
    float        t;              /* s */
    float        x, y;
    float        dx_total;
    float        lux_final;
    float        max_error_avance;
    float        max_salida;
    int          tramos;
    int          transiciones;
    float        rumbo_real_final;
    int          aviso_intercambio;
} resultado_t;

static unsigned s_semilla = 12345;
static float ruido(float amp)
{
    s_semilla = s_semilla * 1103515245u + 12345u;
    return amp * (((float)((s_semilla >> 8) & 0xFFFF) / 65535.0f) * 2.0f - 1.0f);
}

static resultado_t correr(const escenario_t *esc, int verboso)
{
    robot_t r = {
        .x = esc->x0, .y = 0, .rumbo = esc->rumbo0,
        .zona_muerta = esc->zona_muerta, .debil_der = esc->debil_der, .limite = 40.0f,
    };
    luz_param_t p;
    luz_param_defecto(&p);
    if (esc->escala_media_vuelta > 0.0f) {
        p.media_vuelta_ms = (uint32_t)(p.media_vuelta_ms * esc->escala_media_vuelta);
    }
    if (esc->balance_der > 0.0f) {
        p.balance_der = esc->balance_der;
    }
    modo_luz_t m;

    const float dt = 0.02f;
    int64_t ahora = 1000000;
    modo_luz_iniciar(&m, &p, ahora);

    float rumbo_med = 0.0f, rumbo_med_previo = 0.0f, rumbo_real_previo = esc->rumbo0;
    float rumbo_lux = 0.0f, lux_izq = 0.0f, lux_der = 0.0f;
    uint32_t muestras = 7;
    float t_luz = 0.0f;
    int saturado = 0;
    luz_fase_t fase_ant = LUZ_INICIO;

    resultado_t res = { 0 };
    float obj_izq = 0, obj_der = 0;

    for (float t = 0.0f; t < 400.0f; t += dt) {
        /* Planta y sensores con subpasos de 10 ms, como la tarea de sensores */
        for (int k = 0; k < 2; k++) {
            const float h0 = r.rumbo;
            mover(&r, obj_izq, obj_der, dt / 2);
            rumbo_med += (r.rumbo - h0);   /* solo para el log: el modo luz no lo recibe */
        }

        t_luz += dt;
        const int congelado = esc->t_sensor_congelado >= 0 && t > esc->t_sensor_congelado;
        if (t_luz >= 0.12f && !congelado) {
            t_luz = 0.0f;
            /* La lectura integra desde la anterior: rumbo real medio */
            const float h = 0.5f * (rumbo_real_previo + r.rumbo);
            rumbo_real_previo = r.rumbo;
            float li = lectura_luz(&esc->campo, r.x, h - ANGULO_SENSOR) * (1.0f + ruido(0.02f));
            float ld = lectura_luz(&esc->campo, r.x, h + ANGULO_SENSOR) * (1.0f + ruido(0.02f))
                       * ERROR_DER;
            if (esc->intercambiados) {
                const float t = li; li = ld; ld = t;
            }
            saturado = li >= esc->saturacion_lux || ld >= esc->saturacion_lux;
            lux_izq = fminf(li, esc->saturacion_lux);
            lux_der = fminf(ld, esc->saturacion_lux);
            rumbo_lux = 0.5f * (rumbo_med_previo + rumbo_med);
            rumbo_med_previo = rumbo_med;
            muestras++;
        }

        const int falla = esc->t_falla_sensor >= 0 && t > esc->t_falla_sensor;
        luz_entrada_t e = {
            .valido = !falla, .lux_izq = lux_izq, .lux_der = lux_der, .saturado = saturado,
            .muestras = muestras, .rumbo_lux = 0.0f, .rumbo = 0.0f,
        };

        ahora += 20000;
        modo_luz_paso(&m, &e, ahora, &obj_izq, &obj_der);

        const luz_info_t *i = modo_luz_info(&m);
        res.max_salida = fmaxf(res.max_salida, fmaxf(fabsf(obj_izq), fabsf(obj_der)));
        (void)rumbo_lux;
        if (i->fase != fase_ant) {
            res.transiciones++;
            if (verboso) {
                printf("    t=%5.2f s  %-16s -> %-16s x=%6.1f y=%6.1f rumbo=%7.1f "
                       "izq=%8.1f der=%8.1f d=%+.2f (rumbo real)\n",
                       t, modo_luz_nombre_fase(fase_ant), modo_luz_nombre_fase(i->fase),
                       r.x, r.y, rumbo_med, lux_izq, lux_der,
                       modo_luz_diferencia(lux_izq, lux_der));
            }
            fase_ant = i->fase;
        }
        if (modo_luz_terminado(&m)) {
            /* Las salidas deben quedar en 0 de inmediato */
            if (obj_izq != 0.0f || obj_der != 0.0f) {
                printf("    ERROR: salidas distintas de 0 al terminar\n");
                res.max_salida = 999;
            }
            res.fase = i->fase; res.motivo = i->motivo; res.t = t;
            res.x = r.x; res.y = r.y; res.dx_total = r.x - esc->x0;
            res.lux_final = ambiente(&esc->campo, r.x);
            res.tramos = i->tramos;
            res.rumbo_real_final = r.rumbo;
            res.aviso_intercambio = i->aviso_intercambio;
            return res;
        }
    }
    res.fase = modo_luz_info(&m)->fase;
    res.t = 400.0f;
    return res;
}

/* ------------------------------------------------------------------------ */

static int fallas = 0;

#define VERIFICAR(cond, ...) do { \
    if (!(cond)) { printf("    FALLA: "); printf(__VA_ARGS__); printf("  [%s]\n", #cond); fallas++; } \
} while (0)

static void resumen(const escenario_t *e, const resultado_t *r)
{
    printf("  -> %s: %s, t=%.1f s, x=%.1f cm (Δx=%.1f), y=%.1f, tramos=%d, "
           "luz ambiente final=%.0f lux, rumbo real final=%.0f°\n",
           e->nombre, modo_luz_nombre_motivo(r->motivo), r->t, r->x, r->dx_total, r->y,
           r->tramos, r->lux_final, fmodf(fmodf(r->rumbo_real_final, 360.0f) + 360.0f, 360.0f));
}

int main(void)
{
    const campo_t sombra_sol = {
        .sombra = 800, .sol = 20000, .borde_x = 150, .ancho = 25,
        .c_sombra = 0.45f, .c_sol = 0.03f, .rumbo_brillo = 90,
    };
    const escenario_t base = {
        .campo = sombra_sol, .x0 = 0, .rumbo0 = 200, .zona_muerta = 12, .debil_der = 0.92f,
        .escala_media_vuelta = 1, .t_falla_sensor = -1, .t_sensor_congelado = -1,
        .saturacion_lux = 88000,
    };

    /* L4: desde la sombra, de espaldas al sol */
    {
        escenario_t e = base; e.nombre = "L4 sombra -> sol";
        printf("%s\n", e.nombre);
        resultado_t r = correr(&e, 1);
        resumen(&e, &r);
        VERIFICAR(r.fase == LUZ_ESTACIONADO, "no se estacionó");
        VERIFICAR(r.lux_final > 0.8f * e.campo.sol, "quedó lejos del sol (%.0f lux)", r.lux_final);
        VERIFICAR(r.max_salida <= 45.0f, "salida de %.1f %%", r.max_salida);
        VERIFICAR(r.t < 60.0f, "tardó %.1f s (máximo 60 s)", r.t);
    }

    /* L4 con otros rumbos iniciales y otras semillas de ruido */
    {
        int ok = 0, total = 0;
        for (int h = 0; h < 360; h += 30) {
            for (unsigned sem = 1; sem <= 5; sem++) {
                s_semilla = sem * 7919u;
                escenario_t e = base; e.rumbo0 = (float)h; e.nombre = "L4 barrido de rumbos";
                resultado_t r = correr(&e, 0);
                total++;
                if (r.fase == LUZ_ESTACIONADO && r.lux_final > 0.8f * e.campo.sol && r.t < 60.0f) ok++;
                else printf("    rumbo inicial %d°, semilla %u: %s, %.0f lux, %.1f s\n",
                            h, sem, modo_luz_nombre_motivo(r.motivo), r.lux_final, r.t);
            }
        }
        printf("L4 desde 12 rumbos x 5 semillas: %d/%d llegaron al sol\n", ok, total);
        VERIFICAR(ok == total, "%d de %d corridas no llegaron", total - ok, total);
    }

    /* L7: luz uniforme -> no debe avanzar */
    {
        escenario_t e = base; e.nombre = "L7 luz uniforme";
        e.campo.c_sombra = e.campo.c_sol = 0.02f;
        e.campo.sombra = e.campo.sol = 5000;
        printf("%s\n", e.nombre);
        resultado_t r = correr(&e, 1);
        resumen(&e, &r);
        VERIFICAR(r.motivo == LUZ_MOTIVO_SIN_CONTRASTE, "motivo %s", modo_luz_nombre_motivo(r.motivo));
        VERIFICAR(hypotf(r.dx_total, r.y) < 5.0f, "se movió %.1f cm", hypotf(r.dx_total, r.y));
        VERIFICAR(r.t < 15.0f, "tardó %.1f s", r.t);
    }

    /* Ya en pleno sol */
    {
        escenario_t e = base; e.nombre = "ya a pleno sol"; e.x0 = 400;
        printf("%s\n", e.nombre);
        resultado_t r = correr(&e, 1);
        resumen(&e, &r);
        VERIFICAR(r.fase == LUZ_ESTACIONADO, "no se estacionó");
        VERIFICAR(fabsf(r.dx_total) < 50.0f, "se alejó %.1f cm", r.dx_total);
        VERIFICAR(r.lux_final > 0.95f * e.campo.sol, "terminó con %.0f lux", r.lux_final);
    }

    /* Reflejo engañoso: se ve más luz hacia donde la luz baja -> debe volver */
    {
        escenario_t e = base; e.nombre = "reflejo engañoso (empeora)";
        e.campo.pendiente = -30.0f; e.campo.sombra = 8000; e.campo.c_sombra = 0.4f;
        e.x0 = 0; e.rumbo0 = 0;
        printf("%s\n", e.nombre);
        resultado_t r = correr(&e, 1);
        resumen(&e, &r);
        VERIFICAR(r.motivo == LUZ_MOTIVO_VOLVIO_AL_MEJOR, "motivo %s", modo_luz_nombre_motivo(r.motivo));
        VERIFICAR(fabsf(r.dx_total) < 12.0f, "quedó a %.1f cm del inicio", r.dx_total);
    }

    /* media_vuelta_ms mal calibrado (+/-30 %): debe llegar igual */
    {
        const float escalas[] = { 0.7f, 1.3f };
        int ok = 0, total = 0;
        for (unsigned k = 0; k < 2; k++) {
            for (int h = 0; h < 360; h += 30) {
                for (unsigned sem = 1; sem <= 3; sem++) {
                    s_semilla = sem * 65537u + (unsigned)h;
                    escenario_t e = base; e.nombre = "media vuelta mal calibrada";
                    e.escala_media_vuelta = escalas[k]; e.rumbo0 = (float)h;
                    resultado_t r = correr(&e, 0);
                    total++;
                    if (r.fase == LUZ_ESTACIONADO && r.lux_final > 0.8f * e.campo.sol && r.t < 60) ok++;
                    else printf("    escala %.1f, rumbo %d°, semilla %u: %s, %.0f lux, %.1f s\n",
                                escalas[k], h, sem, modo_luz_nombre_motivo(r.motivo),
                                r.lux_final, r.t);
                }
            }
        }
        printf("media vuelta ±30 %%: %d/%d llegaron al sol\n", ok, total);
        VERIFICAR(ok == total, "%d corridas no llegaron", total - ok);
    }

    /* Sensor que deja de estar disponible a mitad de la búsqueda */
    {
        escenario_t e = base; e.nombre = "sensor perdido a los 8 s"; e.t_falla_sensor = 8;
        printf("%s\n", e.nombre);
        resultado_t r = correr(&e, 0);
        resumen(&e, &r);
        VERIFICAR(r.fase == LUZ_ERROR && r.motivo == LUZ_MOTIVO_SENSOR,
                  "motivo %s", modo_luz_nombre_motivo(r.motivo));
        VERIFICAR(fabsf(r.t - 8.0f) < 0.1f, "reaccionó a los %.2f s", r.t);
    }

    /* Sensor que sigue "ok" pero deja de dar lecturas nuevas */
    {
        escenario_t e = base; e.nombre = "lecturas congeladas a los 6 s"; e.t_sensor_congelado = 6;
        printf("%s\n", e.nombre);
        resultado_t r = correr(&e, 0);
        resumen(&e, &r);
        VERIFICAR(r.fase == LUZ_ERROR && r.motivo == LUZ_MOTIVO_SENSOR,
                  "motivo %s", modo_luz_nombre_motivo(r.motivo));
        VERIFICAR(r.t < 8.0f, "reaccionó a los %.2f s", r.t);
    }

    /* La diferencia corrige el rumbo: rueda derecha 25 % más débil */
    {
        escenario_t e = base; e.nombre = "rueda derecha 25 % más débil"; e.debil_der = 0.75f;
        printf("%s\n", e.nombre);
        resultado_t r = correr(&e, 0);
        resumen(&e, &r);
        VERIFICAR(r.fase == LUZ_ESTACIONADO && r.lux_final > 0.8f * e.campo.sol,
                  "%s, %.0f lux", modo_luz_nombre_motivo(r.motivo), r.lux_final);
        VERIFICAR(r.t < 60.0f, "tardó %.1f s", r.t);
    }

    /* Luz en diagonal (sol hacia 135 grados): la orientación debe acercarse a 135 */
    {
        escenario_t e = base; e.nombre = "luz en diagonal (135°)";
        e.campo.rumbo_brillo = 135.0f;
        printf("%s\n", e.nombre);
        resultado_t r = correr(&e, 1);
        resumen(&e, &r);
        VERIFICAR(r.fase == LUZ_ESTACIONADO && r.lux_final > 0.75f * e.campo.sol,
                  "%s, %.0f lux", modo_luz_nombre_motivo(r.motivo), r.lux_final);
    }

    /* Sensores intercambiados: sin giroscopio no siempre puede llegar (la
     * diferencia es lo único que lo orienta). Se exige que avise y que no
     * se aleje: nunca debe terminar con menos luz que al empezar.
     * (La prueba confiable es "make prueba-luz", tecla l.) */
    {
        int avisos = 0, llego = 0, total = 0;
        for (int h = 0; h < 360; h += 30) {
            for (unsigned sem = 1; sem <= 3; sem++) {
                s_semilla = sem * 31u + (unsigned)h;
                escenario_t e = base; e.nombre = "sensores intercambiados"; e.intercambiados = 1;
                e.rumbo0 = (float)h;
                resultado_t r = correr(&e, 0);
                total++;
                avisos += r.aviso_intercambio;
                const float inicial = ambiente(&e.campo, e.x0);
                if (r.fase == LUZ_ESTACIONADO && r.lux_final > 0.8f * e.campo.sol) llego++;
                VERIFICAR(r.fase == LUZ_ESTACIONADO && r.lux_final >= 0.95f * inicial && r.t <= 61,
                          "rumbo %d°: %s, %.0f lux (empezó con %.0f)", h,
                          modo_luz_nombre_motivo(r.motivo), r.lux_final, inicial);
            }
        }
        printf("sensores intercambiados: llegó al sol en %d/%d (avisó en %d)\n",
               llego, total, avisos);
        VERIFICAR(avisos > 0, "nunca avisó del intercambio");
    }

    /* Robustez. Sin giroscopio se exige llegar al sol (75 % de la luz del sol)
     * con la rueda débil o la luz en diagonal por separado. La combinación
     * de las dos solo llega si se calibra el balance de ruedas (SG2); sin
     * calibrar, se exige que nunca termine con menos luz que al empezar. */
    {
        struct { const char *n; float debil; float brillo; float balance; int exigir; } casos[] = {
            { "rueda 0.75", 0.75f, 90, 0, 1 },
            { "diagonal 135°", 0.92f, 135, 0, 1 },
            { "diagonal 45°", 0.92f, 45, 0, 1 },
            { "rueda 0.75 + diagonal, balance calibrado", 0.75f, 135, 1.0f / 0.75f, 1 },
            { "rueda 0.75 + diagonal, sin calibrar", 0.75f, 135, 0, 0 },
        };
        const unsigned n_casos = sizeof(casos) / sizeof(casos[0]);
        for (unsigned k = 0; k < n_casos; k++) {
            int ok = 0, total = 0, avisos = 0, peor = 0;
            float tmax = 0;
            for (int h = 0; h < 360; h += 30) {
                for (unsigned sem = 1; sem <= 3; sem++) {
                    s_semilla = sem * 104729u + (unsigned)h;
                    escenario_t e = base; e.nombre = casos[k].n;
                    e.debil_der = casos[k].debil; e.campo.rumbo_brillo = casos[k].brillo;
                    e.balance_der = casos[k].balance;
                    e.rumbo0 = (float)h;
                    resultado_t r = correr(&e, 0);
                    total++;
                    avisos += r.aviso_intercambio;
                    tmax = fmaxf(tmax, r.t);
                    const int llego = r.fase == LUZ_ESTACIONADO &&
                                      r.lux_final > 0.75f * e.campo.sol && r.t <= 60.5f;
                    ok += llego;
                    peor += r.lux_final < 0.95f * ambiente(&e.campo, e.x0);
                    if (!llego && casos[k].exigir) {
                        printf("    %s, rumbo %d°, semilla %u: %s, %.0f lux, %.1f s\n",
                               casos[k].n, h, sem, modo_luz_nombre_motivo(r.motivo),
                               r.lux_final, r.t);
                    }
                }
            }
            printf("robustez, %s: %d/%d llegaron al sol, tiempo máximo %.1f s, avisos falsos %d\n",
                   casos[k].n, ok, total, tmax, avisos);
            if (casos[k].exigir) {
                VERIFICAR(ok == total, "%s: %d corridas no llegaron", casos[k].n, total - ok);
            }
            VERIFICAR(peor == 0, "%s: %d corridas terminaron con menos luz", casos[k].n, peor);
            VERIFICAR(avisos == 0, "%s: %d avisos falsos de intercambio", casos[k].n, avisos);
        }
    }

    /* La misma luz en ambos sensores con una diferencia propia de 3 %:
     * no debe girar sin motivo (banda de la diferencia) */
    {
        luz_param_t p; luz_param_defecto(&p);
        const float d = modo_luz_diferencia(1000.0f, 1030.0f);
        printf("diferencia propia del 3 %%: d = %+.3f (banda %.2f)\n", d, p.banda_diferencia);
        VERIFICAR(fabsf(d) < p.banda_diferencia, "d = %.3f supera la banda", d);
    }

    /* I5: saturación */
    {
        escenario_t e = base; e.nombre = "I5 saturación"; e.x0 = 120; e.saturacion_lux = 9000;
        printf("%s\n", e.nombre);
        resultado_t r = correr(&e, 0);
        resumen(&e, &r);
        VERIFICAR(r.motivo == LUZ_MOTIVO_SATURADO, "motivo %s", modo_luz_nombre_motivo(r.motivo));
    }

    printf(fallas ? "\n%d FALLAS\n" : "\nTodo bien\n", fallas);
    return fallas ? 1 : 0;
}

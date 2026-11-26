/*
 * modo_luz.c - modo luz CON giroscopio (make fm)
 *
 * La versión sin giroscopio es modo_luz_sin_giro.c; la diferencia y los
 * nombres están en modo_luz_comun.c.
 *
 * No usa ESP-IDF: compila igual en la computadora (test/test_modo_luz.c).
 */

#include "modo_luz.h"

#include <math.h>
#include <string.h>

/* ------------------------------------------------------------------------ */
/* Parámetros por defecto                                                    */
/* ------------------------------------------------------------------------ */

void luz_param_defecto(luz_param_t *p)
{
    *p = (luz_param_t){
        .duty_giro             = 30.0f,   /* ajustar con la prueba M16 (duty mínimo) */
        .duty_avance           = 30.0f,   /* velocidad reducida */
        .tramo_ms              = 1500,
        .tolerancia_grados     = 10.0f,
        .umbral_mejora         = 0.05f,
        .mejora_min_lux        = 1.0f,
        .contraste_min         = 0.15f,
        .banda_diferencia      = 0.06f,   /* cubre la diferencia propia entre sensores */
        .grados_por_diferencia = 40.0f,
        .max_correcciones      = 2,
        .k_diferencia_dps      = 40.0f,
        .correccion_tramo_max  = 45.0f,
        .asentamiento_ms       = 400,
        .muestras_medicion     = 3,
        .muestras_min_barrido  = 12,
        .kp_rumbo              = 0.5f,
        .correccion_max        = 15.0f,
        .tramos_sin_mejora     = 2,
        .max_tramos            = 20,      /* cabe en 60 s: unos 2.2 s por tramo */
        .tiempo_max_ms         = 60000,   /* 60 s, según la propuesta */
        .timeout_barrido_ms    = 20000,
        .timeout_orientar_ms   = 8000,
        .timeout_muestra_ms    = 1500,
    };
}

/* ------------------------------------------------------------------------ */
/* Auxiliares                                                                */
/* ------------------------------------------------------------------------ */

#define MS(us)  ((us) / 1000)

static float total(const luz_entrada_t *e)
{
    return 0.5f * (e->lux_izq + e->lux_der);
}

/* Lleva un ángulo a -180..180 */
static float ajustar_180(float grados)
{
    float a = fmodf(grados + 180.0f, 360.0f);
    if (a < 0.0f) {
        a += 360.0f;
    }
    return a - 180.0f;
}

static float limitar(float x, float lim)
{
    return (x > lim) ? lim : (x < -lim) ? -lim : x;
}

static void entrar(modo_luz_t *m, luz_fase_t fase, int64_t ahora)
{
    m->info.fase  = fase;
    m->t_fase_us  = ahora;
    m->suma_total = 0.0f;
    m->suma_d     = 0.0f;
    m->n_medidas  = 0;
}

static void estacionar(modo_luz_t *m, luz_motivo_t motivo, int64_t ahora)
{
    m->info.motivo = motivo;
    entrar(m, LUZ_ESTACIONADO, ahora);
}

static void fallar(modo_luz_t *m, luz_motivo_t motivo, int64_t ahora)
{
    m->info.motivo = motivo;
    entrar(m, LUZ_ERROR, ahora);
}

static void iniciar_barrido(modo_luz_t *m, float rumbo, int64_t ahora)
{
    m->rumbo_inicio         = rumbo;
    m->info.lux_max_barrido = -1.0f;
    m->lux_min              = INFINITY;
    m->n_barrido            = 0;
    m->signo_ok             = false;
    entrar(m, LUZ_BARRIDO, ahora);
}

static void iniciar_orientacion(modo_luz_t *m, int64_t ahora)
{
    m->girando  = true;
    m->intentos = 0;
    entrar(m, LUZ_ORIENTAR, ahora);
}

static void iniciar_tramo(modo_luz_t *m, int64_t ahora)
{
    m->correcciones          = 0;
    m->d_anterior            = 0.0f;
    m->objetivo_inicio_tramo = m->info.rumbo_objetivo;
    entrar(m, LUZ_AVANZAR, ahora);
}

/* Girar en el sitio: + a la derecha */
static void girar(const modo_luz_t *m, int sentido, float *izq, float *der)
{
    *izq =  sentido * m->p.duty_giro;
    *der = -sentido * m->p.duty_giro;
}

/* Avanzar (signo +1) o retroceder (-1) manteniendo el rumbo objetivo.
 * Si se desvió a la derecha (error > 0), se corrige hacia la izquierda;
 * en ambos sentidos de marcha, girar a la izquierda es izq < der. */
static void mantener_rumbo(const modo_luz_t *m, float signo, float rumbo,
                           float *izq, float *der)
{
    const float v = signo * m->p.duty_avance;
    const float error = ajustar_180(rumbo - m->info.rumbo_objetivo);
    const float c = limitar(m->p.kp_rumbo * error, m->p.correccion_max);
    *izq = v - c;
    *der = v + c;
}

/* d sin la banda muerta: 0 cerca del equilibrio, y luego crece desde 0 */
static float diferencia_efectiva(const modo_luz_t *m, float d)
{
    const float b = m->p.banda_diferencia;
    if (fabsf(d) <= b) {
        return 0.0f;
    }
    return (d > 0.0f) ? d - b : d + b;
}

/*
 * Acumula lecturas nuevas con la plataforma quieta. Devuelve true cuando
 * hay suficientes; los promedios quedan en *luz y *d.
 */
static bool medir(modo_luz_t *m, const luz_entrada_t *e, bool nueva, int64_t ahora,
                  float *luz, float *d)
{
    if (MS(ahora - m->t_fase_us) < m->p.asentamiento_ms || !nueva) {
        return false;
    }
    m->suma_total += total(e);
    m->suma_d     += modo_luz_diferencia(e->lux_izq, e->lux_der);
    m->n_medidas++;
    if (m->n_medidas < m->p.muestras_medicion) {
        return false;
    }
    *luz = m->suma_total / (float)m->n_medidas;
    *d   = m->suma_d / (float)m->n_medidas;
    return true;
}

/*
 * Con la plataforma quieta y ya medida: si la diferencia indica que la luz
 * está a un lado, corrige la orientación hacia ese lado y vuelve a medir;
 * si está equilibrada, avanza el siguiente tramo.
 */
#define PARADAS_PARA_INTERCAMBIO  3

static void dejar_de_usar_diferencia(modo_luz_t *m)
{
    m->sin_diferencia         = true;
    m->info.aviso_intercambio = true;
}

static void corregir_o_avanzar(modo_luz_t *m, float luz, float d, int64_t ahora)
{
    m->info.diferencia = d;

    /* Si en varias paradas seguidas la diferencia sigue del mismo lado y no
     * baja, aunque cada vez se corrigió hacia ese lado, probablemente los
     * sensores estén intercambiados: las correcciones la alejarían de la luz */
    if (!m->sin_diferencia && fabsf(d) > m->p.banda_diferencia) {
        const bool mismo_lado = (d > 0.0f) == (m->d_ultima_parada > 0.0f) &&
                                fabsf(m->d_ultima_parada) > m->p.banda_diferencia;
        m->persistencia = (mismo_lado && fabsf(d) >= 0.9f * fabsf(m->d_ultima_parada))
                          ? m->persistencia + 1 : 1;
        if (m->persistencia >= PARADAS_PARA_INTERCAMBIO) {
            dejar_de_usar_diferencia(m);
        }
    } else {
        m->persistencia = 0;
    }
    m->d_ultima_parada = d;

    if (!m->sin_diferencia && fabsf(d) > m->p.banda_diferencia &&
        m->correcciones < m->p.max_correcciones) {
        /* Tras corregir en el sitio hacia el lado más iluminado, la diferencia
         * creció en el mismo sentido: mismo síntoma */
        if (m->correcciones > 0 && (d > 0.0f) == (m->d_anterior > 0.0f) &&
            fabsf(d) > 1.25f * fabsf(m->d_anterior)) {
            dejar_de_usar_diferencia(m);
            m->info.lux_ref = luz;
            iniciar_tramo(m, ahora);
            return;
        }
        /* d > 0: más luz a la izquierda -> el rumbo objetivo baja */
        m->info.correccion_grados = -m->p.grados_por_diferencia * d;
        m->info.rumbo_objetivo   += m->info.correccion_grados;

        /* Una corrección menor que la tolerancia de giro no se puede hacer
         * en el sitio: la aplica el control de rumbo al avanzar */
        if (fabsf(m->info.correccion_grados) > m->p.tolerancia_grados) {
            m->d_anterior = d;
            m->correcciones++;
            iniciar_orientacion(m, ahora);
            return;
        }
    }

    m->info.lux_ref = luz;
    iniciar_tramo(m, ahora);
}

/* ------------------------------------------------------------------------ */
/* Interfaz                                                                  */
/* ------------------------------------------------------------------------ */

void modo_luz_iniciar(modo_luz_t *m, const luz_param_t *p, int64_t ahora_us)
{
    memset(m, 0, sizeof(*m));
    m->p = *p;
    m->t_inicio_us         = ahora_us;
    m->t_ultima_muestra_us = ahora_us;
    m->info.lux_ref        = -1.0f;
    m->info.lux_nuevo      = -1.0f;
    entrar(m, LUZ_INICIO, ahora_us);
}

void modo_luz_paso(modo_luz_t *m, const luz_entrada_t *e, int64_t ahora,
                   float *izq, float *der)
{
    *izq = 0.0f;
    *der = 0.0f;

    if (modo_luz_terminado(m)) {
        return;
    }

    /* Sensores: disponibles y con lecturas que se renuevan */
    if (!e->valido) {
        fallar(m, LUZ_MOTIVO_SENSOR, ahora);
        return;
    }
    bool nueva = false;
    int64_t dt_muestra_us = 0;
    if (m->info.fase == LUZ_INICIO && m->ultima_muestra == 0) {
        m->ultima_muestra = e->muestras;          /* referencia inicial */
    } else if (e->muestras != m->ultima_muestra) {
        dt_muestra_us          = ahora - m->t_ultima_muestra_us;
        m->ultima_muestra      = e->muestras;
        m->t_ultima_muestra_us = ahora;
        nueva = true;
    }
    if (MS(ahora - m->t_ultima_muestra_us) > m->p.timeout_muestra_ms) {
        fallar(m, LUZ_MOTIVO_SENSOR, ahora);
        return;
    }

    /* Límite total de tiempo (prueba L6) */
    if (MS(ahora - m->t_inicio_us) > m->p.tiempo_max_ms) {
        estacionar(m, LUZ_MOTIVO_LIMITE_TIEMPO, ahora);
        return;
    }

    const int64_t en_fase_ms = MS(ahora - m->t_fase_us);

    switch (m->info.fase) {

    case LUZ_INICIO:
        if (en_fase_ms >= m->p.asentamiento_ms) {
            iniciar_barrido(m, e->rumbo, ahora);
        }
        break;

    case LUZ_BARRIDO: {
        const float girado = e->rumbo - m->rumbo_inicio;

        /* Verificar el signo del rumbo al empezar a girar (prueba I12) */
        if (!m->signo_ok) {
            if (girado > 20.0f) {
                m->signo_ok = true;
            } else if (girado < -20.0f) {
                fallar(m, LUZ_MOTIVO_RUMBO_INVERTIDO, ahora);
                break;
            }
        }

        /* Registrar la luz total de las lecturas tomadas dentro de la vuelta */
        if (nueva) {
            const float pos = e->rumbo_lux - m->rumbo_inicio;
            const float luz = total(e);
            if (pos >= 0.0f && pos <= 360.0f) {
                m->n_barrido++;
                if (luz > m->info.lux_max_barrido) {
                    m->info.lux_max_barrido = luz;
                    m->info.rumbo_objetivo  = e->rumbo_lux;
                }
                if (luz < m->lux_min) {
                    m->lux_min = luz;
                }
            }
        }

        if (girado >= 360.0f) {
            if (m->n_barrido < m->p.muestras_min_barrido) {
                estacionar(m, LUZ_MOTIVO_POCAS_MUESTRAS, ahora);
                break;
            }
            const float max = m->info.lux_max_barrido;
            m->info.contraste = (max > 0.0f) ? (max - m->lux_min) / max : 0.0f;
            if (m->info.contraste < m->p.contraste_min) {
                estacionar(m, LUZ_MOTIVO_SIN_CONTRASTE, ahora);
                break;
            }
            m->correcciones = 0;
            iniciar_orientacion(m, ahora);
            break;
        }

        if (en_fase_ms > m->p.timeout_barrido_ms) {
            estacionar(m, LUZ_MOTIVO_SIN_GIRO, ahora);
            break;
        }
        girar(m, +1, izq, der);
        break;
    }

    case LUZ_ORIENTAR: {
        const float error = ajustar_180(m->info.rumbo_objetivo - e->rumbo);

        if (en_fase_ms > m->p.timeout_orientar_ms) {
            estacionar(m, LUZ_MOTIVO_SIN_GIRO, ahora);
            break;
        }
        if (m->girando) {
            if (fabsf(error) <= m->p.tolerancia_grados) {
                m->girando     = false;           /* la rampa la detiene */
                m->t_parada_us = ahora;
            } else {
                girar(m, (error > 0.0f) ? +1 : -1, izq, der);
            }
        } else if (MS(ahora - m->t_parada_us) >= m->p.asentamiento_ms) {
            /* Ya quieta: aceptar, o corregir si la inercia la pasó de largo */
            if (fabsf(error) <= 2.0f * m->p.tolerancia_grados || m->intentos >= 3) {
                entrar(m, LUZ_MEDIR_REF, ahora);
            } else {
                m->intentos++;
                m->girando = true;
            }
        }
        break;
    }

    case LUZ_MEDIR_REF:
    case LUZ_MEDIR_NUEVO: {
        if (nueva && e->saturado && en_fase_ms >= m->p.asentamiento_ms) {
            estacionar(m, LUZ_MOTIVO_SATURADO, ahora);
            break;
        }
        float luz, d;
        if (!medir(m, e, nueva, ahora, &luz, &d)) {
            break;
        }

        if (m->info.fase == LUZ_MEDIR_REF) {
            corregir_o_avanzar(m, luz, d, ahora);
            break;
        }

        m->info.lux_nuevo = luz;
        m->info.tramos++;
        const float ref = m->info.lux_ref;
        const float margen = fmaxf(ref * m->p.umbral_mejora, m->p.mejora_min_lux);

        if (luz > ref + margen) {
            m->sin_mejora = 0;
            if (m->info.tramos >= m->p.max_tramos) {
                estacionar(m, LUZ_MOTIVO_LIMITE_TRAMOS, ahora);
            } else {
                /* Siguiente tramo; antes, corregir la orientación si hace falta */
                m->correcciones = 0;
                m->d_anterior   = 0.0f;
                corregir_o_avanzar(m, luz, d, ahora);
            }
        } else if (luz < ref - margen) {
            entrar(m, LUZ_RETROCEDER, ahora);
        } else if (++m->sin_mejora < m->p.tramos_sin_mejora &&
                   m->info.tramos < m->p.max_tramos) {
            /* Un tramo sin cambio puede ser una zona de luz casi pareja:
             * otro tramo más, comparando con la misma referencia */
            m->correcciones = 0;
            m->d_anterior   = 0.0f;
            const float ref_guardada = m->info.lux_ref;
            corregir_o_avanzar(m, luz, d, ahora);
            m->info.lux_ref = ref_guardada;
        } else {
            estacionar(m, LUZ_MOTIVO_SIN_MEJORA, ahora);
        }
        break;
    }

    case LUZ_AVANZAR:
        if (en_fase_ms >= m->p.tramo_ms) {
            entrar(m, LUZ_MEDIR_NUEVO, ahora);
            break;
        }
        /* La diferencia mueve el rumbo objetivo hacia el lado con más luz */
        if (nueva && dt_muestra_us > 0 && !m->sin_diferencia) {
            const float d = diferencia_efectiva(m, modo_luz_diferencia(e->lux_izq, e->lux_der));
            const float dt = (float)dt_muestra_us * 1e-6f;
            float objetivo = m->info.rumbo_objetivo - m->p.k_diferencia_dps * d * dt;
            const float desvio = limitar(objetivo - m->objetivo_inicio_tramo,
                                         m->p.correccion_tramo_max);
            m->info.rumbo_objetivo = m->objetivo_inicio_tramo + desvio;
        }
        mantener_rumbo(m, +1.0f, e->rumbo, izq, der);
        break;

    case LUZ_RETROCEDER:
        if (en_fase_ms >= m->p.tramo_ms) {
            estacionar(m, LUZ_MOTIVO_VOLVIO_AL_MEJOR, ahora);
        } else {
            mantener_rumbo(m, -1.0f, e->rumbo, izq, der);
        }
        break;

    default:
        break;
    }
}

const luz_info_t *modo_luz_info(const modo_luz_t *m)
{
    return &m->info;
}

bool modo_luz_terminado(const modo_luz_t *m)
{
    return m->info.fase == LUZ_ESTACIONADO || m->info.fase == LUZ_ERROR;
}

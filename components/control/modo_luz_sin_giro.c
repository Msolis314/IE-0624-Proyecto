/*
 * modo_luz_sin_giro.c - modo luz SIN giroscopio (make fm-sin-giro)
 *
 * Misma interfaz que modo_luz.c (modo_luz.h), pero sin usar el rumbo. Solo
 * se guía con los dos sensores de luz:
 *
 *   - luz total: el promedio de los dos; decide si un tramo mejoró;
 *   - diferencia: d = (izq - der) / (izq + der); si d > 0 hay más luz a la
 *     izquierda y hay que girar a la izquierda.
 *
 * Sin giroscopio, d no distingue si la luz está adelante o atrás (con la luz
 * justo detrás, los dos sensores ven lo mismo). Por eso la búsqueda empieza
 * comparando el frente con atrás:
 *
 *   INICIO -> MEDIR (frente) -> MEDIA VUELTA -> MEDIR (atrás) -+
 *                                                               |
 *        +- el frente tenía más luz: MEDIA VUELTA de regreso <--+
 *        |                                                      |
 *        |  luz pareja en los dos y d ~ 0: ESTACIONADO <--------+
 *        v                                                      |
 *   MEDIR_REF <--------------------------------------------------+
 *     |   ^
 *     |   +-- ORIENTAR: pulso de giro hacia el lado con más luz
 *     |       (|d| fuera de la banda, hasta max_pulsos)
 *     v
 *   AVANZAR (d corrige la dirección) -> MEDIR_NUEVO -+- mejoró: MEDIR_REF
 *                                                    +- sin cambio 2 veces: ESTACIONADO
 *                                                    +- empeoró: RETROCEDER -> ESTACIONADO
 *
 * Sin giroscopio nada corrige que una rueda sea más rápida que la otra,
 * salvo d. Si la plataforma no avanza recta, balance_der multiplica la
 * rueda derecha al avanzar y retroceder (calibración SG2).
 *
 * La media vuelta y los pulsos se hacen por tiempo. La duración del pulso
 * sale de la velocidad de giro, estimada con media_vuelta_ms (el único
 * parámetro que hay que calibrar en la plataforma):
 *
 *   pulso = grados_por_diferencia * |d| / 180 grados * media_vuelta_ms
 *
 * Si después de un pulso d cambia de signo (se pasó de largo), los pulsos
 * siguientes duran la mitad. Si girar hacia el lado con más luz hace crecer
 * d en vez de bajarla, los sensores probablemente estén intercambiados: deja
 * de usar d y lo avisa en info.aviso_intercambio.
 *
 * Igual que la versión con giroscopio, se estaciona si un sensor satura y al
 * llegar al límite de tramos o de 60 s; si un sensor deja de responder,
 * termina con error.
 *
 * No usa ESP-IDF: se prueba en la computadora (test/test_modo_luz_sin_giro.c).
 */

#include "modo_luz.h"

#include <math.h>
#include <string.h>

/* Etapas de la búsqueda (modo_luz_t.etapa) */
enum {
    ETAPA_FRENTE = 0,   /* midiendo al frente */
    ETAPA_ATRAS,        /* media vuelta y midiendo atrás */
    ETAPA_REGRESO,      /* el frente era mejor: media vuelta de regreso */
    ETAPA_BUSCAR,       /* orientar y avanzar tramos */
};

/* ------------------------------------------------------------------------ */
/* Parámetros por defecto                                                    */
/* ------------------------------------------------------------------------ */

void luz_param_defecto(luz_param_t *p)
{
    *p = (luz_param_t){
        .duty_giro             = 30.0f,   /* ajustar con la prueba M16 (duty mínimo) */
        .duty_avance           = 30.0f,
        .tramo_ms              = 1500,
        .umbral_mejora         = 0.05f,
        .mejora_min_lux        = 1.0f,
        .contraste_min         = 0.15f,   /* frente contra atrás */
        .banda_diferencia      = 0.06f,   /* cubre la diferencia propia entre sensores */
        .grados_por_diferencia = 60.0f,
        .asentamiento_ms       = 400,
        .muestras_medicion     = 3,
        .correccion_max        = 15.0f,   /* % máximo de corrección al avanzar */
        .tramos_sin_mejora     = 2,
        .max_tramos            = 20,
        .tiempo_max_ms         = 60000,   /* 60 s, según la propuesta */
        .timeout_muestra_ms    = 1500,

        .media_vuelta_ms       = 2000,    /* CALIBRAR: tiempo de 180 grados a duty_giro */
        .pulso_min_ms          = 150,
        .pulso_max_ms          = 900,
        .max_pulsos            = 6,
        .k_diferencia_pct      = 40.0f,
        .balance_der           = 1.0f,    /* CALIBRAR si no avanza recto */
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

/* Girar en el sitio: + a la derecha */
static void girar(const modo_luz_t *m, int sentido, float *izq, float *der)
{
    *izq =  sentido * m->p.duty_giro;
    *der = -sentido * m->p.duty_giro;
}

static float diferencia_efectiva(const modo_luz_t *m, float d)
{
    const float b = m->p.banda_diferencia;
    if (fabsf(d) <= b) {
        return 0.0f;
    }
    return (d > 0.0f) ? d - b : d + b;
}

/* Acumula lecturas nuevas con la plataforma quieta (igual que modo_luz.c) */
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

static void media_vuelta(modo_luz_t *m, int sentido, int64_t ahora)
{
    m->sentido = (int8_t)sentido;
    entrar(m, LUZ_MEDIA_VUELTA, ahora);
}

static void iniciar_tramo(modo_luz_t *m, float luz, int64_t ahora)
{
    m->info.lux_ref = luz;
    entrar(m, LUZ_AVANZAR, ahora);
}

static void dejar_de_usar_diferencia(modo_luz_t *m)
{
    m->sin_diferencia         = true;
    m->info.aviso_intercambio = true;
}

/* Paradas nuevas (antes de cada tramo): se reinician los pulsos */
static void nueva_parada(modo_luz_t *m)
{
    m->pulsos       = 0;
    m->d_anterior   = 0.0f;
    m->escala_pulso = 1.0f;
}

/*
 * Con la plataforma quieta y ya medida: si la luz está a un lado, da un
 * pulso de giro hacia ese lado y vuelve a medir; si está equilibrada (o ya
 * se dieron todos los pulsos), avanza el siguiente tramo.
 */
static void orientar_o_avanzar(modo_luz_t *m, float luz, float d, int64_t ahora)
{
    m->info.diferencia = d;
    /* Quieta se puede orientar más fino que al avanzar: media banda (sigue
     * siendo mayor que la diferencia propia entre sensores, ~0.015) */
    const float b = 0.5f * m->p.banda_diferencia;

    if (!m->sin_diferencia && fabsf(d) > b && m->pulsos < m->p.max_pulsos) {
        if (m->pulsos > 0) {
            const bool mismo_lado = (d > 0.0f) == (m->d_anterior > 0.0f);
            if (mismo_lado && fabsf(d) > 1.25f * fabsf(m->d_anterior) &&
                fabsf(m->d_anterior) > b) {
                /* Giró hacia el lado con más luz y la diferencia creció: los
                 * sensores parecen intercambiados */
                dejar_de_usar_diferencia(m);
                iniciar_tramo(m, luz, ahora);
                return;
            }
            if (!mismo_lado && fabsf(m->d_anterior) > b) {
                m->escala_pulso *= 0.5f;      /* se pasó de largo */
            }
        }

        /* d > 0: más luz a la izquierda -> girar a la izquierda */
        m->sentido = (d > 0.0f) ? -1 : +1;
        const float grados = m->p.grados_por_diferencia * fabsf(d) * m->escala_pulso;
        float ms = grados / 180.0f * (float)m->p.media_vuelta_ms;
        if (ms < (float)m->p.pulso_min_ms) ms = (float)m->p.pulso_min_ms;
        if (ms > (float)m->p.pulso_max_ms) ms = (float)m->p.pulso_max_ms;
        m->pulso_ms = (uint32_t)ms;
        m->info.correccion_grados = (float)m->sentido * grados;
        m->d_anterior = d;
        m->pulsos++;
        entrar(m, LUZ_ORIENTAR, ahora);
        return;
    }

    iniciar_tramo(m, luz, ahora);
}

/* Terminó una medición quieta en MEDIR_REF */
static void medicion_quieta(modo_luz_t *m, float luz, float d, int64_t ahora)
{
    switch (m->etapa) {

    case ETAPA_FRENTE:
        m->lux_frente = luz;
        m->d_frente   = d;
        m->etapa      = ETAPA_ATRAS;
        media_vuelta(m, +1, ahora);
        break;

    case ETAPA_ATRAS: {
        const float max = fmaxf(m->lux_frente, luz);
        m->info.contraste       = (max > 0.0f) ? fabsf(m->lux_frente - luz) / max : 0.0f;
        m->info.lux_max_barrido = max;
        const float b = m->p.banda_diferencia;
        if (m->info.contraste < m->p.contraste_min &&
            fabsf(m->d_frente) <= 2.0f * b && fabsf(d) <= 2.0f * b) {
            /* Igual al frente y atrás, y sin diferencia a los lados */
            estacionar(m, LUZ_MOTIVO_SIN_CONTRASTE, ahora);
            break;
        }
        if (m->lux_frente > luz) {
            m->etapa = ETAPA_REGRESO;
            media_vuelta(m, -1, ahora);      /* deshacer la media vuelta */
            break;
        }
        m->etapa = ETAPA_BUSCAR;
        nueva_parada(m);
        orientar_o_avanzar(m, luz, d, ahora);
        break;
    }

    default:   /* ETAPA_REGRESO ya terminó, o ETAPA_BUSCAR */
        m->etapa = ETAPA_BUSCAR;
        orientar_o_avanzar(m, luz, d, ahora);
        break;
    }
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
    m->etapa               = ETAPA_FRENTE;
    nueva_parada(m);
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

    /* Sensores de luz disponibles y con lecturas que se renuevan
     * (e->rumbo y e->rumbo_lux no se usan) */
    if (!e->valido) {
        fallar(m, LUZ_MOTIVO_SENSOR, ahora);
        return;
    }
    bool nueva = false;
    int64_t dt_muestra_us = 0;
    if (m->info.fase == LUZ_INICIO && m->ultima_muestra == 0) {
        m->ultima_muestra = e->muestras;
    } else if (e->muestras != m->ultima_muestra) {
        dt_muestra_us          = ahora - m->t_ultima_muestra_us;
        m->ultima_muestra      = e->muestras;
        m->t_ultima_muestra_us = ahora;
        nueva = true;
    }
    (void)dt_muestra_us;
    if (MS(ahora - m->t_ultima_muestra_us) > m->p.timeout_muestra_ms) {
        fallar(m, LUZ_MOTIVO_SENSOR, ahora);
        return;
    }

    if (MS(ahora - m->t_inicio_us) > m->p.tiempo_max_ms) {
        estacionar(m, LUZ_MOTIVO_LIMITE_TIEMPO, ahora);
        return;
    }

    const int64_t en_fase_ms = MS(ahora - m->t_fase_us);

    switch (m->info.fase) {

    case LUZ_INICIO:
        if (en_fase_ms >= m->p.asentamiento_ms) {
            entrar(m, LUZ_MEDIR_REF, ahora);
        }
        break;

    case LUZ_MEDIA_VUELTA:
        if (en_fase_ms >= m->p.media_vuelta_ms) {
            entrar(m, LUZ_MEDIR_REF, ahora);    /* la rampa la detiene */
        } else {
            girar(m, m->sentido, izq, der);
        }
        break;

    case LUZ_ORIENTAR:
        if (en_fase_ms >= m->pulso_ms) {
            entrar(m, LUZ_MEDIR_REF, ahora);
        } else {
            girar(m, m->sentido, izq, der);
        }
        break;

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
            medicion_quieta(m, luz, d, ahora);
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
                nueva_parada(m);
                orientar_o_avanzar(m, luz, d, ahora);
            }
        } else if (luz < ref - margen) {
            entrar(m, LUZ_RETROCEDER, ahora);
        } else if (++m->sin_mejora < m->p.tramos_sin_mejora &&
                   m->info.tramos < m->p.max_tramos) {
            /* Otro tramo más, comparando con la misma referencia */
            nueva_parada(m);
            const float ref_guardada = m->info.lux_ref;
            orientar_o_avanzar(m, luz, d, ahora);
            m->info.lux_ref = ref_guardada;
        } else {
            estacionar(m, LUZ_MOTIVO_SIN_MEJORA, ahora);
        }
        break;
    }

    case LUZ_AVANZAR: {
        if (en_fase_ms >= m->p.tramo_ms) {
            entrar(m, LUZ_MEDIR_NUEVO, ahora);
            break;
        }
        /* d > 0: más luz a la izquierda -> la rueda izquierda va más lenta */
        float c = 0.0f;
        if (!m->sin_diferencia) {
            const float d = diferencia_efectiva(m, modo_luz_diferencia(e->lux_izq, e->lux_der));
            c = limitar(m->p.k_diferencia_pct * d, m->p.correccion_max);
        }
        *izq = m->p.duty_avance - c;
        *der = (m->p.duty_avance + c) * m->p.balance_der;
        break;
    }

    case LUZ_RETROCEDER:
        if (en_fase_ms >= m->p.tramo_ms) {
            estacionar(m, LUZ_MOTIVO_VOLVIO_AL_MEJOR, ahora);
        } else {
            *izq = -m->p.duty_avance;
            *der = -m->p.duty_avance * m->p.balance_der;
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

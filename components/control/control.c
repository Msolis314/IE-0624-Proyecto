/*
 * control.c - tarea de control de los motores (manual y modo luz)
 *
 * Este archivo contiene la lógica de control de los motores,
 * ejecutada en una tarea periódica de 20 ms.
 *
 * En modo luz, la decisión de cómo moverse la toma modo_luz.c (lógica pura)
 * con los datos de sensores; este archivo solo aplica su resultado.
 *
 * Versión sin giroscopio (JUNIOR_SIN_GIRO, make fm-sin-giro): el modo luz es
 * el de modo_luz_sin_giro.c, no hay calibración del giroscopio y la
 * odometría solo estima la distancia recorrida (sin rumbo no hay x, y).
 *
 * En cada ciclo también estima la posición (odometria.c, con el rumbo y la
 * salida de los motores) y copia los datos de los sensores al estado que
 * publica, para que la red los envíe en la telemetría.
 */


#include "control.h"

#include <math.h>

#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "config_pines.h"
#include "estado.h"
#include "modo_luz.h"
#include "motores.h"
#include "odometria.h"
#include "sensores.h"

static const char *TAG = "control";

// Parametros de control

#define CONTROL_PERIODO_MS     20
#define CONTROL_PILA_BYTES     8192   /* los ESP_LOG con float usan bastante pila */
#define CONTROL_PRIORIDAD      10
#define CONTROL_NUCLEO         1      /* el WiFi corre en el núcleo 0 */

#define VELOCIDAD_INICIAL      30.0f  /* % */
#define PASO_VELOCIDAD         10.0f  /* % por cada +/- */
#define PASO_VELOCIDAD_FINO    1.0f   /* % por cada [ / ] (consola) */

/* Sin comandos de la web por este tiempo, en modo manual se hace un alto */
#define TIMEOUT_WEB_MS         500

/* Una calibración del giroscopio tarda 2 s por intento y hasta 5 intentos */
#define TIMEOUT_CALIBRACION_MS 15000

/* Salida por debajo de esto (%) se considera motor detenido */
#define SALIDA_QUIETA          0.5f


// Estado interno

typedef struct {
    estado_sistema_t e;
    int64_t ultimo_mov_us;
    modo_luz_t  luz;               /* búsqueda de luz (modo_luz.c) */
    luz_param_t luz_param;
    luz_fase_t  luz_fase_anterior; /* para registrar los cambios de fase */
    bool        luz_aviso_registrado;

    odometria_t  odom;             /* posición estimada (odometria.c) */
    odom_param_t odom_param;

    /* Calibración del giroscopio en curso (al arrancar o pedida) */
    bool        calib_vio_no_ok;   /* ya se vio la IMU no disponible */
    int64_t     calib_inicio_us;
} control_t;

static const char *nombre_mov(movimiento_t m)
{
    switch (m) {
    case MOV_ADELANTE:  return "adelante";
    case MOV_ATRAS:     return "atrás";
    case MOV_IZQUIERDA: return "izquierda";
    case MOV_DERECHA:   return "derecha";
    default:            return "alto";
    }
}


static const char *nombre_origen(origen_t o)
{
    return (o == ORIGEN_WEB) ? "web" : "consola";
}

/* Traduce el movimiento pedido a objetivos de los motores */
static void aplicar_movimiento(const control_t *c)
{
    const float v = c->e.velocidad_base;
    float izq = 0.0f;
    float der = 0.0f;

    switch (c->e.movimiento) {
    case MOV_ADELANTE:  izq =  v; der =  v; break;
    case MOV_ATRAS:     izq = -v; der = -v; break;
    case MOV_IZQUIERDA: izq = -v; der =  v; break;
    case MOV_DERECHA:   izq =  v; der = -v; break;
    default: break;
    }
    motores_set_objetivo(izq, der);
}

static void detener_suave(control_t *c)
{
    c->e.movimiento = MOV_NINGUNO;
    aplicar_movimiento(c);
}

static void imprimir_estado(const control_t *c)
{
    ESP_LOGI(TAG, "modo %s | puentes %s | %s (%s) | salida izq %+6.1f %% der %+6.1f %% | "
                  "base %.0f %% (límite %.0f %%) | timeouts %lu | perdidos %lu",
             c->e.modo == MODO_MANUAL ? "manual" : "luz",
             c->e.habilitado ? "habilitados" : "deshabilitados",
             nombre_mov(c->e.movimiento), nombre_origen(c->e.origen_movimiento),
             motores_obtener_salida(MOTOR_IZQ), motores_obtener_salida(MOTOR_DER),
             c->e.velocidad_base, c->e.limite,
             (unsigned long)c->e.timeouts,
             (unsigned long)estado_comandos_perdidos());

    sensores_datos_t s;
    sensores_obtener(&s);
    ESP_LOGI(TAG, "luz | izq %s %.1f lux (g%u%s) | der %s %.1f lux (g%u%s) | d %+.2f",
             s.luz_ok[LUZ_IZQ] ? "ok" : "NO", s.lux[LUZ_IZQ], s.luz_ganancia[LUZ_IZQ],
             s.luz_saturada[LUZ_IZQ] ? " sat" : "",
             s.luz_ok[LUZ_DER] ? "ok" : "NO", s.lux[LUZ_DER], s.luz_ganancia[LUZ_DER],
             s.luz_saturada[LUZ_DER] ? " sat" : "",
             modo_luz_diferencia(s.lux[LUZ_IZQ], s.lux[LUZ_DER]));
#ifdef JUNIOR_SIN_GIRO
    ESP_LOGI(TAG, "versión sin giroscopio | distancia %.1f cm | v %+.1f cm/s",
             c->odom.distancia_cm, c->odom.v_cm_s);
#else
    ESP_LOGI(TAG, "IMU %s%s | rumbo %.1f° (absoluto %.1f°) | giro %+.1f °/s",
             s.imu_ok ? "ok" : "NO", c->e.imu_calibrando ? " (calibrando)" : "",
             odometria_rumbo_rel(&c->odom, s.rumbo), s.rumbo, s.giro_dps);
    ESP_LOGI(TAG, "posición x %+.1f cm, y %+.1f cm | distancia %.1f cm | v %+.1f cm/s%s",
             c->odom.x_cm, c->odom.y_cm, c->odom.distancia_cm, c->odom.v_cm_s,
             c->odom.valida ? "" : " | NO CONFIABLE (se movió sin IMU)");
#endif
    ESP_LOGI(TAG, "pila libre de la tarea de control: %u bytes",
             (unsigned)uxTaskGetStackHighWaterMark(NULL));

    if (c->e.modo == MODO_LUZ) {
        const luz_info_t *i = modo_luz_info(&c->luz);
        ESP_LOGI(TAG, "modo luz | fase %s | motivo %s | tramos %u | ref %.1f lux | "
                      "objetivo %.0f° | d %+.2f%s",
                 modo_luz_nombre_fase(i->fase), modo_luz_nombre_motivo(i->motivo),
                 i->tramos, i->lux_ref, i->rumbo_objetivo, i->diferencia,
                 i->aviso_intercambio ? " | diferencia desactivada" : "");
    }
}

/* ------------------------------------------------------------------------ */
/* Modo luz                                                                  */
/* ------------------------------------------------------------------------ */

static void leer_entrada_luz(luz_entrada_t *in, sensores_datos_t *s)
{
    sensores_obtener(s);
    in->valido    = sensores_listos(s);
    in->lux_izq   = s->lux[LUZ_IZQ];
    in->lux_der   = s->lux[LUZ_DER];
    in->saturado  = s->luz_saturada[LUZ_IZQ] || s->luz_saturada[LUZ_DER];
    in->muestras  = s->luz_muestras;
    in->rumbo_lux = s->rumbo_luz;
    in->rumbo     = s->rumbo;
}

static void iniciar_modo_luz(control_t *c, int64_t ahora_us)
{
    if (!c->e.habilitado) {
        ESP_LOGW(TAG, "modo luz: en paro; presione 'r' para reanudar");
        return;
    }
    sensores_datos_t s;
    sensores_obtener(&s);
    if (!sensores_listos(&s)) {
        ESP_LOGW(TAG, "modo luz: sensores no listos (luz izq %s, luz der %s, IMU %s)",
                 s.luz_ok[LUZ_IZQ] ? "ok" : "NO", s.luz_ok[LUZ_DER] ? "ok" : "NO",
                 s.imu_ok ? "ok" : "NO");
        return;
    }
    detener_suave(c);
    c->e.modo = MODO_LUZ;
    modo_luz_iniciar(&c->luz, &c->luz_param, ahora_us);
    c->luz_fase_anterior = LUZ_INICIO;
    c->luz_aviso_registrado = false;
    ESP_LOGI(TAG, "modo luz: iniciando búsqueda (izq %.1f lux, der %.1f lux, rumbo %.0f°)",
             s.lux[LUZ_IZQ], s.lux[LUZ_DER], s.rumbo);
}

static void registrar_fase(const control_t *c, const luz_info_t *i, const sensores_datos_t *s)
{
    switch (i->fase) {
    case LUZ_BARRIDO:
        if (c->luz_fase_anterior == LUZ_MEDIR_NUEVO) {
            ESP_LOGI(TAG, "modo luz: mejoró (%.1f -> %.1f lux); nuevo barrido",
                     i->lux_ref, i->lux_nuevo);
        } else {
            ESP_LOGI(TAG, "modo luz: barrido de 360° desde %.0f°", s->rumbo);
        }
        break;
#ifdef JUNIOR_SIN_GIRO
    case LUZ_MEDIA_VUELTA:
        if (i->contraste > 0.0f) {
            ESP_LOGI(TAG, "modo luz: el frente tenía más luz (contraste %.0f %%); regresando",
                     i->contraste * 100.0f);
        } else {
            ESP_LOGI(TAG, "modo luz: frente medido; media vuelta para medir atrás");
        }
        break;
    case LUZ_ORIENTAR:
        ESP_LOGI(TAG, "modo luz: d %+.2f, pulso de giro hacia la %s (~%.0f°)",
                 i->diferencia, i->correccion_grados < 0.0f ? "izquierda" : "derecha",
                 fabsf(i->correccion_grados));
        break;
    case LUZ_MEDIR_REF:
        ESP_LOGI(TAG, "modo luz: quieta; midiendo");
        break;
#else
    case LUZ_ORIENTAR:
        if (c->luz_fase_anterior == LUZ_BARRIDO) {
            ESP_LOGI(TAG, "modo luz: más luz hacia %.0f° (%.1f lux, contraste %.0f %%)",
                     i->rumbo_objetivo, i->lux_max_barrido, i->contraste * 100.0f);
        } else {
            ESP_LOGI(TAG, "modo luz: d %+.2f, corrigiendo %+.0f° hacia el lado con más luz",
                     i->diferencia, i->correccion_grados);
        }
        break;
    case LUZ_MEDIR_REF:
        ESP_LOGI(TAG, "modo luz: orientada a %.0f° (objetivo %.0f°); midiendo",
                 s->rumbo, i->rumbo_objetivo);
        break;
#endif
    case LUZ_AVANZAR:
        ESP_LOGI(TAG, "modo luz: referencia %.1f lux, d %+.2f; avanzando tramo %u",
                 i->lux_ref, i->diferencia, i->tramos + 1);
        break;
    case LUZ_MEDIR_NUEVO:
        ESP_LOGI(TAG, "modo luz: tramo terminado; midiendo");
        break;
    case LUZ_RETROCEDER:
        ESP_LOGI(TAG, "modo luz: empeoró (%.1f -> %.1f lux); retrocediendo",
                 i->lux_ref, i->lux_nuevo);
        break;
    case LUZ_ESTACIONADO:
        ESP_LOGI(TAG, "modo luz: ESTACIONADA (%s) con %.1f lux (izq %.1f, der %.1f) tras %u tramos",
                 modo_luz_nombre_motivo(i->motivo), 0.5f * (s->lux[LUZ_IZQ] + s->lux[LUZ_DER]),
                 s->lux[LUZ_IZQ], s->lux[LUZ_DER], i->tramos);
        break;
    case LUZ_ERROR:
        ESP_LOGE(TAG, "modo luz: %s; vuelve a manual", modo_luz_nombre_motivo(i->motivo));
        break;
    default:
        break;
    }
}

/* Un paso del modo luz: la lógica está en modo_luz.c; aquí solo se escribe
 * su resultado en los motores. */
static void ejecutar_modo_luz(control_t *c, int64_t ahora_us)
{
    if (c->e.modo != MODO_LUZ) {
        return;
    }
    if (!motores_habilitados()) {
        c->e.modo = MODO_MANUAL;
        return;
    }

    luz_entrada_t in;
    sensores_datos_t s;
    leer_entrada_luz(&in, &s);

    float izq, der;
    modo_luz_paso(&c->luz, &in, ahora_us, &izq, &der);
    motores_set_objetivo(izq, der);

    const luz_info_t *i = modo_luz_info(&c->luz);
    if (i->aviso_intercambio && !c->luz_aviso_registrado) {
        c->luz_aviso_registrado = true;
#ifdef JUNIOR_SIN_GIRO
        ESP_LOGW(TAG, "modo luz: la diferencia no responde como debería; ¿sensores de luz "
                      "intercambiados? Se deja de corregir con ella. Revise con make prueba-luz");
#else
        ESP_LOGW(TAG, "modo luz: la diferencia no responde como debería; ¿sensores de luz "
                      "intercambiados? Se sigue solo con el barrido. Revise con make prueba-luz");
#endif
    }
    if (i->fase != c->luz_fase_anterior) {
        registrar_fase(c, i, &s);
        c->luz_fase_anterior = i->fase;
        if (i->fase == LUZ_ESTACIONADO || i->fase == LUZ_ERROR) {
            c->e.luz_ultimo_fin    = modo_luz_nombre_fase(i->fase);
            c->e.luz_ultimo_motivo = modo_luz_nombre_motivo(i->motivo);
            c->e.luz_fin_id++;
        }
    }
    if (i->fase == LUZ_ERROR) {
        c->e.modo = MODO_MANUAL;
        detener_suave(c);
    }
}


/* ------------------------------------------------------------------------ */
/* Calibración del giroscopio                                                */
/* ------------------------------------------------------------------------ */

static bool plataforma_quieta(void)
{
    return fabsf(motores_obtener_salida(MOTOR_IZQ)) < SALIDA_QUIETA &&
           fabsf(motores_obtener_salida(MOTOR_DER)) < SALIDA_QUIETA;
}

static void pedir_calibracion(control_t *c, origen_t origen, int64_t ahora_us)
{
#ifdef JUNIOR_SIN_GIRO
    (void)c; (void)origen; (void)ahora_us;
    ESP_LOGW(TAG, "versión sin giroscopio: no hay nada que calibrar");
    return;
#endif
    if (c->e.imu_calibrando) {
        ESP_LOGW(TAG, "calibración: ya hay una en curso");
        return;
    }
    if (c->e.modo == MODO_LUZ && modo_luz_info(&c->luz)->fase != LUZ_ESTACIONADO) {
        ESP_LOGW(TAG, "calibración rechazada: el modo luz está activo");
        return;
    }
    if (c->e.movimiento != MOV_NINGUNO || !plataforma_quieta()) {
        ESP_LOGW(TAG, "calibración rechazada: la plataforma se está moviendo");
        return;
    }
    sensores_datos_t s;
    sensores_obtener(&s);
    if (!s.imu_ok) {
        ESP_LOGW(TAG, "calibración: la IMU no está disponible; se reintenta sola cada segundo");
        return;
    }
    sensores_recalibrar_imu();
    c->e.imu_calibrando = true;
    c->calib_vio_no_ok  = false;
    c->calib_inicio_us  = ahora_us;
    ESP_LOGI(TAG, "calibrando el giroscopio (%s): no mueva la plataforma",
             nombre_origen(origen));
}

/* Detecta cuándo terminó la calibración: la IMU deja de estar disponible
 * mientras calibra y vuelve al terminar. */
static void revisar_calibracion(control_t *c, const sensores_datos_t *s, int64_t ahora_us)
{
    if (!c->e.imu_calibrando) {
        return;
    }
    if (!s->imu_ok) {
        c->calib_vio_no_ok = true;
    } else if (c->calib_vio_no_ok) {
        c->e.imu_calibrando = false;
        ESP_LOGI(TAG, "giroscopio listo (sesgo %+.3f °/s)", s->sesgo_dps);
        return;
    }
    if (ahora_us - c->calib_inicio_us > (int64_t)TIMEOUT_CALIBRACION_MS * 1000) {
        c->e.imu_calibrando = false;
        ESP_LOGW(TAG, "la calibración no terminó en %d s; revise la IMU (tecla i)",
                 TIMEOUT_CALIBRACION_MS / 1000);
    }
}

/* ------------------------------------------------------------------------ */
/* Telemetría: copia los sensores, la posición y el modo luz al estado       */
/* ------------------------------------------------------------------------ */

static void copiar_telemetria(control_t *c, const sensores_datos_t *s)
{
    estado_sistema_t *e = &c->e;

    for (int i = 0; i < LUZ_LADOS; i++) {
        e->luz_ok[i]       = s->luz_ok[i];
        e->lux[i]          = s->lux[i];
        e->luz_saturada[i] = s->luz_saturada[i];
        e->luz_ganancia[i] = s->luz_ganancia[i];
    }
    e->luz_diferencia = modo_luz_diferencia(s->lux[LUZ_IZQ], s->lux[LUZ_DER]);

    e->imu_ok   = s->imu_ok;
    e->rumbo    = odometria_rumbo_rel(&c->odom, s->rumbo);
    e->giro_dps = s->giro_dps;

    e->pos_x_cm       = c->odom.x_cm;
    e->pos_y_cm       = c->odom.y_cm;
    e->distancia_cm   = c->odom.distancia_cm;
    e->velocidad_cm_s = c->odom.v_cm_s;
    e->pos_valida     = c->odom.valida;
    e->pos_id         = c->odom.id;

    if (e->modo == MODO_LUZ) {
        const luz_info_t *i = modo_luz_info(&c->luz);
        e->luz_fase              = modo_luz_nombre_fase(i->fase);
        e->luz_motivo            = modo_luz_nombre_motivo(i->motivo);
        e->luz_tramos            = i->tramos;
        e->luz_lux_ref           = i->lux_ref;
        e->luz_rumbo_objetivo    = odometria_rumbo_rel(&c->odom, i->rumbo_objetivo);
        e->luz_aviso_intercambio = i->aviso_intercambio;
    } else {
        e->luz_fase   = NULL;
        e->luz_motivo = NULL;
    }
}


// Procesamiento de comandos

static void procesar(control_t *c, const comando_t *cmd, int64_t ahora_us)
{
    switch (cmd->tipo) {

    case CMD_MOVER:
        if (!c->e.habilitado) {
            /* Desde la web llega cada 100 ms: solo se avisa al cambiar */
            if (cmd->origen == ORIGEN_CONSOLA) {
                ESP_LOGW(TAG, "en paro: presione 'r' para reanudar");
            }
            break;
        }
        if (c->e.modo != MODO_MANUAL) {
            if (cmd->origen == ORIGEN_CONSOLA) {
                ESP_LOGW(TAG, "en modo luz: presione 'x' o 'm' para volver a manual");
            }
            break;
        }
        if (c->e.imu_calibrando && cmd->arg.mov != MOV_NINGUNO) {
            /* Moverla ahora arruinaría la calibración */
            if (cmd->origen == ORIGEN_CONSOLA) {
                ESP_LOGW(TAG, "calibrando el giroscopio: espere a que termine");
            }
            break;
        }
        if (cmd->arg.mov == MOV_NINGUNO) {
            detener_suave(c);
            break;
        }
        c->ultimo_mov_us = ahora_us;
        if (cmd->arg.mov != c->e.movimiento || cmd->origen != c->e.origen_movimiento) {
            c->e.movimiento        = cmd->arg.mov;
            c->e.origen_movimiento = cmd->origen;
            aplicar_movimiento(c);
            ESP_LOGI(TAG, "%s (%.0f %%, %s)", nombre_mov(c->e.movimiento),
                     c->e.velocidad_base, nombre_origen(cmd->origen));
        }
        break;

    case CMD_ALTO:
        if (c->e.modo != MODO_MANUAL) {
            c->e.modo = MODO_MANUAL;
            ESP_LOGI(TAG, "modo luz cancelado (%s): modo manual", nombre_origen(cmd->origen));
        }
        if (c->e.movimiento != MOV_NINGUNO) {
            ESP_LOGI(TAG, "alto (%s)", nombre_origen(cmd->origen));
        }
        detener_suave(c);
        break;

    case CMD_PARO:
        motores_paro();
        c->e.movimiento = MOV_NINGUNO;
        c->e.modo       = MODO_MANUAL;    /* tras un paro nunca se vuelve solo al modo luz */
        ESP_LOGW(TAG, "PARO (%s)", nombre_origen(cmd->origen));
        break;

    case CMD_REANUDAR:
        if (!motores_habilitados()) {
            c->e.movimiento = MOV_NINGUNO;
            motores_habilitar(true);
            ESP_LOGI(TAG, "puentes habilitados (%s)", nombre_origen(cmd->origen));
        }
        break;

    case CMD_VELOCIDAD:
    case CMD_VELOCIDAD_FINA: {
        const float paso = (cmd->tipo == CMD_VELOCIDAD) ? PASO_VELOCIDAD : PASO_VELOCIDAD_FINO;
        float v = c->e.velocidad_base + cmd->arg.pasos * paso;
        if (v < 0.0f)       v = 0.0f;
        if (v > c->e.limite) v = c->e.limite;
        c->e.velocidad_base = v;
        if (c->e.modo == MODO_MANUAL) {     /* en modo luz la velocidad la fija modo_luz.c */
            aplicar_movimiento(c);
        }
        ESP_LOGI(TAG, "velocidad base %.0f %% (límite %.0f %%)", v, c->e.limite);
        break;
    }

    case CMD_MODO:
        if (cmd->arg.modo == MODO_MANUAL) {
            c->e.modo = MODO_MANUAL;
            detener_suave(c);
            ESP_LOGI(TAG, "modo manual");
        } else {
            iniciar_modo_luz(c, ahora_us);  /* si ya estaba en modo luz, reinicia la búsqueda */
        }
        break;

    case CMD_CLIENTE_PERDIDO:
        /* Manual: si la web estaba moviendo la plataforma, se detiene ya.
         * Luz: se ignora, la búsqueda continúa. */
        if (c->e.modo == MODO_MANUAL &&
            c->e.movimiento != MOV_NINGUNO &&
            c->e.origen_movimiento == ORIGEN_WEB) {
            ESP_LOGW(TAG, "se cerró una conexión web: alto");
            detener_suave(c);
        }
        break;

    case CMD_INFO:
        imprimir_estado(c);
        break;

    case CMD_POS_CERO: {
        sensores_datos_t s;
        sensores_obtener(&s);
        odometria_reiniciar(&c->odom, s.rumbo);
#ifdef JUNIOR_SIN_GIRO
        ESP_LOGI(TAG, "distancia en 0 (%s)", nombre_origen(cmd->origen));
#else
        ESP_LOGI(TAG, "posición en (0, 0) y rumbo en 0° (%s)", nombre_origen(cmd->origen));
#endif
        break;
    }

    case CMD_CALIBRAR:
        pedir_calibracion(c, cmd->origen, ahora_us);
        break;

    default:
        break;
    }
}

/*
 * Timeout de la web. Solo aplica a movimientos pedidos desde la web: la
 * aplicación repite el comando cada 100 ms mientras el botón está
 * presionado. Los de la consola no vencen (pruebas de banco de la fase 1).
 */
static void revisar_timeout(control_t *c, int64_t ahora_us)
{
    if (c->e.modo != MODO_MANUAL ||
        c->e.movimiento == MOV_NINGUNO ||
        c->e.origen_movimiento != ORIGEN_WEB) {
        return;
    }
    if (ahora_us - c->ultimo_mov_us > (int64_t)TIMEOUT_WEB_MS * 1000) {
        c->e.timeouts++;
        ESP_LOGW(TAG, "%d ms sin comandos de la web: alto", TIMEOUT_WEB_MS);
        detener_suave(c);
    }
}

// Tarea

static void tarea_control(void *arg)
{
    control_t c = {
        .e = {
            .modo              = MODO_MANUAL,
            .habilitado        = false,
            .movimiento        = MOV_NINGUNO,
            .origen_movimiento = ORIGEN_CONSOLA,
            .limite            = MOTOR_LIMITE_PORCENTAJE,
            .velocidad_base    = (VELOCIDAD_INICIAL < MOTOR_LIMITE_PORCENTAJE)
                                 ? VELOCIDAD_INICIAL : MOTOR_LIMITE_PORCENTAJE,
        },
        .ultimo_mov_us = 0,
    };
    luz_param_defecto(&c.luz_param);
#ifdef JUNIOR_SIN_GIRO
    c.luz_param.media_vuelta_ms = CONFIG_JUNIOR_LUZ_SG_MEDIA_VUELTA_MS;
    c.luz_param.balance_der     = CONFIG_JUNIOR_LUZ_SG_BALANCE_DER / 100.0f;
    ESP_LOGI(TAG, "versión sin giroscopio: modo luz por diferencia "
                  "(media vuelta %lu ms, balance derecho %.2f)",
             (unsigned long)c.luz_param.media_vuelta_ms, c.luz_param.balance_der);
#endif

    odometria_param_defecto(&c.odom_param);
    c.odom_param.v30_cm_s    = CONFIG_JUNIOR_ODOM_V30_MM_S / 10.0f;
    c.odom_param.zona_muerta = (float)CONFIG_JUNIOR_ODOM_ZONA_MUERTA;
    odometria_iniciar(&c.odom, 0.0f);          /* el rumbo vale 0 al arrancar */
    ESP_LOGI(TAG, "odometría: v30 %.1f cm/s, zona muerta %.0f %%",
             c.odom_param.v30_cm_s, c.odom_param.zona_muerta);

    /* El giroscopio se calibra al arrancar: se avisa hasta que esté listo */
#ifdef JUNIOR_SIN_GIRO
    c.e.imu_calibrando = false;
#else
    c.e.imu_calibrando = true;
#endif
    c.calib_vio_no_ok  = true;
    c.calib_inicio_us  = esp_timer_get_time();

    const float dt_s = CONTROL_PERIODO_MS / 1000.0f;
    TickType_t ultimo = xTaskGetTickCount();
    comando_t cmd;

    while (1) {
        const int64_t ahora_us = esp_timer_get_time();

        /* 1. Comandos pendientes */
        while (estado_recibir_comando(&cmd)) {
            procesar(&c, &cmd, ahora_us);
        }

        /* 2. Timeout de la web */
        revisar_timeout(&c, ahora_us);

        /* 3. Modo luz (solo si está activo) */
        ejecutar_modo_luz(&c, ahora_us);

        /* 4. Rampa y PWM */
        motores_actualizar(dt_s);

        /* 5. Posición estimada y telemetría de los sensores */
        sensores_datos_t s;
        sensores_obtener(&s);
        revisar_calibracion(&c, &s, ahora_us);
#ifdef JUNIOR_SIN_GIRO
        odometria_paso_sin_rumbo(&c.odom, &c.odom_param,
                                 motores_obtener_salida(MOTOR_IZQ),
                                 motores_obtener_salida(MOTOR_DER), dt_s);
#else
        odometria_paso(&c.odom, &c.odom_param,
                       motores_obtener_salida(MOTOR_IZQ), motores_obtener_salida(MOTOR_DER),
                       s.rumbo, s.imu_ok, dt_s);
#endif
        copiar_telemetria(&c, &s);

        /* 6. Publicar el estado */
        c.e.habilitado = motores_habilitados();
        c.e.salida_izq = motores_obtener_salida(MOTOR_IZQ);
        c.e.salida_der = motores_obtener_salida(MOTOR_DER);
        c.e.ciclo++;
        estado_publicar(&c.e);

        /* 7. Esperar el siguiente periodo */
        xTaskDelayUntil(&ultimo, pdMS_TO_TICKS(CONTROL_PERIODO_MS));
    }
}

esp_err_t control_iniciar(void)
{
    BaseType_t ok = xTaskCreatePinnedToCore(tarea_control, "control",
                                            CONTROL_PILA_BYTES, NULL,
                                            CONTROL_PRIORIDAD, NULL,
                                            CONTROL_NUCLEO);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG,
                        "no se pudo crear la tarea de control");
    return ESP_OK;
}

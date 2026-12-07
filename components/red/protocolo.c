/*
 * protocolo.c
 *
 * No usa ESP-IDF: se puede compilar y probar en la computadora
 * (ver test/test_protocolo.c).
 */

#include "protocolo.h"

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char     *texto;
    comando_tipo_t  tipo;
    int             arg;
} entrada_t;

static const entrada_t TABLA[] = {
    { "MOV ADE",     CMD_MOVER,     MOV_ADELANTE  },
    { "MOV ATR",     CMD_MOVER,     MOV_ATRAS     },
    { "MOV IZQ",     CMD_MOVER,     MOV_IZQUIERDA },
    { "MOV DER",     CMD_MOVER,     MOV_DERECHA   },
    { "ALTO",        CMD_ALTO,      0             },
    { "PARO",        CMD_PARO,      0             },
    { "REANUDAR",    CMD_REANUDAR,  0             },
    { "VEL +",       CMD_VELOCIDAD, +1            },
    { "VEL -",       CMD_VELOCIDAD, -1            },
    { "MODO MANUAL", CMD_MODO,      MODO_MANUAL   },
    { "MODO LUZ",    CMD_MODO,      MODO_LUZ      },
    { "INFO",        CMD_INFO,      0             },
    { "POS CERO",    CMD_POS_CERO,  0             },
    { "CALIBRAR",    CMD_CALIBRAR,  0             },
};

#define LARGO_MAX_MENSAJE  32

bool protocolo_interpretar(const char *texto, comando_t *cmd)
{
    if (texto == NULL || cmd == NULL) {
        return false;
    }

    /* Copia sin espacios ni saltos de línea al final */
    char limpio[LARGO_MAX_MENSAJE];
    size_t n = strnlen(texto, sizeof(limpio));
    if (n >= sizeof(limpio)) {
        return false;
    }
    memcpy(limpio, texto, n);
    while (n > 0 && (limpio[n - 1] == ' ' || limpio[n - 1] == '\r' ||
                     limpio[n - 1] == '\n' || limpio[n - 1] == '\t')) {
        n--;
    }
    limpio[n] = '\0';

    for (size_t i = 0; i < sizeof(TABLA) / sizeof(TABLA[0]); i++) {
        if (strcmp(limpio, TABLA[i].texto) != 0) {
            continue;
        }
        memset(cmd, 0, sizeof(*cmd));
        cmd->tipo   = TABLA[i].tipo;
        cmd->origen = ORIGEN_WEB;
        switch (cmd->tipo) {
        case CMD_MOVER:     cmd->arg.mov   = (movimiento_t)TABLA[i].arg; break;
        case CMD_VELOCIDAD: cmd->arg.pasos = (int8_t)TABLA[i].arg;       break;
        case CMD_MODO:      cmd->arg.modo  = (modo_t)TABLA[i].arg;       break;
        default: break;
        }
        return true;
    }
    return false;
}

static const char *codigo_mov(movimiento_t m)
{
    switch (m) {
    case MOV_ADELANTE:  return "ADE";
    case MOV_ATRAS:     return "ATR";
    case MOV_IZQUIERDA: return "IZQ";
    case MOV_DERECHA:   return "DER";
    default:            return "NIN";
    }
}

/* ------------------------------------------------------------------------ */
/* JSON                                                                      */
/* ------------------------------------------------------------------------ */

typedef struct {
    char   *buf;
    size_t  largo;
    size_t  n;
    bool    ok;
} escritor_t;

static void ap(escritor_t *w, const char *fmt, ...)
{
    if (!w->ok) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    int k = vsnprintf(w->buf + w->n, w->largo - w->n, fmt, args);
    va_end(args);
    if (k < 0 || (size_t)k >= w->largo - w->n) {
        w->ok = false;
        return;
    }
    w->n += (size_t)k;
}

/* printf escribe "nan" o "inf", que no es JSON válido: JSON.parse fallaría
 * y la aplicación dejaría de actualizarse sin ningún aviso. */
static double num(float v)
{
    return isfinite(v) ? (double)v : 0.0;
}

static const char *bool_json(bool b)
{
    return b ? "true" : "false";
}

/* Cadena entre comillas, con " \ y caracteres de control escapados */
static void ap_texto(escritor_t *w, const char *t)
{
    if (t == NULL) {
        ap(w, "null");
        return;
    }
    ap(w, "\"");
    for (const char *c = t; *c != '\0' && w->ok; c++) {
        const unsigned char u = (unsigned char)*c;
        if (u == '"' || u == '\\') {
            ap(w, "\\%c", u);
        } else if (u < 0x20) {
            ap(w, "\\u%04x", u);
        } else {
            ap(w, "%c", u);
        }
    }
    ap(w, "\"");
}

/*
 * Campos:
 *   modo      "manual" | "luz"
 *   hab       true si los puentes están habilitados (false = en paro)
 *   mov       "ADE" | "ATR" | "IZQ" | "DER" | "NIN"
 *   origen    "web" | "consola"
 *   vb, lim   velocidad base y límite, en %
 *   izq, der  salida de cada motor después de la rampa, en % con signo
 *   timeouts  altos por falta de comandos de la web
 *   perdidos  comandos descartados por cola llena
 *   clientes  WebSockets conectados
 *   ciclo     contador del lazo de control (si no avanza, el lazo se detuvo)
 *   giro      true en la versión con giroscopio; false en la de make fm-sin-giro
 *
 *   luz       {ok:[izq,der], lux:[izq,der], sat:[izq,der], g:[izq,der], d}
 *             g: ganancia 0 (1x) .. 3 (9876x); d = (izq - der) / (izq + der)
 *   imu       {ok, cal, rumbo, giro}; null sin giroscopio
 *             cal: calibrando; rumbo en grados desde "POS CERO" (+ = derecha);
 *             giro en grados/s
 *   pos       {x, y, dist, v, ok, id}
 *             cm desde el origen (+x derecha, +y adelante); v en cm/s;
 *             ok = false si se movió sin IMU; id cambia en cada "POS CERO".
 *             Sin giroscopio: {dist, v, id} (no hay x, y)
 *   ml        null fuera del modo luz; si no:
 *             {fase, motivo, tramos, ref, obj, aviso}
 *             ref: luz de referencia (lux); obj: rumbo objetivo (grados, como rumbo;
 *             no está sin giroscopio)
 *   fin       null si el modo luz nunca terminó; si no:
 *             {tipo: "estacionado" | "error", motivo, id}
 */
int protocolo_estado_json(const estado_sistema_t *e, int clientes,
                          char *buf, size_t largo)
{
    if (e == NULL || buf == NULL || largo == 0) {
        return -1;
    }
    escritor_t w = { .buf = buf, .largo = largo, .n = 0, .ok = true };
    buf[0] = '\0';

    ap(&w, "{\"modo\":\"%s\",\"hab\":%s,\"mov\":\"%s\",\"origen\":\"%s\","
           "\"vb\":%.0f,\"lim\":%.0f,\"izq\":%.1f,\"der\":%.1f,"
           "\"timeouts\":%lu,\"perdidos\":%lu,\"clientes\":%d,\"ciclo\":%lu",
       e->modo == MODO_LUZ ? "luz" : "manual",
       bool_json(e->habilitado),
       codigo_mov(e->movimiento),
       e->origen_movimiento == ORIGEN_WEB ? "web" : "consola",
       num(e->velocidad_base), num(e->limite),
       num(e->salida_izq), num(e->salida_der),
       (unsigned long)e->timeouts, (unsigned long)e->comandos_perdidos,
       clientes, (unsigned long)e->ciclo);

#ifdef JUNIOR_SIN_GIRO
    ap(&w, ",\"giro\":false");
#else
    ap(&w, ",\"giro\":true");
#endif

    ap(&w, ",\"luz\":{\"ok\":[%s,%s],\"lux\":[%.1f,%.1f],\"sat\":[%s,%s],"
           "\"g\":[%u,%u],\"d\":%.3f}",
       bool_json(e->luz_ok[0]), bool_json(e->luz_ok[1]),
       num(e->lux[0]), num(e->lux[1]),
       bool_json(e->luz_saturada[0]), bool_json(e->luz_saturada[1]),
       (unsigned)e->luz_ganancia[0], (unsigned)e->luz_ganancia[1],
       num(e->luz_diferencia));

#ifdef JUNIOR_SIN_GIRO
    ap(&w, ",\"imu\":null");
    ap(&w, ",\"pos\":{\"dist\":%.1f,\"v\":%.1f,\"id\":%lu}",
       num(e->distancia_cm), num(e->velocidad_cm_s), (unsigned long)e->pos_id);
#else
    ap(&w, ",\"imu\":{\"ok\":%s,\"cal\":%s,\"rumbo\":%.1f,\"giro\":%.1f}",
       bool_json(e->imu_ok), bool_json(e->imu_calibrando),
       num(e->rumbo), num(e->giro_dps));

    ap(&w, ",\"pos\":{\"x\":%.1f,\"y\":%.1f,\"dist\":%.1f,\"v\":%.1f,\"ok\":%s,\"id\":%lu}",
       num(e->pos_x_cm), num(e->pos_y_cm), num(e->distancia_cm),
       num(e->velocidad_cm_s), bool_json(e->pos_valida), (unsigned long)e->pos_id);
#endif

    if (e->modo == MODO_LUZ && e->luz_fase != NULL) {
        ap(&w, ",\"ml\":{\"fase\":");
        ap_texto(&w, e->luz_fase);
        ap(&w, ",\"motivo\":");
        ap_texto(&w, e->luz_motivo);
#ifdef JUNIOR_SIN_GIRO
        ap(&w, ",\"tramos\":%u,\"ref\":%.1f,\"aviso\":%s}",
           (unsigned)e->luz_tramos, num(e->luz_lux_ref), bool_json(e->luz_aviso_intercambio));
#else
        ap(&w, ",\"tramos\":%u,\"ref\":%.1f,\"obj\":%.0f,\"aviso\":%s}",
           (unsigned)e->luz_tramos, num(e->luz_lux_ref),
           num(e->luz_rumbo_objetivo), bool_json(e->luz_aviso_intercambio));
#endif
    } else {
        ap(&w, ",\"ml\":null");
    }

    if (e->luz_ultimo_fin != NULL) {
        ap(&w, ",\"fin\":{\"tipo\":");
        ap_texto(&w, e->luz_ultimo_fin);
        ap(&w, ",\"motivo\":");
        ap_texto(&w, e->luz_ultimo_motivo);
        ap(&w, ",\"id\":%lu}", (unsigned long)e->luz_fin_id);
    } else {
        ap(&w, ",\"fin\":null");
    }

    ap(&w, "}");

    if (!w.ok) {
        return -1;
    }
    return (int)w.n;
}

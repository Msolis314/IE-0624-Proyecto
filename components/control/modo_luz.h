#ifndef MODO_LUZ_H
#define MODO_LUZ_H

/*
 * Modo luz: buscar la zona más iluminada y estacionarse (privado de control).
 *
 * Usa dos sensores de luz, izquierdo y derecho:
 *   - luz total: el promedio de los dos; decide hacia dónde y cuándo parar;
 *   - diferencia: d = (izq - der) / (izq + der), entre -1 y 1; si d > 0 hay
 *     más luz a la izquierda. Corrige la orientación y el rumbo al avanzar.
 *
 *   INICIO -> BARRIDO 360  -> ORIENTAR -> MEDIR_REF --+-> AVANZAR -> MEDIR_NUEVO
 *                                ^                     |                |
 *                                +-- |d| grande: ------+                |
 *                                    corregir orientación               |
 *         +---- mejoró: siguiente tramo (corrigiendo con d) <-----------+
 *         v                                                             |
 *     AVANZAR      ESTACIONADO <-- no cambió en 2 tramos seguidos <-----+
 *                       ^                                               |
 *                       +---- RETROCEDER <-- empeoró <------------------+
 *
 * Además se estaciona si la luz no tiene una dirección dominante, si un
 * sensor satura (pleno sol) o al llegar al límite de tramos o de 60 s.
 *
 * Si la diferencia se comporta como si los sensores estuvieran intercambiados
 * (corregir hacia el lado con más luz no la reduce), deja de usarla, sigue
 * solo con el barrido y el giroscopio, y lo avisa en info.aviso_intercambio.
 *
 * Hay dos implementaciones de esta interfaz, y se compila una sola:
 *   - modo_luz.c (make fm): la descrita arriba, con el giroscopio;
 *   - modo_luz_sin_giro.c (make fm-sin-giro): sin rumbo. Compara la luz al
 *     frente y atrás (media vuelta por tiempo), se orienta con pulsos de
 *     giro según d y corrige con d al avanzar. Ver ese archivo.
 * modo_luz_comun.c tiene lo que comparten (diferencia y nombres).
 *
 * Es lógica pura: recibe la luz y el rumbo, y devuelve los objetivos de los
 * motores. No llama a motores ni a sensores; eso lo hace control.c. Por eso
 * se puede probar en la computadora (test/test_modo_luz.c).
 *
 * Convención del rumbo: grados, continuo, positivo al girar a la derecha.
 */

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    LUZ_INICIO = 0,      /* espera a que la plataforma esté quieta */
    LUZ_BARRIDO,         /* gira 360 grados y registra la luz total contra el rumbo */
    LUZ_ORIENTAR,        /* gira hacia el rumbo objetivo */
    LUZ_MEDIR_REF,       /* quieta: mide luz total y diferencia antes del tramo */
    LUZ_AVANZAR,         /* avanza un tramo; la diferencia corrige el rumbo */
    LUZ_MEDIR_NUEVO,     /* quieta: mide después del tramo */
    LUZ_RETROCEDER,      /* empeoró: deshace el último tramo */
    LUZ_MEDIA_VUELTA,    /* sin giroscopio: gira media vuelta por tiempo */
    LUZ_ESTACIONADO,     /* terminó; ver el motivo */
    LUZ_ERROR,           /* falla; control vuelve a manual */
} luz_fase_t;

typedef enum {
    LUZ_MOTIVO_NINGUNO = 0,
    LUZ_MOTIVO_SIN_MEJORA,        /* el último tramo no cambió la luz */
    LUZ_MOTIVO_VOLVIO_AL_MEJOR,   /* empeoró y retrocedió al punto anterior */
    LUZ_MOTIVO_SIN_CONTRASTE,     /* luz uniforme: no hay hacia dónde ir */
    LUZ_MOTIVO_SATURADO,          /* un sensor satura: ya está a pleno sol */
    LUZ_MOTIVO_LIMITE_TRAMOS,
    LUZ_MOTIVO_LIMITE_TIEMPO,     /* 60 s */
    LUZ_MOTIVO_SIN_GIRO,          /* no completó el giro: duty de giro muy bajo o atascada */
    LUZ_MOTIVO_POCAS_MUESTRAS,    /* giró demasiado rápido para los sensores */
    LUZ_MOTIVO_RUMBO_INVERTIDO,   /* el rumbo baja al girar a la derecha */
    LUZ_MOTIVO_SENSOR,            /* sensor no disponible o sin lecturas nuevas */
} luz_motivo_t;

typedef struct {
    float    duty_giro;            /* % para girar en el sitio */
    float    duty_avance;          /* % para avanzar o retroceder (velocidad reducida) */
    uint32_t tramo_ms;             /* duración de cada tramo */
    float    tolerancia_grados;    /* error de orientación aceptado */
    float    umbral_mejora;        /* fracción: 0.05 = 5 % más luz para seguir */
    float    mejora_min_lux;       /* mejora mínima absoluta (útil con poca luz) */
    float    contraste_min;        /* (máx - mín) / máx mínimo del barrido */
    float    banda_diferencia;     /* |d| menor que esto se considera equilibrado */
    float    grados_por_diferencia;/* corrección de la orientación quieta: grados por unidad de d */
    uint8_t  max_correcciones;     /* correcciones de orientación por parada */
    float    k_diferencia_dps;     /* al avanzar: grados/s de corrección por unidad de d */
    float    correccion_tramo_max; /* al avanzar: grados máximos de corrección por tramo */
    uint32_t asentamiento_ms;      /* espera tras detenerse antes de medir */
    uint8_t  muestras_medicion;    /* lecturas promediadas al medir quieta */
    uint8_t  muestras_min_barrido; /* lecturas mínimas en 360 grados */
    float    kp_rumbo;             /* % de corrección por grado de error al avanzar */
    float    correccion_max;       /* % máximo de corrección */
    uint8_t  tramos_sin_mejora;    /* tramos seguidos sin cambio antes de estacionarse */
    uint8_t  max_tramos;
    uint32_t tiempo_max_ms;        /* duración máxima de la búsqueda (60 s) */
    uint32_t timeout_barrido_ms;   /* para completar los 360 grados */
    uint32_t timeout_orientar_ms;
    uint32_t timeout_muestra_ms;   /* sin lecturas nuevas de luz por este tiempo: error */

    /* Solo sin giroscopio (modo_luz_sin_giro.c) */
    uint32_t media_vuelta_ms;      /* tiempo para girar 180 grados a duty_giro (calibrar) */
    uint32_t pulso_min_ms;         /* pulso de giro más corto */
    uint32_t pulso_max_ms;         /* pulso de giro más largo */
    uint8_t  max_pulsos;           /* pulsos de orientación por parada */
    float    k_diferencia_pct;     /* al avanzar: % de diferencia entre ruedas por unidad de d */
    float    balance_der;          /* multiplica la rueda derecha al avanzar (1 = igual) */
} luz_param_t;

/* Lo que el modo luz necesita de los sensores */
typedef struct {
    bool     valido;        /* los dos sensores de luz y la IMU disponibles */
    float    lux_izq;
    float    lux_der;
    bool     saturado;      /* alguno de los dos */
    uint32_t muestras;      /* contador de pares nuevos de lecturas */
    float    rumbo_lux;     /* rumbo de ese par */
    float    rumbo;         /* rumbo actual */
} luz_entrada_t;

/* Datos para el log y la telemetría */
typedef struct {
    luz_fase_t   fase;
    luz_motivo_t motivo;
    float        rumbo_objetivo;
    float        contraste;
    float        lux_max_barrido;
    float        lux_ref;
    float        lux_nuevo;
    float        diferencia;       /* última d medida con la plataforma quieta */
    float        correccion_grados;/* última corrección de orientación por d */
    uint8_t      tramos;
    bool         aviso_intercambio;/* la diferencia se dejó de usar: revisar los sensores */
} luz_info_t;

/* Estado interno: se declara aquí para poder reservarlo sin memoria dinámica.
 * Sus campos solo los usa modo_luz.c. */
typedef struct {
    luz_param_t  p;
    luz_info_t   info;
    int64_t      t_inicio_us;
    int64_t      t_fase_us;
    int64_t      t_ultima_muestra_us;
    uint32_t     ultima_muestra;
    /* barrido */
    float        rumbo_inicio;
    float        lux_min;
    uint16_t     n_barrido;
    bool         signo_ok;
    /* orientar */
    bool         girando;
    int64_t      t_parada_us;
    uint8_t      intentos;
    /* correcciones con la diferencia */
    uint8_t      correcciones;
    float        d_anterior;
    float        d_ultima_parada;      /* para detectar sensores intercambiados */
    uint8_t      persistencia;         /* paradas seguidas con d del mismo lado sin bajar */
    bool         sin_diferencia;       /* se dejó de usar d (posible intercambio) */
    uint8_t      sin_mejora;           /* tramos seguidos sin cambio */
    float        objetivo_inicio_tramo;
    /* medir */
    float        suma_total;
    float        suma_d;
    uint8_t      n_medidas;
    /* solo sin giroscopio */
    uint8_t      etapa;                /* comparar frente / atrás / regresar / buscar */
    int8_t       sentido;              /* del pulso o media vuelta: +1 derecha */
    uint32_t     pulso_ms;
    float        escala_pulso;         /* baja a la mitad si un pulso se pasa de largo */
    uint8_t      pulsos;
    float        lux_frente;
    float        d_frente;
} modo_luz_t;

void luz_param_defecto(luz_param_t *p);

void modo_luz_iniciar(modo_luz_t *m, const luz_param_t *p, int64_t ahora_us);

/* Un paso del lazo de control (cada 20 ms). Escribe los objetivos de los
 * motores en *izq y *der (en %, -100..100). */
void modo_luz_paso(modo_luz_t *m, const luz_entrada_t *e, int64_t ahora_us,
                   float *izq, float *der);

const luz_info_t *modo_luz_info(const modo_luz_t *m);
bool modo_luz_terminado(const modo_luz_t *m);   /* ESTACIONADO o ERROR */

/* Diferencia normalizada entre los dos sensores, -1..1 (+ = más luz a la izquierda) */
float modo_luz_diferencia(float lux_izq, float lux_der);

const char *modo_luz_nombre_fase(luz_fase_t f);
const char *modo_luz_nombre_motivo(luz_motivo_t m);

#endif /* MODO_LUZ_H */

/*
 * sensores.c
 *
 * Tarea de 10 ms:
 *   - cada ciclo: giroscopio Z, integración del rumbo;
 *   - cada 12 ciclos (120 ms): los dos TSL2591;
 *   - publica una copia de los datos protegida con un mutex.
 *
 * En la versión sin giroscopio (JUNIOR_SIN_GIRO) no se inicia ni se lee
 * el MPU-6050: imu_ok queda en false y el rumbo en 0.
 *
 * Si un sensor deja de responder se marca como no disponible y se vuelve
 * a iniciar cada segundo (prueba I11), sin detener a los demás.
 */

#include "sensores.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "bus_i2c.h"
#include "bus_sw.h"
#include "mpu6050.h"
#include "tsl2591.h"

static const char *TAG = "sensores";

#define PERIODO_MS            10
#define LUZ_CADA_CICLOS       12      /* 120 ms: la integración dura 100 ms */
#define REINTENTO_MS          1000
#define FALLAS_PARA_PERDER    5       /* lecturas fallidas seguidas */

#define CALIB_MUESTRAS        200     /* 2 s */
#define CALIB_INTENTOS        5
#define CALIB_DESVIACION_MAX  0.8f    /* grados/s: más que esto es que se está moviendo */
#define BANDA_MUERTA_DPS      0.2f    /* evita que el rumbo derive con la plataforma quieta */

#define PILA_BYTES            4096
#define PRIORIDAD             8       /* menor que control (10) */
#define NUCLEO                1

#if CONFIG_JUNIOR_IMU_RUMBO_INVERTIDO
#define SIGNO_RUMBO           (+1.0f)
#else
/* Con el chip hacia arriba, girar a la derecha da un giro Z negativo */
#define SIGNO_RUMBO           (-1.0f)
#endif

/* Corrige la sensibilidad del giroscopio (+/-3 % según la hoja de datos):
 * se mide girando la plataforma 360 grados exactos (calibración C5) */
#define ESCALA_GIRO           (CONFIG_JUNIOR_IMU_ESCALA_PPM / 1000000.0f)

/* En qué bus está cada lado */
#if CONFIG_JUNIOR_LUZ_INTERCAMBIAR
static const bus_i2c_t BUS_DE_LADO[LUZ_LADOS] = { BUS_I2C_1, BUS_I2C_0 };
#else
static const bus_i2c_t BUS_DE_LADO[LUZ_LADOS] = { BUS_I2C_0, BUS_I2C_1 };
#endif
static const float FACTOR_DE_LADO[LUZ_LADOS] = { 1.0f, CONFIG_JUNIOR_LUZ_CORRECCION_DER / 100.0f };
static const char *NOMBRE_LADO[LUZ_LADOS] = { "izquierdo", "derecho" };

static SemaphoreHandle_t s_mutex = NULL;
static sensores_datos_t  s_publicado;
static atomic_bool       s_pedir_calibracion = false;

/* ------------------------------------------------------------------------ */
/* Calibración del giroscopio                                                */
/* ------------------------------------------------------------------------ */

#ifndef JUNIOR_SIN_GIRO
static bool calibrar_giroscopio(float *sesgo)
{
    for (int intento = 1; intento <= CALIB_INTENTOS; intento++) {
        double suma = 0.0, suma2 = 0.0;
        int n = 0;

        for (int i = 0; i < CALIB_MUESTRAS; i++) {
            float dps;
            if (mpu6050_leer_giro_z(&dps) == ESP_OK) {
                suma  += dps;
                suma2 += (double)dps * dps;
                n++;
            }
            vTaskDelay(pdMS_TO_TICKS(PERIODO_MS));
        }
        if (n < CALIB_MUESTRAS / 2) {
            ESP_LOGW(TAG, "calibración: solo %d lecturas válidas", n);
            return false;
        }

        const double media = suma / n;
        const double desviacion = sqrt(fmax(0.0, suma2 / n - media * media));
        if (desviacion <= CALIB_DESVIACION_MAX) {
            *sesgo = (float)media;
            ESP_LOGI(TAG, "giroscopio calibrado: sesgo %+.3f °/s, ruido %.3f °/s",
                     media, desviacion);
            return true;
        }
        ESP_LOGW(TAG, "calibración %d/%d: la plataforma se está moviendo (ruido %.2f °/s); "
                      "déjela quieta", intento, CALIB_INTENTOS, desviacion);
    }
    return false;
}
#endif /* !JUNIOR_SIN_GIRO */

/* ------------------------------------------------------------------------ */
/* Tarea                                                                     */
/* ------------------------------------------------------------------------ */

typedef struct {
    sensores_datos_t d;
    tsl2591_t luz[LUZ_LADOS];
    int     fallas_luz[LUZ_LADOS];
    int64_t reintento_luz_us[LUZ_LADOS];
    int     fallas_imu;
    int64_t reintento_imu_us;
    int64_t ultimo_giro_us;
    float   rumbo_lectura_luz_anterior;
} sensores_t;

static void publicar(const sensores_datos_t *d)
{
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    s_publicado = *d;
    xSemaphoreGive(s_mutex);
}

static void intentar_iniciar_luz(sensores_t *s, lado_luz_t lado, int64_t ahora)
{
    if (ahora < s->reintento_luz_us[lado]) {
        return;
    }
    s->reintento_luz_us[lado] = ahora + (int64_t)REINTENTO_MS * 1000;
    if (tsl2591_iniciar(&s->luz[lado], BUS_DE_LADO[lado]) == ESP_OK) {
        s->d.luz_ok[lado] = true;
        s->fallas_luz[lado] = 0;
        ESP_LOGI(TAG, "sensor de luz %s listo (bus %d)", NOMBRE_LADO[lado], BUS_DE_LADO[lado]);
    }
}

#ifndef JUNIOR_SIN_GIRO
static void intentar_iniciar_imu(sensores_t *s, int64_t ahora)
{
    if (ahora < s->reintento_imu_us) {
        return;
    }
    s->reintento_imu_us = ahora + (int64_t)REINTENTO_MS * 1000;

    uint8_t id;
    if (mpu6050_iniciar(&id) != ESP_OK) {
        return;
    }
    /* Mientras calibra, la IMU no está disponible */
    s->d.imu_ok = false;
    publicar(&s->d);

    float sesgo;
    if (calibrar_giroscopio(&sesgo)) {
        s->d.sesgo_dps    = sesgo;
        s->d.imu_ok       = true;
        s->fallas_imu     = 0;
        s->ultimo_giro_us = esp_timer_get_time();
    }
}

static void leer_giro(sensores_t *s, int64_t ahora)
{
    float dps;
    if (mpu6050_leer_giro_z(&dps) != ESP_OK) {
        if (++s->fallas_imu == 1) {
            bus_sw_reiniciar();
        }
        if (s->fallas_imu >= FALLAS_PARA_PERDER) {
            ESP_LOGE(TAG, "el MPU-6050 dejó de responder");
            s->d.imu_ok = false;
            s->d.giro_dps = 0.0f;
        }
        return;
    }
    s->fallas_imu = 0;

    float giro = dps - s->d.sesgo_dps;
    if (fabsf(giro) < BANDA_MUERTA_DPS) {
        giro = 0.0f;
    }
    giro *= SIGNO_RUMBO * ESCALA_GIRO;

    const float dt = (float)(ahora - s->ultimo_giro_us) * 1e-6f;
    s->ultimo_giro_us = ahora;
    if (dt > 0.0f && dt < 0.1f) {             /* descarta saltos tras una pausa */
        s->d.rumbo += giro * dt;
    }
    s->d.giro_dps = giro;
}
#endif /* !JUNIOR_SIN_GIRO */

/* Devuelve true si el sensor dio una lectura nueva */
static bool leer_lado(sensores_t *s, lado_luz_t lado)
{
    tsl2591_lectura_t l;
    if (tsl2591_leer(&s->luz[lado], &l) != ESP_OK) {
        if (++s->fallas_luz[lado] == 1) {
            bus_reiniciar(BUS_DE_LADO[lado]);
        }
        if (s->fallas_luz[lado] >= FALLAS_PARA_PERDER) {
            ESP_LOGE(TAG, "el sensor de luz %s dejó de responder", NOMBRE_LADO[lado]);
            s->d.luz_ok[lado] = false;
        }
        return false;
    }
    s->fallas_luz[lado] = 0;
    if (!l.nueva) {
        return false;
    }
    s->d.lux[lado]          = l.lux * FACTOR_DE_LADO[lado];
    s->d.luz_saturada[lado] = l.saturado;
    s->d.luz_ganancia[lado] = l.ganancia;
    return true;
}

static void leer_luz(sensores_t *s)
{
    bool nuevas = true;
    for (int lado = 0; lado < LUZ_LADOS; lado++) {
        if (!s->d.luz_ok[lado]) {
            nuevas = false;
            continue;
        }
        if (!leer_lado(s, (lado_luz_t)lado)) {
            nuevas = false;
        }
    }

    /* La muestra cuenta cuando los dos lados dieron una lectura nueva en el
     * mismo ciclo: así la diferencia compara lecturas de la misma integración */
    const float rumbo_ahora = s->d.rumbo;
    if (nuevas) {
        s->d.rumbo_luz = 0.5f * (s->rumbo_lectura_luz_anterior + rumbo_ahora);
        s->d.luz_muestras++;
    }
    s->rumbo_lectura_luz_anterior = rumbo_ahora;
}

static void tarea_sensores(void *arg)
{
    sensores_t s;
    memset(&s, 0, sizeof(s));
    s.ultimo_giro_us = esp_timer_get_time();

    TickType_t ultimo = xTaskGetTickCount();
    uint32_t ciclo = 0;

    while (1) {
        const int64_t ahora = esp_timer_get_time();

#ifndef JUNIOR_SIN_GIRO
        if (atomic_exchange(&s_pedir_calibracion, false) && s.d.imu_ok) {
            s.d.imu_ok = false;
            s.reintento_imu_us = 0;
            ESP_LOGI(TAG, "recalibrando el giroscopio: no mueva la plataforma");
        }

        if (!s.d.imu_ok) {
            intentar_iniciar_imu(&s, ahora);
        } else {
            leer_giro(&s, ahora);
        }
#endif

        if (ciclo % LUZ_CADA_CICLOS == 0) {
            for (int lado = 0; lado < LUZ_LADOS; lado++) {
                if (!s.d.luz_ok[lado]) {
                    intentar_iniciar_luz(&s, (lado_luz_t)lado, ahora);
                }
            }
            leer_luz(&s);
        }

        publicar(&s.d);
        ciclo++;

        /* Una calibración puede tardar varios segundos: no recuperar ciclos perdidos */
        if (xTaskDelayUntil(&ultimo, pdMS_TO_TICKS(PERIODO_MS)) == pdFALSE) {
            ultimo = xTaskGetTickCount();
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Interfaz                                                                  */
/* ------------------------------------------------------------------------ */

esp_err_t sensores_iniciar(void)
{
    ESP_RETURN_ON_FALSE(s_mutex == NULL, ESP_ERR_INVALID_STATE, TAG, "ya estaba iniciado");

    s_mutex = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_mutex != NULL, ESP_ERR_NO_MEM, TAG, "sin memoria para el mutex");
    memset(&s_publicado, 0, sizeof(s_publicado));

    ESP_RETURN_ON_ERROR(bus_iniciar(BUS_I2C_0), TAG, "bus I2C 0");
    ESP_RETURN_ON_ERROR(bus_iniciar(BUS_I2C_1), TAG, "bus I2C 1");
#ifndef JUNIOR_SIN_GIRO
    ESP_RETURN_ON_ERROR(bus_sw_iniciar(), TAG, "bus por software");
#endif

    /* Escaneo informativo (prueba I1) */
    for (int lado = 0; lado < LUZ_LADOS; lado++) {
        ESP_LOGI(TAG, "TSL2591 %s (bus %d, 0x%02X): %s", NOMBRE_LADO[lado], BUS_DE_LADO[lado],
                 TSL2591_DIRECCION,
                 bus_responde(BUS_DE_LADO[lado], TSL2591_DIRECCION) ? "responde" : "NO responde");
    }
#ifdef JUNIOR_SIN_GIRO
    ESP_LOGI(TAG, "versión sin giroscopio: el MPU-6050 no se usa");
#else
    ESP_LOGI(TAG, "MPU-6050 (por software, 0x%02X): %s", CONFIG_JUNIOR_MPU6050_DIRECCION,
             bus_sw_responde(CONFIG_JUNIOR_MPU6050_DIRECCION) ? "responde" : "NO responde");
#endif

    BaseType_t ok = xTaskCreatePinnedToCore(tarea_sensores, "sensores", PILA_BYTES, NULL,
                                            PRIORIDAD, NULL, NUCLEO);
    ESP_RETURN_ON_FALSE(ok == pdPASS, ESP_ERR_NO_MEM, TAG, "no se pudo crear la tarea");
    return ESP_OK;
}

void sensores_obtener(sensores_datos_t *datos)
{
    if (datos == NULL) {
        return;
    }
    if (s_mutex == NULL) {
        memset(datos, 0, sizeof(*datos));
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *datos = s_publicado;
    xSemaphoreGive(s_mutex);
}

void sensores_recalibrar_imu(void)
{
    atomic_store(&s_pedir_calibracion, true);
}

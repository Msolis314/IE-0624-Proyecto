/*
 * prueba_giro.c - Prueba del giroscopio MPU-6050, sin los sensores de luz
 *
 * Se compila EN LUGAR de main.c con:   make prueba-giro
 * (usa la carpeta build_giro/). Usa solo el bus por software (bus_sw.c,
 * GPIO 12 y 13) y el driver mpu6050.c: no inicia los buses de los TSL2591.
 *
 * Al arrancar ejecuta una autoprueba y muestra PASA/FALLA en cada punto:
 *   0. cableado sin el protocolo: pull-up del módulo, pines que bajan y
 *      suben, corto entre SDA y SCL, y escaneo con SDA y SCL cruzados
 *   1. líneas SDA y SCL en reposo (en alto)
 *   2. escaneo del bus: el MPU-6050 en 0x68 (o 0x69)
 *   3. WHO_AM_I (0x68 en el original; 0x70, 0x72 o 0x98 en clones/MPU-6500)
 *   4. configuración: los registros quedan con lo que escribe mpu6050.c
 *   5. 200 lecturas con la plataforma QUIETA: sin errores, ejes que cambian
 *      (no trabados), ruido y sesgo de cada eje
 *
 * Después queda integrando el rumbo cada 10 ms, igual que sensores.c
 * (sesgo, banda muerta, signo y escala de "Junior: sensores"). Teclas:
 *   c  mostrar rumbo y giro cada 0.5 s (on/off)
 *   z  rumbo a 0                          k  recalibrar el sesgo (quieto)
 *   g  prueba guiada: gire 90 grados a la derecha y presione una tecla
 *   v  calibración de escala: dos vueltas (720 grados) a la derecha y una tecla
 *   r  leer registros                      e  escanear el bus
 *   t  repetir la autoprueba               ?  ayuda
 *
 * No necesita los 12 V. Los motores quedan deshabilitados.
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"

#include "bus_sw.h"
#include "config_pines.h"
#include "consola.h"
#include "motores.h"
#include "mpu6050.h"

static const char *TAG = "prueba_giro";

#define PERIODO_MS          10
#define PERIODO_REPORTE_MS  500
#define MUESTRAS_QUIETO     200      /* 2 s */
#define PILA_BYTES          6144
#define PRIORIDAD           5

#define DIR                 CONFIG_JUNIOR_MPU6050_DIRECCION
#define REG_SMPLRT_DIV      0x19
#define REG_CONFIG          0x1A
#define REG_GYRO_CONFIG     0x1B
#define REG_GYRO_XOUT_H     0x43
#define REG_PWR_MGMT_1      0x6B
#define REG_WHO_AM_I        0x75
#define LSB_POR_DPS         65.5f    /* +/-500 grados/s */

/* Mismos criterios que sensores.c */
#define RUIDO_MAX_DPS       0.8f
#define BANDA_MUERTA_DPS    0.2f
#define SESGO_TIPICO_DPS    10.0f    /* más que esto es raro, pero no impide usarlo */
#if CONFIG_JUNIOR_IMU_RUMBO_INVERTIDO
#define SIGNO_RUMBO         (+1.0f)
#else
#define SIGNO_RUMBO         (-1.0f)
#endif
#define ESCALA_GIRO         (CONFIG_JUNIOR_IMU_ESCALA_PPM / 1000000.0f)

static const char EJE[3] = { 'X', 'Y', 'Z' };

typedef enum { GUIA_NINGUNA, GUIA_90, GUIA_720 } guia_t;

static QueueHandle_t s_teclas;
static bool  s_listo = false;      /* pasó la configuración (paso 4) */
static float s_sesgo_z = 0.0f;
static bool  s_calibrado = false;

/* ------------------------------------------------------------------------ */
/* Auxiliares                                                                */
/* ------------------------------------------------------------------------ */

static void al_recibir_tecla(char tecla)
{
    xQueueSend(s_teclas, &tecla, 0);
}

static void mostrar_ayuda(void)
{
    ESP_LOGI(TAG, "c mostrar cada 0.5 s, z rumbo a 0, k recalibrar, g giro de 90°, "
                  "v calibración de escala (720°), r registros, e escanear, t autoprueba, ? ayuda");
}

static const char *pasa(bool ok)
{
    return ok ? "PASA" : "FALLA";
}

/* Los tres ejes en grados/s, sin corregir; dt_us = duración de la lectura */
static esp_err_t leer_ejes(float dps[3], int64_t *dt_us)
{
    uint8_t b[6];
    const int64_t t0 = esp_timer_get_time();
    const esp_err_t err = bus_sw_leer(DIR, REG_GYRO_XOUT_H, b, sizeof(b));
    if (dt_us != NULL) {
        *dt_us = esp_timer_get_time() - t0;
    }
    if (err != ESP_OK) {
        return err;
    }
    for (int i = 0; i < 3; i++) {
        dps[i] = (float)(int16_t)((b[2 * i] << 8) | b[2 * i + 1]) / LSB_POR_DPS;
    }
    return ESP_OK;
}

static void escanear(void)
{
    char lista[96] = "";
    int n = 0;
    for (uint8_t dir = 0x08; dir <= 0x77; dir++) {
        if (bus_sw_responde(dir)) {
            char t[8];
            snprintf(t, sizeof(t), " 0x%02X", dir);
            strlcat(lista, t, sizeof(lista));
            n++;
        }
    }
    ESP_LOGI(TAG, "    bus por software (SDA %d, SCL %d): %d dispositivo(s):%s", PIN_MPU_SDA,
             PIN_MPU_SCL, n, n ? lista : " ninguno");
}

static void mostrar_registros(void)
{
    static const struct { uint8_t reg; const char *nombre; } R[] = {
        { REG_WHO_AM_I, "WHO_AM_I" }, { REG_PWR_MGMT_1, "PWR_MGMT_1" },
        { REG_CONFIG, "CONFIG" }, { REG_SMPLRT_DIV, "SMPLRT_DIV" },
        { REG_GYRO_CONFIG, "GYRO_CONFIG" },
    };
    char t[160] = "";
    for (size_t i = 0; i < sizeof(R) / sizeof(R[0]); i++) {
        uint8_t v = 0;
        char p[32];
        const esp_err_t err = bus_sw_leer(DIR, R[i].reg, &v, 1);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "no se pudo leer %s: %s", R[i].nombre, esp_err_to_name(err));
            return;
        }
        snprintf(p, sizeof(p), "%s 0x%02X  ", R[i].nombre, v);
        strlcat(t, p, sizeof(t));
    }
    ESP_LOGI(TAG, "%s", t);
}

/* ------------------------------------------------------------------------ */
/* Lecturas con la plataforma quieta (paso 5 y tecla k)                      */
/* ------------------------------------------------------------------------ */

typedef struct {
    int     ok, errores;
    float   media[3], ruido[3];
    bool    cambia[3];
    int64_t t_medio_us, t_max_us;
} quieto_t;

static void medir_quieto(quieto_t *q)
{
    memset(q, 0, sizeof(*q));
    double suma[3] = { 0 }, suma2[3] = { 0 };
    float primero[3] = { 0 };
    int64_t t_total = 0;
    TickType_t ultimo = xTaskGetTickCount();
    for (int i = 0; i < MUESTRAS_QUIETO; i++) {
        float d[3];
        int64_t dt;
        if (leer_ejes(d, &dt) == ESP_OK) {
            for (int e = 0; e < 3; e++) {
                if (q->ok == 0) {
                    primero[e] = d[e];
                } else if (d[e] != primero[e]) {
                    q->cambia[e] = true;
                }
                suma[e] += d[e];
                suma2[e] += (double)d[e] * d[e];
            }
            q->ok++;
            t_total += dt;
            q->t_max_us = dt > q->t_max_us ? dt : q->t_max_us;
        } else {
            if (q->errores++ == 0) {
                bus_sw_reiniciar();
            }
        }
        vTaskDelayUntil(&ultimo, pdMS_TO_TICKS(PERIODO_MS));
    }
    if (q->ok == 0) {
        return;
    }
    q->t_medio_us = t_total / q->ok;
    for (int e = 0; e < 3; e++) {
        const double m = suma[e] / q->ok;
        q->media[e] = (float)m;
        q->ruido[e] = (float)sqrt(fmax(0.0, suma2[e] / q->ok - m * m));
    }
}

/* Devuelve true si el sesgo de Z quedó calibrado */
static bool calibrar(bool detallado)
{
    ESP_LOGI(TAG, "    midiendo %d lecturas (%d s): NO mueva la plataforma",
             MUESTRAS_QUIETO, MUESTRAS_QUIETO * PERIODO_MS / 1000);
    quieto_t q;
    medir_quieto(&q);

    const bool sin_errores = q.errores == 0 && q.ok == MUESTRAS_QUIETO;
    ESP_LOGI(TAG, "[5] %d lecturas, %d errores; tiempo de lectura medio %lld µs, máximo %lld µs: %s",
             q.ok, q.errores, (long long)q.t_medio_us, (long long)q.t_max_us, pasa(sin_errores));
    if (q.ok < MUESTRAS_QUIETO / 2) {
        ESP_LOGE(TAG, "    demasiados errores: revise los cables de GPIO %d y %d y la "
                      "alimentación del módulo", PIN_MPU_SDA, PIN_MPU_SCL);
        return false;
    }

    bool ok = sin_errores;
    for (int e = 0; e < 3; e++) {
        const bool vivo  = q.cambia[e];
        const bool quieto = q.ruido[e] <= RUIDO_MAX_DPS;
        const bool sesgo_normal = fabsf(q.media[e]) <= SESGO_TIPICO_DPS;
        if (detallado || e == 2) {
            ESP_LOGI(TAG, "    eje %c: sesgo %+7.3f °/s, ruido %.3f °/s%s%s%s", EJE[e], q.media[e],
                     q.ruido[e], vivo ? "" : "  <- NO CAMBIA (eje trabado o lectura fija)",
                     quieto ? "" : "  <- mucho ruido: ¿se movió?",
                     sesgo_normal ? "" : "  <- sesgo alto (se puede usar, pero es raro)");
        }
        /* Z es el que se usa; X e Y solo informan */
        if (e == 2) {
            ok &= vivo && quieto;
        }
    }
    if (!q.cambia[0] && !q.cambia[1] && !q.cambia[2]) {
        ESP_LOGE(TAG, "    ningún eje cambia: el chip devuelve siempre lo mismo (¿dormido? vea "
                      "PWR_MGMT_1 con la tecla r; debe ser 0x01)");
    }
    if (q.ruido[2] > RUIDO_MAX_DPS) {
        ESP_LOGW(TAG, "    el eje Z tiene ruido %.2f °/s (máximo %.1f): deje la plataforma "
                      "quieta y presione k", q.ruido[2], RUIDO_MAX_DPS);
    }
    ESP_LOGI(TAG, "    eje Z listo para el rumbo: %s", pasa(ok));
    if (ok) {
        s_sesgo_z = q.media[2];
        s_calibrado = true;
    }
    return ok;
}

/* ------------------------------------------------------------------------ */
/* Diagnóstico del cableado (paso 0)                                         */
/* ------------------------------------------------------------------------ */

/* I2C muy lento (unos 10 kHz) con los pines que se le pasen, para probar
 * SDA y SCL cruzados. Solo direcciones: START + dirección + STOP. */
#define LENTO_US 50

static bool lento_scl_alto(int scl)
{
    gpio_set_level(scl, 1);
    for (int t = 0; t < 1000; t += 10) {
        if (gpio_get_level(scl)) {
            esp_rom_delay_us(LENTO_US);
            return true;
        }
        esp_rom_delay_us(10);
    }
    return false;
}

static bool lento_responde(int sda, int scl, uint8_t dir)
{
    bool ack = false;
    gpio_set_level(sda, 1);
    esp_rom_delay_us(LENTO_US);
    if (lento_scl_alto(scl) && gpio_get_level(sda)) {
        gpio_set_level(sda, 0);                       /* START */
        esp_rom_delay_us(LENTO_US);
        gpio_set_level(scl, 0);
        const uint8_t b = (uint8_t)(dir << 1);
        bool ok = true;
        for (int i = 7; i >= 0 && ok; i--) {
            gpio_set_level(sda, (b >> i) & 1);
            esp_rom_delay_us(LENTO_US);
            ok = lento_scl_alto(scl);
            gpio_set_level(scl, 0);
        }
        gpio_set_level(sda, 1);                       /* bit de ACK */
        esp_rom_delay_us(LENTO_US);
        if (ok && lento_scl_alto(scl)) {
            ack = gpio_get_level(sda) == 0;
        }
        gpio_set_level(scl, 0);
    }
    gpio_set_level(sda, 0);                           /* STOP */
    esp_rom_delay_us(LENTO_US);
    lento_scl_alto(scl);
    gpio_set_level(sda, 1);
    esp_rom_delay_us(LENTO_US);
    return ack;
}

static void diagnosticar_cableado(void)
{
    const int pin[2] = { PIN_MPU_SDA, PIN_MPU_SCL };
    static const char *NOMBRE[2] = { "SDA", "SCL" };

    ESP_LOGI(TAG, "[0] cableado (sin el protocolo I2C):");
    gpio_set_level(pin[0], 1);
    gpio_set_level(pin[1], 1);

    /* Sin la pull-up interna: solo la del módulo puede subir la línea */
    gpio_set_pull_mode(pin[0], GPIO_FLOATING);
    gpio_set_pull_mode(pin[1], GPIO_FLOATING);
    esp_rom_delay_us(2000);
    int externa[2];
    for (int i = 0; i < 2; i++) {
        externa[i] = gpio_get_level(pin[i]);
        ESP_LOGI(TAG, "    %s (GPIO %d) sin pull-up interna: %d -> %s", NOMBRE[i], pin[i],
                 externa[i], externa[i] ? "hay pull-up externa: el cable llega a un módulo "
                                          "alimentado"
                                        : "SIN pull-up externa: el cable no llega al módulo, "
                                          "el módulo no está alimentado o no trae pull-up");
    }
    if (CONFIG_JUNIOR_I2C_PULLUP_INTERNO) {
        gpio_set_pull_mode(pin[0], GPIO_PULLUP_ONLY);
        gpio_set_pull_mode(pin[1], GPIO_PULLUP_ONLY);
        esp_rom_delay_us(2000);
    }

    /* Cada pin baja y vuelve a subir; el otro no debe seguirlo */
    for (int i = 0; i < 2; i++) {
        gpio_set_level(pin[i], 0);
        esp_rom_delay_us(100);
        const int bajo = gpio_get_level(pin[i]), otro = gpio_get_level(pin[1 - i]);
        gpio_set_level(pin[i], 1);
        esp_rom_delay_us(1000);
        const int sube = gpio_get_level(pin[i]);
        ESP_LOGI(TAG, "    %s baja %s, sube %s%s", NOMBRE[i], bajo == 0 ? "PASA" : "FALLA",
                 sube == 1 ? "PASA" : "FALLA",
                 otro == 0 ? "  <- el otro pin también bajó: CORTO entre SDA y SCL" : "");
    }

    /* Escaneo lento, normal y con los pines cruzados */
    for (int cruzado = 0; cruzado < 2; cruzado++) {
        const int sda = pin[cruzado], scl = pin[1 - cruzado];
        char lista[96] = "";
        int n = 0;
        for (uint8_t dir = 0x08; dir <= 0x77; dir++) {
            if (lento_responde(sda, scl, dir)) {
                char t[8];
                snprintf(t, sizeof(t), " 0x%02X", dir);
                strlcat(lista, t, sizeof(lista));
                n++;
            }
        }
        ESP_LOGI(TAG, "    escaneo lento %s (SDA %d, SCL %d): %d dispositivo(s):%s",
                 cruzado ? "CRUZADO" : "normal ", sda, scl, n, n ? lista : " ninguno");
        if (cruzado && n > 0) {
            ESP_LOGE(TAG, "    -> responde con los pines cruzados: intercambie los cables de "
                          "GPIO %d y GPIO %d", pin[0], pin[1]);
        }
    }
    bus_sw_reiniciar();
}

/* ------------------------------------------------------------------------ */
/* Autoprueba                                                                */
/* ------------------------------------------------------------------------ */

static bool autoprueba(void)
{
    int fallas = 0;
    s_listo = false;
    s_calibrado = false;
    ESP_LOGI(TAG, "======== autoprueba del MPU-6050 (SDA %d, SCL %d, dirección 0x%02X) ========",
             PIN_MPU_SDA, PIN_MPU_SCL, DIR);

    if (bus_sw_iniciar() != ESP_OK) {
        ESP_LOGE(TAG, "no se pudo configurar GPIO %d y %d", PIN_MPU_SDA, PIN_MPU_SCL);
        return false;
    }
    diagnosticar_cableado();

    /* 1. Líneas en reposo */
    bus_sw_reiniciar();
    const int sda = gpio_get_level(PIN_MPU_SDA), scl = gpio_get_level(PIN_MPU_SCL);
    const bool lineas_ok = sda == 1 && scl == 1;
    ESP_LOGI(TAG, "[1] líneas en reposo: SDA %d, SCL %d (se espera 1 1): %s", sda, scl,
             pasa(lineas_ok));
    if (!lineas_ok) {
        ESP_LOGE(TAG, "    una línea en 0: corto a GND, módulo sin alimentación que la carga, "
                      "o SDA/SCL conectados a otro pin");
        fallas++;
    }

    /* 2. Escaneo */
    escanear();
    const bool responde = bus_sw_responde(DIR);
    ESP_LOGI(TAG, "[2] responde en 0x%02X: %s", DIR, pasa(responde));
    if (!responde) {
        const uint8_t otra = DIR == 0x68 ? 0x69 : 0x68;
        if (bus_sw_responde(otra)) {
            ESP_LOGE(TAG, "    responde en 0x%02X: AD0 está %s. Conecte AD0 a %s o cambie la "
                          "dirección en make menuconfig -> Junior: sensores", otra,
                     otra == 0x69 ? "en alto" : "en bajo", otra == 0x69 ? "GND" : "3.3 V");
        } else {
            ESP_LOGE(TAG, "    revise: pines del módulo soldados, SDA en GPIO %d y SCL en GPIO %d "
                          "(no XDA/XCL), VCC a 3.3 V y GND", PIN_MPU_SDA, PIN_MPU_SCL);
        }
        ESP_LOGI(TAG, "======== resultado: EL MPU-6050 NO RESPONDE ========");
        return false;
    }

    /* 3. WHO_AM_I */
    uint8_t quien = 0;
    const esp_err_t err_id = bus_sw_leer(DIR, REG_WHO_AM_I, &quien, 1);
    const bool original = err_id == ESP_OK && quien == 0x68;
    const bool compatible = err_id == ESP_OK &&
                            (quien == 0x70 || quien == 0x72 || quien == 0x98 || quien == 0x69);
    ESP_LOGI(TAG, "[3] WHO_AM_I 0x%02X (%s): %s", quien, esp_err_to_name(err_id),
             original ? "PASA (MPU-6050)" : compatible ? "PASA (clon o MPU-6500, compatible)"
                                                       : "REVISAR");
    if (err_id != ESP_OK) {
        fallas++;
    } else if (!original && !compatible) {
        ESP_LOGW(TAG, "    ID desconocido: se continúa, pero el chip podría no ser compatible");
    }

    /* 4. Configuración con el driver del firmware */
    uint8_t id;
    const esp_err_t err = mpu6050_iniciar(&id);
    uint8_t pwr = 0, cfg = 0, div = 0, gyro = 0;
    bool regs_ok = err == ESP_OK &&
                   bus_sw_leer(DIR, REG_PWR_MGMT_1, &pwr, 1) == ESP_OK &&
                   bus_sw_leer(DIR, REG_CONFIG, &cfg, 1) == ESP_OK &&
                   bus_sw_leer(DIR, REG_SMPLRT_DIV, &div, 1) == ESP_OK &&
                   bus_sw_leer(DIR, REG_GYRO_CONFIG, &gyro, 1) == ESP_OK;
    regs_ok = regs_ok && pwr == 0x01 && (cfg & 0x07) == 0x03 && div == 9 && (gyro & 0x18) == 0x08;
    ESP_LOGI(TAG, "[4] configuración (PWR_MGMT_1 0x01, CONFIG 0x03, SMPLRT_DIV 9, GYRO_CONFIG "
                  "0x08): PWR 0x%02X CONFIG 0x%02X DIV %u GYRO 0x%02X: %s",
             pwr, cfg, div, gyro, pasa(regs_ok));
    if (!regs_ok) {
        ESP_LOGE(TAG, "    %s", err != ESP_OK ? esp_err_to_name(err)
                                             : "los registros no quedaron como se escribieron");
        fallas++;
        ESP_LOGI(TAG, "======== resultado: HAY FALLAS (ver arriba) ========");
        return false;
    }
    s_listo = true;

    /* 5. Quieto */
    if (!calibrar(true)) {
        fallas++;
    }

    ESP_LOGI(TAG, "======== resultado: %s ========",
             fallas == 0 ? "GIROSCOPIO CORRECTO" : "HAY FALLAS (ver arriba)");
    if (fallas == 0) {
        ESP_LOGI(TAG, "siguiente paso: tecla g (giro de 90° a la derecha) para revisar el signo");
    }
    return fallas == 0;
}

/* ------------------------------------------------------------------------ */
/* Resultado de las pruebas guiadas                                          */
/* ------------------------------------------------------------------------ */

static void terminar_guia(guia_t guia, float rumbo)
{
    if (guia == GUIA_90) {
        ESP_LOGI(TAG, "======== giro de 90° a la derecha: rumbo %+.1f° ========", rumbo);
        if (fabsf(rumbo) < 20.0f) {
            ESP_LOGW(TAG, "    casi no cambió: ¿giró la plataforma? Si giró, el MPU-6050 no está "
                          "plano (el eje Z debe apuntar hacia arriba)");
        } else if (rumbo < 0.0f) {
            ESP_LOGE(TAG, "    SIGNO INVERTIDO: active \"Invertir el signo del rumbo\" en make "
                          "menuconfig -> Junior: sensores");
        } else if (rumbo < 60.0f || rumbo > 120.0f) {
            ESP_LOGW(TAG, "    signo correcto, pero lejos de 90°: repita con más cuidado; si "
                          "sigue, calibre la escala (tecla v)");
        } else {
            ESP_LOGI(TAG, "    signo correcto: PASA (para la escala exacta use la tecla v)");
        }
        return;
    }
    ESP_LOGI(TAG, "======== dos vueltas a la derecha: G = %+.1f° (se esperaba +720°) ========",
             rumbo);
    if (rumbo < 0.0f) {
        ESP_LOGE(TAG, "    el rumbo bajó: primero corrija el signo (tecla g)");
        return;
    }
    if (rumbo < 360.0f || rumbo > 1080.0f) {
        ESP_LOGW(TAG, "    demasiado lejos de 720°: ¿fueron dos vueltas completas? Repita");
        return;
    }
    const long sugerida = lroundf(CONFIG_JUNIOR_IMU_ESCALA_PPM * 720.0f / rumbo);
    ESP_LOGI(TAG, "    error %+.2f %%. Escala sugerida: JUNIOR_IMU_ESCALA_PPM = %ld (actual %d)",
             (rumbo / 720.0f - 1.0f) * 100.0f, sugerida, CONFIG_JUNIOR_IMU_ESCALA_PPM);
    ESP_LOGI(TAG, "    repita 2 o 3 veces y use el promedio; si el error es menor que 1 %%, "
                  "puede dejar el valor actual");
}

/* ------------------------------------------------------------------------ */
/* Tarea                                                                     */
/* ------------------------------------------------------------------------ */

static void tarea_prueba(void *arg)
{
    autoprueba();
    mostrar_ayuda();

    bool continuo = true;
    guia_t guia = GUIA_NINGUNA;
    float rumbo = 0.0f, giro = 0.0f, ejes[3] = { 0 };
    uint32_t lecturas = 0, errores = 0, seguidos = 0;
    int64_t ultimo_us = esp_timer_get_time(), ultimo_reporte = 0;
    TickType_t ultimo = xTaskGetTickCount();

    while (1) {
        char tecla;
        while (xQueueReceive(s_teclas, &tecla, 0) == pdTRUE) {
            if (guia != GUIA_NINGUNA) {
                terminar_guia(guia, rumbo);   /* cualquier tecla termina la guía */
                guia = GUIA_NINGUNA;
                continue;
            }
            switch (tecla) {
            case 'c': continuo = !continuo;
                      ESP_LOGI(TAG, "mostrar cada 0.5 s: %s", continuo ? "sí" : "no"); break;
            case 'z': rumbo = 0.0f; ESP_LOGI(TAG, "rumbo a 0"); break;
            case 'k': if (s_listo) { calibrar(false); rumbo = 0.0f; } break;
            case 'g': case 'v':
                if (!s_calibrado) {
                    ESP_LOGE(TAG, "primero el giroscopio debe pasar la autoprueba (t o k)");
                    break;
                }
                guia = tecla == 'g' ? GUIA_90 : GUIA_720;
                rumbo = 0.0f;
                ESP_LOGW(TAG, ">>> rumbo a 0. Gire la plataforma %s A LA DERECHA (horario visto "
                              "desde arriba), despacio y sin levantarla; luego presione cualquier "
                              "tecla", guia == GUIA_90 ? "90°" : "DOS VUELTAS (720°)");
                break;
            case 'r': mostrar_registros(); break;
            case 'e': escanear(); break;
            case 't': autoprueba(); rumbo = 0.0f; errores = lecturas = 0; break;
            case '?': mostrar_ayuda(); break;
            default: break;
            }
            ultimo = xTaskGetTickCount();
            ultimo_us = esp_timer_get_time();
        }

        if (s_calibrado) {
            const int64_t ahora = esp_timer_get_time();
            if (leer_ejes(ejes, NULL) == ESP_OK) {
                lecturas++;
                seguidos = 0;
                float g = ejes[2] - s_sesgo_z;
                if (fabsf(g) < BANDA_MUERTA_DPS) {
                    g = 0.0f;
                }
                giro = g * SIGNO_RUMBO * ESCALA_GIRO;
                const float dt = (float)(ahora - ultimo_us) * 1e-6f;
                if (dt > 0.0f && dt < 0.1f) {
                    rumbo += giro * dt;
                }
            } else {
                errores++;
                if (seguidos++ == 0) {
                    ESP_LOGE(TAG, "error de lectura (%lu en total)", (unsigned long)errores);
                    bus_sw_reiniciar();
                }
                if (seguidos == 100) {
                    ESP_LOGE(TAG, "1 s sin lecturas: el MPU-6050 dejó de responder. Revise los "
                                  "cables y presione t");
                    s_calibrado = false;
                }
            }
            ultimo_us = ahora;

            if ((continuo || guia != GUIA_NINGUNA) &&
                ahora - ultimo_reporte >= PERIODO_REPORTE_MS * 1000LL) {
                ultimo_reporte = ahora;
                ESP_LOGI(TAG, "rumbo %+8.1f° | giro %+7.2f °/s | crudo X %+7.2f Y %+7.2f Z %+7.2f "
                              "| lecturas %lu, errores %lu%s", rumbo, giro, ejes[0], ejes[1],
                         ejes[2], (unsigned long)lecturas, (unsigned long)errores,
                         guia != GUIA_NINGUNA ? " | (presione una tecla al terminar)" : "");
            }
        }

        if (xTaskDelayUntil(&ultimo, pdMS_TO_TICKS(PERIODO_MS)) == pdFALSE) {
            ultimo = xTaskGetTickCount();
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Prueba del giroscopio MPU-6050: SDA %d, SCL %d, dirección 0x%02X, rumbo %s, "
                  "escala %d ppm", PIN_MPU_SDA, PIN_MPU_SCL, DIR,
             SIGNO_RUMBO > 0 ? "invertido" : "normal", CONFIG_JUNIOR_IMU_ESCALA_PPM);

    /* Motores deshabilitados durante toda la prueba */
    ESP_ERROR_CHECK(motores_init());

    s_teclas = xQueueCreate(16, sizeof(char));
    if (s_teclas == NULL) {
        ESP_LOGE(TAG, "no se pudo crear la cola de teclas");
        return;
    }
    ESP_ERROR_CHECK(consola_iniciar(al_recibir_tecla));
    xTaskCreate(tarea_prueba, "prueba_giro", PILA_BYTES, NULL, PRIORIDAD, NULL);
}

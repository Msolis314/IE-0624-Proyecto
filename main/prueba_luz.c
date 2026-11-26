/*
 * prueba_luz.c - Prueba de comunicación y captura de los dos sensores TSL2591
 *
 * Se compila EN LUGAR de main.c con:   make prueba-luz
 * (usa la carpeta build_luz/). Prueba los drivers directamente, sin la
 * tarea de sensores ni el modo luz, para aislar la comunicación I2C.
 *
 *   Sensor izquierdo: bus I2C 0 (GPIO 8 y 9)
 *   Sensor derecho:   bus I2C 1 (GPIO 10 y 11)
 *   (al revés si JUNIOR_LUZ_INTERCAMBIAR está activo)
 *
 * Al arrancar ejecuta una autoprueba y muestra PASA/FALLA en cada punto:
 *   0. líneas SDA/SCL e I2C por software, sin el driver   (solo al arrancar)
 *   1. buses I2C y escaneo de direcciones                (prueba I1)
 *   2. cada TSL2591 responde en 0x29 con ID 0x50          (prueba I2)
 *   3. los registros quedan con la configuración escrita
 *   4. captura de 20 pares de lecturas: sin errores, datos coherentes
 *   5. respuesta a la ganancia: los canales escalan con el factor esperado
 *   6. con la misma luz, los dos sensores leen parecido (y la corrección sugerida)
 *
 * Después queda leyendo cada 120 ms. Teclas:
 *   c  mostrar lecturas cada 0.5 s (on/off)    f  mostrar cada lectura (on/off)
 *   a  ganancia automática                     0..3  ganancia fija
 *   l  prueba guiada de lados (tapar cada sensor)
 *   r  leer registros                          e  escanear los buses
 *   t  repetir la autoprueba                   s  reiniciar estadísticas
 *   i  prueba de ATIME (docs/prueba_atime_tsl2591.md, ~1 min)
 *   w  vigilar el ACK de los dos sensores cada 50 ms (cualquier tecla termina)
 *   p  pausar/reanudar las lecturas (se pausan solas tras 10 ciclos con error)
 *   ?  ayuda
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

#include "bus_i2c.h"
#include "bus_sw.h"
#include "config_pines.h"
#include "consola.h"
#include "motores.h"
#include "tsl2591.h"

static const char *TAG = "prueba_luz";

#define PERIODO_LECTURA_MS   120
#define PERIODO_REPORTE_MS   500
#define LECTURAS_CAPTURA     20
#define CICLOS_ERROR_PAUSA   10
#define PILA_BYTES           8192
#define PRIORIDAD            5

enum { IZQ = 0, DER, LADOS };

#if CONFIG_JUNIOR_LUZ_INTERCAMBIAR
static const bus_i2c_t BUS_DE_LADO[LADOS] = { BUS_I2C_1, BUS_I2C_0 };
#else
static const bus_i2c_t BUS_DE_LADO[LADOS] = { BUS_I2C_0, BUS_I2C_1 };
#endif
static const char *NOMBRE_LADO[LADOS]  = { "izquierdo", "derecho" };
static const char *CORTO_LADO[LADOS]   = { "izq", "der" };
static const float CORRECCION_DER      = CONFIG_JUNIOR_LUZ_CORRECCION_DER / 100.0f;

static const char *NOMBRE_GANANCIA[] = { "baja 1x", "media 25x", "alta 428x", "máx 9876x" };
static const float FACTOR_GANANCIA[] = { 1.0f, 25.0f, 428.0f, 9876.0f };

static QueueHandle_t s_teclas;
static tsl2591_t     s_luz[LADOS];
static bool          s_listo[LADOS];

typedef struct {
    uint32_t ok, errores, nuevas, incoherentes;
    int64_t  t_total_us, t_max_us;
    int64_t  t_inicio_us;
} estadisticas_t;

typedef struct {
    tsl2591_lectura_t l[LADOS];
    bool              nueva[LADOS];
} par_t;

/* ------------------------------------------------------------------------ */
/* Auxiliares                                                                */
/* ------------------------------------------------------------------------ */

static void al_recibir_tecla(char tecla)
{
    xQueueSend(s_teclas, &tecla, 0);
}

static void mostrar_ayuda(void)
{
    ESP_LOGI(TAG, "c lecturas cada 0.5 s, f cada lectura, a ganancia automática, "
                  "0..3 ganancia fija, l prueba de lados, r registros, e escanear, "
                  "t autoprueba, s reiniciar estadísticas, i prueba de ATIME, w vigilar ACK, p pausar/reanudar lecturas, ? ayuda");
}

static const char *pasa(bool ok)
{
    return ok ? "PASA" : "FALLA";
}

static void reiniciar(estadisticas_t *e)
{
    memset(e, 0, sizeof(*e));
    e->t_inicio_us = esp_timer_get_time();
}

static float diferencia(float izq, float der)
{
    const float suma = izq + der;
    return (suma > 0.01f) ? (izq - der) / suma : 0.0f;
}

/* Una lectura de un lado, con medición del tiempo y control de coherencia */
static esp_err_t leer_lado(int lado, tsl2591_lectura_t *l, estadisticas_t *e)
{
    const int64_t t0 = esp_timer_get_time();
    esp_err_t err = tsl2591_leer(&s_luz[lado], l);
    const int64_t dt = esp_timer_get_time() - t0;

    if (err != ESP_OK) {
        const bool primero = e[lado].errores++ == 0;
        if (primero) {
            ESP_LOGE(TAG, "%s: primer error de lectura: %s", NOMBRE_LADO[lado],
                     esp_err_to_name(err));
        }
        /* Igual que sensores.c: reiniciar el bus libera a un sensor trabado */
        bus_reiniciar(BUS_DE_LADO[lado]);
        if (primero) {
            /* ENABLE en 0x00 indica que el sensor se reinició (alimentación) */
            tsl2591_registros_t r;
            if (tsl2591_leer_registros(&s_luz[lado], &r) == ESP_OK) {
                ESP_LOGW(TAG, "    tras el error: ENABLE 0x%02X CONFIG 0x%02X ID 0x%02X STATUS 0x%02X%s",
                         r.enable, r.config, r.id, r.status,
                         (r.enable & 0x03) != 0x03 ? "  <- el sensor se reinició" : "");
            }
        }
        return err;
    }
    e[lado].ok++;
    e[lado].t_total_us += dt;
    if (dt > e[lado].t_max_us) {
        e[lado].t_max_us = dt;
    }
    if (l->nueva) {
        e[lado].nuevas++;
        if (l->ch1 > l->ch0) {        /* el infrarrojo nunca supera al total */
            e[lado].incoherentes++;
        }
    }
    return ESP_OK;
}

/* Lee los dos lados listos. Devuelve true si los dos dieron lectura nueva. */
static bool leer_par(par_t *p, estadisticas_t *e)
{
    bool ambos = true;
    for (int lado = 0; lado < LADOS; lado++) {
        p->nueva[lado] = false;
        if (!s_listo[lado]) {
            ambos = false;
            continue;
        }
        if (leer_lado(lado, &p->l[lado], e) == ESP_OK && p->l[lado].nueva) {
            p->nueva[lado] = true;
        } else {
            ambos = false;
        }
    }
    return ambos;
}

/* Promedio de lux de cada lado durante n pares */
static bool promediar(int n, float *izq, float *der, estadisticas_t *e)
{
    float si = 0, sd = 0;
    int k = 0;
    par_t p;
    for (int i = 0; i < n * 3 && k < n; i++) {
        vTaskDelay(pdMS_TO_TICKS(PERIODO_LECTURA_MS));
        if (leer_par(&p, e)) {
            si += p.l[IZQ].lux;
            sd += p.l[DER].lux;
            k++;
        }
    }
    if (k == 0) {
        return false;
    }
    *izq = si / k;
    *der = sd / k;
    return true;
}

static void fijar_ganancia_todos(int g)
{
    for (int lado = 0; lado < LADOS; lado++) {
        if (s_listo[lado]) {
            tsl2591_fijar_ganancia(&s_luz[lado], g);
        }
    }
}

static void escanear(void)
{
    /* Sin dispositivos, el driver registra un error por cada dirección */
    const esp_log_level_t nivel = esp_log_level_get("i2c.master");
    esp_log_level_set("i2c.master", ESP_LOG_NONE);
    for (int b = 0; b < BUS_I2C_CANTIDAD; b++) {
        char lista[96] = "";
        int n = 0;
        for (uint8_t dir = 0x08; dir <= 0x77; dir++) {
            if (bus_responde((bus_i2c_t)b, dir)) {
                char t[8];
                snprintf(t, sizeof(t), " 0x%02X", dir);
                strlcat(lista, t, sizeof(lista));
                n++;
            }
        }
        ESP_LOGI(TAG, "    bus %d (SDA %d, SCL %d): %d dispositivo(s):%s", b,
                 bus_pin_sda((bus_i2c_t)b), bus_pin_scl((bus_i2c_t)b), n, n ? lista : " ninguno");
    }
    esp_log_level_set("i2c.master", nivel);
    ESP_LOGI(TAG, "    esperados: 0x29 en cada bus (TSL2591)");

    /* MPU-6050: bus por software, en sus propios pines */
    bool hay_mpu = false;
    for (uint8_t dir = 0x68; dir <= 0x69; dir++) {
        uint8_t id = 0;
        if (bus_sw_responde(dir)) {
            hay_mpu = true;
            const esp_err_t err = bus_sw_leer(dir, 0x75, &id, 1);
            ESP_LOGI(TAG, "    MPU-6050 (SDA %d, SCL %d): responde en 0x%02X, WHO_AM_I 0x%02X (%s)",
                     PIN_MPU_SDA, PIN_MPU_SCL, dir, id, esp_err_to_name(err));
            if (dir != CONFIG_JUNIOR_MPU6050_DIRECCION) {
                ESP_LOGW(TAG, "    el firmware espera 0x%02X: revise AD0",
                         CONFIG_JUNIOR_MPU6050_DIRECCION);
            }
        }
    }
    if (!hay_mpu) {
        ESP_LOGW(TAG, "    MPU-6050 (SDA %d, SCL %d): NO responde en 0x68 ni 0x69; "
                      "líneas en reposo SDA %d SCL %d (se espera 1 1)",
                 PIN_MPU_SDA, PIN_MPU_SCL, gpio_get_level(PIN_MPU_SDA),
                 gpio_get_level(PIN_MPU_SCL));
    }
}

/* ------------------------------------------------------------------------ */
/* Diagnóstico de las líneas, sin el driver I2C                              */
/* ------------------------------------------------------------------------ */

/* I2C por software (bit-banging) a unos 10 kHz, en drenaje abierto: poner
 * un 1 suelta la línea y la pull-up la sube. Separa un problema de cableado
 * de uno de configuración del driver. */

#define MEDIO_PERIODO_US   50
#define ESPERA_SCL_US      1000    /* máximo que se espera a que SCL suba */
#define TSL2591_CMD_ID     0xB2    /* bit de comando (0xA0) | registro ID (0x12) */

typedef struct {
    int sda, scl;
} lineas_t;

static void soltar(int pin) { gpio_set_level(pin, 1); }
static void bajar(int pin)  { gpio_set_level(pin, 0); }
static void medio(void)     { esp_rom_delay_us(MEDIO_PERIODO_US); }

/* Suelta SCL y espera a que suba; false si algo lo mantiene en bajo */
static bool subir_scl(const lineas_t *l)
{
    soltar(l->scl);
    for (int t = 0; t < ESPERA_SCL_US; t += 10) {
        if (gpio_get_level(l->scl)) {
            medio();
            return true;
        }
        esp_rom_delay_us(10);
    }
    return false;
}

static bool sw_inicio(const lineas_t *l)
{
    soltar(l->sda);
    medio();
    if (!subir_scl(l) || !gpio_get_level(l->sda)) {
        return false;
    }
    bajar(l->sda);
    medio();
    bajar(l->scl);
    medio();
    return true;
}

static void sw_parada(const lineas_t *l)
{
    bajar(l->sda);
    medio();
    subir_scl(l);
    soltar(l->sda);
    medio();
}

/* Envía un byte; true si el dispositivo respondió con ACK */
static bool sw_escribir(const lineas_t *l, uint8_t b)
{
    for (int i = 7; i >= 0; i--) {
        gpio_set_level(l->sda, (b >> i) & 1);
        medio();
        if (!subir_scl(l)) {
            return false;
        }
        bajar(l->scl);
    }
    soltar(l->sda);
    medio();
    if (!subir_scl(l)) {
        return false;
    }
    const bool ack = gpio_get_level(l->sda) == 0;
    bajar(l->scl);
    medio();
    return ack;
}

/* Lee un byte y responde NACK (último byte) */
static uint8_t sw_leer(const lineas_t *l)
{
    uint8_t b = 0;
    soltar(l->sda);
    for (int i = 0; i < 8; i++) {
        medio();
        subir_scl(l);
        b = (uint8_t)((b << 1) | gpio_get_level(l->sda));
        bajar(l->scl);
    }
    medio();
    subir_scl(l);
    bajar(l->scl);
    medio();
    return b;
}

static bool sw_responde(const lineas_t *l, uint8_t dir)
{
    const bool ack = sw_inicio(l) && sw_escribir(l, (uint8_t)(dir << 1));
    sw_parada(l);
    return ack;
}

static bool sw_leer_registro(const lineas_t *l, uint8_t dir, uint8_t reg, uint8_t *valor)
{
    const bool ok = sw_inicio(l) && sw_escribir(l, (uint8_t)(dir << 1)) && sw_escribir(l, reg) &&
                    sw_inicio(l) && sw_escribir(l, (uint8_t)((dir << 1) | 1));
    if (ok) {
        *valor = sw_leer(l);
    }
    sw_parada(l);
    return ok;
}

static void configurar_lineas(const lineas_t *l, bool pullup)
{
    soltar(l->sda);
    soltar(l->scl);
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << l->sda) | (1ULL << l->scl),
        .mode         = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en   = pullup ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    soltar(l->sda);
    soltar(l->scl);
    esp_rom_delay_us(200);
}

/* Baja un pin y revisa que de verdad baje, que no arrastre al otro y que
 * vuelva a subir al soltarlo */
static void probar_pin(int pin, int otro, const char *nombre, const char *nombre_otro)
{
    bajar(pin);
    esp_rom_delay_us(100);
    const int bajo = gpio_get_level(pin);
    const int otro_bajo = gpio_get_level(otro);
    soltar(pin);
    esp_rom_delay_us(100);
    const int sube = gpio_get_level(pin);

    ESP_LOGI(TAG, "    %s: baja %s, vuelve a subir %s", nombre, pasa(bajo == 0), pasa(sube == 1));
    if (otro_bajo == 0) {
        ESP_LOGE(TAG, "    al bajar %s también bajó %s: están en corto entre sí", nombre, nombre_otro);
    }
    if (sube == 0) {
        ESP_LOGE(TAG, "    %s no vuelve a subir: falta la pull-up o la línea está muy cargada", nombre);
    }
}

static void diagnosticar_lineas(bus_i2c_t bus)
{
    const lineas_t l = { bus_pin_sda(bus), bus_pin_scl(bus) };
    ESP_LOGI(TAG, "[0] bus %d (SDA %d, SCL %d), sin el driver I2C:", bus, l.sda, l.scl);

    /* a. Sin la pull-up interna, la línea solo queda en 1 si hay una externa */
    configurar_lineas(&l, false);
    const int sda_ext = gpio_get_level(l.sda);
    const int scl_ext = gpio_get_level(l.scl);
    ESP_LOGI(TAG, "    sin pull-up interna: SDA %d, SCL %d (1 = hay pull-up externa)", sda_ext, scl_ext);

    /* b. Con la pull-up interna, un 0 es algo que mantiene la línea en bajo */
    configurar_lineas(&l, true);
    const int sda_int = gpio_get_level(l.sda);
    const int scl_int = gpio_get_level(l.scl);
    ESP_LOGI(TAG, "    en reposo: SDA %d, SCL %d: %s", sda_int, scl_int, pasa(sda_int && scl_int));
    if (!sda_int || !scl_int) {
        ESP_LOGE(TAG, "    algo mantiene la línea en bajo: módulo sin alimentar, corto a GND "
                      "o un sensor trabado");
    }

    /* c. Cada pin manda en su línea */
    probar_pin(l.scl, l.sda, "SCL", "SDA");
    probar_pin(l.sda, l.scl, "SDA", "SCL");

    /* d. Recuperación del bus: 9 pulsos de reloj y parada, por si un
     * sensor quedó a mitad de una transferencia sosteniendo SDA */
    for (int i = 0; i < 9; i++) {
        bajar(l.scl);
        medio();
        subir_scl(&l);
    }
    sw_parada(&l);

    /* e. Escaneo por software */
    char lista[96] = "";
    int n = 0;
    for (uint8_t dir = 0x08; dir <= 0x77; dir++) {
        if (sw_responde(&l, dir)) {
            char t[8];
            snprintf(t, sizeof(t), " 0x%02X", dir);
            strlcat(lista, t, sizeof(lista));
            n++;
        }
    }
    ESP_LOGI(TAG, "    escaneo por software: %d dispositivo(s):%s", n, n ? lista : " ninguno");

    /* Con SDA y SCL cruzados las dos líneas tienen pull-up y se mueven bien,
     * pero nadie responde: se prueba con los pines intercambiados */
    if (n == 0) {
        const lineas_t cruzadas = { l.scl, l.sda };
        if (sw_responde(&cruzadas, TSL2591_DIRECCION)) {
            ESP_LOGE(TAG, "    con SDA y SCL intercambiados SÍ responde en 0x29: el cable de "
                          "GPIO %d va al pin SCL del módulo y el de GPIO %d al pin SDA",
                     l.sda, l.scl);
        } else {
            ESP_LOGW(TAG, "    tampoco responde con SDA y SCL intercambiados");
        }
    }

    /* f. ID del TSL2591 */
    uint8_t id = 0;
    if (sw_leer_registro(&l, TSL2591_DIRECCION, TSL2591_CMD_ID, &id)) {
        ESP_LOGI(TAG, "    TSL2591: ID 0x%02X: %s", id, pasa(id == 0x50));
    } else {
        ESP_LOGW(TAG, "    TSL2591: no responde en 0x29 por software");
    }

    gpio_reset_pin(l.sda);
    gpio_reset_pin(l.scl);
}

static void mostrar_registros(void)
{
    for (int lado = 0; lado < LADOS; lado++) {
        tsl2591_registros_t r;
        if (!s_listo[lado]) {
            ESP_LOGE(TAG, "%s: no se pudieron leer los registros: el sensor no pasó la "
                          "autoprueba (ver [2] arriba o repetir con t)", NOMBRE_LADO[lado]);
            continue;
        }
        esp_err_t err = tsl2591_leer_registros(&s_luz[lado], &r);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "%s: no se pudieron leer los registros: %s", NOMBRE_LADO[lado],
                     esp_err_to_name(err));
            continue;
        }
        ESP_LOGI(TAG, "%s: ENABLE 0x%02X  CONFIG 0x%02X (ganancia %u, integración %u)  "
                      "ID 0x%02X  STATUS 0x%02X (AVALID %u)",
                 NOMBRE_LADO[lado], r.enable, r.config, (r.config >> 4) & 0x3, r.config & 0x7,
                 r.id, r.status, r.status & 0x1);
    }
}

/* Un lado sin iniciar no tiene lecturas: se indica en vez de mostrar 0 lux */
static void formatear_lado(char *t, size_t n, int lado, const par_t *p)
{
    if (!s_listo[lado]) {
        snprintf(t, n, "%s  SIN SENSOR (no pasó [2])", CORTO_LADO[lado]);
        return;
    }
    snprintf(t, n, "%s %9.2f lux (%s%s)", CORTO_LADO[lado], p->l[lado].lux,
             NOMBRE_GANANCIA[p->l[lado].ganancia], p->l[lado].saturado ? " SAT" : "");
}

static void mostrar_par(const par_t *p, const estadisticas_t *e, bool automatica)
{
    const int ref = s_listo[IZQ] ? IZQ : DER;
    const float seg = (float)(esp_timer_get_time() - e[ref].t_inicio_us) / 1e6f;
    char izq[48], der[48], comparacion[40] = "";
    formatear_lado(izq, sizeof(izq), IZQ, p);
    formatear_lado(der, sizeof(der), DER, p);
    if (s_listo[IZQ] && s_listo[DER]) {
        const float li = p->l[IZQ].lux;
        const float ld = p->l[DER].lux;
        snprintf(comparacion, sizeof(comparacion), " | der/izq %.2f | d %+.2f",
                 li > 0.01f ? ld / li : 0.0f, diferencia(li, ld * CORRECCION_DER));
    }
    ESP_LOGI(TAG, "%s | %s%s | %s | lecturas %lu (%.1f/s) | errores %lu/%lu",
             izq, der, comparacion, automatica ? "auto" : "fija",
             (unsigned long)e[ref].nuevas, seg > 0 ? e[ref].nuevas / seg : 0.0f,
             (unsigned long)e[IZQ].errores, (unsigned long)e[DER].errores);
}

/* ------------------------------------------------------------------------ */
/* Autoprueba                                                                */
/* ------------------------------------------------------------------------ */

static bool autoprueba(void)
{
    int fallas = 0;
    ESP_LOGI(TAG, "======== autoprueba de los dos TSL2591 ========");

    /* 1. Buses y escaneo */
    bool buses_ok = true;
    for (int b = 0; b < BUS_I2C_CANTIDAD; b++) {
        buses_ok &= bus_iniciar((bus_i2c_t)b) == ESP_OK;
    }
    ESP_LOGI(TAG, "[1] buses I2C 0 y 1 iniciados: %s", pasa(buses_ok));
    if (!buses_ok) {
        return false;
    }
    if (bus_sw_iniciar() != ESP_OK) {
        ESP_LOGE(TAG, "    no se pudo iniciar el I2C por software del MPU-6050");
    }
    escanear();

    /* 2 y 3. Presencia, ID y registros de cada lado */
    for (int lado = 0; lado < LADOS; lado++) {
        const bus_i2c_t bus = BUS_DE_LADO[lado];
        s_listo[lado] = false;

        const bool responde = bus_responde(bus, TSL2591_DIRECCION);
        ESP_LOGI(TAG, "[2] %s (bus %d, SDA %d, SCL %d) responde en 0x29: %s", NOMBRE_LADO[lado],
                 bus, bus_pin_sda(bus), bus_pin_scl(bus), pasa(responde));
        if (!responde) {
            ESP_LOGE(TAG, "    revise SDA en GPIO %d, SCL en GPIO %d, 3.3 V y GND del módulo",
                     bus_pin_sda(bus), bus_pin_scl(bus));
            fallas++;
            continue;
        }
        esp_err_t err = tsl2591_iniciar(&s_luz[lado], bus);
        ESP_LOGI(TAG, "    ID 0x50 y configuración: %s", pasa(err == ESP_OK));
        if (err != ESP_OK) {
            fallas++;
            continue;
        }
        s_listo[lado] = true;

        tsl2591_registros_t r;
        err = tsl2591_leer_registros(&s_luz[lado], &r);
        const bool regs_ok = err == ESP_OK && r.id == 0x50 && (r.enable & 0x03) == 0x03 &&
                             r.config == 0x10;
        ESP_LOGI(TAG, "[3] %s: registros (ENABLE 0x03, CONFIG 0x10, ID 0x50): %s",
                 NOMBRE_LADO[lado], pasa(regs_ok));
        if (!regs_ok) {
            fallas++;
        }
    }
    if (!s_listo[IZQ] && !s_listo[DER]) {
        ESP_LOGI(TAG, "======== resultado: NINGÚN SENSOR RESPONDE ========");
        return false;
    }

    /* 4. Captura de pares */
    estadisticas_t e[LADOS];
    reiniciar(&e[IZQ]);
    reiniciar(&e[DER]);
    par_t p;
    float min[LADOS] = { INFINITY, INFINITY }, max[LADOS] = { 0, 0 };
    float suma_razon = 0.0f;
    int capturados = 0, con_razon = 0;
    for (int i = 0; i < LECTURAS_CAPTURA * 3 && capturados < LECTURAS_CAPTURA; i++) {
        vTaskDelay(pdMS_TO_TICKS(PERIODO_LECTURA_MS));
        const bool ambos = leer_par(&p, e);
        bool alguno = false;
        for (int lado = 0; lado < LADOS; lado++) {
            if (p.nueva[lado]) {
                alguno = true;
                min[lado] = fminf(min[lado], p.l[lado].lux);
                max[lado] = fmaxf(max[lado], p.l[lado].lux);
            }
        }
        if (ambos && p.l[IZQ].lux > 1.0f) {
            suma_razon += p.l[DER].lux / p.l[IZQ].lux;
            con_razon++;
        }
        if ((s_listo[IZQ] && s_listo[DER]) ? ambos : alguno) {
            capturados++;
        }
    }
    for (int lado = 0; lado < LADOS; lado++) {
        if (!s_listo[lado]) {
            continue;
        }
        const bool ok = e[lado].nuevas >= LECTURAS_CAPTURA && e[lado].errores == 0 &&
                        e[lado].incoherentes == 0;
        const float t_medio = e[lado].ok ? (float)e[lado].t_total_us / e[lado].ok : 0.0f;
        ESP_LOGI(TAG, "[4] %s: %lu lecturas, %lu errores, %lu incoherentes (ch1 > ch0): %s",
                 NOMBRE_LADO[lado], (unsigned long)e[lado].nuevas,
                 (unsigned long)e[lado].errores, (unsigned long)e[lado].incoherentes, pasa(ok));
        ESP_LOGI(TAG, "    lux entre %.2f y %.2f; tiempo de lectura medio %.0f µs, máximo %lld µs",
                 isfinite(min[lado]) ? min[lado] : 0.0f, max[lado], t_medio,
                 (long long)e[lado].t_max_us);
        if (!ok) {
            fallas++;
        }
    }

    /* 5. Respuesta a la ganancia, los dos a la vez */
    ESP_LOGI(TAG, "[5] respuesta a la ganancia (mantenga la luz constante unos 3 s)");
    uint16_t ch0[LADOS][4] = { { 0 } };
    bool sat[LADOS][4] = { { false } };
    for (int g = 0; g < 4; g++) {
        fijar_ganancia_todos(g);
        par_t q;
        for (int i = 0; i < 10; i++) {
            vTaskDelay(pdMS_TO_TICKS(PERIODO_LECTURA_MS));
            leer_par(&q, e);
            bool completo = true;
            for (int lado = 0; lado < LADOS; lado++) {
                if (q.nueva[lado]) {
                    ch0[lado][g] = q.l[lado].ch0;
                    sat[lado][g] = q.l[lado].saturado;
                }
                if (s_listo[lado] && ch0[lado][g] == 0 && !q.nueva[lado]) {
                    completo = false;
                }
            }
            if (completo) {
                break;
            }
        }
        ESP_LOGI(TAG, "    ganancia %-9s  izq ch0 %5u%s   der ch0 %5u%s", NOMBRE_GANANCIA[g],
                 ch0[IZQ][g], sat[IZQ][g] ? " (sat)" : "", ch0[DER][g], sat[DER][g] ? " (sat)" : "");
    }
    fijar_ganancia_todos(-1);

    for (int lado = 0; lado < LADOS; lado++) {
        if (!s_listo[lado]) {
            continue;
        }
        int comparadas = 0, fuera = 0;
        for (int g = 1; g < 4; g++) {
            if (sat[lado][g] || sat[lado][g - 1] || ch0[lado][g - 1] < 20 || ch0[lado][g] == 0) {
                continue;
            }
            const float medido   = (float)ch0[lado][g] / (float)ch0[lado][g - 1];
            const float esperado = FACTOR_GANANCIA[g] / FACTOR_GANANCIA[g - 1];
            const bool ok = medido > 0.5f * esperado && medido < 1.5f * esperado;
            comparadas++;
            fuera += !ok;
            ESP_LOGI(TAG, "    %s %s -> %s: factor %.1f (esperado %.1f): %s", NOMBRE_LADO[lado],
                     NOMBRE_GANANCIA[g - 1], NOMBRE_GANANCIA[g], medido, esperado, pasa(ok));
        }
        if (comparadas == 0) {
            ESP_LOGW(TAG, "    %s: no aplica (la luz satura o es muy baja); repita con luz de "
                          "interior (tecla t)", NOMBRE_LADO[lado]);
        } else if (fuera > 0) {
            fallas++;
        }
    }

    /* 6. Comparación entre los dos sensores */
    if (s_listo[IZQ] && s_listo[DER] && con_razon > 0) {
        const float razon = suma_razon / con_razon;
        const bool ok = razon > 0.85f && razon < 1.15f;
        ESP_LOGI(TAG, "[6] con la misma luz, derecho/izquierdo = %.3f (aceptable 0.85 a 1.15): %s",
                 razon, ok ? "PASA" : "REVISAR");
        ESP_LOGI(TAG, "    esta prueba solo vale si los dos reciben la MISMA luz (por ejemplo, "
                      "ambos hacia arriba, sin sombras)");
        ESP_LOGI(TAG, "    corrección sugerida: JUNIOR_LUZ_CORRECCION_DER = %d (actual %d)",
                 (int)lroundf(100.0f / razon), CONFIG_JUNIOR_LUZ_CORRECCION_DER);
    }

    ESP_LOGI(TAG, "======== resultado: %s ========",
             fallas == 0 ? "COMUNICACIÓN Y CAPTURA CORRECTAS" : "HAY FALLAS (ver arriba)");
    if (fallas == 0) {
        ESP_LOGI(TAG, "siguiente paso: tecla l para confirmar qué sensor está en cada lado");
    }
    return fallas == 0;
}

/* ------------------------------------------------------------------------ */
/* Prueba guiada de lados                                                    */
/* ------------------------------------------------------------------------ */

/* Tapa un lado y devuelve qué sensor bajó: IZQ, DER, o -1 si no es claro */
static int tapar(int lado, estadisticas_t *e)
{
    float bi, bd, ti, td;
    if (!promediar(8, &bi, &bd, e)) {
        return -1;
    }
    ESP_LOGW(TAG, ">>> TAPE el sensor %s (el del lado %s de la plataforma, mirando hacia "
                  "adelante) durante 4 s", NOMBRE_LADO[lado], NOMBRE_LADO[lado]);
    vTaskDelay(pdMS_TO_TICKS(3000));
    if (!promediar(8, &ti, &td, e)) {
        return -1;
    }
    ESP_LOGI(TAG, "    antes: izq %.1f der %.1f lux | tapado: izq %.1f der %.1f lux",
             bi, bd, ti, td);
    ESP_LOGW(TAG, ">>> DESTAPE el sensor");
    vTaskDelay(pdMS_TO_TICKS(2000));

    const bool bajo_izq = bi > 1.0f && ti < 0.5f * bi;
    const bool bajo_der = bd > 1.0f && td < 0.5f * bd;
    if (bajo_izq && !bajo_der) return IZQ;
    if (bajo_der && !bajo_izq) return DER;
    return -1;
}

static void prueba_de_lados(estadisticas_t *e)
{
    if (!s_listo[IZQ] || !s_listo[DER]) {
        ESP_LOGE(TAG, "la prueba de lados necesita los dos sensores funcionando");
        return;
    }
    ESP_LOGI(TAG, "======== prueba de lados ========");
    ESP_LOGI(TAG, "con luz de interior, sin moverse; tape cada sensor cuando se indique");
    vTaskDelay(pdMS_TO_TICKS(2000));

    const int r_izq = tapar(IZQ, e);
    const int r_der = tapar(DER, e);

    if (r_izq == IZQ && r_der == DER) {
        ESP_LOGI(TAG, "======== LADOS CORRECTOS ========");
    } else if (r_izq == DER && r_der == IZQ) {
        ESP_LOGE(TAG, "======== LADOS INTERCAMBIADOS ========");
        ESP_LOGE(TAG, "cambie los cables de bus o active \"Intercambiar los sensores de luz\" "
                      "en make menuconfig -> Junior: sensores");
    } else {
        ESP_LOGW(TAG, "======== NO CONCLUYENTE: tape bien cada sensor y repita (tecla l) ========");
    }
}

/* ------------------------------------------------------------------------ */
/* Prueba del tiempo de integración (ATIME)                                  */
/* ------------------------------------------------------------------------ */

/*
 * docs/prueba_atime_tsl2591.md. Separa las tres causas posibles del reinicio
 * del sensor unos 120 ms después de AEN:
 *   A. el fin de la conversión, B. la primera lectura con el ADC encendido,
 *   C. un tiempo fijo desde AEN.
 * tsl2591_leer() fija siempre ATIME en 100 ms, así que aquí se escriben los
 * registros directamente. Se prueba un sensor a la vez: mientras tanto el
 * otro bus no tiene tráfico (esta tarea es la única que usa los buses).
 */

#define ATIME_REG_ENABLE    (0xA0 | 0x00)
#define ATIME_REG_CONFIG    (0xA0 | 0x01)
#define ATIME_REG_ID        (0xA0 | 0x12)
#define ATIME_REG_STATUS    (0xA0 | 0x13)
#define ATIME_PON           0x01
#define ATIME_PON_AEN       0x03
#define ATIME_CONFIG_100MS  0x10    /* ganancia media, ATIME 100 ms */
#define ATIME_CONFIG_600MS  0x15    /* ganancia media, ATIME 600 ms */
#define ATIME_AVALID        0x01
#define ATIME_SONDEO_MS     10
#define ATIME_REPETICIONES  3
#define ATIME_SIN_TRAFICO_MS 3000

typedef struct {
    bool    medido;           /* false si no se pudo preparar el sensor */
    int64_t t_avalid_ms;      /* primera vez con AVALID en 1; -1 si nunca */
    int64_t t_error_ms;       /* primer error; -1 si no hubo */
    int     lecturas_ok;      /* lecturas de STATUS correctas antes del error */
    int     lecturas_avalid;  /* de ellas, cuántas con AVALID en 1 */
    bool    reinicio;         /* tras el error ENABLE no quedó en 0x03 */
} sondeo_t;

typedef enum { SIN_MEDIR = -1, SOBREVIVE = 0, SE_REINICIA = 1 } resultado_quieto_t;

/*
 * Con qué paso volvió a responder el sensor después de fallar. En la primera
 * corrida, atime_preparar() fallaba siempre con NACK y un instante después
 * tsl2591_iniciar() funcionaba: la diferencia es que este último hace antes
 * un sondeo de la dirección (bus_responde: START + dirección + STOP). Aquí se
 * prueba cada paso por separado para saber cuál lo revive.
 */
typedef enum { REC_DIRECTO = 0, REC_REINICIO, REC_SONDEO, REC_NINGUNO, REC_CANTIDAD } recuperacion_t;
static const char *NOMBRE_REC[REC_CANTIDAD] = {
    "a la primera", "tras bus_reiniciar", "tras sondear la dirección", "no respondió"
};
static int s_recuperacion[REC_CANTIDAD];

/* Nivel de SDA y SCL en este instante (1 = en reposo, 0 = alguien la baja) */
static void atime_lineas(int lado, char *t, size_t n)
{
    const bus_i2c_t bus = BUS_DE_LADO[lado];
    snprintf(t, n, "SDA %d SCL %d", gpio_get_level(bus_pin_sda(bus)),
             gpio_get_level(bus_pin_scl(bus)));
}

/* Repite una operación con recuperaciones cada vez más fuertes */
typedef esp_err_t (*operacion_t)(int lado, void *arg);

static esp_err_t atime_con_recuperacion(int lado, const char *que, operacion_t op, void *arg)
{
    char lineas[24];
    esp_err_t err = op(lado, arg);
    if (err == ESP_OK) {
        s_recuperacion[REC_DIRECTO]++;
        return ESP_OK;
    }
    atime_lineas(lado, lineas, sizeof(lineas));
    ESP_LOGW(TAG, "  %s: falla a la primera (%s, %s)", que, esp_err_to_name(err), lineas);

    bus_reiniciar(BUS_DE_LADO[lado]);
    err = op(lado, arg);
    ESP_LOGW(TAG, "  %s tras bus_reiniciar: %s", que, esp_err_to_name(err));
    if (err == ESP_OK) {
        s_recuperacion[REC_REINICIO]++;
        return ESP_OK;
    }

    const bool responde = bus_responde(BUS_DE_LADO[lado], TSL2591_DIRECCION);
    err = op(lado, arg);
    ESP_LOGW(TAG, "  %s tras sondear la dirección (ACK %s): %s", que, responde ? "sí" : "no",
             esp_err_to_name(err));
    s_recuperacion[err == ESP_OK ? REC_SONDEO : REC_NINGUNO]++;
    return err;
}

static esp_err_t op_apagar(int lado, void *arg)
{
    return bus_escribir(s_luz[lado].disp, ATIME_REG_ENABLE, 0x00);
}

static esp_err_t op_registros(int lado, void *arg)
{
    return tsl2591_leer_registros(&s_luz[lado], (tsl2591_registros_t *)arg);
}

static esp_err_t atime_registros(int lado, tsl2591_registros_t *r)
{
    return atime_con_recuperacion(lado, "leer registros", op_registros, r);
}

/* Estado inicial de cada caso: ENABLE = 0x00, 10 ms y el ID en 0x50 */
static bool atime_preparar(int lado)
{
    esp_err_t err = atime_con_recuperacion(lado, "ENABLE = 0x00", op_apagar, NULL);
    vTaskDelay(pdMS_TO_TICKS(10));
    uint8_t id = 0;
    if (err == ESP_OK) {
        err = bus_leer(s_luz[lado].disp, ATIME_REG_ID, &id, 1);
    }
    if (err != ESP_OK || id != 0x50) {
        ESP_LOGE(TAG, "  no se pudo preparar el sensor (%s, ID 0x%02X): caso omitido",
                 esp_err_to_name(err), id);
        return false;
    }
    return true;
}

static void atime_mostrar_tras_error(int lado, uint8_t enable_esperado, bool *reinicio)
{
    char lineas[24];
    atime_lineas(lado, lineas, sizeof(lineas));
    ESP_LOGW(TAG, "  líneas justo después del error: %s", lineas);

    tsl2591_registros_t r;
    const esp_err_t err = atime_registros(lado, &r);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  tras el error: no responde (%s)", esp_err_to_name(err));
        *reinicio = true;
        return;
    }
    *reinicio = r.enable != enable_esperado;
    ESP_LOGW(TAG, "  tras el error: ENABLE 0x%02X CONFIG 0x%02X ID 0x%02X STATUS 0x%02X%s",
             r.enable, r.config, r.id, r.status, *reinicio ? "  <- reinicio" : "");
}

/* Casos 1 y 2: AEN y lectura de STATUS cada 10 ms */
static void atime_sondeo(int lado, int caso, uint8_t config, int duracion_ms, sondeo_t *res)
{
    *res = (sondeo_t){ .medido = false, .t_avalid_ms = -1, .t_error_ms = -1 };
    ESP_LOGI(TAG, "[ATIME] %s, caso %d (ATIME %d ms, sondeo cada %d ms)", NOMBRE_LADO[lado],
             caso, ((config & 0x07) + 1) * 100, ATIME_SONDEO_MS);
    if (!atime_preparar(lado)) {
        return;
    }
    i2c_master_dev_handle_t d = s_luz[lado].disp;
    esp_err_t err = bus_escribir(d, ATIME_REG_CONFIG, config);
    if (err == ESP_OK) {
        err = bus_escribir(d, ATIME_REG_ENABLE, ATIME_PON_AEN);
    }
    const int64_t t0 = esp_timer_get_time();          /* t = 0: ENABLE = 0x03 */
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  no se pudo escribir CONFIG/ENABLE: %s", esp_err_to_name(err));
        return;
    }
    res->medido = true;

    TickType_t ultimo = xTaskGetTickCount();
    int status_previo = -1;
    while (true) {
        vTaskDelayUntil(&ultimo, pdMS_TO_TICKS(ATIME_SONDEO_MS));
        const int64_t t_ms = (esp_timer_get_time() - t0) / 1000;
        if (t_ms > duracion_ms) {
            break;
        }
        uint8_t status = 0;
        err = bus_leer(d, ATIME_REG_STATUS, &status, 1);
        if (err != ESP_OK) {
            res->t_error_ms = t_ms;
            ESP_LOGW(TAG, "  t=%5lld ms  ERROR %s (lectura %d)", (long long)t_ms,
                     esp_err_to_name(err), res->lecturas_ok + 1);
            break;
        }
        res->lecturas_ok++;
        const bool primer_avalid = (status & ATIME_AVALID) && res->t_avalid_ms < 0;
        if (status & ATIME_AVALID) {
            res->lecturas_avalid++;
            if (primer_avalid) {
                res->t_avalid_ms = t_ms;
            }
        }
        if (status != status_previo) {
            ESP_LOGI(TAG, "  t=%5lld ms  STATUS 0x%02X%s", (long long)t_ms, status,
                     primer_avalid ? "  <- AVALID" : "");
            status_previo = status;
        }
    }

    if (res->t_error_ms >= 0) {
        /* Sin bus_reiniciar aquí: atime_registros() prueba primero leer tal
         * cual, para saber si el chip responde sin ayuda */
        atime_mostrar_tras_error(lado, ATIME_PON_AEN, &res->reinicio);
    }

    char avalid[32], error[64];
    if (res->t_avalid_ms >= 0) {
        snprintf(avalid, sizeof(avalid), "a %lld ms", (long long)res->t_avalid_ms);
    } else {
        snprintf(avalid, sizeof(avalid), "nunca");
    }
    if (res->t_error_ms >= 0) {
        snprintf(error, sizeof(error), "a %lld ms (%s)", (long long)res->t_error_ms,
                 res->lecturas_ok == 0 ? "primera lectura" : "tras lecturas correctas");
    } else {
        snprintf(error, sizeof(error), "ninguno en %d ms", duracion_ms);
    }
    ESP_LOGI(TAG, "  resumen: AVALID %s, primer error %s, %d lecturas correctas (%d con AVALID)",
             avalid, error, res->lecturas_ok, res->lecturas_avalid);
}

/* Casos 3 y 4: se escribe ENABLE y no se envía nada durante 3 s */
static resultado_quieto_t atime_sin_trafico(int lado, int caso, uint8_t enable)
{
    ESP_LOGI(TAG, "[ATIME] %s, caso %d (%s, %d s sin tráfico)", NOMBRE_LADO[lado], caso,
             enable == ATIME_PON_AEN ? "ADC encendido" : "control: ADC apagado, solo PON",
             ATIME_SIN_TRAFICO_MS / 1000);
    if (!atime_preparar(lado)) {
        return SIN_MEDIR;
    }
    i2c_master_dev_handle_t d = s_luz[lado].disp;
    esp_err_t err = bus_escribir(d, ATIME_REG_CONFIG, ATIME_CONFIG_100MS);
    if (err == ESP_OK) {
        err = bus_escribir(d, ATIME_REG_ENABLE, enable);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  no se pudo escribir CONFIG/ENABLE: %s", esp_err_to_name(err));
        return SIN_MEDIR;
    }
    vTaskDelay(pdMS_TO_TICKS(ATIME_SIN_TRAFICO_MS));

    tsl2591_registros_t r;
    err = atime_registros(lado, &r);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "  no responde después de %d s: %s  <- reinicio o bloqueo",
                 ATIME_SIN_TRAFICO_MS / 1000, esp_err_to_name(err));
        return SE_REINICIA;
    }
    const bool intacto = r.enable == enable && r.config == ATIME_CONFIG_100MS;
    ESP_LOGI(TAG, "  ENABLE 0x%02X CONFIG 0x%02X ID 0x%02X STATUS 0x%02X%s", r.enable, r.config,
             r.id, r.status, intacto ? "  (sin cambios)" : "  <- reinicio sin tráfico");
    return intacto ? SOBREVIVE : SE_REINICIA;
}

static void atime_tabla(const char *nombre, const sondeo_t *s)
{
    for (int i = 0; i < ATIME_REPETICIONES; i++) {
        if (!s[i].medido) {
            ESP_LOGI(TAG, "    %s, rep %d: sin medir", nombre, i + 1);
            continue;
        }
        ESP_LOGI(TAG, "    %s, rep %d: AVALID %5lld ms | error %5lld ms | %3d lecturas antes%s",
                 nombre, i + 1, (long long)s[i].t_avalid_ms, (long long)s[i].t_error_ms,
                 s[i].lecturas_ok, s[i].reinicio ? " | reinicio" : "");
    }
}

/* Interpretación según la sección 4 del documento. Es orientativa: los
 * tiempos de cada repetición están arriba. */
static void atime_conclusion(const sondeo_t *c1, const sondeo_t *c2,
                             const resultado_quieto_t *c3, const resultado_quieto_t *c4)
{
    int f1 = 0, f2 = 0, f3 = 0, f4 = 0, primera = 0, varias_avalid = 0;
    int m1n = 0, m2n = 0, m3n = 0, m4n = 0;
    int64_t s1 = 0, s2 = 0, min1 = INT64_MAX, max1 = 0;
    for (int i = 0; i < ATIME_REPETICIONES; i++) {
        m1n += c1[i].medido;
        m2n += c2[i].medido;
        m3n += c3[i] != SIN_MEDIR;
        m4n += c4[i] != SIN_MEDIR;
        if (c1[i].t_error_ms >= 0) {
            f1++;
            s1 += c1[i].t_error_ms;
            min1 = c1[i].t_error_ms < min1 ? c1[i].t_error_ms : min1;
            max1 = c1[i].t_error_ms > max1 ? c1[i].t_error_ms : max1;
            primera += c1[i].lecturas_ok == 0;
            varias_avalid += c1[i].lecturas_avalid >= 2;
        }
        if (c2[i].t_error_ms >= 0) {
            f2++;
            s2 += c2[i].t_error_ms;
        }
        f3 += c3[i] == SE_REINICIA;
        f4 += c4[i] == SE_REINICIA;
    }
    ESP_LOGI(TAG, "    fallas / medidos: caso 1 %d/%d, caso 2 %d/%d, caso 3 %d/%d, caso 4 %d/%d",
             f1, m1n, f2, m2n, f3, m3n, f4, m4n);
    ESP_LOGI(TAG, "    el sensor respondió: %s %d, %s %d, %s %d, %s %d",
             NOMBRE_REC[REC_DIRECTO], s_recuperacion[REC_DIRECTO],
             NOMBRE_REC[REC_REINICIO], s_recuperacion[REC_REINICIO],
             NOMBRE_REC[REC_SONDEO], s_recuperacion[REC_SONDEO],
             NOMBRE_REC[REC_NINGUNO], s_recuperacion[REC_NINGUNO]);
    if (s_recuperacion[REC_SONDEO] > 0 && s_recuperacion[REC_REINICIO] == 0) {
        ESP_LOGW(TAG, "  -> solo revive tras sondear la dirección: bus_reiniciar no alcanza. "
                      "Mirar con el analizador lógico qué cambia entre el sondeo y una escritura");
    }

    if (m1n + m2n + m3n + m4n == 0) {
        ESP_LOGE(TAG, "  -> NO SE MIDIÓ NINGÚN CASO: el sensor no respondió ni al preparar. "
                      "Revise los mensajes de recuperación de arriba");
        return;
    }
    const int medidos = m1n + m2n + m3n + m4n;
    if (medidos < 4 * ATIME_REPETICIONES) {
        ESP_LOGW(TAG, "  -> solo se midieron %d de %d casos: la interpretación de la sección 4 no "
                      "aplica todavía", medidos, 4 * ATIME_REPETICIONES);
    }
    if (f1 + f2 + f3 + f4 == 0) {
        if (medidos < 4 * ATIME_REPETICIONES) {
            return;
        }
        ESP_LOGI(TAG, "  -> ningún caso falla: el problema depende de la secuencia de prueba_luz "
                      "(período de 120 ms, los dos buses a la vez)");
        return;
    }
    if (f4 > 0) {
        ESP_LOGW(TAG, "  -> el control (ADC apagado) también se reinicia: el problema no tiene "
                      "que ver con el ADC (alimentación o contacto)");
    }
    if (f1 > 0 && primera == f1) {
        ESP_LOGW(TAG, "  -> B: el caso 1 falla en la primera lectura, con AVALID en 0: leer con "
                      "el ADC encendido mata al chip");
    } else if (f1 > 0 && f2 > 0) {
        const int64_t m1 = s1 / f1, m2 = s2 / f2;
        if (m2 - m1 > 300) {
            ESP_LOGW(TAG, "  -> A: el error sigue a ATIME (caso 1 ~%lld ms, caso 2 ~%lld ms): el "
                          "reinicio ocurre al terminar la conversión", (long long)m1, (long long)m2);
        } else if (m2 - m1 < 50 && m1 - m2 < 50) {
            ESP_LOGW(TAG, "  -> C: los dos casos fallan a ~%lld ms sin importar ATIME: depende "
                          "del tiempo desde AEN", (long long)((m1 + m2) / 2));
        } else {
            ESP_LOGW(TAG, "  -> no concluyente: caso 1 ~%lld ms, caso 2 ~%lld ms", (long long)m1,
                     (long long)m2);
        }
    }
    if (varias_avalid > 0) {
        ESP_LOGW(TAG, "  -> en %d repetición(es) el caso 1 leyó AVALID varias veces antes de "
                      "fallar: la falla no es la primera conversión (contacto intermitente)",
                 varias_avalid);
    }
    if (f1 > 1 && max1 - min1 > 50) {
        ESP_LOGW(TAG, "  -> el error del caso 1 varía entre %lld y %lld ms: falla intermitente, "
                      "no determinista", (long long)min1, (long long)max1);
    }
    if (f3 > 0) {
        ESP_LOGW(TAG, "  -> el caso 3 se reinicia sin tráfico: hardware (alimentación o chip)");
    } else if (f1 > 0) {
        ESP_LOGW(TAG, "  -> sin tráfico sobrevive pero el caso 1 falla: el problema aparece al "
                      "leer (igual que B)");
    }
}

static void prueba_atime(void)
{
    ESP_LOGI(TAG, "======== prueba de ATIME (docs/prueba_atime_tsl2591.md) ========");
    ESP_LOGI(TAG, "con VIN a 3.3 V y después de 'baja PASA' en [0]; anote el montaje "
                  "(protoboard o cables, tierras)");
    for (int lado = 0; lado < LADOS; lado++) {
        if (s_luz[lado].disp == NULL) {
            ESP_LOGE(TAG, "%s: el sensor nunca se inició (ver [2]): se omite", NOMBRE_LADO[lado]);
            continue;
        }
        memset(s_recuperacion, 0, sizeof(s_recuperacion));
        sondeo_t c1[ATIME_REPETICIONES], c2[ATIME_REPETICIONES];
        resultado_quieto_t c3[ATIME_REPETICIONES], c4[ATIME_REPETICIONES];
        for (int i = 0; i < ATIME_REPETICIONES; i++) {
            c1[i] = c2[i] = (sondeo_t){ .medido = false, .t_avalid_ms = -1, .t_error_ms = -1 };
            c3[i] = c4[i] = SIN_MEDIR;
        }
        /* Si el sensor no responde ni al sondeo de la dirección, repetir los
         * casos solo llena la consola: se abandona el lado */
        int sin_respuesta = 0;
        for (int rep = 0; rep < ATIME_REPETICIONES && sin_respuesta < 2; rep++) {
            ESP_LOGI(TAG, "-------- %s, repetición %d de %d --------", NOMBRE_LADO[lado],
                     rep + 1, ATIME_REPETICIONES);
            atime_sondeo(lado, 1, ATIME_CONFIG_100MS, 1000, &c1[rep]);
            sin_respuesta = c1[rep].medido ? 0 : sin_respuesta + 1;
            if (sin_respuesta >= 2) break;
            atime_sondeo(lado, 2, ATIME_CONFIG_600MS, 2000, &c2[rep]);
            sin_respuesta = c2[rep].medido ? 0 : sin_respuesta + 1;
            if (sin_respuesta >= 2) break;
            c3[rep] = atime_sin_trafico(lado, 3, ATIME_PON_AEN);
            sin_respuesta = c3[rep] != SIN_MEDIR ? 0 : sin_respuesta + 1;
            if (sin_respuesta >= 2) break;
            c4[rep] = atime_sin_trafico(lado, 4, ATIME_PON);
            sin_respuesta = c4[rep] != SIN_MEDIR ? 0 : sin_respuesta + 1;
        }
        if (sin_respuesta >= 2) {
            ESP_LOGE(TAG, "%s: dos casos seguidos sin respuesta: se abandona este lado. Con SDA "
                          "y SCL en 1 y sin ACK, el chip está sin alimentación o en reinicio: "
                          "use la tecla w y mida VIN, 3Vo y GND del módulo", NOMBRE_LADO[lado]);
        }

        ESP_LOGI(TAG, "======== ATIME %s: resumen (tiempos en ms desde AEN, -1 = no ocurrió) "
                      "========", NOMBRE_LADO[lado]);
        atime_tabla("caso 1 (100 ms)", c1);
        atime_tabla("caso 2 (600 ms)", c2);
        for (int i = 0; i < ATIME_REPETICIONES; i++) {
            static const char *TEXTO[] = { "sobrevive", "SE REINICIA" };
            ESP_LOGI(TAG, "    caso 3 / caso 4, rep %d: %s / %s", i + 1,
                     c3[i] == SIN_MEDIR ? "sin medir" : TEXTO[c3[i]],
                     c4[i] == SIN_MEDIR ? "sin medir" : TEXTO[c4[i]]);
        }
        atime_conclusion(c1, c2, c3, c4);

        /* Deja el sensor como lo dejó la autoprueba: 100 ms, ganancia automática */
        s_listo[lado] = tsl2591_iniciar(&s_luz[lado], BUS_DE_LADO[lado]) == ESP_OK;
        ESP_LOGI(TAG, "%s: configuración normal restaurada: %s", NOMBRE_LADO[lado],
                 pasa(s_listo[lado]));
    }
    ESP_LOGI(TAG, "======== fin de la prueba de ATIME ========");
}

/* ------------------------------------------------------------------------ */
/* Vigilancia del ACK                                                        */
/* ------------------------------------------------------------------------ */

/*
 * Sondea 0x29 en los dos buses cada 50 ms (solo START + dirección + STOP, no
 * cambia ningún registro) y muestra cada cambio con su tiempo. Sirve para:
 *   - ver si los dos sensores dejan de responder en el mismo instante
 *     (causa común: alimentación o tierra compartida);
 *   - medir con el multímetro mientras el sensor está caído;
 *   - mover cables y ver cuál provoca el corte.
 * Cualquier tecla termina.
 */
#define VIGILANCIA_PERIODO_MS  50

static void vigilar_ack(void)
{
    ESP_LOGI(TAG, "======== vigilancia de ACK en 0x29, cada %d ms (cualquier tecla termina) "
                  "========", VIGILANCIA_PERIODO_MS);
    const esp_log_level_t nivel = esp_log_level_get("i2c.master");
    esp_log_level_set("i2c.master", ESP_LOG_NONE);

    int estado[LADOS] = { -1, -1 };
    int64_t desde_ms[LADOS] = { 0, 0 };
    uint32_t caidas[LADOS] = { 0, 0 };
    const int64_t t0 = esp_timer_get_time();
    int64_t ultimo_resumen = 0;
    TickType_t ultimo = xTaskGetTickCount();

    while (true) {
        char tecla;
        if (xQueueReceive(s_teclas, &tecla, 0) == pdTRUE) {
            break;
        }
        const int64_t t_ms = (esp_timer_get_time() - t0) / 1000;
        bool cambio = false;
        int ack[LADOS];
        for (int lado = 0; lado < LADOS; lado++) {
            ack[lado] = bus_responde(BUS_DE_LADO[lado], TSL2591_DIRECCION);
            if (ack[lado] != estado[lado]) {
                cambio = true;
            }
        }
        if (cambio) {
            char lineas[LADOS][24];
            for (int lado = 0; lado < LADOS; lado++) {
                atime_lineas(lado, lineas[lado], sizeof(lineas[lado]));
                if (estado[lado] == 1 && ack[lado] == 0) {
                    caidas[lado]++;
                }
                if (ack[lado] != estado[lado] && estado[lado] >= 0) {
                    ESP_LOGI(TAG, "    %s estuvo %s %lld ms", NOMBRE_LADO[lado],
                             estado[lado] ? "respondiendo" : "SIN RESPUESTA",
                             (long long)(t_ms - desde_ms[lado]));
                }
                if (ack[lado] != estado[lado]) {
                    desde_ms[lado] = t_ms;
                    estado[lado] = ack[lado];
                }
            }
            ESP_LOGI(TAG, "  t=%7lld ms  izq %s (%s) | der %s (%s)", (long long)t_ms,
                     ack[IZQ] ? "ACK   " : "NO ACK", lineas[IZQ],
                     ack[DER] ? "ACK   " : "NO ACK", lineas[DER]);
        }
        if (t_ms - ultimo_resumen >= 10000) {
            ultimo_resumen = t_ms;
            ESP_LOGI(TAG, "  t=%7lld ms  sin cambios: izq %s, der %s (caídas: izq %lu, der %lu)",
                     (long long)t_ms, estado[IZQ] ? "ACK" : "NO ACK",
                     estado[DER] ? "ACK" : "NO ACK", (unsigned long)caidas[IZQ],
                     (unsigned long)caidas[DER]);
        }
        vTaskDelayUntil(&ultimo, pdMS_TO_TICKS(VIGILANCIA_PERIODO_MS));
    }
    esp_log_level_set("i2c.master", nivel);
    ESP_LOGI(TAG, "======== fin de la vigilancia: caídas izq %lu, der %lu ========",
             (unsigned long)caidas[IZQ], (unsigned long)caidas[DER]);
}

/* ------------------------------------------------------------------------ */
/* Tarea de prueba                                                           */
/* ------------------------------------------------------------------------ */

static void tarea_prueba(void *arg)
{
    /* Antes de crear los buses: después los pines son del driver I2C */
    ESP_LOGI(TAG, "======== diagnóstico de las líneas I2C ========");
    for (int b = 0; b < BUS_I2C_CANTIDAD; b++) {
        diagnosticar_lineas((bus_i2c_t)b);
    }
    ESP_LOGI(TAG, "si el escaneo por software encuentra 0x29 y el del driver ([1]) no, el "
                  "cableado está bien y el problema es de configuración");

    autoprueba();

    estadisticas_t e[LADOS];
    reiniciar(&e[IZQ]);
    reiniciar(&e[DER]);
    par_t p;
    memset(&p, 0, sizeof(p));
    bool continuo = true, cada_lectura = false, automatica = true;
    int64_t ultimo_reporte = 0;
    uint32_t errores_antes = 0;
    int seguidos = 0;
    bool leyendo = true;
    mostrar_ayuda();

    while (1) {
        char tecla;
        while (xQueueReceive(s_teclas, &tecla, 0) == pdTRUE) {
            switch (tecla) {
            case 'c': continuo = !continuo;
                      ESP_LOGI(TAG, "lecturas cada 0.5 s: %s", continuo ? "sí" : "no"); break;
            case 'f': cada_lectura = !cada_lectura;
                      ESP_LOGI(TAG, "cada lectura: %s", cada_lectura ? "sí" : "no"); break;
            case 'a': automatica = true; fijar_ganancia_todos(-1);
                      ESP_LOGI(TAG, "ganancia automática"); break;
            case '0': case '1': case '2': case '3':
                      automatica = false; fijar_ganancia_todos(tecla - '0');
                      ESP_LOGI(TAG, "ganancia fija: %s", NOMBRE_GANANCIA[tecla - '0']); break;
            case 'l': prueba_de_lados(e); break;
            case 'r': mostrar_registros(); break;
            case 'e': escanear(); break;
            case 't': autoprueba(); automatica = true; leyendo = true;
                      reiniciar(&e[IZQ]); reiniciar(&e[DER]); break;
            case 'i': prueba_atime(); automatica = true;
                      reiniciar(&e[IZQ]); reiniciar(&e[DER]);
                      ESP_LOGI(TAG, "lecturas %s (p para %s)", leyendo ? "activas" : "pausadas",
                               leyendo ? "pausar" : "reanudar"); break;
            case 'w': vigilar_ack(); break;
            case 'p': leyendo = !leyendo; seguidos = 0;
                      ESP_LOGI(TAG, "lecturas: %s", leyendo ? "activas" : "pausadas"); break;
            case 's': reiniciar(&e[IZQ]); reiniciar(&e[DER]);
                      ESP_LOGI(TAG, "estadísticas reiniciadas"); break;
            case '?': mostrar_ayuda(); break;
            default: break;
            }
        }

        if (leyendo && (s_listo[IZQ] || s_listo[DER])) {
            if (leer_par(&p, e) || ((!s_listo[IZQ] || !s_listo[DER]) &&
                                    (p.nueva[IZQ] || p.nueva[DER]))) {
                const int64_t ahora = esp_timer_get_time();
                if (cada_lectura ||
                    (continuo && ahora - ultimo_reporte >= PERIODO_REPORTE_MS * 1000LL)) {
                    mostrar_par(&p, e, automatica);
                    ultimo_reporte = ahora;
                }
            }
            const uint32_t errores = e[IZQ].errores + e[DER].errores;
            if (errores != errores_antes && errores % 10 == 1) {
                ESP_LOGW(TAG, "error de lectura (izq %lu, der %lu en total)",
                         (unsigned long)e[IZQ].errores, (unsigned long)e[DER].errores);
            }
            /* Un sensor que no responde llena la consola de errores y no deja
             * ver nada más: tras varios ciclos seguidos con error se pausa */
            seguidos = (errores != errores_antes) ? seguidos + 1 : 0;
            errores_antes = errores;
            if (seguidos >= CICLOS_ERROR_PAUSA) {
                leyendo = false;
                seguidos = 0;
                ESP_LOGW(TAG, "%d ciclos seguidos con error: lecturas PAUSADAS para no llenar "
                              "la consola", CICLOS_ERROR_PAUSA);
                ESP_LOGW(TAG, "  i prueba de ATIME, w vigilar ACK, r registros, t autoprueba, p reanudar");
            }
        }

        vTaskDelay(pdMS_TO_TICKS(PERIODO_LECTURA_MS));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "Prueba de los sensores de luz TSL2591: %s en bus %d, %s en bus %d",
             CORTO_LADO[IZQ], BUS_DE_LADO[IZQ], CORTO_LADO[DER], BUS_DE_LADO[DER]);

    /* Motores deshabilitados durante toda la prueba */
    ESP_ERROR_CHECK(motores_init());

    s_teclas = xQueueCreate(16, sizeof(char));
    if (s_teclas == NULL) {
        ESP_LOGE(TAG, "no se pudo crear la cola de teclas");
        return;
    }
    ESP_ERROR_CHECK(consola_iniciar(al_recibir_tecla));
    xTaskCreate(tarea_prueba, "prueba_luz", PILA_BYTES, NULL, PRIORIDAD, NULL);
}

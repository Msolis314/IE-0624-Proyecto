/*
 * bus_sw.c
 *
 * Maestro I2C por software en drenaje abierto: poner un 1 suelta la línea
 * y la pull-up la sube. Va a unos 80 kHz; leer el giroscopio ocupa la CPU
 * menos de 1 ms. Si otra tarea interrumpe una transacción, solo se alarga
 * un ciclo de reloj, lo que I2C permite.
 */

#include "bus_sw.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

#include "config_pines.h"

static const char *TAG = "bus_sw";

#define SDA               PIN_MPU_SDA
#define SCL               PIN_MPU_SCL
#define MEDIO_PERIODO_US  5
#define ESPERA_SCL_US     1000    /* máximo que se espera a que SCL suba */

static bool s_listo = false;

static void medio(void) { esp_rom_delay_us(MEDIO_PERIODO_US); }

/* Suelta SCL y espera a que suba; false si algo lo mantiene en bajo */
static bool subir_scl(void)
{
    gpio_set_level(SCL, 1);
    for (int t = 0; t < ESPERA_SCL_US; t++) {
        if (gpio_get_level(SCL)) {
            medio();
            return true;
        }
        esp_rom_delay_us(1);
    }
    return false;
}

/* También sirve de inicio repetido: SCL queda en bajo después de cada byte */
static bool inicio(void)
{
    gpio_set_level(SDA, 1);
    medio();
    if (!subir_scl() || !gpio_get_level(SDA)) {
        return false;
    }
    gpio_set_level(SDA, 0);
    medio();
    gpio_set_level(SCL, 0);
    return true;
}

static void parada(void)
{
    gpio_set_level(SCL, 0);
    gpio_set_level(SDA, 0);
    medio();
    subir_scl();
    gpio_set_level(SDA, 1);
    medio();
}

/* Envía un bit y devuelve en *leido el nivel de SDA con SCL en alto */
static bool bit_io(int valor, int *leido)
{
    gpio_set_level(SDA, valor);
    medio();
    if (!subir_scl()) {
        return false;
    }
    *leido = gpio_get_level(SDA);
    gpio_set_level(SCL, 0);
    return true;
}

/* ESP_ERR_INVALID_RESPONSE si nadie dio ACK */
static esp_err_t enviar(uint8_t b)
{
    int nivel;
    for (int i = 7; i >= 0; i--) {
        if (!bit_io((b >> i) & 1, &nivel)) {
            return ESP_ERR_TIMEOUT;
        }
    }
    if (!bit_io(1, &nivel)) {
        return ESP_ERR_TIMEOUT;
    }
    return nivel == 0 ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t recibir(uint8_t *b, bool ultimo)
{
    int nivel;
    uint8_t v = 0;
    for (int i = 0; i < 8; i++) {
        if (!bit_io(1, &nivel)) {
            return ESP_ERR_TIMEOUT;
        }
        v = (uint8_t)((v << 1) | nivel);
    }
    *b = v;
    return bit_io(ultimo ? 1 : 0, &nivel) ? ESP_OK : ESP_ERR_TIMEOUT;
}

static esp_err_t iniciar_y_enviar(uint8_t b)
{
    return inicio() ? enviar(b) : ESP_ERR_INVALID_STATE;
}

esp_err_t bus_sw_iniciar(void)
{
    if (s_listo) {
        return ESP_OK;
    }
    gpio_set_level(SDA, 1);
    gpio_set_level(SCL, 1);
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << SDA) | (1ULL << SCL),
        .mode         = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en   = CONFIG_JUNIOR_I2C_PULLUP_INTERNO ? GPIO_PULLUP_ENABLE
                                                         : GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&cfg), TAG, "configurar pines");
    s_listo = true;
    bus_sw_reiniciar();

    ESP_LOGI(TAG, "I2C por software en SDA %d, SCL %d (reposo: SDA %d SCL %d, se espera 1 1)",
             SDA, SCL, gpio_get_level(SDA), gpio_get_level(SCL));
    return ESP_OK;
}

void bus_sw_reiniciar(void)
{
    if (!s_listo) {
        return;
    }
    /* Hasta 9 pulsos de reloj para que termine un byte a medias */
    gpio_set_level(SDA, 1);
    for (int i = 0; i < 9; i++) {
        gpio_set_level(SCL, 0);
        medio();
        if (!subir_scl()) {
            break;
        }
        if (gpio_get_level(SDA)) {
            break;
        }
    }
    parada();
}

bool bus_sw_responde(uint8_t direccion)
{
    if (!s_listo) {
        return false;
    }
    const bool ack = iniciar_y_enviar((uint8_t)(direccion << 1)) == ESP_OK;
    parada();
    return ack;
}

esp_err_t bus_sw_escribir(uint8_t direccion, uint8_t reg, uint8_t valor)
{
    if (!s_listo) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = iniciar_y_enviar((uint8_t)(direccion << 1));
    if (err == ESP_OK) err = enviar(reg);
    if (err == ESP_OK) err = enviar(valor);
    parada();
    return err;
}

esp_err_t bus_sw_leer(uint8_t direccion, uint8_t reg, uint8_t *datos, size_t n)
{
    if (!s_listo) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = iniciar_y_enviar((uint8_t)(direccion << 1));
    if (err == ESP_OK) err = enviar(reg);
    if (err == ESP_OK) err = iniciar_y_enviar((uint8_t)((direccion << 1) | 1));
    for (size_t i = 0; i < n && err == ESP_OK; i++) {
        err = recibir(&datos[i], i + 1 == n);
    }
    parada();
    return err;
}

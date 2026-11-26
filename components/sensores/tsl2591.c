/*
 * tsl2591.c
 *
 * Registros según la hoja de datos del TSL2591. Cada acceso lleva el bit
 * de comando (0x80) y "transacción normal" (0x20) en el byte de registro.
 * La fórmula de lux es la de la biblioteca de Adafruit para este sensor.
 */

#include "tsl2591.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "tsl2591";

#define CMD                 0xA0
#define REG_ENABLE          0x00
#define REG_CONFIG          0x01
#define REG_ID              0x12
#define REG_STATUS          0x13
#define REG_C0DATAL         0x14

#define ENABLE_PON          0x01
#define ENABLE_AEN          0x02
#define STATUS_AVALID       0x01
#define ID_ESPERADO         0x50

#define ATIME_100MS         0x00
#define TIEMPO_INTEGRACION_MS  100.0f

/* Máximo del ADC con 100 ms de integración (con 200 ms o más es 65535) */
#define CUENTA_MAXIMA       36863
#define UMBRAL_BAJAR        (CUENTA_MAXIMA * 8 / 10)   /* cerca de saturar */
#define UMBRAL_SUBIR        (CUENTA_MAXIMA * 3 / 100)  /* muy poca señal */
#define LUX_DF              408.0f

#define GANANCIA_BAJA       0
#define GANANCIA_MEDIA      1
#define GANANCIA_MAXIMA     3

static const float FACTOR_GANANCIA[] = { 1.0f, 25.0f, 428.0f, 9876.0f };

static esp_err_t aplicar_ganancia(tsl2591_t *s, uint8_t ganancia)
{
    /* Apagar AEN, cambiar la configuración y volver a encender reinicia la
     * integración, para que la próxima lectura sea toda con la ganancia nueva */
    ESP_RETURN_ON_ERROR(bus_escribir(s->disp, CMD | REG_ENABLE, ENABLE_PON), TAG, "enable");
    ESP_RETURN_ON_ERROR(bus_escribir(s->disp, CMD | REG_CONFIG,
                                     (uint8_t)((ganancia << 4) | ATIME_100MS)), TAG, "config");
    ESP_RETURN_ON_ERROR(bus_escribir(s->disp, CMD | REG_ENABLE, ENABLE_PON | ENABLE_AEN),
                        TAG, "enable");
    s->ganancia  = ganancia;
    s->descartar = true;
    return ESP_OK;
}

esp_err_t tsl2591_iniciar(tsl2591_t *s, bus_i2c_t bus)
{
    ESP_RETURN_ON_FALSE(s != NULL, ESP_ERR_INVALID_ARG, TAG, "sin sensor");
    ESP_RETURN_ON_FALSE(bus_responde(bus, TSL2591_DIRECCION), ESP_ERR_NOT_FOUND, TAG,
                        "no responde en 0x%02X del bus %d", TSL2591_DIRECCION, bus);

    if (s->disp == NULL || s->bus != bus) {
        s->bus  = bus;
        s->disp = NULL;
        ESP_RETURN_ON_ERROR(bus_agregar(bus, TSL2591_DIRECCION, &s->disp), TAG, "agregar");
    }

    uint8_t id = 0;
    ESP_RETURN_ON_ERROR(bus_leer(s->disp, CMD | REG_ID, &id, 1), TAG, "leer ID");
    ESP_RETURN_ON_FALSE(id == ID_ESPERADO, ESP_ERR_INVALID_RESPONSE, TAG,
                        "bus %d: ID 0x%02X, se esperaba 0x%02X", bus, id, ID_ESPERADO);

    s->automatica = true;
    ESP_RETURN_ON_ERROR(aplicar_ganancia(s, GANANCIA_MEDIA), TAG, "configurar");
    ESP_LOGI(TAG, "bus %d: listo (ID 0x%02X, integración de 100 ms)", bus, id);
    return ESP_OK;
}

static float calcular_lux(uint16_t ch0, uint16_t ch1, uint8_t ganancia)
{
    if (ch0 == 0) {
        return 0.0f;
    }
    const float cpl = (TIEMPO_INTEGRACION_MS * FACTOR_GANANCIA[ganancia]) / LUX_DF;
    const float c0 = (float)ch0;
    const float c1 = (float)ch1;
    float lux = (c0 - c1) * (1.0f - c1 / c0) / cpl;
    return (lux > 0.0f) ? lux : 0.0f;
}

esp_err_t tsl2591_leer(tsl2591_t *s, tsl2591_lectura_t *l)
{
    ESP_RETURN_ON_FALSE(s != NULL && s->disp != NULL && l != NULL, ESP_ERR_INVALID_STATE,
                        TAG, "sin iniciar");
    l->nueva = false;

    uint8_t estado = 0;
    ESP_RETURN_ON_ERROR(bus_leer(s->disp, CMD | REG_STATUS, &estado, 1), TAG, "estado");
    if ((estado & STATUS_AVALID) == 0) {
        return ESP_OK;                       /* todavía no termina la integración */
    }

    uint8_t buf[4];
    ESP_RETURN_ON_ERROR(bus_leer(s->disp, CMD | REG_C0DATAL, buf, sizeof(buf)), TAG, "datos");
    const uint16_t ch0 = (uint16_t)(buf[0] | (buf[1] << 8));
    const uint16_t ch1 = (uint16_t)(buf[2] | (buf[3] << 8));

    if (s->descartar) {
        s->descartar = false;                /* primera lectura tras cambiar la ganancia */
        return ESP_OK;
    }

    const uint8_t ganancia = s->ganancia;
    const bool cerca_saturacion = (ch0 >= UMBRAL_BAJAR) || (ch1 >= UMBRAL_BAJAR);

    l->ch0      = ch0;
    l->ch1      = ch1;
    l->ganancia = ganancia;
    l->lux      = calcular_lux(ch0, ch1, ganancia);
    l->saturado = cerca_saturacion && (ganancia == GANANCIA_BAJA || !s->automatica);
    l->nueva    = true;

    if (!s->automatica) {
        return ESP_OK;
    }

    /* Ajuste de ganancia para la próxima lectura. Entre ganancias el factor
     * es de 17 a 25, así que los umbrales no oscilan. */
    if (cerca_saturacion && ganancia > GANANCIA_BAJA) {
        /* Esta lectura puede estar recortada: se entrega como no válida */
        l->nueva = false;
        ESP_RETURN_ON_ERROR(aplicar_ganancia(s, ganancia - 1), TAG, "bajar ganancia");
    } else if (ch0 < UMBRAL_SUBIR && ganancia < GANANCIA_MAXIMA) {
        ESP_RETURN_ON_ERROR(aplicar_ganancia(s, ganancia + 1), TAG, "subir ganancia");
    }
    return ESP_OK;
}

esp_err_t tsl2591_fijar_ganancia(tsl2591_t *s, int ganancia)
{
    ESP_RETURN_ON_FALSE(s != NULL && s->disp != NULL, ESP_ERR_INVALID_STATE, TAG, "sin iniciar");
    ESP_RETURN_ON_FALSE(ganancia >= -1 && ganancia <= GANANCIA_MAXIMA, ESP_ERR_INVALID_ARG,
                        TAG, "ganancia %d", ganancia);
    if (ganancia < 0) {
        s->automatica = true;
        return ESP_OK;
    }
    s->automatica = false;
    return aplicar_ganancia(s, (uint8_t)ganancia);
}

esp_err_t tsl2591_leer_registros(tsl2591_t *s, tsl2591_registros_t *r)
{
    ESP_RETURN_ON_FALSE(s != NULL && s->disp != NULL && r != NULL, ESP_ERR_INVALID_STATE,
                        TAG, "sin iniciar");
    ESP_RETURN_ON_ERROR(bus_leer(s->disp, CMD | REG_ENABLE, &r->enable, 1), TAG, "enable");
    ESP_RETURN_ON_ERROR(bus_leer(s->disp, CMD | REG_CONFIG, &r->config, 1), TAG, "config");
    ESP_RETURN_ON_ERROR(bus_leer(s->disp, CMD | REG_ID,     &r->id,     1), TAG, "id");
    ESP_RETURN_ON_ERROR(bus_leer(s->disp, CMD | REG_STATUS, &r->status, 1), TAG, "status");
    return ESP_OK;
}

/*
 * bus_i2c.c
 *
 * Buses I2C con el driver nuevo de ESP-IDF (driver/i2c_master.h).
 * La ESP32-S3 tiene dos controladores I2C: uno por bus.
 * Los ejemplos con i2c_driver_install() son de la API vieja.
 */

#include "bus_i2c.h"

#include "esp_check.h"
#include "esp_log.h"

#include "config_pines.h"

static const char *TAG = "bus_i2c";

#define TIEMPO_ESPERA_MS  20

static const int PIN_SDA[BUS_I2C_CANTIDAD] = { PIN_I2C_SDA, PIN_I2C2_SDA };
static const int PIN_SCL[BUS_I2C_CANTIDAD] = { PIN_I2C_SCL, PIN_I2C2_SCL };

static i2c_master_bus_handle_t s_bus[BUS_I2C_CANTIDAD] = { NULL };

static bool valido(bus_i2c_t bus)
{
    return bus >= BUS_I2C_0 && bus < BUS_I2C_CANTIDAD;
}

esp_err_t bus_iniciar(bus_i2c_t bus)
{
    ESP_RETURN_ON_FALSE(valido(bus), ESP_ERR_INVALID_ARG, TAG, "bus %d", bus);
    if (s_bus[bus] != NULL) {
        return ESP_OK;
    }

    i2c_master_bus_config_t cfg = {
        .i2c_port          = (i2c_port_num_t)bus,
        .sda_io_num        = PIN_SDA[bus],
        .scl_io_num        = PIN_SCL[bus],
        .clk_source        = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = CONFIG_JUNIOR_I2C_PULLUP_INTERNO,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&cfg, &s_bus[bus]), TAG,
                        "no se pudo crear el bus I2C %d", bus);

    ESP_LOGI(TAG, "bus I2C %d en SDA %d, SCL %d, %d Hz", bus, PIN_SDA[bus], PIN_SCL[bus],
             CONFIG_JUNIOR_I2C_FRECUENCIA_HZ);
    return ESP_OK;
}

esp_err_t bus_agregar(bus_i2c_t bus, uint8_t direccion, i2c_master_dev_handle_t *disp)
{
    ESP_RETURN_ON_FALSE(valido(bus) && s_bus[bus] != NULL, ESP_ERR_INVALID_STATE, TAG,
                        "bus %d sin iniciar", bus);

    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = direccion,
        .scl_speed_hz    = CONFIG_JUNIOR_I2C_FRECUENCIA_HZ,
    };
    return i2c_master_bus_add_device(s_bus[bus], &cfg, disp);
}

bool bus_responde(bus_i2c_t bus, uint8_t direccion)
{
    return valido(bus) && s_bus[bus] != NULL &&
           i2c_master_probe(s_bus[bus], direccion, TIEMPO_ESPERA_MS) == ESP_OK;
}

void bus_reiniciar(bus_i2c_t bus)
{
    if (valido(bus) && s_bus[bus] != NULL) {
        i2c_master_bus_reset(s_bus[bus]);
    }
}

int bus_pin_sda(bus_i2c_t bus) { return valido(bus) ? PIN_SDA[bus] : -1; }
int bus_pin_scl(bus_i2c_t bus) { return valido(bus) ? PIN_SCL[bus] : -1; }

esp_err_t bus_escribir(i2c_master_dev_handle_t disp, uint8_t reg, uint8_t valor)
{
    const uint8_t buf[2] = { reg, valor };
    return i2c_master_transmit(disp, buf, sizeof(buf), TIEMPO_ESPERA_MS);
}

esp_err_t bus_leer(i2c_master_dev_handle_t disp, uint8_t reg, uint8_t *datos, size_t n)
{
    return i2c_master_transmit_receive(disp, &reg, 1, datos, n, TIEMPO_ESPERA_MS);
}

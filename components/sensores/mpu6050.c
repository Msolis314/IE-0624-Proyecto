/*
 * mpu6050.c
 *
 * Solo se usa el giroscopio Z, para el rumbo. El acelerómetro no se usa:
 * integrarlo dos veces para la posición deriva en pocos segundos.
 */

#include "mpu6050.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_check.h"
#include "esp_log.h"

#include "bus_sw.h"

static const char *TAG = "mpu6050";

#define REG_SMPLRT_DIV    0x19
#define REG_CONFIG        0x1A
#define REG_GYRO_CONFIG   0x1B
#define REG_GYRO_ZOUT_H   0x47
#define REG_PWR_MGMT_1    0x6B
#define REG_WHO_AM_I      0x75

#define PWR_RESET         0x80
#define PWR_RELOJ_PLL_X   0x01      /* reloj del giroscopio X: más estable que el interno */
#define DLPF_44HZ         0x03
#define SMPLRT_100HZ      9         /* 1 kHz / (1 + 9) */
#define GYRO_500DPS       0x08
#define LSB_POR_DPS       65.5f

static bool s_iniciado = false;

static const uint8_t DIR = CONFIG_JUNIOR_MPU6050_DIRECCION;

esp_err_t mpu6050_iniciar(uint8_t *id)
{
    ESP_RETURN_ON_FALSE(bus_sw_responde(DIR), ESP_ERR_NOT_FOUND, TAG, "no responde en 0x%02X", DIR);

    uint8_t quien = 0;
    ESP_RETURN_ON_ERROR(bus_sw_leer(DIR, REG_WHO_AM_I, &quien, 1), TAG, "WHO_AM_I");
    if (quien != 0x68) {
        /* Algunos módulos GY-521 traen clones o un MPU-6500 (0x70, 0x72, 0x98).
         * Los registros del giroscopio son los mismos, así que se continúa. */
        ESP_LOGW(TAG, "WHO_AM_I = 0x%02X (se esperaba 0x68); se continúa", quien);
    }
    if (id != NULL) {
        *id = quien;
    }

    ESP_RETURN_ON_ERROR(bus_sw_escribir(DIR, REG_PWR_MGMT_1, PWR_RESET), TAG, "reinicio");
    vTaskDelay(pdMS_TO_TICKS(100));
    ESP_RETURN_ON_ERROR(bus_sw_escribir(DIR, REG_PWR_MGMT_1, PWR_RELOJ_PLL_X), TAG, "reloj");
    ESP_RETURN_ON_ERROR(bus_sw_escribir(DIR, REG_CONFIG, DLPF_44HZ), TAG, "filtro");
    ESP_RETURN_ON_ERROR(bus_sw_escribir(DIR, REG_SMPLRT_DIV, SMPLRT_100HZ), TAG, "muestreo");
    ESP_RETURN_ON_ERROR(bus_sw_escribir(DIR, REG_GYRO_CONFIG, GYRO_500DPS), TAG, "escala");
    vTaskDelay(pdMS_TO_TICKS(50));

    ESP_LOGI(TAG, "listo en 0x%02X (±500 °/s, filtro de 44 Hz)", DIR);
    s_iniciado = true;
    return ESP_OK;
}

esp_err_t mpu6050_leer_giro_z(float *dps)
{
    ESP_RETURN_ON_FALSE(s_iniciado && dps != NULL, ESP_ERR_INVALID_STATE, TAG, "sin iniciar");

    uint8_t buf[2];
    ESP_RETURN_ON_ERROR(bus_sw_leer(DIR, REG_GYRO_ZOUT_H, buf, sizeof(buf)), TAG, "giro Z");
    const int16_t crudo = (int16_t)((buf[0] << 8) | buf[1]);
    *dps = (float)crudo / LSB_POR_DPS;
    return ESP_OK;
}

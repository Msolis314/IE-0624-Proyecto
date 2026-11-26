# bus_i2c.h, bus_sw.h, tsl2591.h y mpu6050.h son públicos para los
# programas de prueba (main/prueba_luz.c y main/prueba_giro.c); por eso
# esp_driver_i2c va en REQUIRES (aparece en un encabezado público).
idf_component_register(
    SRCS "sensores.c" "bus_i2c.c" "bus_sw.c" "tsl2591.c" "mpu6050.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES esp_driver_i2c
    PRIV_REQUIRES config esp_timer esp_driver_gpio
)

# El programa normal es main.c (con giroscopio). En su lugar se compilan:
#   make fm-sin-giro (-DSIN_GIRO=ON)    main_sin_giro.c versión sin giroscopio
#   make prueba-pwm  (-DPRUEBA_PWM=ON)  prueba_pwm.c  osciloscopio del PWM
#   make prueba-luz  (-DPRUEBA_LUZ=ON)  prueba_luz.c  comunicación del TSL2591
#   make prueba-giro (-DPRUEBA_GIRO=ON) prueba_giro.c giroscopio MPU-6050
if(SIN_GIRO)
    set(fuentes "main_sin_giro.c")
elseif(PRUEBA_PWM)
    set(fuentes "prueba_pwm.c")
elseif(PRUEBA_LUZ)
    set(fuentes "prueba_luz.c")
elseif(PRUEBA_GIRO)
    set(fuentes "prueba_giro.c")
else()
    set(fuentes "main.c")
endif()

# Los requisitos NO pueden depender de PRUEBA_PWM: ESP-IDF los lee en una
# primera pasada en la que las variables -D todavía no existen. Por eso se
# declaran los de ambos programas; lo que uno no usa no se enlaza.
idf_component_register(
    SRCS ${fuentes}
    INCLUDE_DIRS "."
    PRIV_REQUIRES config motores consola estado control red sensores
                  nvs_flash esp_driver_ledc esp_driver_gpio esp_timer
)

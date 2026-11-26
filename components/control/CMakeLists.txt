# Con giroscopio (make fm) se compila modo_luz.c; sin giroscopio
# (make fm-sin-giro, -DSIN_GIRO=ON) se compila modo_luz_sin_giro.c en su
# lugar. Los dos implementan modo_luz.h.
if(SIN_GIRO)
    set(modo_luz "modo_luz_sin_giro.c")
else()
    set(modo_luz "modo_luz.c")
endif()

idf_component_register(
    SRCS "control.c" ${modo_luz} "modo_luz_comun.c" "odometria.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    PRIV_REQUIRES estado motores config sensores esp_timer
)

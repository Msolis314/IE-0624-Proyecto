cmake_minimum_required(VERSION 3.22)
 
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
 
# En la prueba del osciloscopio se permite el rango completo de 0 a 100 %
if(PRUEBA_PWM)
    idf_build_set_property(COMPILE_DEFINITIONS "MOTOR_LIMITE_PORCENTAJE=100.0f" APPEND)
endif()

# Versión sin giroscopio (make fm-sin-giro): no usa el MPU-6050. El modo
# luz se guía solo con la diferencia entre los sensores de luz y la
# aplicación web no muestra rumbo ni mapa. JUNIOR_SIN_GIRO llega a todos
# los componentes.
if(SIN_GIRO)
    idf_build_set_property(COMPILE_DEFINITIONS "JUNIOR_SIN_GIRO=1" APPEND)
endif()

project(IE-0624-Proyecto)
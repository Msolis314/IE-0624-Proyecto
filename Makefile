# Makefile envoltorio para ESP-IDF (idf.py)
# Proyecto: control inalámbrico y seguimiento de luz, plataforma Junior
#
# Uso:
#   make                 compila
#   make flash           compila y flashea
#   make monitor         abre el monitor serial (salir con Ctrl+])
#   make fm              flashea y abre el monitor
#   make menuconfig      configuración del proyecto
#   make prueba-pwm      compila y flashea la prueba del osciloscopio
#   make prueba-luz      compila y flashea la prueba del sensor de luz
#   make prueba-giro     compila y flashea la prueba del giroscopio
#   make build-sin-giro  compila la versión sin giroscopio (en build_sin_giro/)
#   make fm-sin-giro     compila, flashea y abre el monitor de la versión sin giroscopio
#   make PORT=/dev/ttyUSB0 flash   usar otro puerto

SHELL := /bin/bash

# --- Configuración -------------------------------------------------------
IDF_VERSION  ?= v6.1
IDF_ACTIVATE ?= $(HOME)/.espressif/tools/activate_idf_$(IDF_VERSION).sh
TARGET       ?= esp32s3
PORT         ?= /dev/ttyACM0
BAUD         ?= 921600

# Si el entorno ya está activado (IDF_PATH definido) se usa directamente;
# si no, se activa en cada receta. Cada línea de una receta corre en su
# propio shell, por eso el source va en la misma línea que idf.py.
ifdef IDF_PATH
  IDF := idf.py
else
  IDF := source "$(IDF_ACTIVATE)" > /dev/null && idf.py
endif

# Cada prueba y la versión sin giroscopio se compilan en su propia carpeta,
# para no mezclarlas con la compilación normal en build/
BUILD_PWM    := build_pwm
BUILD_LUZ    := build_luz
BUILD_GIRO   := build_giro
BUILD_SG     := build_sin_giro

.PHONY: all build flash monitor fm menuconfig size clean fullclean erase set-target check-env help prueba-pwm prueba-luz prueba-giro build-sin-giro fm-sin-giro

all: build

build: check-env
	$(IDF) build

flash: check-env
	$(IDF) -p $(PORT) -b $(BAUD) flash

monitor: check-env
	$(IDF) -p $(PORT) monitor

fm: check-env
	$(IDF) -p $(PORT) -b $(BAUD) flash monitor

menuconfig: check-env
	$(IDF) menuconfig

size: check-env
	$(IDF) size

set-target: check-env
	$(IDF) set-target $(TARGET)

clean: check-env
	$(IDF) clean

fullclean: check-env
	$(IDF) fullclean

erase: check-env
	$(IDF) -p $(PORT) erase-flash

prueba-pwm: check-env
	$(IDF) -B $(BUILD_PWM) -DPRUEBA_PWM=ON -p $(PORT) -b $(BAUD) flash monitor

prueba-luz: check-env
	$(IDF) -B $(BUILD_LUZ) -DPRUEBA_LUZ=ON -p $(PORT) -b $(BAUD) flash monitor

build-sin-giro: check-env
	$(IDF) -B $(BUILD_SG) -DSIN_GIRO=ON build

fm-sin-giro: check-env
	$(IDF) -B $(BUILD_SG) -DSIN_GIRO=ON -p $(PORT) -b $(BAUD) flash monitor

prueba-giro: check-env
	$(IDF) -B $(BUILD_GIRO) -DPRUEBA_GIRO=ON -p $(PORT) -b $(BAUD) flash monitor

check-env:
ifndef IDF_PATH
	@test -f "$(IDF_ACTIVATE)" || { \
	  echo "No se encontro $(IDF_ACTIVATE)."; \
	  echo "Ajuste IDF_VERSION o IDF_ACTIVATE, o active el entorno antes de llamar a make."; \
	  exit 1; }
endif

help:
	@grep -E '^#   make' $(MAKEFILE_LIST) | sed 's/^#   //'
# Plataforma Junior: movilidad con ESP32-S3

Proyecto del curso IE0624 Laboratorio de Microcontroladores (II-2026), Universidad de Costa Rica.

Una ESP32-S3 controla los dos motores DC de la plataforma de la microrred fotovoltaica Junior, usando dos puentes H BTS7960. La plataforma se maneja por WiFi desde una aplicación web que sirve la propia ESP32. En el modo luz, dos sensores TSL2591, uno a cada lado, le permiten buscar la zona con más luz y estacionarse ahí. La aplicación muestra en tiempo real la luz de cada sensor, el rumbo del giroscopio y la posición estimada desde el punto de partida (0, 0), con el recorrido dibujado.

| Fase | Contenido | Estado |
|---|---|---|
| 1 | PWM de 20 kHz, rampa, paro y consola de pruebas | Completa |
| 2 | Punto de acceso WiFi, WebSocket y aplicación web | Completa |
| 3 | Telemetría: luz, rumbo, posición estimada y estado del modo luz en la aplicación | Implementada; falta calibrar en la plataforma ([docs/calibracion.md](docs/calibracion.md)) |
| 4 | Sensores I2C: dos TSL2591 y MPU-6050 | Completa |
| 5 | Modo luz: buscar y estacionarse | Implementado; pendiente de probar en la plataforma |
| 6 | Versión sin giroscopio (`make fm-sin-giro`) | Implementada; falta calibrar la media vuelta ([docs/calibracion.md](docs/calibracion.md#versión-sin-giroscopio)) |

### Dos versiones del firmware

El proyecto compila dos versiones, cada una con su `main`, su modo luz y su aplicación web:

| | Con giroscopio | Sin giroscopio |
|---|---|---|
| Comando | `make fm` | `make fm-sin-giro` |
| Carpeta de compilación | `build/` | `build_sin_giro/` |
| Programa principal | `main/main.c` | `main/main_sin_giro.c` |
| Modo luz | `modo_luz.c`: barrido de 360° y rumbo objetivo | `modo_luz_sin_giro.c`: compara frente y atrás, gira por pulsos hacia el lado con más luz |
| Aplicación web | `web/`: luz, brújula, mapa del recorrido y calibrar | `web_sin_giro/`: luz y distancia recorrida |
| Telemetría | rumbo, posición (x, y), distancia | distancia y velocidad (`"imu":null`, `"giro":false`) |
| MPU-6050 | se inicia y se calibra al arrancar | no se inicia (no hace falta conectarlo) |
| Tecla `g` y `CALIBRAR` | recalibra el giroscopio | no existen / se rechazan |
| Tecla `o` y `POS CERO` | posición a (0, 0) y rumbo a 0° | distancia a 0 |

Las dos comparten todo lo demás (motores, control, sensores de luz, red, protocolo). Las diferencias en el código compartido están marcadas con `#ifdef JUNIOR_SIN_GIRO`, que el `CMakeLists.txt` raíz define para todos los componentes cuando se compila con `-DSIN_GIRO=ON`. Como cada versión compila en su propia carpeta y comparten el mismo `sdkconfig`, se puede pasar de una a otra sin `fullclean`.

### Contenido del README

| Sección | Para qué |
|---|---|
| [Inicio rápido](#inicio-rápido-compilar-instalar-y-usar) | Compilar, flashear y usar la plataforma, paso a paso |
| [1. Conexiones](#1-conexiones) | Pines, puentes H, sensores y alimentación |
| [2. Entorno de desarrollo](#2-entorno-de-desarrollo) | Instalación de ESP-IDF y comandos del `Makefile` |
| [3. Pruebas](#3-pruebas) | Pruebas en la placa y en la computadora |
| [4. Estructura del repositorio](#4-estructura-del-repositorio) | Qué hay en cada carpeta y cómo se comunican los módulos |

---

## Inicio rápido: compilar, instalar y usar

Requisitos: una computadora con Linux (probado en Ubuntu), una ESP32-S3 con 16 MB de flash y PSRAM octal, un cable USB conectado al puerto **USB nativo** de la placa, y el hardware conectado como se indica en la [sección 1](#1-conexiones).

**1. Instalar ESP-IDF v6.1** (una sola vez; detalles en la [sección 2](#2-entorno-de-desarrollo)):

```bash
sudo apt install eim
eim install -i v6.1
sudo usermod -aG dialout $USER     # luego cerrar y abrir la sesión
```

**2. Descomprimir el proyecto** (si se usa el archivo de la entrega en lugar del repositorio):

```bash
tar -xzf datos_II-2026_3.tar.gz
cd IE-0624-Proyecto
```

**3. Compilar y flashear.** La primera vez hay que fijar el chip:

```bash
make set-target
make fm                 # versión con giroscopio
# o bien
make fm-sin-giro        # versión sin giroscopio (no necesita el MPU-6050)
```

`make fm` compila, flashea por `/dev/ttyACM0` y abre el monitor serial. Si la placa aparece en otro puerto: `make PORT=/dev/ttyUSB0 fm`. Para salir del monitor: `Ctrl+]`.

**4. Usar la plataforma.**

1. Encender la plataforma **quieta**: el giroscopio se calibra durante los primeros 2 s.
2. Conectar el teléfono o la laptop a la red WiFi **Junior-ESP32**, contraseña **junior2026**.
3. Abrir `http://192.168.4.1` en el navegador. El indicador debe decir "Conectado".
4. Presionar **Reanudar** (el sistema arranca con los puentes H deshabilitados).
5. Manejar con los botones de dirección (se mueve mientras se mantienen presionados) o, en una laptop, con `W A S D` o las flechas.
6. Presionar **Modo luz** para que la plataforma busque la zona con más luz y se estacione ahí. **Manual** lo cancela.
7. **Paro** (o la barra espaciadora) detiene los motores de inmediato.

También se puede manejar desde el monitor serial, con las teclas de la [sección 3.2](#32-prueba-de-banco-con-los-motores-a-12-v-make-fm) (`r` reanudar, `w a s d` mover, `p` paro, `l` modo luz, `i` estado, `?` ayuda). La aplicación web y la telemetría se describen en la [sección 3.3](#33-prueba-de-la-aplicación-web-make-fm) y el modo luz en la [sección 3.5](#35-modo-luz-make-fm).

**5. Pruebas en la computadora (opcional).** No necesitan la placa, solo `gcc`; los comandos están en las secciones [3.6](#36-prueba-del-modo-luz-en-la-computadora), [3.7](#37-odometría-make-fm) y [3.8](#38-prueba-del-protocolo-en-la-computadora). Cada una debe terminar con `Todo bien`.

**6. Calibración (opcional).** Los parámetros de la odometría y del modo luz sin giroscopio se calibran en la plataforma con [docs/calibracion.md](docs/calibracion.md) y los programas de `tools/` (necesitan Python 3).

---

## 1. Conexiones

### 1.1 Pines de la ESP32-S3

| Señal | GPIO | Va a |
|---|---|---|
| Motor izquierdo RPWM | 4 | RPWM del BTS7960 izquierdo |
| Motor izquierdo LPWM | 5 | LPWM del BTS7960 izquierdo |
| Motor izquierdo EN | 6 | R_EN y L_EN del BTS7960 izquierdo, unidos |
| Motor derecho RPWM | 15 | RPWM del BTS7960 derecho |
| Motor derecho LPWM | 16 | LPWM del BTS7960 derecho |
| Motor derecho EN | 17 | R_EN y L_EN del BTS7960 derecho, unidos |
| I2C bus 0, SDA | 8 | SDA del TSL2591 izquierdo |
| I2C bus 0, SCL | 9 | SCL del TSL2591 izquierdo |
| I2C bus 1, SDA | 10 | SDA del TSL2591 derecho |
| I2C bus 1, SCL | 11 | SCL del TSL2591 derecho |
| I2C por software, SDA | 12 | SDA del MPU-6050 |
| I2C por software, SCL | 13 | SCL del MPU-6050 |
| Marcador del osciloscopio | 7 | Punta del osciloscopio (solo en `make prueba-pwm`) |
| GND | GND | GND de ambos BTS7960, de los sensores y negativo de los 12 V |

No usar estos pines para otra cosa:

| GPIO | Motivo |
|---|---|
| 0, 3, 45, 46 | Pines de *strapping*: definen el modo de arranque |
| 19, 20 | USB nativo (programación y consola en `/dev/ttyACM0`) |
| 26 a 37 | Flash y PSRAM octal |
| 43, 44 | UART0 |

### 1.2 Cada módulo BTS7960 (IBT-2)

| Pin del módulo | Conexión |
|---|---|
| RPWM | GPIO de RPWM del motor correspondiente |
| LPWM | GPIO de LPWM del motor correspondiente |
| R_EN y L_EN | Unidos entre sí, al GPIO de EN, con una **resistencia de 10 kΩ de EN a GND** |
| R_IS, L_IS | Sin conectar (no se usa la medición de corriente) |
| VCC | 3.3 V (lógica del módulo) |
| GND | GND común con la ESP32 |
| B+ / B− | +12 V / negativo de la fuente de los motores |
| M+ / M− | Terminales del motor |

Las resistencias pull-down de 10 kΩ en EN son obligatorias. 

**Nivel lógico:** la lógica de los IBT-2 se alimenta con 3.3 V, igual que la ESP32, para que su buffer de entrada (74HC244) reconozca bien los altos. Con VCC a 5 V, los 3.3 V de la ESP32 pueden quedar por debajo del umbral (prueba E1).

Si un motor gira al revés, no hace falta cambiar los cables:  poner su `MOTOR_*_INVERTIDO` en `1`, en `components/config/include/config_pines.h`.

### 1.3 Sensores I2C

El TSL2591 tiene la dirección 0x29 **fija**, así que los dos sensores de luz no pueden compartir un bus. Cada uno va en uno de los dos controladores I2C de la ESP32-S3. El MPU-6050 va aparte, por I2C por software (`bus_sw.c`), para que una falla suya no afecte a los sensores de luz.

| Pin del módulo | TSL2591 izquierdo (bus 0) | TSL2591 derecho (bus 1) | MPU-6050 (software) |
|---|---|---|---|
| VIN / VCC | 3.3 V | 3.3 V | 3.3 V |
| GND | GND | GND | GND |
| SDA | GPIO 8 | GPIO 10 | GPIO 12 |
| SCL | GPIO 9 | GPIO 11 | GPIO 13 |
| INT | Sin conectar | Sin conectar | Sin conectar |
| 3Vo (si lo tiene) | Sin conectar: es una salida | Sin conectar: es una salida | — |
| Dirección | 0x29 | 0x29 | 0x68 (AD0 a GND) o 0x69 (AD0 a 3.3 V) |

- **Pull-up:** cada bus necesita las suyas. La mayoría de los módulos ya las traen (unos 10 kΩ de SDA a VIN). Si no, ponga 4.7 kΩ de SDA a 3.3 V y de SCL a 3.3 V en cada bus. Las internas de la ESP32 quedan activadas solo como respaldo.
- **MPU-6050:** móntelo plano, con el chip hacia arriba y bien fijo. Si al girar a la derecha el rumbo baja, active "Invertir el signo del rumbo" en `make menuconfig` → "Junior: sensores".
- **TSL2591:** uno a cada lado del frente, apuntando hacia adelante y unos 30° a 45° hacia su lado, **inclinados hacia el frente** y no hacia el cielo. Mirando hacia arriba miden casi lo mismo en cualquier rumbo, y el modo luz se estaciona sin moverse ("luz sin dirección dominante"). Una pequeña visera o un tubo corto en cada uno ayuda a que distingan mejor la dirección. Los dos deben quedar a la misma altura y con la misma inclinación.
- Si el izquierdo quedó en el bus 1, no hace falta recablear: active "Intercambiar los sensores de luz" en `make menuconfig` → "Junior: sensores". `make prueba-luz` (tecla `l`) indica si hace falta.

### 1.4 Alimentación

Todo lo que se puede va a 3.3 V. La ESP32 se alimenta desde los 12 V con un regulador, y su salida de 3.3 V alimenta la lógica de los IBT-2 y los sensores, que consumen pocos mA.

```
Fuente 12 V ──┬── B+ BTS7960 izquierdo
              ├── B+ BTS7960 derecho
              └── Regulador ──── ESP32-S3
                                   │ 3.3 V
                                   ├── VCC IBT-2 izquierdo y derecho
                                   ├── VCC TSL2591 izquierdo y derecho
                                   └── VCC MPU-6050

GND común: ESP32, regulador, ambos BTS7960, sensores y negativo de los 12 V
```

Para programar, el USB nativo se puede conectar al mismo tiempo que el regulador. La prueba E4 se repite con el regulador: la ESP32 no debe reiniciarse al arrancar los motores.

---

## 2. Entorno de desarrollo

- ESP-IDF v6.1, instalado con el ESP-IDF Installation Manager (EIM):

  ```bash
  sudo apt install eim
  eim install -i v6.1
  ```

- El `Makefile` activa el entorno solo, con `~/.espressif/tools/activate_idf_v6.1.sh`.
- El usuario debe estar en el grupo `dialout` para acceder al puerto serial: `sudo usermod -aG dialout $USER`, y luego cerrar y abrir la sesión.
- La placa aparece como `/dev/ttyACM0`.

### Primera compilación (o después de cambiar `sdkconfig.defaults`)

```bash
rm -f sdkconfig sdkconfig.old
make fullclean
make set-target
make fm
```

`sdkconfig.defaults` solo se aplica cuando no existe `sdkconfig`. Si se cambia y no se borra `sdkconfig`, la compilación sigue usando la configuración vieja.

### Comandos del Makefile

| Comando | Acción |
|---|---|
| `make` | Compila |
| `make flash` | Compila y flashea |
| `make monitor` | Abre el monitor serial |
| `make fm` | Flashea y abre el monitor |
| `make prueba-pwm` | Compila y flashea la prueba del osciloscopio (en `build_pwm/`) |
| `make prueba-luz` | Compila y flashea la prueba del sensor de luz (en `build_luz/`) |
| `make prueba-giro` | Compila y flashea la prueba del giroscopio (en `build_giro/`) |
| `make fm-sin-giro` | Compila, flashea y abre el monitor de la **versión sin giroscopio** (en `build_sin_giro/`) |
| `make build-sin-giro` | Solo compila la versión sin giroscopio |
| `make set-target` | Fija el chip `esp32s3` |
| `make menuconfig` | Configuración (menús "Junior: red WiFi", "Junior: sensores", "Junior: odometría" y "Junior: modo luz sin giroscopio") |
| `make size` | Tamaño del firmware |
| `make clean` / `make fullclean` | Borra la compilación |
| `make erase` | Borra toda la flash |
| `make help` | Lista los comandos |

Se puede cambiar el puerto o la velocidad: `make PORT=/dev/ttyUSB0 BAUD=460800 fm`.

Para salir del monitor: `Ctrl+]`, o `Ctrl+T` y luego `Ctrl+X`.

---

## 3. Pruebas

 La evidencia de cada prueba se guarda en `docs/pruebas/AAAA-MM-DD_<ID>`.

### 3.1 Prueba del PWM con osciloscopio (`make prueba-pwm`)

```bash
make prueba-pwm
```

Este programa reemplaza a `main.c`: se compila en `build_pwm/` y sube el límite de velocidad a 100 %. Al arrancar, el log debe indicar un límite de 100 %. **No conecte los 12 V de los motores:** la medición se hace directamente en los GPIO.

| Tecla | Acción |
|---|---|
| `0` a `9` | Nivel de 0 % a 90 % |
| `m` | Nivel de 100 % |
| `n` | Invertir el sentido |
| `c` | Alternar el sentido cada 1.5 s (encender o apagar) |
| `t` | Marcador en GPIO 7 en cada ciclo de control (onda de 40 ms) |
| `p` | Paro de seguridad |
| `r` | Rehabilitar los puentes |
| `i` | Reportar el duty actual |
| `?` | Ayuda |

El marcador en GPIO 7 sube justo antes de cada comando. Hay que dispararle el osciloscopio para medir latencias.

| Medición | Cómo | Valor esperado |
|---|---|---|
| Frecuencia (M3) | Cualquier nivel | 20 kHz (periodo de 50 µs) |
| Ciclo de trabajo (M4) | Teclas `1`, `2`, `5`, `7` | 5, 10, 25 y 35 µs en alto |
| Extremos (M5) | Teclas `0` y `m` | Bajo constante / alto constante |
| Exclusión RPWM/LPWM (M6) | Tecla `c`, dos canales | Nunca están los dos en alto a la vez |
| Rampa (M7) | Filtro RC de 10 kΩ y 100 nF, 100 ms/div, de `0` a `m` | 500 ms |
| Latencia del paro (S3) | Tecla `p`, disparo en el marcador | EN y PWM en 0 en ≤ 21 ms |
| Periodo del lazo (M10) | Tecla `t`, persistencia | Onda cuadrada de 40 ms |
| Arranque sin pulsos (S1) | Disparo único en EN y PWM, presionar RESET | Ningún pulso |

### 3.2 Prueba de banco con los motores a 12 V (`make fm`)

Antes de empezar: ruedas en el aire, mano cerca del corte de los 12 V y `MOTOR_LIMITE_PORCENTAJE` en 40.

```bash
make fm
```

Las teclas se escriben directamente en el monitor, sin Enter:

| Tecla | Acción |
|---|---|
| `w` / `s` | Adelante / atrás |
| `a` / `d` | Girar en el sitio a la izquierda / derecha |
| `x` | Alto suave, con rampa |
| `p` | Paro de seguridad: inmediato, deshabilita los puentes |
| `r` | Reanudar (habilitar los puentes) |
| `+` / `-` | Velocidad base ±10 % (arranca en 30 %) |
| `]` / `[` | Velocidad base ±1 % (para medir la zona muerta) |
| `l` | Modo luz: buscar la zona con más luz y estacionarse |
| `m` | Modo manual (cancela el modo luz) |
| `g` | Recalibrar el giroscopio (con la plataforma quieta; se rechaza si se mueve) |
| `o` | Posición a (0, 0) y rumbo a 0° |
| `i` | Estado actual: sensores de luz, d, rumbo, posición estimada y pila libre |
| `?` | Ayuda |

El sistema arranca con los puentes deshabilitados, así que hay que presionar `r` antes de moverlo. Los movimientos que se ordenan desde la consola no tienen timeout.

Qué revisar:

1. Con `r` y luego `w`, ambas ruedas giran hacia adelante (M11).
2. Con `a` y `d`, la plataforma gira hacia el lado correcto (M12).
3. Al cambiar varias veces entre `w` y `s`, la transición es suave y no hay `rst:` ni `Brownout` en el log (M13).
4. Con `w` y luego `p`, se detiene de inmediato, y `w` no hace nada hasta presionar `r` (S3, S4).
5. Con `+` varias veces, nunca supera el 40 % (M9).

### 3.3 Prueba de la aplicación web (`make fm`)

1. Flashear con `make fm`. En el log debe aparecer `red "Junior-ESP32" lista`.
2. Conectar el teléfono o la laptop a la red **Junior-ESP32**, con la contraseña **junior2026**.
3. Abrir `http://192.168.4.1`. El indicador de la esquina debe decir "Conectado".
4. Presionar **Reanudar** y mantener presionado un botón de dirección.

Desde una laptop también se puede usar el teclado: `W A S D` o las flechas para moverse, `X` para el alto, `P` o la barra espaciadora para el paro, `R` para reanudar, `+` / `−` para la velocidad, `L` modo luz, `M` manual, `O` reiniciar la posición y `G` calibrar el giroscopio.

La aplicación muestra, debajo de los controles:

- **Modo luz:** la fase (barrido, orientándose, avanzando, estacionada), los tramos, la luz de referencia y el rumbo objetivo. Al volver a manual queda el resultado de la última búsqueda, en rojo si terminó con un error.
- **Luz:** los lux de cada sensor en escala logarítmica (de 0.1 a 88 000 lux), `SAT` si satura, y la diferencia d como una marca que se corre hacia el lado con más luz.
- **Orientación:** una brújula con el rumbo desde el último reinicio, la velocidad de giro y el botón **Calibrar giroscopio**, que solo se activa con la plataforma quieta.
- **Posición:** x, y, distancia y velocidad estimadas, el recorrido sobre una cuadrícula que se ajusta sola y el botón **Reiniciar posición**. Si la plataforma se movió sin IMU, aparece "No confiable" y el recorrido se dibuja en gris.

| Prueba | Cómo | Resultado esperado |
|---|---|---|
| Botones (W5) | Mantener presionado y soltar cada botón | Se mueve mientras se presiona y se detiene al soltar |
| Timeout de 500 ms (W7) | Mientras avanza: cerrar la pestaña o apagar el WiFi del teléfono | Se detiene; en "Diagnóstico" aumenta "Timeouts" |
| Sin tartamudeo (W8) | Mantener un botón 30 s | Salida constante |
| Mensajes inválidos (W11) | Enviar texto desconocido por el WebSocket | Se ignora; en el log aparece `mensaje desconocido` |
| Consola junto con la web (W14) | Presionar `p` e `i` en el monitor mientras se maneja desde la web | La consola responde y el paro funciona |
| Telemetría completa (T1) | Abrir la aplicación | Aparecen las tarjetas de luz, orientación y posición, sin "Sin datos" |
| Luz en la app (T2) | Tapar un sensor | Sus lux bajan y la marca de d se corre al otro lado |
| Brújula (T3) | Girar con `d` | El rumbo aumenta y la flecha gira en sentido horario |
| Calibración protegida (T6) | Presionar Calibrar mientras avanza | El botón está desactivado; por consola (`g`) se rechaza con un aviso |

Para cambiar el nombre de la red, la contraseña, el canal o el periodo de la telemetría: `make menuconfig` → "Junior: red WiFi".

### 3.4 Prueba de los sensores de luz (`make prueba-luz`)

Verifica solo la comunicación con los dos TSL2591 y la captura de los datos, sin la tarea de sensores ni el modo luz. No necesita los 12 V; los motores quedan deshabilitados.

```bash
make prueba-luz
```

Al arrancar, ejecuta una autoprueba y marca cada punto con PASA o FALLA:

| Paso | Qué verifica | ID |
|---|---|---|
| 1 | Los dos buses I2C arrancan; el escaneo muestra 0x29 en cada bus y el MPU-6050 en 0x68 (GPIO 12 y 13) | I1 |
| 2 | Cada TSL2591 responde en 0x29 y su ID es 0x50 | I2 |
| 3 | Los registros de cada uno quedan con la configuración escrita (ENABLE 0x03, CONFIG 0x10) | — |
| 4 | 20 pares de lecturas sin errores, con ch1 ≤ ch0, y el tiempo de cada lectura I2C | — |
| 5 | Con la misma luz, los canales de cada sensor escalan con la ganancia (×25, ×17, ×23 aprox.) | — |
| 6 | Con la misma luz, los dos sensores leen parecido (derecho/izquierdo entre 0.85 y 1.15) | — |

- **Paso 5:** hay que mantener la luz constante unos 3 s. Con luz de interior funciona bien. Al sol o en la oscuridad, casi todas las ganancias saturan o no dan señal, y el paso queda como "no aplica".
- **Paso 6:** solo vale si los dos sensores reciben la misma luz, por ejemplo con ambos hacia arriba y sin sombras. Muestra la corrección sugerida para `JUNIOR_LUZ_CORRECCION_DER`. Conviene que la diferencia entre ellos quede por debajo de 3 %.

El resultado final debe decir `COMUNICACIÓN Y CAPTURA CORRECTAS`. Después queda mostrando un par de lecturas cada 0.5 s:

```
izq    312.45 lux (media 25x) | der    305.10 lux (media 25x) | der/izq 0.98 | d +0.01 | auto | pares 84 (8.3/s) | errores 0/0
```

`d` es la diferencia que usa el modo luz: (izq − der) / (izq + der), con la corrección del derecho aplicada. Es positiva si hay más luz a la izquierda.

**Prueba de lados (tecla `l`):** pide tapar primero el sensor izquierdo y luego el derecho, y confirma cuál bajó. Debe terminar en `LADOS CORRECTOS`. Si dice `LADOS INTERCAMBIADOS`, cambie los cables de bus o active "Intercambiar los sensores de luz" en `make menuconfig`.

| Tecla | Acción |
|---|---|
| `c` | Mostrar un par de lecturas cada 0.5 s (encender o apagar) |
| `f` | Mostrar todas las lecturas |
| `a` | Ganancia automática |
| `0` a `3` | Ganancia fija para los dos: baja, media, alta, máxima |
| `l` | Prueba guiada de lados |
| `r` | Leer los registros de los dos |
| `e` | Escanear los dos buses |
| `t` | Repetir la autoprueba |
| `s` | Reiniciar las estadísticas |

Qué revisar después de la autoprueba:

1. La prueba de lados (`l`) termina en `LADOS CORRECTOS`.
2. Al tapar un sensor con la mano, sus lux bajan, su ganancia automática sube y `d` cambia de signo hacia el otro lado.
3. Con una linterna encima de uno, sus lux suben y su ganancia baja hasta "baja 1x".
4. Con la referencia (luxómetro o aplicación del teléfono), la tendencia es la misma en interior, en sombra y al sol (I4).
5. Al sol directo, revise si aparece `SAT` con ganancia baja (I5).
6. Después de unos minutos, los contadores de errores siguen en 0 y hay unos 8 pares por segundo.

Si el paso 2 falla en un lado, revise su SDA y su SCL (GPIO 8 y 9 para el izquierdo, 10 y 11 para el derecho), 3.3 V, GND y las resistencias pull-up. Lo más común es tener SDA y SCL intercambiados.

### 3.5 Modo luz (`make fm`)

1. Encienda la plataforma **quieta**: el giroscopio se calibra durante los primeros 2 s. En el log debe aparecer `giroscopio calibrado` y `sensor de luz izquierdo listo` y `derecho listo`.
2. Presione `r` para habilitar los puentes y `i` para ver el estado. Las líneas `luz` e `IMU` deben decir `ok` en los tres sensores.
3. Gire con `d` y revise que el rumbo **aumente** (I12). Si disminuye, active "Invertir el signo del rumbo" en `make menuconfig` → "Junior: sensores".
4. Presione `l` en la consola, o **Modo luz** en la aplicación web.

Cómo funciona:

1. **Barrido:** gira 360° y registra la luz total (el promedio de los dos sensores) contra el rumbo.
2. **Orientación:** gira hacia el rumbo con más luz.
3. **Corrección con la diferencia:** con la plataforma quieta, mide d = (izq − der) / (izq + der). Si no está equilibrada (|d| > 0.06), corrige la orientación hacia el lado con más luz, unos 40° por unidad de d, y vuelve a medir. Lo hace hasta 2 veces.
4. **Tramo:** avanza 1.5 s a velocidad reducida. El giroscopio mantiene el rumbo y la diferencia lo va corrigiendo hacia el lado con más luz, hasta 45° por tramo.
5. **Decisión:** se detiene y vuelve a medir. Si la luz total mejoró más de un 5 %, sigue con otro tramo, corrigiendo antes con la diferencia. Si no cambió en dos tramos seguidos, se estaciona. Si empeoró, retrocede el tramo y se estaciona en el punto anterior.

El log muestra cada fase:

```
modo luz: barrido de 360° desde 12°
modo luz: más luz hacia 104° (1225.5 lux, contraste 47 %)
modo luz: orientada a 101° (objetivo 104°); midiendo
modo luz: d +0.18, corrigiendo -7° hacia el lado con más luz
modo luz: referencia 1207.3 lux, d +0.02; avanzando tramo 1
modo luz: tramo terminado; midiendo
...
modo luz: ESTACIONADA (sin mejora) con 19221.3 lux (izq 19105.2, der 19337.4) tras 8 tramos
```

También se estaciona en estos casos:

| Motivo en el log | Qué significa |
|---|---|
| luz sin dirección dominante | Luz uniforme, o sensores mirando hacia arriba (L7) |
| sensor saturado (pleno sol) | Ya está al sol y los sensores no distinguen más |
| límite de tramos / límite de 60 s | 20 tramos o 60 s desde que empezó (L6) |
| no completó el giro | El duty de giro es menor que el mínimo para mover la plataforma |
| giró muy rápido | Menos de 12 pares de lecturas en la vuelta: baje el duty de giro |

Si un sensor falla o el rumbo está invertido, vuelve a manual con un error en el log. Si la diferencia se comporta como si los sensores estuvieran intercambiados (corregir hacia un lado no la reduce), el log lo avisa, deja de usar la diferencia y sigue solo con el barrido y el giroscopio. En ese caso, revise los lados con `make prueba-luz`.

En cualquier fase, `p` o **PARO** detienen la plataforma, y `x`, `m` o soltar un botón de dirección la devuelven a manual (L10, L11). Si se pierde el WiFi, la búsqueda continúa (L9).

#### Modo luz sin giroscopio (`make fm-sin-giro`)

Sin rumbo, el modo luz solo se guía con los dos sensores de luz. Los pasos 1 a 4 de arriba son iguales, salvo que no hay calibración del giroscopio ni línea `IMU`. El log del arranque debe decir `versión sin giroscopio: modo luz por diferencia (media vuelta 2000 ms, balance derecho 1.00)`.

1. **Frente contra atrás:** mide la luz al frente, da media vuelta (por tiempo, `media_vuelta_ms`) y mide atrás. Si el frente tenía más luz, regresa con otra media vuelta. Hace falta porque, con la luz justo detrás, los dos sensores ven lo mismo y d no indica nada. Si la luz es pareja al frente y atrás, y d también es pareja, se estaciona sin moverse ("luz sin dirección dominante").
2. **Orientación por pulsos:** si |d| > 0.03, gira un pulso hacia el lado con más luz. El pulso dura lo necesario para girar unos 60° por unidad de d, calculado con la media vuelta, entre 150 y 900 ms. Vuelve a medir y repite, hasta 6 pulsos. Si un pulso se pasa de largo (d cambia de signo), los siguientes duran la mitad.
3. **Tramo:** avanza 1.5 s. Sin giroscopio no hay rumbo que mantener: la diferencia frena la rueda del lado con más luz para ir hacia ella.
4. **Decisión:** igual que con giroscopio (mejoró, sin cambio dos veces o empeoró).

```
modo luz: quieta; midiendo
modo luz: frente medido; media vuelta para medir atrás
modo luz: quieta; midiendo
modo luz: d +0.21, pulso de giro hacia la izquierda (~13°)
modo luz: quieta; midiendo
modo luz: referencia 1207.3 lux, d +0.02; avanzando tramo 1
...
```

Diferencias con la versión con giroscopio: no detecta un giro que no se completa (no sabe cuánto giró) y su precisión depende de que `media_vuelta_ms` esté calibrado (la simulación tolera ±30 %). Si una rueda es más rápida que la otra, la plataforma se curva al avanzar y solo la diferencia de luz lo corrige: para eso está el balance de ruedas. Las dos calibraciones están en [docs/calibracion.md](docs/calibracion.md#versión-sin-giroscopio).

### 3.6 Prueba del modo luz en la computadora

Esta prueba corre la lógica real del modo luz (`modo_luz.c`) con una plataforma simulada: rampa de los motores, zona muerta, una rueda más débil que la otra, ruido del giroscopio, dos sensores que apuntan 35° a cada lado del frente con un 3 % de diferencia entre ellos, y un campo con sombra y sol.

```bash
gcc -Wall -Wextra -O2 -I components/control test/test_modo_luz.c \
    components/control/modo_luz.c components/control/modo_luz_comun.c \
    -lm -o build_test_luz && ./build_test_luz
```

Versión sin giroscopio, con la misma plataforma simulada:

```bash
gcc -Wall -Wextra -O2 -I components/control test/test_modo_luz_sin_giro.c \
    components/control/modo_luz_sin_giro.c components/control/modo_luz_comun.c \
    -lm -o build_test_luz_sg && ./build_test_luz_sg
```

Revisa que llegue al sol desde 12 rumbos iniciales con 5 semillas de ruido (60/60), con la media vuelta mal calibrada ±30 % (72/72), con una rueda 25 % más débil, con luz en diagonal, con luz uniforme (se estaciona sin moverse), con un reflejo engañoso (vuelve al mejor punto), con sensores perdidos o congelados (error) y con saturación. Con los sensores intercambiados solo exige que avise y que nunca termine con menos luz que al empezar. Una rueda 25 % más débil **junto con** luz en diagonal solo llega si se calibra el balance de ruedas (SG2).

| Escenario | Resultado esperado |
|---|---|
| Desde la sombra, 12 rumbos iniciales × 5 semillas de ruido | Llega al sol en menos de 60 s en las 60 corridas |
| Luz uniforme / ya a pleno sol | Se estaciona sin moverse |
| Un tramo que empeora la luz | Retrocede al punto anterior |
| Rueda 25 % más débil, luz en diagonal y combinaciones (144 corridas) | Llega al sol en todas |
| Sensores intercambiados (36 corridas) | Llega al sol en todas |
| Rumbo invertido, plataforma que no gira, sensor perdido o congelado, saturación | El motivo correcto en cada caso |

Al final debe imprimir `Todo bien`. Con `-DERROR_DER=1.08f` se simula un sensor derecho 8 % descalibrado: en el caso más difícil (rueda débil y luz en diagonal) falla una corrida de 144, por eso conviene calibrar con el paso 6 de `make prueba-luz`.

### 3.7 Odometría (`make fm`)

La plataforma no tiene encoders, así que la posición se **estima** en `odometria.c` con el rumbo del giroscopio y la salida real de cada motor (después de la rampa). Cada rueda se modela así, con u el duty en %:

- |u| ≤ zona muerta: la rueda no gira.
- |u| > zona muerta: v = v30 · (|u| − zm) / (30 − zm), con el signo de u.

v30 es la velocidad con las dos ruedas al 30 %. La velocidad de la plataforma es el promedio de las dos ruedas, así que un giro en el sitio no la desplaza. Con el rumbo r (desde el último reinicio, + a la derecha): x += v·sin(r)·dt, y += v·cos(r)·dt.

Los parámetros se ajustan en `make menuconfig` → "Junior: odometría" (v30 y zona muerta) y "Junior: sensores" (escala del giroscopio). El procedimiento completo está en [docs/calibracion.md](docs/calibracion.md).

La estimación se aleja de la posición real con el resbalamiento de las ruedas, los cambios de voltaje de la batería y la deriva del giroscopio; por eso conviene reiniciarla (`o` o **Reiniciar posición**) al empezar cada prueba.

Prueba en la computadora, con 14 casos (recta, retroceso, giro en el sitio, cuadrado de 1 m, ruedas desiguales, zona muerta, reinicio con rumbo, pérdida de la IMU, rumbo continuo, entradas inválidas y la versión sin giroscopio):

```bash
gcc -Wall -Wextra -O2 -I components/control test/test_odometria.c \
    components/control/odometria.c -lm -o build_test_odom && ./build_test_odom
```

Al final debe imprimir `Todo bien`.

En la versión sin giroscopio solo se estima la distancia recorrida y la velocidad, con el mismo modelo de ruedas.

### 3.8 Prueba del protocolo en la computadora

Esta prueba no necesita la ESP32. Verifica que cada mensaje de la web se traduzca al comando correcto y que el JSON de la telemetría se genere bien: todos los campos, sin `nan` ni `inf` (que harían fallar `JSON.parse`), con los textos escapados y con el peor caso (unos 660 bytes) dentro del búfer de 768.

```bash
gcc -Wall -Wextra -I components/estado/include -I components/red \
    -I test/stubs test/test_protocolo.c components/red/protocolo.c \
    -lm -o build_test && ./build_test
```

Para la versión sin giroscopio, la misma prueba con `-DJUNIOR_SIN_GIRO`:

```bash
gcc -Wall -Wextra -DJUNIOR_SIN_GIRO -I components/estado/include -I components/red \
    -I test/stubs test/test_protocolo.c components/red/protocolo.c \
    -lm -o build_test_sg && ./build_test_sg
```

#### Mensajes de la aplicación

| Mensaje | Acción |
|---|---|
| `MOV ADE`, `MOV ATR`, `MOV IZQ`, `MOV DER` | Moverse; se repite cada 100 ms mientras se presiona |
| `ALTO`, `PARO`, `REANUDAR` | Alto suave, paro de seguridad, habilitar los puentes |
| `VEL +`, `VEL -` | Velocidad base ±10 % |
| `MODO MANUAL`, `MODO LUZ` | Cambiar de modo |
| `POS CERO` | Posición a (0, 0) y rumbo a 0° |
| `CALIBRAR` | Recalibrar el giroscopio (se rechaza si se mueve) |
| `INFO` | Estado en el log |

La telemetría es un objeto JSON cada 200 ms; los campos están descritos en `protocolo.c`:

```json
{"modo":"luz","hab":true,"mov":"NIN","origen":"web","vb":30,"lim":40,"izq":28.0,"der":31.5,
 "timeouts":0,"perdidos":0,"clientes":1,"ciclo":12345,
 "luz":{"ok":[true,true],"lux":[312.4,305.1],"sat":[false,false],"g":[2,2],"d":0.012},
 "imu":{"ok":true,"cal":false,"rumbo":104.2,"giro":-3.1},
 "pos":{"x":12.3,"y":85.0,"dist":120.4,"v":19.5,"ok":true,"id":2},
 "ml":{"fase":"avanzar","motivo":"-","tramos":3,"ref":1207.3,"obj":101,"aviso":false},
 "fin":{"tipo":"estacionado","motivo":"sin mejora","id":1}}
```

Al final debe imprimir `Todo bien`.

### 3.9 Prueba del giroscopio (`make prueba-giro`)

Verifica solo el MPU-6050, por su bus propio (GPIO 12 y 13), sin los sensores de luz ni la tarea de sensores. No necesita los 12 V; los motores quedan deshabilitados. **Deje la plataforma quieta al arrancar** (unos 2 s).

```bash
make prueba-giro
```

| Paso | Qué verifica |
|---|---|
| 0 | Cableado sin el protocolo: pull-up del módulo (con la interna apagada), cada pin baja y sube, corto entre SDA y SCL, y escaneo lento normal y con SDA y SCL cruzados |
| 1 | SDA y SCL en reposo, en alto |
| 2 | Escaneo del bus; el MPU-6050 responde en la dirección configurada (0x68) |
| 3 | WHO_AM_I: 0x68 en el original; 0x70, 0x72 o 0x98 en clones o MPU-6500 compatibles |
| 4 | Los registros quedan con la configuración de `mpu6050.c` (±500 °/s, filtro de 44 Hz, 100 muestras/s) |
| 5 | 200 lecturas quieto: sin errores, los ejes cambian (no están trabados), ruido de Z ≤ 0.8 °/s y el sesgo de cada eje |

El resultado final debe decir `GIROSCOPIO CORRECTO`. Después muestra cada 0.5 s el rumbo, integrado igual que en el firmware (sesgo, banda muerta, signo y escala de "Junior: sensores"):

```
rumbo    +12.4° | giro   +0.00 °/s | crudo X  -1.21 Y  +0.85 Z  -0.54 | lecturas 1520, errores 0
```

| Tecla | Acción |
|---|---|
| `c` | Mostrar rumbo y giro cada 0.5 s (encender o apagar) |
| `z` | Rumbo a 0 |
| `k` | Recalibrar el sesgo (plataforma quieta) |
| `g` | Prueba guiada: girar 90° a la derecha y presionar una tecla; revisa el signo |
| `v` | Escala: dos vueltas (720°) a la derecha y una tecla; sugiere `JUNIOR_IMU_ESCALA_PPM` |
| `r` | Leer los registros |
| `e` | Escanear el bus |
| `t` | Repetir la autoprueba |

Qué revisar: quieto, el rumbo no deriva más de 1° por minuto; con `g` el rumbo sube cerca de +90° (si baja, active "Invertir el signo del rumbo"); con `v`, repita 2 o 3 veces y use el promedio de la escala sugerida.

---

## 4. Estructura del repositorio

```
IE-0624-Proyecto/
├── CMakeLists.txt            proyecto; con PRUEBA_PWM sube el límite a 100 %;
│                             con SIN_GIRO define JUNIOR_SIN_GIRO
├── Makefile                  envoltorio de idf.py (ver la sección 2)
├── partitions.csv            tabla de particiones: app de 4 MB
├── sdkconfig.defaults        flash 16 MB, PSRAM octal, FreeRTOS 1 kHz,
│                             consola USB, particiones propias, WebSocket
├── LICENSE
├── README.md                 este archivo: instalación, uso y pruebas
├── main/
│   ├── CMakeLists.txt        elige main.c, main_sin_giro.c o un programa de prueba
│   ├── main.c                arranque y traducción de teclas a comandos
│   ├── main_sin_giro.c       lo mismo, versión sin giroscopio (make fm-sin-giro)
│   ├── prueba_pwm.c          prueba del PWM con osciloscopio
│   ├── prueba_luz.c          prueba de comunicación de los dos TSL2591
│   └── prueba_giro.c         prueba del giroscopio MPU-6050
├── components/
│   ├── config/               config_pines.h: pines y constantes
│   ├── motores/              PWM de 20 kHz, rampa y paro (BTS7960)
│   ├── consola/              lectura de teclas por el USB nativo
│   ├── estado/               cola de comandos y copia del estado
│   ├── control/
│   │   ├── control.c         tarea de 20 ms, la única que escribe en los motores
│   │   ├── modo_luz.c        modo luz con giroscopio (lógica pura)
│   │   ├── modo_luz_sin_giro.c  modo luz sin giroscopio (lógica pura)
│   │   ├── modo_luz_comun.c  diferencia y nombres, para las dos versiones
│   │   ├── odometria.c       posición estimada (lógica pura)
│   │   └── Kconfig           menús "Junior: odometría" y "modo luz sin giroscopio"
│   ├── sensores/
│   │   ├── sensores.c        tarea de 10 ms: rumbo y luz, copia protegida
│   │   ├── bus_i2c.c         dos buses I2C (driver i2c_master.h)
│   │   ├── tsl2591.c         sensor de luz con ganancia automática (uno por lado)
│   │   ├── bus_sw.c          I2C por software (MPU-6050)
│   │   ├── mpu6050.c         giroscopio Z
│   │   └── Kconfig           menú "Junior: sensores"
│   └── red/
│       ├── red.c             punto de acceso WiFi
│       ├── servidor.c        HTTP, WebSocket y telemetría
│       ├── protocolo.c       traducción de mensajes y JSON
│       └── Kconfig           menú "Junior: red WiFi"
├── web/                      aplicación web, embebida en el firmware (con giroscopio)
│   ├── index.html
│   ├── app.js
│   └── estilo.css
├── web_sin_giro/             aplicación web de la versión sin giroscopio
├── test/
│   ├── test_protocolo.c      prueba del protocolo en la computadora
│   ├── test_modo_luz.c       modo luz con una plataforma simulada
│   ├── test_modo_luz_sin_giro.c  lo mismo, versión sin giroscopio
│   ├── test_odometria.c      odometría en la computadora
│   └── stubs/                sustitutos de encabezados de ESP-IDF
├── tools/
│   ├── calibrar_odometria.py  calcula v30 y la zona muerta desde corridas en el piso
│   └── calibrar_balance.py    balance de ruedas de la versión sin giroscopio (SG2)
└── docs/
    ├── calibracion.md        calibración en la plataforma (v30, zona muerta, giroscopio)
    ├── diagnostico_sensores_luz.md  diagnóstico de fallas de los TSL2591
    ├── prueba_atime_tsl2591.md      prueba del tiempo de integración del TSL2591
    └── pruebas/              evidencia de las pruebas, con fecha
```

Las carpetas `build*/`, `sdkconfig` y `managed_components/` se generan al compilar y no forman parte del código fuente.

### Cómo se comunican los módulos

```
consola ─┐
         ├─> comando_t ─> [cola] ─> control ─> motores
red ─────┘                          ▲    │
                                    │    └─> estado_sistema_t ─> red (telemetría)
sensores ─> sensores_datos_t ───────┘
            (copia: luz y rumbo)    control llama a modo_luz.c y aplica su resultado,
                                    estima la posición con odometria.c y copia luz,
                                    rumbo y posición al estado para la telemetría
```

- La tarea de control es la única que llama a funciones de `motores.h`.
- `modo_luz.c` no toca hardware: recibe la luz y el rumbo, y devuelve los objetivos de los motores. Por eso se prueba en la computadora. Lo mismo `odometria.c`.
- `sensores` tiene su propia tarea: una lectura I2C lenta no atrasa el lazo de 20 ms.
- `consola` y `red` solo envían comandos (`comando_t`) y leen copias del estado. No conocen los motores.
- Para cambiar el PWM, la rampa o los pines basta con editar `motores` o `config`. Para cambiar el formato de los mensajes, `protocolo.c` y `app.js`. En ninguno de los dos casos hay que tocar el resto.

### Parámetros que se suelen ajustar

| Parámetro | Archivo | Valor actual |
|---|---|---|
| `MOTOR_LIMITE_PORCENTAJE` | `components/config/include/config_pines.h` | 40 % (subir después de las pruebas de banco) |
| `MOTOR_IZQ_INVERTIDO`, `MOTOR_DER_INVERTIDO` | `components/config/include/config_pines.h` | 0 |
| `RAMPA_PORCENTAJE_POR_S` | `components/config/include/config_pines.h` | 200 (de 0 a 100 % en 0.5 s) |
| `TIMEOUT_WEB_MS` | `components/control/control.c` | 500 ms |
| `VELOCIDAD_INICIAL`, `PASO_VELOCIDAD` | `components/control/control.c` | 30 %, 10 % |
| v30, zona muerta de la odometría | `make menuconfig` → "Junior: odometría" | 200 mm/s, 8 % (provisionales: calibrar) |
| Escala del giroscopio | `make menuconfig` → "Junior: sensores" | 1000000 (sin corrección) |
| Tiempo de media vuelta (sin giroscopio) | `make menuconfig` → "Junior: modo luz sin giroscopio" | 2000 ms (calibrar, SG1) |
| Balance de la rueda derecha (sin giroscopio) | `make menuconfig` → "Junior: modo luz sin giroscopio" | 100 % (calibrar, SG2) |
| SSID, contraseña, canal, telemetría | `make menuconfig` → "Junior: red WiFi" | Junior-ESP32, junior2026, 6, 200 ms |
| Frecuencia I2C, dirección del MPU-6050, signo del rumbo | `make menuconfig` → "Junior: sensores" | 100 kHz, 0x68, sin invertir |
| Intercambiar los sensores de luz, corrección del derecho | `make menuconfig` → "Junior: sensores" | No, 100 % |
| `duty_giro`, `duty_avance` | `luz_param_defecto()` en `components/control/modo_luz.c` | 30 %, 30 % (deben superar el duty mínimo de la prueba M16) |
| `tramo_ms`, `umbral_mejora` | `luz_param_defecto()` | 1.5 s, 5 % |
| `contraste_min`, `tolerancia_grados` | `luz_param_defecto()` | 15 %, 10° |
| `banda_diferencia`, `grados_por_diferencia` | `luz_param_defecto()` | 0.06, 40° por unidad de d |
| `k_diferencia_dps`, `correccion_tramo_max` | `luz_param_defecto()` | 40 °/s por unidad de d, 45° por tramo |
| `tramos_sin_mejora`, `max_tramos`, `tiempo_max_ms` | `luz_param_defecto()` | 2, 20, 60 s |

---


## Licencia

MIT. Ver `LICENSE`.
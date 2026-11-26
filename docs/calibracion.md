# Calibración en la plataforma (24 de noviembre de 2026)

Todo el código está listo; lo que queda es medir en la plataforma real y poner los valores en `make menuconfig`. Hay que seguir el orden: cada paso usa lo que se calibró en el anterior.

Tiempo estimado: unas 3 a 4 horas en total.

Los resultados de cada paso se anotan en las tablas de este archivo, y las capturas y fotos se guardan en `docs/pruebas/2026-11-24_<ID>`.

---

## 0. Antes de empezar

**Materiales**

- [ ] Batería o fuente de 12 V **bien cargada**, siempre la misma. v30 cambia con el voltaje: si la batería baja mucho durante la sesión, repita C5 al final.
- [ ] Cinta métrica de al menos 3 m y cinta de pintor para marcar el piso.
- [ ] Un piso plano y liso de al menos 3 m × 2 m, el mismo donde se va a presentar si es posible.
- [ ] Teléfono con la aplicación y una laptop con el monitor serial.
- [ ] Una marca en el chasis, por ejemplo una flecha de cinta al frente y en el centro, para medir siempre desde el mismo punto.

**Compilar y flashear**

```bash
make fm
```

No hace falta borrar `sdkconfig`: las opciones nuevas toman los valores de `sdkconfig.defaults`. En el log del arranque debe aparecer:

```
odometría: v30 20.0 cm/s, zona muerta 8 %
```

- [ ] Aparece la línea anterior.
- [ ] Aparecen `giroscopio calibrado`, `sensor de luz izquierdo listo` y `derecho listo`.

**Pruebas en la computadora** (opcional, ya pasan):

```bash
gcc -Wall -Wextra -O2 -I components/control test/test_odometria.c components/control/odometria.c -lm -o build_test_odom && ./build_test_odom
gcc -Wall -Wextra -I components/estado/include -I components/red -I test/stubs test/test_protocolo.c components/red/protocolo.c -lm -o build_test && ./build_test
```

---

## C0. Telemetría en el banco (ruedas en el aire, 20 min)

Conecte el teléfono a **Junior-ESP32** y abra `http://192.168.4.1`.

| ID | Qué hacer | Esperado | ✔ |
|---|---|---|---|
| T1 | Abrir la aplicación | Se ven las tarjetas de luz, orientación y posición; el chip dice "Conectado" y nunca "Sin datos" | |
| T2 | Tapar el sensor izquierdo, luego el derecho | Sus lux bajan y la marca de "Diferencia" se corre hacia el otro lado | |
| T3 | Reanudar y mantener ▶ | La brújula gira en sentido horario y el rumbo aumenta | |
| T4 | Mantener ▲ 30 s | Las barras de los motores no tartamudean y "Ciclo del lazo" (Diagnóstico) sigue subiendo | |
| T5 | Con ▲ presionado, ver x, y y Distancia | y y la distancia aumentan aunque las ruedas estén en el aire (es lo esperado: no hay encoders) | |
| T6 | Con ▲ presionado, intentar **Calibrar giroscopio** | El botón está desactivado; en consola, `g` responde "calibración rechazada" | |
| T6b | Quieta, presionar **Calibrar giroscopio** | El chip dice "Calibrando: no la mueva", los botones de dirección no hacen nada y a los 2 s vuelve a "OK" | |
| T7 | Tecla `i` en la consola | "pila libre de la tarea de control" **mayor que 1024 bytes** | |
| T8 | Presionar **Reiniciar posición** | x, y y distancia vuelven a 0, el rumbo a 0° y se borra el recorrido | |
| T9 | Modo luz y luego Manual | Aparece la fase y, al volver, "Última búsqueda: …" | |

Pila libre medida en T7: ________ bytes. Si es menor que 1024, suba `CONTROL_PILA_BYTES` en `control.c`.

---

## C1. Signo del rumbo (5 min)

Ya en el piso, con `r` y luego `d` (giro a la derecha):

- [ ] El rumbo **aumenta**, en la consola (`i`) y en la app. Si disminuye, active "Invertir el signo del rumbo" en `make menuconfig` → "Junior: sensores" y vuelva a flashear.

---

## C2. Escala del giroscopio (20 min)

Corrige la sensibilidad del MPU-6050 (la hoja de datos admite ±3 %). Un error de escala hace que la posición se curve y que el modo luz se oriente mal.

1. Marque en el piso una línea, y alinee con ella la flecha del chasis.
2. Con la plataforma quieta, presione `o` (rumbo a 0°).
3. Con los puentes en paro (`p`), gire la plataforma **a mano, dos vueltas completas (720°) hacia la derecha**, despacio y sin levantarla, hasta que la flecha quede otra vez sobre la línea.
4. Lea el rumbo **sin normalizar** en Diagnóstico → "Rumbo sin normalizar", o en la consola con `i` → "rumbo … °". Anótelo como G.
5. Repita hacia la izquierda: `o`, dos vueltas, y lea G (será negativo; use su valor absoluto).

| Corrida | Sentido | G medido (°) | 720 / G |
|---|---|---|---|
| 1 | Derecha | | |
| 2 | Izquierda | | |
| 3 | Derecha | | |
| | | **Promedio** | |

**Nuevo valor:** `CONFIG_JUNIOR_IMU_ESCALA_PPM = 1000000 × promedio(720 / G)` = ______________

Ejemplo: si G sale 705°, el factor es 1.0213, y el valor es 1021277.

- [ ] Ponerlo en `make menuconfig` → "Junior: sensores" → "Escala del giroscopio", flashear y repetir una corrida: debe dar 720° ± 5°.

Si el error es menor que 1 % (G entre 713° y 727°), puede dejar 1000000.

---

## C3. Deriva del giroscopio con la plataforma quieta (5 min)

1. Plataforma quieta en el piso. Presione `o`.
2. Espere **2 minutos** sin tocarla y lea el rumbo.

| Rumbo después de 2 min (°) | Deriva (°/min) |
|---|---|
| | |

- [ ] La deriva es menor que 2 °/min. Si es mayor, recalibre con `g` y repita. Si sigue alta, anótelo en el informe: con la plataforma quieta la banda muerta de 0.2 °/s debería dejarla casi en 0.

---

## C4. Zona muerta de los motores (20 min) — prueba M16

Es la duty mínima a la que las ruedas mueven la plataforma **en el piso**. Se mide con los pasos de 1 %: `]` sube y `[` baja.

**Al avanzar:**

1. `r`, luego `-` tres veces para dejar la velocidad base en 0 %.
2. Presione `w` (avanzar; desde la consola no hay timeout).
3. Presione `]` una vez por segundo hasta que la plataforma **empiece a avanzar de forma continua**. Anote esa duty como "arranque".
4. Súbala unos 5 % más y luego baje con `[` hasta que **se detenga**. Anote esa duty como "paro".
5. Presione `x`.

**Al girar en el sitio:** repita con `d` en vez de `w`.

| Movimiento | Arranque (%) | Paro (%) |
|---|---|---|
| Avanzar (`w`) | | |
| Retroceder (`s`) | | |
| Girar (`d`) | | |

- **Zona muerta de la odometría:** el valor de **paro** al avanzar, que es cuando la plataforma ya está en movimiento. `CONFIG_JUNIOR_ODOM_ZONA_MUERTA` = ______ (C6 lo afina).
- **Modo luz:** `duty_giro` (30 %) debe ser al menos 5 % mayor que el **arranque al girar**, y `duty_avance` (30 %) al menos 5 % mayor que el **arranque al avanzar**. Si no lo son, súbalos en `luz_param_defecto()` en `components/control/modo_luz.c`, sin pasar del límite de 40 %.

- [ ] `duty_giro` y `duty_avance` tienen margen suficiente.

---

## C5. Velocidad a 30 % (v30) (40 min)

1. Pegue en el piso una cinta métrica de 3 m y una marca de salida.
2. Ponga la flecha del chasis sobre la marca de salida, alineada con la cinta.
3. `r`, y confirme con `i` que la velocidad base es **30 %** (use `+` y `-`).
4. Presione `o` (posición a 0).
5. Presione `w`, cuente unos **5 segundos** y presione `x`. Espere a que se detenga.
6. Mida la distancia real desde la salida hasta la flecha, **a lo largo de la cinta**. Anote también cuánto se desvió hacia un lado.
7. Lea la distancia estimada en la app ("Distancia") o con `i`.
8. Repita 3 veces.

| Corrida | Duty | Estimada (cm) | Real (cm) | Desvío lateral (cm) |
|---|---|---|---|---|
| 1 | 30 | | | |
| 2 | 30 | | | |
| 3 | 30 | | | |

---

## C6. Linealidad: 20 % y 40 % (30 min)

Igual que C5, pero con la velocidad base en 20 % (`-` una vez) y en 40 % (`+` una vez; 40 % es el límite). A 20 % deje correr unos 7 s para que la distancia no sea muy corta.

| Corrida | Duty | Estimada (cm) | Real (cm) |
|---|---|---|---|
| 1 | 20 | | |
| 2 | 20 | | |
| 3 | 40 | | |
| 4 | 40 | | |

**Calcular los valores nuevos** con todas las corridas de C5 y C6 (formato `duty:estimada:real`):

```bash
python3 tools/calibrar_odometria.py --v30 200 --zm 8 \
    30:85.2:97.0 30:84.0:95.5 30:86.1:98.2 20:40.3:41.0 20:41.0:41.8 40:130.5:142.0 40:129.0:141.1
```

`--v30` y `--zm` deben ser los valores **con los que se hicieron las corridas** (200 y 8 si no se cambiaron). El script imprime:

```
CONFIG_JUNIOR_ODOM_V30_MM_S=...
CONFIG_JUNIOR_ODOM_ZONA_MUERTA=...
```

Compare la zona muerta calculada con el "paro al avanzar" de C4: deberían quedar cerca (± 3 %). Si el script avisa que el residuo es grande, el modelo lineal no ajusta bien; úselo igual y anótelo como limitación.

- [ ] Poner los dos valores en `make menuconfig` → "Junior: odometría", flashear.
- [ ] **Verificación:** una corrida más a 30 % de unos 2 m. El error debe ser **menor que 5 %**.

| Verificación | Estimada (cm) | Real (cm) | Error (%) |
|---|---|---|---|
| 30 %, ~2 m | | | |

---

## C7. Validación de la odometría (40 min)

Con los valores ya calibrados. Antes de cada prueba, `o` o **Reiniciar posición**. Tome una captura de la app al final de cada una.

| ID | Prueba | Qué medir | Resultado |
|---|---|---|---|
| O1 | Recta de 2 m a 30 % | Error en y (%) y desvío real en x frente al estimado | |
| O2 | Giro en el sitio de 360° (`d`) | Desplazamiento estimado al final (debería ser casi 0) | |
| O3 | Cuadrado de 1 m manejado desde la app (marque las 4 esquinas con cinta) | Distancia al origen estimada al volver a la salida (error de cierre) | |
| O4 | Deriva quieta 2 min (C3) | Deriva del rumbo y cambio de posición (debería ser 0) | |
| O5 | Una búsqueda en modo luz | Foto o video desde arriba del recorrido real y captura del recorrido en la app | |

---

## C8. Modo luz con la aplicación (30 min)

Con una lámpara o junto a una ventana, repita la sección 3.5 del README viendo la tarjeta del modo luz:

- [ ] La fase avanza: barrido, orientándose, midiendo, avanzando un tramo…
- [ ] Al estacionarse aparece el motivo, y al volver a manual queda "Última búsqueda: estacionada (…)".
- [ ] L9: apagar el WiFi del teléfono durante la búsqueda; sigue sola y, al reconectar, la app muestra la fase actual.
- [ ] L10/L11: PARO detiene; Manual o ALTO cancelan.
- [ ] El recorrido en la app se parece al real.

---

## C9. Al terminar

- [ ] Copiar los valores finales a `sdkconfig.defaults` (sección "Calibración de la plataforma"). `sdkconfig` no se sube al repositorio, así que si no se copian se pierden:

  ```
  CONFIG_JUNIOR_ODOM_V30_MM_S=___
  CONFIG_JUNIOR_ODOM_ZONA_MUERTA=___
  CONFIG_JUNIOR_IMU_ESCALA_PPM=___
  ```

- [ ] Actualizar la tabla "Parámetros que se suelen ajustar" del README con los valores medidos.
- [ ] Si se cambiaron `duty_giro` o `duty_avance`, correr `test_modo_luz` otra vez (debe seguir en `Todo bien`).
- [ ] Guardar las capturas, fotos y tablas en `docs/pruebas/2026-11-24_*`.
- [ ] Con las tablas de C5 a C7, escribir la sección de resultados experimentales del informe: error de v30, error de cierre del cuadrado, deriva y limitaciones (resbalamiento, voltaje de la batería, deriva del giroscopio, sin encoders).

---

# Versión sin giroscopio

Si el giroscopio no funciona, se usa la versión sin giroscopio: `make fm-sin-giro`. No necesita el MPU-6050 conectado. Las secciones C1, C2, C3 y C7 (rumbo y posición) no aplican. C4, C5 y C6 siguen sirviendo para la distancia que muestra la aplicación. Lo nuevo son dos calibraciones del modo luz, que en total toman unos 40 minutos.

## SG0. Flashear y revisar (10 min)

```bash
make fm-sin-giro
```

- [ ] En el log del arranque aparecen `Plataforma Junior SIN GIROSCOPIO`, `versión sin giroscopio: el MPU-6050 no se usa` y `modo luz por diferencia (media vuelta 2000 ms, balance derecho 1.00)`.
- [ ] La aplicación muestra la etiqueta "sin giroscopio" junto al título, la tarjeta de luz y la de recorrido (sin brújula ni mapa). En Diagnóstico, "Firmware" dice "sin giroscopio".
- [ ] Tapar un sensor mueve la marca de la diferencia hacia el otro lado (T2).
- [ ] `g` en la consola no hace nada y `o` pone la distancia en 0.

## SG1. Tiempo de media vuelta (15 min)

La media vuelta y los pulsos de orientación se hacen por tiempo, así que hay que saber cuánto tarda la plataforma en girar 180° al duty de giro del modo luz (30 %).

1. Marque una línea en el piso y alinee con ella la flecha del chasis.
2. `r`, y confirme con `i` que la velocidad base es **30 %**.
3. Presione `d` (girar a la derecha). Cuando ya gire de forma pareja, empiece a cronometrar en un momento en que la flecha pase por la línea.
4. Cuente **3 vueltas completas** y detenga el cronómetro cuando la flecha pase por la línea la tercera vez. Presione `x`.
5. Repita girando a la izquierda (`a`).

| Corrida | Sentido | Tiempo de 3 vueltas (s) |
|---|---|---|
| 1 | Derecha | |
| 2 | Izquierda | |
| 3 | Derecha | |
| | **Promedio** | |

**Valor:** `CONFIG_JUNIOR_LUZ_SG_MEDIA_VUELTA_MS = promedio × 1000 / 6` = ________ ms

Ejemplo: si 3 vueltas tardan 12.6 s, la media vuelta es 2100 ms.

Póngalo en `make menuconfig` → "Junior: modo luz sin giroscopio". Grabar el giro con el teléfono y contar los cuadros da un tiempo más preciso, pero la simulación tolera un error de ±30 %.

- [ ] Verificación: desde la línea, modo luz con luz pareja. La primera media vuelta debe dejar la flecha más o menos al otro lado (180° ± 50°).

## SG2. Balance de ruedas (15 min)

Sin giroscopio, si una rueda es más rápida que la otra, la plataforma se curva al avanzar en modo luz y solo la diferencia de luz lo corrige.

1. Mida el **ancho de vía**: la distancia entre los centros de las dos ruedas (cm).
2. Ponga la plataforma sobre la cinta métrica, alineada, con la velocidad base en 30 %.
3. `w`, deje avanzar unos 2 m y `x`.
4. Mida cuánto avanzó a lo largo de la cinta y cuánto se desvió hacia un lado al final.
5. Repita 3 veces y promedie el desvío.

| Corrida | Avance (cm) | Desvío (cm) | Lado |
|---|---|---|---|
| 1 | | | |
| 2 | | | |
| 3 | | | |

```bash
python3 tools/calibrar_balance.py --ancho 30 --distancia 200 --desvio 18 --lado derecha
```

El script imprime `CONFIG_JUNIOR_LUZ_SG_BALANCE_DER=...`. Póngalo en `make menuconfig` → "Junior: modo luz sin giroscopio".

- Si el desvío promedio es menor que 5 cm en 2 m, deje 100.
- El balance solo se aplica en el modo luz; en manual la plataforma se sigue curvando igual.

## SG3. Modo luz sin giroscopio (30 min)

Con una lámpara o junto a una ventana:

- [ ] **Luz al frente:** mide, da media vuelta, mide, regresa, se orienta y avanza hacia la luz.
- [ ] **Luz atrás:** después de la primera media vuelta se queda mirando hacia la luz (no regresa).
- [ ] **Luz a un lado:** los pulsos la giran hacia ese lado (el log dice "pulso de giro hacia la izquierda" o "derecha", hacia el lado con más luz).
- [ ] **Luz pareja** (sensores tapados con papel blanco o luz difusa): se estaciona sin avanzar ("luz sin dirección dominante").
- [ ] **Empeora:** si avanza hacia una zona más oscura, retrocede y se estaciona ("volvió al mejor punto").
- [ ] Termina en menos de 60 s.
- [ ] L9, L10 y L11: WiFi perdido, PARO, Manual o ALTO, igual que con giroscopio.

Si los pulsos giran hacia el lado **contrario** a la luz, los sensores están intercambiados: revise con `make prueba-luz` o active "Intercambiar los sensores" en "Junior: sensores".

## SG4. Al terminar

- [ ] Copiar los valores a `sdkconfig.defaults` (al final, "Solo versión sin giroscopio"):

  ```
  CONFIG_JUNIOR_LUZ_SG_MEDIA_VUELTA_MS=___
  CONFIG_JUNIOR_LUZ_SG_BALANCE_DER=___
  ```

- [ ] Si se cambia algún parámetro de `modo_luz_sin_giro.c`, correr `test_modo_luz_sin_giro` (debe seguir en `Todo bien`).

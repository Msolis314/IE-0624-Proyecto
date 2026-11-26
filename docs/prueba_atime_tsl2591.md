# Prueba de tiempo de integración (ATIME) del TSL2591

Complementa `diagnostico_sensores_luz.md`. El objetivo es saber **qué provoca el reinicio** del sensor antes de seguir buscando fallas en el hardware.

---

## 1. Qué se quiere distinguir

El sensor se reinicia unos 120 ms después de encender el ADC (AEN). Esa observación es compatible con tres causas distintas, y las pruebas actuales no las separan:

| Causa | Qué la provocaría |
|---|---|
| **A. Fin de la conversión** | Al terminar la integración cambia el consumo del chip y cae su alimentación (regulador del módulo, desacople, chip defectuoso) |
| **B. Primera lectura después de AEN** | Lo que mata al chip es la transacción I2C con el ADC encendido, no la conversión |
| **C. Tiempo desde AEN** | Algo que ocurre a un tiempo fijo después de encender el ADC, sin relación con la integración ni con el bus |

Hay un detalle importante: en `prueba_luz.c`, `PERIODO_LECTURA_MS` vale **120 ms**. La primera lectura de STATUS ocurre justo a los ~120 ms de AEN, que es cuando aparece el error. Así que con los datos actuales no se puede descartar la causa B.

---

## 2. Registros que se usan

| Registro | Dirección | Valor | Significado |
|---|---|---|---|
| ENABLE | `0xA0 \| 0x00` | `0x01` | PON (oscilador encendido, ADC apagado) |
| ENABLE | `0xA0 \| 0x00` | `0x03` | PON + AEN (ADC midiendo) |
| CONFIG | `0xA0 \| 0x01` | `0x10` | Ganancia media, ATIME 100 ms (lo que usa el driver) |
| CONFIG | `0xA0 \| 0x01` | `0x15` | Ganancia media, **ATIME 600 ms** |
| STATUS | `0xA0 \| 0x13` | bit 0 | AVALID: hay una conversión completa |

`CONFIG = (ganancia << 4) | ATIME`, con ATIME de `0` (100 ms) a `5` (600 ms), en pasos de 100 ms.

> `tsl2591_leer()` y `aplicar_ganancia()` fijan siempre ATIME en 100 ms, así que esta prueba escribe los registros directamente con `bus_escribir()` y `bus_leer()` sobre `s_luz[lado].disp`. No hay que modificar `tsl2591.c`.

---

## 3. Procedimiento

Se hace **un sensor a la vez**, con el otro bus sin tráfico. Antes de cada caso se reinicia el estado: `ENABLE = 0x00`, 10 ms de espera y se verifica el ID (`0x50`).

El tiempo se mide con `esp_timer_get_time()` desde el instante en que se escribe `ENABLE = 0x03` (t = 0).

### Caso 1. Sondeo rápido con ATIME de 100 ms (referencia)

1. `CONFIG = 0x10`, `ENABLE = 0x03`, t = 0.
2. Leer STATUS **cada 10 ms** durante 1 s.
3. Registrar:
   - el tiempo en que AVALID pasa a 1 por primera vez;
   - el tiempo del primer error (NACK), si lo hay.
4. Si hay un error, detener el sondeo, llamar a `bus_reiniciar()` y leer ENABLE, CONFIG, ID y STATUS.

Con este caso también se responde a la pregunta de la lectura temprana: la primera lectura de STATUS ocurre a los 10 ms, mucho antes de que termine la integración.

### Caso 2. Sondeo rápido con ATIME de 600 ms

Igual que el caso 1, pero con `CONFIG = 0x15` y sondeando durante 2 s.

### Caso 3. ADC encendido sin tráfico

1. `CONFIG = 0x10`, `ENABLE = 0x03`, t = 0.
2. **No enviar nada al sensor durante 3 s** (unas 30 conversiones completas).
3. Leer ENABLE, CONFIG, ID y STATUS una sola vez.

### Caso 4. Control: ADC apagado sin tráfico

Igual que el caso 3, pero con `ENABLE = 0x01` (PON sin AEN). Debe dar `ENABLE 0x01` y `CONFIG 0x10`. Si también se reinicia, el problema no tiene que ver con el ADC.

---

## 4. Cómo interpretar los resultados

| Resultado | Conclusión | Siguiente paso |
|---|---|---|
| Caso 1 falla a ~100–110 ms y caso 2 a ~600 ms, justo cuando AVALID se activaría | **A.** El reinicio ocurre al terminar la conversión | Revisar la alimentación del chip: osciloscopio en VDD (después del regulador del módulo), capacitores de desacople, un módulo de otro fabricante |
| Caso 1 falla en la **primera lectura** (~10 ms), con AVALID todavía en 0 | **B.** Leer con el ADC encendido mata al chip | Analizador lógico en SDA y SCL. Probar a 10 kHz y con el escaneo por software (`[0]`). Sospechar de la integridad de la señal o de un chip clonado |
| Caso 1 y caso 2 fallan a los mismos ~120 ms, sin importar ATIME | **C.** Depende del tiempo desde AEN | Buscar qué más ocurre en ese momento en la placa (otras tareas, periféricos, la alimentación de la ESP32) |
| El caso 1 lee AVALID varias veces sin errores y después falla | El reinicio no ocurre en la primera conversión, sino al azar | Vuelve a pesar la hipótesis de un contacto intermitente (tierra o protoboard) |
| Caso 3 da `ENABLE 0x00` | Se confirma que el chip se reinicia **sin tráfico** | Hardware: alimentación o chip |
| Caso 3 da `ENABLE 0x03` pero el caso 1 falla | Sin tráfico sobrevive: el problema aparece al leer | Igual que la causa B |
| Ningún caso falla | El problema depende de la secuencia de `prueba_luz` (período de 120 ms, los dos buses a la vez) | Repetir el caso 1 con los dos sensores a la vez, sondeando cada 120 ms |

---

## 5. Salida esperada

Un formato que permite comparar los casos de un vistazo:

```
[ATIME] izquierdo, caso 1 (ATIME 100 ms, sondeo cada 10 ms)
  t=   10 ms  STATUS 0x00
  ...
  t=  110 ms  STATUS 0x01  <- AVALID
  t=  120 ms  NACK (ESP_ERR_INVALID_RESPONSE)
  tras el error: ENABLE 0x00 CONFIG 0x00 ID 0x50 STATUS 0x00  <- reinicio
  resumen: AVALID a 110 ms, primer error a 120 ms

[ATIME] izquierdo, caso 3 (ADC encendido, 3 s sin tráfico)
  ENABLE 0x00 CONFIG 0x00 ID 0x50 STATUS 0x00  <- reinicio sin tráfico
```

Para no llenar la consola, en los casos 1 y 2 basta con imprimir los cambios de STATUS, el primer error y el resumen.

---

## 6. Notas

- Hacer la prueba con **VIN a 3.3 V** y después de confirmar `baja PASA` en el paso `[0]` (ver la sección 6 del diagnóstico).
- Repetir cada caso **al menos 3 veces** por sensor. Si los tiempos varían mucho entre repeticiones, se trata de una falla intermitente y no de una falla determinista.
- Anotar en cada corrida cómo está montado el circuito (protoboard o cables directos, tierra compartida o una por módulo), para poder cruzar estos resultados con las pruebas de tierra.

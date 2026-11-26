# Diagnóstico de los sensores de luz TSL2591

Estado al 21 de noviembre de 2026. Resume las pruebas con `make prueba-luz`, lo que se descartó y la hipótesis actual: una **tierra (GND) de mala calidad**.

---

## 1. Montaje bajo prueba

| | Sensor izquierdo | Sensor derecho |
|---|---|---|
| Bus I2C | 0 | 1 |
| SDA / SCL | GPIO 8 / GPIO 9 | GPIO 10 / GPIO 11 |
| Dirección | 0x29 | 0x29 |
| Alimentación | VIN desde el pin 3V3 de la ESP32-S3 | VIN desde el pin 3V3 de la ESP32-S3 |

- Módulos **genéricos** del TSL2591 (no Adafruit). Ya se cambiaron una vez por módulos nuevos y el problema siguió.
- El MPU-6050 **no está conectado**; solo se prueban los sensores de luz.
- Frecuencia de los buses: se bajó de 100 kHz a **50 kHz** (`CONFIG_JUNIOR_I2C_FRECUENCIA_HZ` en `sdkconfig`).

---

## 2. Síntoma actual

Los dos sensores se detectan y se configuran bien, pero **se reinician solos unos 120 ms después de encender el ADC**, los dos al mismo tiempo:

```
[3] izquierdo: registros (ENABLE 0x03, CONFIG 0x10, ID 0x50): PASA     <- 922 ms
[3] derecho:   registros (ENABLE 0x03, CONFIG 0x10, ID 0x50): PASA     <- 932 ms
tsl2591_leer(101): estado
izquierdo: primer error de lectura: ESP_ERR_INVALID_RESPONSE            <- 1053 ms
derecho:   primer error de lectura: ESP_ERR_INVALID_RESPONSE            <- 1075 ms
...
(tecla r)
izquierdo: ENABLE 0x00  CONFIG 0x00  ID 0x50  STATUS 0x00 (AVALID 0)
derecho:   ENABLE 0x00  CONFIG 0x00  ID 0x50  STATUS 0x00 (AVALID 0)
```

- `ESP_ERR_INVALID_RESPONSE` significa que el sensor respondió con **NACK**, es decir, rechazó la lectura. Lo confirma el driver de ESP-IDF v6.1 (`i2c_master.c`: "NACK is received").
- `ENABLE 0x00` y `CONFIG 0x00` son los **valores de encendido** del chip. Se habían escrito `0x03` y `0x10`, y la relectura en `[3]` lo había confirmado. Si vuelven a cero, **el chip se reinició**.
- Mientras el ADC está apagado, todo funciona: lectura del ID, escaneos y escritura y lectura de registros. Falla cuando el ADC termina su primera medición, y lo mismo después de cada cambio de ganancia.

---

## 3. Por qué no es un problema de software

1. **El reinicio ocurre sin tráfico en el bus.** Entre la configuración (~925 ms) y la primera lectura (~1053 ms) el programa no envía nada a ningún sensor. Están en buses separados, y aun así los dos se reinician en esa ventana. El software no puede reiniciar el chip sin escribirle.
2. **El mismo firmware dio resultados distintos sin reflashear.** En una prueba, el sensor del bus 1 no respondía al arrancar y respondió 2 minutos después, al repetir la autoprueba (tecla `t`). Esa vez dio 20 lecturas sin errores y la respuesta a la ganancia esperada (factor 16.9 contra 17.1 teórico).
3. **El escaneo por software también falló cuando hubo fallas.** El paso `[0]` mueve los pines directamente a ~10 kHz, sin el driver I2C de ESP-IDF ni nuestro driver del TSL2591. Cuando un bus fallaba, ese escaneo también fallaba.
4. **Existe una prueba independiente.** El ejemplo oficial `i2c_tools` de Espressif quedó compilado para la placa (`i2cconfig` + `i2cdetect`), para comprobarlo sin nada de este proyecto.

---

## 4. Lo que ya se descartó

| Hipótesis | Prueba | Resultado |
|---|---|---|
| Cables cortados o mal puestos | Continuidad; resistencia de 10 kΩ de SDA a VIN en el módulo | Correcto |
| SDA y SCL intercambiados | Escaneo por software con los pines cruzados | Nadie responde cruzado; con el orden normal sí |
| Falta de resistencias pull-up | `[0]`: lectura de las líneas sin la pull-up interna | Hay pull-up externa en los dos buses |
| GPIO que no controla su línea | `[0]`: bajar y soltar cada pin | `PASA` en los cuatro pines (con VIN a 3.3 V) |
| Módulos dañados | Se cambiaron por módulos nuevos | Mismo comportamiento |
| MPU-6050 interfiriendo | No está conectado | Descartado |
| Modo de bajo consumo de la ESP32 | `CONFIG_PM_ENABLE` no está activado | Descartado |
| Al chip le falta voltaje (regulador del módulo) | VIN a 5 V | **No lo resolvió y lo empeoró** (ver sección 6) |

---

## 5. Hipótesis actual: tierra de mala calidad

### La idea

Los dos módulos comparten el retorno a tierra: el mismo riel del protoboard, unido a la ESP32 por un solo cable o contacto. Si esa unión tiene resistencia, por ejemplo por un contacto flojo, oxidado o un cable delgado y largo, la "tierra" del módulo deja de ser la misma que la de la ESP32.

```
 ESP32 GND ──[ R de contacto ]──┬── GND módulo izquierdo
                                └── GND módulo derecho
```

### Qué produciría

- **Reinicios del chip.** Cuando el TSL2591 enciende el ADC o termina una conversión, su consumo cambia. Con resistencia en la tierra, la tierra del módulo sube un momento, la diferencia de voltaje que ve el chip (VDD − GND local) cae y el circuito de reinicio por bajo voltaje lo reinicia. Como los dos módulos comparten la tierra, **se reinician juntos**, que es lo observado.
- **Direcciones fantasma.** El mismo rebote de la tierra corre el nivel de referencia de SDA y SCL, así que un bit se lee mal. En las pruebas aparecieron dispositivos que no existen: `0x6C`, `0x4A`, `0x6D`, `0x0B` y `0x40`. Nunca aparecen en el escaneo lento por software, que tolera mejor el ruido.
- **Resultados que cambian solos.** Un contacto flojo cambia al mover los cables. Por eso el bus 1 empezó a funcionar en medio de una prueba sin reflashear.
- **Pasa la prueba de continuidad.** El modo de continuidad del multímetro pita con varias decenas de ohmios, así que no detecta una resistencia de pocos ohmios. Para el chip, esos pocos ohmios ya bastan para hacerlo fallar.

### Cómo confirmarla

1. **Resistencia de la tierra**, con el multímetro en ohmios y la placa sin alimentar. Mida entre el pin GND de cada módulo y un pin GND de la ESP32. Debe dar **menos de 1 Ω**. Mueva un poco los cables mientras mide: si el valor cambia, encontró el problema.
2. **Caída de voltaje en la tierra**, con todo funcionando. Mida en voltios DC entre el GND del módulo y el GND de la ESP32. Debe dar unos 0 mV. Si da decenas de mV o más, la tierra tiene resistencia.
3. **Tierra directa para cada módulo.** Use un cable corto propio para cada uno, del GND del módulo a un pin GND de la ESP32, sin pasar por el riel del protoboard. Si con esto los reinicios desaparecen, la hipótesis queda confirmada.

---

## 6. Advertencia: no alimentar estos módulos con 5 V

Con VIN a 5 V, el diagnóstico `[0]` pasó de `baja PASA` a `baja FALLA` en los cuatro pines, y fallaron casi todas las lecturas (59 de 60 en el izquierdo). Lo más probable es que, en estos módulos genéricos, las pull-up de SDA y SCL vayan a VIN. Entonces, con 5 V, las líneas quedan a unos 5 V, y **los GPIO de la ESP32-S3 no toleran 5 V**.

- Los módulos deben alimentarse con **3.3 V**.
- Al volver a 3.3 V, compruebe que `[0]` vuelve a dar `baja PASA` en los cuatro pines. Si algún pin sigue en `FALLA`, ese GPIO pudo dañarse; conviene mover ese bus a otros pines (cambie `PIN_I2C*_SDA` y `PIN_I2C*_SCL` en `components/config/include/config_pines.h`).
- Para comprobarlo sin riesgo, con el módulo **desconectado de la ESP32**, póngale 5 V en VIN y mida SDA–GND. Si da cerca de 5 V, el módulo no adapta los niveles.

---

## 7. Otras causas posibles, si la tierra está bien

| Causa | Cómo probarla |
|---|---|
| Falta de desacople en el módulo | Soldar un capacitor de 10 µF y otro de 100 nF entre VIN y GND, lo más cerca posible del módulo |
| Protoboard o contactos en mal estado | Conectar un sensor con cables directos del módulo a los pines de la placa |
| Headers sin soldar o mal soldados | Revisar y resoldar los pines del módulo |
| Variante genérica defectuosa o fuera de especificación | Fotografiar el módulo por ambos lados para identificar sus componentes; probar uno de otro fabricante (por ejemplo, Adafruit) |

---

## 8. Herramientas de diagnóstico disponibles

### `make prueba-luz` (`main/prueba_luz.c`)

| Paso | Qué hace |
|---|---|
| `[0]` | Sin el driver I2C, en cada bus: <br>• lee las líneas con y sin la pull-up interna; <br>• prueba que cada pin baje y suba; <br>• detecta un corto entre SDA y SCL; <br>• envía 9 pulsos de reloj para recuperar el bus; <br>• escanea por software y vuelve a probar con SDA y SCL cruzados si nadie responde; <br>• lee el ID del TSL2591 |
| `[1]`–`[3]` | Crea los buses, escanea con el driver, inicializa cada sensor y verifica sus registros |
| `[4]` | Captura 20 pares de lecturas. Ante un error, imprime el código, reinicia el bus y relee los registros (avisa con `<- el sensor se reinició`) |
| `[5]`–`[6]` | Respuesta a la ganancia y comparación entre los dos sensores |

Teclas útiles con el programa corriendo:

- `r`: leer los registros.
- `e`: escanear los buses.
- `t`: repetir la autoprueba.

Un lado sin sensor aparece como `SIN SENSOR`, no como 0 lux.

### `i2c_tools` de Espressif (independiente del proyecto)

Quedó compilado en el scratchpad de la sesión, en `/tmp/claude-1000/-home-mari-local-src-repos-github-IE-0624-Proyecto/47061c1c-5e1c-4a77-ad77-21d086f7d3c3/scratchpad/i2c_tools`. Si ya no existe, se copia desde `~/.espressif/v6.1/esp-idf/examples/peripherals/i2c/i2c_tools`, con `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y` en `sdkconfig.defaults`.

```
idf.py -p /dev/ttyACM0 flash monitor
i2cconfig --sda=8 --scl=9 --freq=50000
i2cdetect
i2cconfig --sda=10 --scl=11 --freq=50000
i2cdetect
```

---

## 9. Próximos pasos

1. Volver VIN a **3.3 V** y confirmar `baja PASA` en el paso `[0]`.
2. Medir la **resistencia de la tierra** (menos de 1 Ω) y la **caída de voltaje en la tierra** con todo funcionando.
3. Conectar **una tierra directa y corta para cada módulo** y repetir `make prueba-luz`.
4. Si persiste: agregar **capacitores de desacople**, eliminar el protoboard y fotografiar los módulos.
5. Cuando `[4]` dé 20 lecturas sin errores en los dos lados, seguir con la prueba de lados (tecla `l`) y la corrección entre sensores (`JUNIOR_LUZ_CORRECCION_DER`).

/*
 * Prueba del protocolo en la computadora (no necesita la ESP32):
 *
 *   gcc -Wall -Wextra -I components/estado/include -I components/red \
 *       -I test/stubs test/test_protocolo.c components/red/protocolo.c \
 *       -lm -o build_test && ./build_test
 */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "protocolo.h"

static int fallas = 0;

#define VERIFICAR(cond) do { \
    if (!(cond)) { printf("FALLA línea %d: %s\n", __LINE__, #cond); fallas++; } \
} while (0)

int main(void)
{
    comando_t c;

    VERIFICAR(protocolo_interpretar("MOV ADE", &c));
    VERIFICAR(c.tipo == CMD_MOVER && c.arg.mov == MOV_ADELANTE && c.origen == ORIGEN_WEB);
    VERIFICAR(protocolo_interpretar("MOV ATR", &c) && c.arg.mov == MOV_ATRAS);
    VERIFICAR(protocolo_interpretar("MOV IZQ", &c) && c.arg.mov == MOV_IZQUIERDA);
    VERIFICAR(protocolo_interpretar("MOV DER", &c) && c.arg.mov == MOV_DERECHA);
    VERIFICAR(protocolo_interpretar("ALTO", &c) && c.tipo == CMD_ALTO);
    VERIFICAR(protocolo_interpretar("PARO", &c) && c.tipo == CMD_PARO);
    VERIFICAR(protocolo_interpretar("PARO\r\n", &c) && c.tipo == CMD_PARO);
    VERIFICAR(protocolo_interpretar("REANUDAR", &c) && c.tipo == CMD_REANUDAR);
    VERIFICAR(protocolo_interpretar("VEL +", &c) && c.tipo == CMD_VELOCIDAD && c.arg.pasos == 1);
    VERIFICAR(protocolo_interpretar("VEL -", &c) && c.arg.pasos == -1);
    VERIFICAR(protocolo_interpretar("MODO LUZ", &c) && c.tipo == CMD_MODO && c.arg.modo == MODO_LUZ);
    VERIFICAR(protocolo_interpretar("MODO MANUAL", &c) && c.arg.modo == MODO_MANUAL);
    VERIFICAR(protocolo_interpretar("INFO", &c) && c.tipo == CMD_INFO);
    VERIFICAR(protocolo_interpretar("POS CERO", &c) && c.tipo == CMD_POS_CERO && c.origen == ORIGEN_WEB);
    VERIFICAR(protocolo_interpretar("CALIBRAR", &c) && c.tipo == CMD_CALIBRAR);
    VERIFICAR(!protocolo_interpretar("POS", &c));
    VERIFICAR(!protocolo_interpretar("calibrar", &c));

    /* Mensajes inválidos (prueba W11) */
    VERIFICAR(!protocolo_interpretar("", &c));
    VERIFICAR(!protocolo_interpretar("mov ade", &c));
    VERIFICAR(!protocolo_interpretar("MOV", &c));
    VERIFICAR(!protocolo_interpretar("MOV ADELANTE", &c));
    VERIFICAR(!protocolo_interpretar("{\"cmd\":\"paro\"}", &c));
    VERIFICAR(!protocolo_interpretar("XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX", &c));
    VERIFICAR(!protocolo_interpretar(NULL, &c));

    /* JSON */
    estado_sistema_t e = {
        .modo = MODO_MANUAL, .habilitado = true, .movimiento = MOV_IZQUIERDA,
        .origen_movimiento = ORIGEN_WEB, .velocidad_base = 30, .limite = 40,
        .salida_izq = -30, .salida_der = 30, .timeouts = 2, .comandos_perdidos = 0,
        .ciclo = 123456,
    };
    char buf[PROTOCOLO_LARGO_JSON];
    int n = protocolo_estado_json(&e, 1, buf, sizeof(buf));
    printf("%s\n(%d bytes)\n", buf, n);
    VERIFICAR(n > 0);
    VERIFICAR(strstr(buf, "\"mov\":\"IZQ\"") != NULL);
    VERIFICAR(strstr(buf, "\"hab\":true") != NULL);
    VERIFICAR(strstr(buf, "\"izq\":-30.0") != NULL);

    VERIFICAR(strstr(buf, "\"luz\":{\"ok\":[false,false]") != NULL);
#ifdef JUNIOR_SIN_GIRO
    VERIFICAR(strstr(buf, "\"giro\":false") != NULL);
    VERIFICAR(strstr(buf, "\"imu\":null") != NULL);
    VERIFICAR(strstr(buf, "\"pos\":{\"dist\":") != NULL);
#else
    VERIFICAR(strstr(buf, "\"giro\":true") != NULL);
    VERIFICAR(strstr(buf, "\"imu\":{") != NULL);
    VERIFICAR(strstr(buf, "\"pos\":{") != NULL);
#endif
    VERIFICAR(strstr(buf, "\"ml\":null") != NULL);     /* en manual */
    VERIFICAR(strstr(buf, "\"fin\":null") != NULL);
    VERIFICAR(buf[n - 1] == '}');

    /* Sensores, posición y modo luz */
    e.luz_ok[0] = true; e.luz_ok[1] = true;
    e.lux[0] = 312.45f; e.lux[1] = 305.1f;
    e.luz_ganancia[0] = 2; e.luz_ganancia[1] = 3; e.luz_saturada[1] = true;
    e.luz_diferencia = 0.0116f;
    e.imu_ok = true; e.rumbo = 104.25f; e.giro_dps = -3.1f;
    e.pos_x_cm = 12.34f; e.pos_y_cm = -85.0f; e.distancia_cm = 120.4f;
    e.velocidad_cm_s = 19.5f; e.pos_valida = true; e.pos_id = 2;
    e.modo = MODO_LUZ; e.luz_fase = "avanzar"; e.luz_motivo = "-"; e.luz_tramos = 3;
    e.luz_lux_ref = 1207.3f; e.luz_rumbo_objetivo = 101.4f;
    e.luz_ultimo_fin = "estacionado"; e.luz_ultimo_motivo = "sin mejora"; e.luz_fin_id = 1;
    n = protocolo_estado_json(&e, 1, buf, sizeof(buf));
    printf("%s\n(%d bytes)\n", buf, n);
    VERIFICAR(n > 0);
    VERIFICAR(strstr(buf, "\"modo\":\"luz\"") != NULL);
    VERIFICAR(strstr(buf, "\"lux\":[312.4,305.1]") != NULL || strstr(buf, "\"lux\":[312.5,305.1]") != NULL);
    VERIFICAR(strstr(buf, "\"sat\":[false,true]") != NULL);
    VERIFICAR(strstr(buf, "\"g\":[2,3]") != NULL);
#ifdef JUNIOR_SIN_GIRO
    VERIFICAR(strstr(buf, "rumbo") == NULL && strstr(buf, "\"x\":") == NULL);
    VERIFICAR(strstr(buf, "\"obj\":") == NULL);
    VERIFICAR(strstr(buf, "\"dist\":120.4,\"v\":19.5,\"id\":2") != NULL);
#else
    VERIFICAR(strstr(buf, "\"rumbo\":104.2") != NULL || strstr(buf, "\"rumbo\":104.3") != NULL);
    VERIFICAR(strstr(buf, "\"x\":12.3,\"y\":-85.0") != NULL);
#endif
    VERIFICAR(strstr(buf, "\"id\":2") != NULL);
    VERIFICAR(strstr(buf, "\"ml\":{\"fase\":\"avanzar\"") != NULL);
    VERIFICAR(strstr(buf, "\"tramos\":3") != NULL);
    VERIFICAR(strstr(buf, "\"fin\":{\"tipo\":\"estacionado\",\"motivo\":\"sin mejora\",\"id\":1}") != NULL);

    /* En modo luz pero sin fase (no debería pasar): ml = null, no se cae */
    e.luz_fase = NULL;
    n = protocolo_estado_json(&e, 1, buf, sizeof(buf));
    VERIFICAR(n > 0 && strstr(buf, "\"ml\":null") != NULL);
    e.luz_fase = "avanzar";

    /* NaN e infinito no deben llegar al JSON (JSON.parse fallaría) */
    e.lux[0] = NAN; e.rumbo = INFINITY; e.pos_x_cm = -INFINITY;
    n = protocolo_estado_json(&e, 1, buf, sizeof(buf));
    VERIFICAR(n > 0);
    VERIFICAR(strstr(buf, "nan") == NULL && strstr(buf, "inf") == NULL);

    /* Comillas y barras en un texto se escapan */
    e.luz_motivo = "con \"comillas\" y \\barra";
    n = protocolo_estado_json(&e, 1, buf, sizeof(buf));
    VERIFICAR(n > 0 && strstr(buf, "con \\\"comillas\\\" y \\\\barra") != NULL);

    /* Peor caso de largo: todo al máximo, textos más largos de modo_luz.c */
    e.timeouts = 4294967295u; e.comandos_perdidos = 4294967295u; e.ciclo = 4294967295u;
    e.salida_izq = -100; e.salida_der = -100; e.velocidad_base = 100; e.limite = 100;
    e.lux[0] = -88000.5f; e.lux[1] = -88000.5f; e.luz_diferencia = -1.0f;
    e.rumbo = -123456.7f; e.giro_dps = -2000.0f;
    e.pos_x_cm = -1234567.8f; e.pos_y_cm = -1234567.8f; e.distancia_cm = 12345678.9f;
    e.velocidad_cm_s = -999.9f; e.pos_id = 4294967295u;
    e.luz_fase = "medir referencia";
    e.luz_motivo = "rumbo invertido (JUNIOR_IMU_RUMBO_INVERTIDO)";
    e.luz_tramos = 255; e.luz_lux_ref = -88000.5f; e.luz_rumbo_objetivo = -123456.7f;
    e.luz_aviso_intercambio = true;
    e.luz_ultimo_fin = "estacionado";
    e.luz_ultimo_motivo = "no completó el giro (suba duty_giro)";
    e.luz_fin_id = 4294967295u;
    n = protocolo_estado_json(&e, 99, buf, sizeof(buf));
    printf("peor caso: %d bytes de %d\n", n, PROTOCOLO_LARGO_JSON);
    VERIFICAR(n > 0);
    VERIFICAR(n < PROTOCOLO_LARGO_JSON - 64);   /* margen */
    VERIFICAR(protocolo_estado_json(&e, 1, buf, 20) == -1);
    VERIFICAR(protocolo_estado_json(&e, 99, buf, (size_t)n) == -1);   /* sin lugar para el '\0' */
    VERIFICAR(protocolo_estado_json(&e, 99, buf, (size_t)n + 1) == n);

    printf(fallas ? "\n%d FALLAS\n" : "\nTodo bien\n", fallas);
    return fallas ? 1 : 0;
}

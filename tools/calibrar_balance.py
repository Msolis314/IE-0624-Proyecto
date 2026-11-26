#!/usr/bin/env python3
"""
Balance de ruedas para el modo luz SIN giroscopio (calibración SG2).

Se avanza en línea recta con la consola (w, al 30 %) una distancia L y se
mide cuánto se desvió hacia un lado. Con el ancho de vía b (distancia entre
los centros de las dos ruedas) se calcula la relación de velocidades de las
ruedas y el valor de CONFIG_JUNIOR_LUZ_SG_BALANCE_DER.

Uso:
    python3 tools/calibrar_balance.py --ancho 30 --distancia 200 --desvio 18 --lado derecha

    --ancho      ancho de vía b (cm)
    --distancia  distancia recorrida hacia adelante L (cm)
    --desvio     desvío lateral al final (cm)
    --lado       hacia dónde se desvió: izquierda o derecha
    --actual     valor actual de JUNIOR_LUZ_SG_BALANCE_DER (%%; por defecto 100)

Modelo: con las ruedas a velocidades vL y vR, la plataforma recorre un arco de
curvatura k = 2 (vL - vR) / (b (vL + vR)). Un arco que avanza L y se desvía x
tiene radio R = (L^2 + x^2) / (2 x), y k = 1 / R.
"""

import argparse


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ancho", type=float, required=True)
    ap.add_argument("--distancia", type=float, required=True)
    ap.add_argument("--desvio", type=float, required=True)
    ap.add_argument("--lado", choices=["izquierda", "derecha"], required=True)
    ap.add_argument("--actual", type=float, default=100.0)
    a = ap.parse_args()

    if a.distancia <= 0 or a.ancho <= 0:
        raise SystemExit("ancho y distancia deben ser positivos")

    # Desvío a la derecha: la rueda derecha es más lenta (k > 0)
    signo = 1.0 if a.lado == "derecha" else -1.0
    if a.desvio <= 0:
        print("Sin desvío: no hace falta corregir.")
        print(f"CONFIG_JUNIOR_LUZ_SG_BALANCE_DER={round(a.actual)}")
        return
    # Arco que pasa por (desvío, distancia): radio R = (L^2 + x^2) / (2 x)
    k = signo * 2.0 * a.desvio / (a.distancia ** 2 + a.desvio ** 2)
    kb2 = k * a.ancho / 2.0
    r = (1.0 - kb2) / (1.0 + kb2)          # vR / vL
    nuevo = a.actual / r

    print(f"curvatura {k * 100:.3f} 1/m, rueda derecha / izquierda = {r:.3f}")
    if not 70 <= nuevo <= 140:
        print("Aviso: el resultado sale del rango permitido (70 a 140 %); "
              "revise la medición o la mecánica de las ruedas.")
    nuevo = min(140.0, max(70.0, nuevo))
    print(f"CONFIG_JUNIOR_LUZ_SG_BALANCE_DER={round(nuevo)}")


if __name__ == "__main__":
    main()

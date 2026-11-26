#!/usr/bin/env python3
"""
Calcula v30 y la zona muerta de la odometría a partir de corridas en el piso.

Cada corrida: duty usado (%), distancia que estimó la plataforma (cm, campo
"Distancia" de la app o "distancia" de la tecla i) y distancia real medida
con la cinta (cm). Los valores actuales son los que tenía el firmware
cuando se hicieron las corridas.

Uso:
    python3 tools/calibrar_odometria.py --v30 200 --zm 8 \
        30:85.2:97.0 30:84.0:95.5 30:86.1:98.2 20:40.3:41.0 40:130.5:142.0

    (v30 en mm/s, como en make menuconfig; cada corrida es duty:estimada:real)

Con una sola duty (30 %) solo se corrige v30. Con dos o más duties distintas
se ajusta una recta v(duty) y se obtienen v30 y la zona muerta.
"""

import argparse
import sys


def v_modelo(u, v30, zm):
    """Velocidad (cm/s) que el firmware atribuye a la duty u (igual que odometria.c)."""
    a = abs(u)
    if a <= zm or zm >= 30:
        return 0.0
    return v30 * (a - zm) / (30 - zm)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--v30", type=float, required=True,
                    help="JUNIOR_ODOM_V30_MM_S usado en las corridas (mm/s)")
    ap.add_argument("--zm", type=float, required=True,
                    help="JUNIOR_ODOM_ZONA_MUERTA usado en las corridas (%%)")
    ap.add_argument("corridas", nargs="+", help="duty:estimada_cm:real_cm")
    args = ap.parse_args()

    v30_cm = args.v30 / 10.0
    puntos = []   # (duty, velocidad real cm/s)
    print(f"{'duty':>5} {'estimada':>9} {'real':>8} {'real/est':>9} {'v modelo':>9} {'v real':>8}")
    for c in args.corridas:
        try:
            u, est, real = (float(x) for x in c.split(":"))
        except ValueError:
            sys.exit(f"corrida inválida: {c} (formato duty:estimada:real)")
        vm = v_modelo(u, v30_cm, args.zm)
        if est <= 0 or vm <= 0:
            sys.exit(f"corrida {c}: la estimada debe ser > 0 y la duty mayor que la zona muerta")
        # La plataforma estimó est = vm * t, así que t = est / vm y v real = real / t
        vr = vm * real / est
        puntos.append((u, vr))
        print(f"{u:5.0f} {est:9.1f} {real:8.1f} {real / est:9.3f} {vm:9.2f} {vr:8.2f}")

    duties = sorted({u for u, _ in puntos})
    if len(duties) == 1:
        r = sum(vr for _, vr in puntos) / len(puntos) / v_modelo(duties[0], v30_cm, args.zm)
        v30_nuevo = args.v30 * r
        print(f"\nUna sola duty: se corrige solo v30 (factor {r:.3f}).")
        print(f"CONFIG_JUNIOR_ODOM_V30_MM_S={round(v30_nuevo)}")
        print(f"CONFIG_JUNIOR_ODOM_ZONA_MUERTA={round(args.zm)}   (sin cambio)")
        return

    # Recta por mínimos cuadrados: v = a * u + b
    n = len(puntos)
    su = sum(u for u, _ in puntos)
    sv = sum(v for _, v in puntos)
    suu = sum(u * u for u, _ in puntos)
    suv = sum(u * v for u, v in puntos)
    den = n * suu - su * su
    a = (n * suv - su * sv) / den
    b = (sv - a * su) / n
    if a <= 0:
        sys.exit("la velocidad no aumenta con la duty: revise las mediciones")
    zm = -b / a
    v30 = a * 30 + b
    resid = max(abs(v - (a * u + b)) for u, v in puntos)

    print(f"\nRecta: v = {a:.3f} * duty {b:+.2f}  (cm/s); residuo máximo {resid:.2f} cm/s")
    if zm < 0 or zm >= 29:
        print(f"Zona muerta calculada fuera de rango ({zm:.1f} %): se deja la actual.")
        zm = args.zm
    print(f"CONFIG_JUNIOR_ODOM_V30_MM_S={round(v30 * 10)}")
    print(f"CONFIG_JUNIOR_ODOM_ZONA_MUERTA={round(zm)}")
    if resid > 0.1 * v30:
        print("Aviso: el residuo es mayor que 10 % de v30; el modelo lineal no ajusta bien "
              "(anótelo como limitación en el informe).")


if __name__ == "__main__":
    main()

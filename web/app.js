'use strict';

/*
 * Aplicación de control de Junior.
 *
 * Mientras un botón de dirección está presionado se repite "MOV xxx" cada
 * 100 ms. La ESP32 detiene la plataforma si pasan 500 ms sin repetición,
 * así que soltar el botón, perder el WiFi o cerrar la pestaña la detiene.
 * Al soltar se envía además "ALTO" para no esperar el timeout.
 */


const PERIODO_REPETICION_MS = 100;
const ESPERA_RECONEXION_MS = 1000;
const TELEMETRIA_VIEJA_MS = 1500;

const NOMBRE_MOV = {ADE: 'Adelante', ATR: 'Atrás', IZQ: 'Izquierda', DER: 'Derecha', NIN: 'Detenido'};

const $ = (id) => document.getElementById(id);

let ws = null;
let movActual = null;
let temporizador = null;
let ultimaTelemetria = null;

/* Conexión WebSocket */

function conectar () {
  ws = new WebSocket(`ws://${location.host}/ws`);

  ws.onopen = () => mostrarConexion('ok');
  ws.onclose = () => {
    terminarMovimiento(false);
    mostrarConexion('mal');
    setTimeout(conectar, ESPERA_RECONEXION_MS);
  };
  ws.onerror = () => ws.close();
  ws.onmessage = (ev) => {
    try {
      mostrarEstado(JSON.parse(ev.data));
      ultimaTelemetria = Date.now();
    } catch (e) {
      console.warn('telemetría inválida', ev.data);
    }
  };
}

function enviar(texto) {
    if (ws && ws.readyState === WebSocket.OPEN) {
        ws.send(texto);
    }
}

function mostrarConexion(estado) {
  const chip = $('conexion');
  const textos = { ok: 'Conectado', mal: 'Desconectado', aviso: 'Sin datos' };
  chip.textContent = textos[estado];
  chip.className = 'chip ' + (estado === 'ok' ? 'chip-ok' : estado === 'aviso' ? 'chip-aviso' : 'chip-mal');
  document.body.classList.toggle('sin-conexion', estado !== 'ok');
}

/* Si llega conexión pero no telemetría, algo anda mal en la ESP32 */
setInterval(() => {
  if (ws && ws.readyState === WebSocket.OPEN) {
    mostrarConexion(Date.now() - ultimaTelemetria > TELEMETRIA_VIEJA_MS ? 'aviso' : 'ok');
  }
}, 500);


// Movimiento

function iniciarMovimiento(mov) {
  if (movActual === mov) return;
  clearInterval(temporizador);
  movActual = mov;
  enviar('MOV ' + mov);
  temporizador = setInterval(() => enviar('MOV ' + movActual), PERIODO_REPETICION_MS);
  resaltar(mov);
}

function terminarMovimiento(enviarAlto = true) {
  if (movActual === null) return;
  clearInterval(temporizador);
  temporizador = null;
  movActual = null;
  if (enviarAlto) enviar('ALTO');
  resaltar(null);
}

function resaltar(mov) {
  document.querySelectorAll('.dir').forEach((b) => {
    b.classList.toggle('activo', b.dataset.mov === mov);
  });
}

document.querySelectorAll('.dir').forEach((boton) => {
  const mov = boton.dataset.mov;
  boton.addEventListener('pointerdown', (ev) => {
    ev.preventDefault();
    iniciarMovimiento(mov);
  });
  /* Soltar, salir del botón o que el sistema cancele el toque detienen */
  ['pointerup', 'pointerleave', 'pointercancel'].forEach((tipo) =>
    boton.addEventListener(tipo, () => {
      if (movActual === mov) terminarMovimiento();
    })
  );
  boton.addEventListener('contextmenu', (ev) => ev.preventDefault());
});

/* Cambiar de pestaña o de aplicación también detiene */
window.addEventListener('blur', () => terminarMovimiento());
document.addEventListener('visibilitychange', () => {
  if (document.hidden) terminarMovimiento();
});

// Otros botones

$('alto').addEventListener('click', () => { terminarMovimiento(false); enviar('ALTO'); });
$('paro').addEventListener('pointerdown', () => { terminarMovimiento(false); enviar('PARO'); });
$('reanudar').addEventListener('click', () => enviar('REANUDAR'));
$('vel-mas').addEventListener('click', () => enviar('VEL +'));
$('vel-menos').addEventListener('click', () => enviar('VEL -'));
$('modo-manual').addEventListener('click', () => enviar('MODO MANUAL'));
$('modo-luz').addEventListener('click', () => enviar('MODO LUZ'));
$('calibrar').addEventListener('click', () => enviar('CALIBRAR'));
$('pos-cero').addEventListener('click', () => enviar('POS CERO'));


// Teclado (laptop)

const TECLAS_MOV = {
  w: 'ADE', ArrowUp: 'ADE',
  s: 'ATR', ArrowDown: 'ATR',
  a: 'IZQ', ArrowLeft: 'IZQ',
  d: 'DER', ArrowRight: 'DER',
};

document.addEventListener('keydown', (ev) => {
  const mov = TECLAS_MOV[ev.key];
  if (mov) {
    ev.preventDefault();
    if (!ev.repeat) iniciarMovimiento(mov);
    return;
  }
  if (ev.repeat) return;
  switch (ev.key) {
    case 'p': case 'P': case ' ': terminarMovimiento(false); enviar('PARO'); break;
    case 'x': case 'X': terminarMovimiento(false); enviar('ALTO'); break;
    case 'r': case 'R': enviar('REANUDAR'); break;
    case '+': enviar('VEL +'); break;
    case '-': enviar('VEL -'); break;
    case 'l': case 'L': enviar('MODO LUZ'); break;
    case 'm': case 'M': enviar('MODO MANUAL'); break;
    case 'o': case 'O': enviar('POS CERO'); break;
    case 'g': case 'G': enviar('CALIBRAR'); break;
  }
});

document.addEventListener('keyup', (ev) => {
  const mov = TECLAS_MOV[ev.key];
  if (mov && movActual === mov) terminarMovimiento();
});


// Telemetría

function mostrarBarra(idBarra, idTexto, valor) {
  const barra = $(idBarra);
  const v = Math.max(-100, Math.min(100, valor));
  const ancho = Math.abs(v) / 2;
  barra.style.width = ancho + '%';
  barra.style.left = v >= 0 ? '50%' : (50 - ancho) + '%';
  barra.classList.toggle('negativo', v < 0);
  $(idTexto).textContent = (v > 0 ? '+' : '') + v.toFixed(0) + ' %';
}

function mostrarEstado(e) {
  const hab = $('habilitado');
  hab.textContent = e.hab ? 'Habilitados' : 'En paro';
  hab.className = 'chip ' + (e.hab ? 'chip-ok' : 'chip-mal');

  $('modo').textContent = e.modo === 'luz' ? 'Luz' : 'Manual';
  $('movimiento').textContent = (NOMBRE_MOV[e.mov] || e.mov) + (e.mov !== 'NIN' ? ` (${e.origen})` : '');
  $('vb').textContent = e.vb + ' %';
  $('lim').textContent = `límite ${e.lim} %`;

  mostrarBarra('barra-izq', 'salida-izq', e.izq);
  mostrarBarra('barra-der', 'salida-der', e.der);

  $('modo-manual').classList.toggle('activo', e.modo === 'manual');
  $('modo-luz').classList.toggle('activo', e.modo === 'luz');

  $('clientes').textContent = e.clientes;
  $('timeouts').textContent = e.timeouts;
  $('perdidos').textContent = e.perdidos;
  $('ciclo').textContent = e.ciclo;

  /* Cada parte tolera que el campo falte (firmware anterior) */
  mostrarModoLuz(e.ml, e.fin);
  mostrarLuz(e.luz);
  mostrarImu(e.imu);
  mostrarPosicion(e.pos);
  actualizarCalibrar(e);
}

// Modo luz

const NOMBRE_FASE = {
  'inicio': 'Esperando que esté quieta',
  'barrido': 'Barrido de 360°',
  'orientar': 'Orientándose',
  'medir referencia': 'Midiendo antes del tramo',
  'avanzar': 'Avanzando un tramo',
  'medir tramo': 'Midiendo después del tramo',
  'retroceder': 'Retrocediendo',
  'estacionado': 'Estacionada',
  'error': 'Error',
};

function mostrarModoLuz(ml, fin) {
  const caja = $('ml-estado');
  if (ml) {
    caja.classList.remove('oculto');
    let fase = NOMBRE_FASE[ml.fase] || ml.fase;
    if ((ml.fase === 'estacionado' || ml.fase === 'error') && ml.motivo && ml.motivo !== '-') {
      fase += ` (${ml.motivo})`;
    }
    $('ml-fase').textContent = fase;
    $('ml-tramos').textContent = ml.tramos;
    $('ml-ref').textContent = ml.ref > 0 ? formatoLux(ml.ref) : '—';
    $('ml-obj').textContent = (ml.fase === 'inicio' || ml.fase === 'barrido') ? '—' : normalizar(ml.obj).toFixed(0) + '°';
    $('ml-aviso').classList.toggle('oculto', !ml.aviso);
  } else {
    caja.classList.add('oculto');
  }

  /* El resultado de la última búsqueda queda visible al volver a manual */
  const p = $('ml-fin');
  if (fin && !ml) {
    p.classList.remove('oculto');
    p.classList.toggle('error', fin.tipo === 'error');
    p.textContent = fin.tipo === 'error'
      ? `La última búsqueda terminó con un error: ${fin.motivo}. Volvió a manual.`
      : `Última búsqueda: estacionada (${fin.motivo}).`;
  } else {
    p.classList.add('oculto');
  }
}

// Luz

const LUX_MIN = 0.1;
const LUX_MAX = 88000;
const NOMBRE_GANANCIA = ['1x', '25x', '428x', '9876x'];

function formatoLux(v) {
  if (v >= 10000) return (v / 1000).toFixed(1) + ' klux';
  if (v >= 100) return v.toFixed(0) + ' lux';
  return v.toFixed(1) + ' lux';
}

function mostrarSensorLuz(lado, ok, lux, sat) {
  const barra = $('luz-barra-' + lado);
  const texto = $('luz-' + lado);
  barra.classList.toggle('sin-dato', !ok);
  barra.classList.toggle('saturada', ok && sat);
  if (!ok) {
    texto.textContent = 'sin sensor';
    return;
  }
  const v = Math.max(LUX_MIN, lux);
  const pct = 100 * (Math.log10(v) - Math.log10(LUX_MIN)) / (Math.log10(LUX_MAX) - Math.log10(LUX_MIN));
  barra.style.width = Math.max(0, Math.min(100, pct)) + '%';
  texto.textContent = formatoLux(lux) + (sat ? ' SAT' : '');
}

function mostrarLuz(luz) {
  if (!luz) return;
  mostrarSensorLuz('izq', luz.ok[0], luz.lux[0], luz.sat[0]);
  mostrarSensorLuz('der', luz.ok[1], luz.lux[1], luz.sat[1]);

  const ambos = luz.ok[0] && luz.ok[1];
  const d = Math.max(-1, Math.min(1, luz.d));
  /* d > 0: más luz a la izquierda, la marca va a la izquierda */
  $('d-marca').style.left = (50 - d * 50) + '%';
  $('d-valor').textContent = ambos ? (d > 0 ? '+' : '') + d.toFixed(2) : '—';

  let detalle = 'Faltan sensores de luz.';
  if (ambos) {
    if (Math.abs(d) <= 0.06) detalle = 'Luz equilibrada entre los dos lados.';
    else detalle = 'Más luz hacia la ' + (d > 0 ? 'izquierda' : 'derecha') + '.';
  }
  $('luz-detalle').textContent = detalle;
  $('ganancias').textContent = `${NOMBRE_GANANCIA[luz.g[0]] || '?'} / ${NOMBRE_GANANCIA[luz.g[1]] || '?'}`;
}

// Orientación

function normalizar(grados) {
  return ((grados % 360) + 360) % 360;
}

let imuCalibrando = false;
let rumboActual = 0;

function mostrarImu(imu) {
  if (!imu) return;
  imuCalibrando = !!imu.cal;
  rumboActual = imu.rumbo;
  const chip = $('imu-chip');
  if (imu.cal) {
    chip.textContent = 'Calibrando: no la mueva';
    chip.className = 'chip chip-aviso';
  } else if (imu.ok) {
    chip.textContent = 'OK';
    chip.className = 'chip chip-ok';
  } else {
    chip.textContent = 'Sin IMU';
    chip.className = 'chip chip-mal';
  }
  document.body.classList.toggle('calibrando', imuCalibrando);

  /* El rumbo es continuo (no salta de 359 a 0 grados): la flecha no da la vuelta entera */
  $('brujula-flecha').style.transform = `rotate(${imu.rumbo}deg)`;
  $('brujula').classList.toggle('sin-dato', !imu.ok);
  $('rumbo').textContent = normalizar(imu.rumbo).toFixed(0) + '°';
  $('giro').textContent = (imu.giro > 0 ? '+' : '') + imu.giro.toFixed(1) + ' °/s';
  $('rumbo-crudo').textContent = imu.rumbo.toFixed(1) + '°';
}

function actualizarCalibrar(e) {
  const quieta = e.mov === 'NIN' && Math.abs(e.izq) < 0.5 && Math.abs(e.der) < 0.5;
  const enBusqueda = e.modo === 'luz' && !(e.ml && e.ml.fase === 'estacionado');
  const imuOk = e.imu ? e.imu.ok : false;
  const b = $('calibrar');
  b.disabled = !quieta || enBusqueda || imuCalibrando || !imuOk;
  b.textContent = imuCalibrando ? 'Calibrando…' : 'Calibrar giroscopio';
}

// Posición

const MAX_PUNTOS = 3000;
const PASO_PUNTO_CM = 1;
const ESCALA_MIN_CM = 100;   /* el mapa muestra al menos +/-1 m */

let recorrido = [];
let idPosicion = null;
let ultimaPos = null;

function mostrarPosicion(pos) {
  if (!pos) return;
  if (pos.id !== idPosicion) {
    idPosicion = pos.id;
    recorrido = [];
  }
  const ultimo = recorrido[recorrido.length - 1];
  if (!ultimo || Math.hypot(pos.x - ultimo.x, pos.y - ultimo.y) >= PASO_PUNTO_CM) {
    recorrido.push({ x: pos.x, y: pos.y });
    if (recorrido.length > MAX_PUNTOS) recorrido.shift();
  }
  ultimaPos = pos;

  $('pos-x').textContent = pos.x.toFixed(1) + ' cm';
  $('pos-y').textContent = pos.y.toFixed(1) + ' cm';
  $('pos-dist').textContent = pos.dist >= 1000 ? (pos.dist / 100).toFixed(2) + ' m' : pos.dist.toFixed(1) + ' cm';
  $('pos-v').textContent = pos.v.toFixed(1) + ' cm/s';
  $('pos-chip').className = 'chip chip-aviso' + (pos.ok ? ' oculto' : '');
  $('puntos').textContent = recorrido.length;
  dibujarMapa();
}

function pasoCuadricula(extension) {
  const pasos = [10, 25, 50, 100, 200, 500, 1000, 2000, 5000];
  for (const p of pasos) {
    if (extension / p <= 5) return p;
  }
  return 10000;
}

function dibujarMapa() {
  const lienzo = $('mapa');
  const dpr = window.devicePixelRatio || 1;
  const lado = lienzo.clientWidth;
  if (lado === 0) return;
  if (lienzo.width !== Math.round(lado * dpr)) {
    lienzo.width = Math.round(lado * dpr);
    lienzo.height = Math.round(lado * dpr);
  }
  const ctx = lienzo.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, lado, lado);

  const css = getComputedStyle(document.documentElement);
  const color = (n) => css.getPropertyValue(n).trim();

  /* Escala: el origen al centro y todo el recorrido a la vista */
  let ext = ESCALA_MIN_CM;
  for (const p of recorrido) ext = Math.max(ext, Math.abs(p.x), Math.abs(p.y));
  ext *= 1.15;
  const c = lado / 2;
  const k = c / ext;                       /* px por cm */
  const aPx = (p) => [c + p.x * k, c - p.y * k];

  /* Cuadrícula */
  const paso = pasoCuadricula(ext);
  ctx.strokeStyle = color('--borde');
  ctx.lineWidth = 1;
  ctx.beginPath();
  for (let v = paso; v <= ext; v += paso) {
    for (const s of [v, -v]) {
      ctx.moveTo(c + s * k, 0); ctx.lineTo(c + s * k, lado);
      ctx.moveTo(0, c - s * k); ctx.lineTo(lado, c - s * k);
    }
  }
  ctx.stroke();
  ctx.strokeStyle = color('--tenue');
  ctx.beginPath();
  ctx.moveTo(c, 0); ctx.lineTo(c, lado);
  ctx.moveTo(0, c); ctx.lineTo(lado, c);
  ctx.stroke();

  ctx.fillStyle = color('--tenue');
  ctx.font = '11px system-ui, sans-serif';
  ctx.fillText(`cuadro: ${paso >= 100 ? paso / 100 + ' m' : paso + ' cm'}`, 6, lado - 6);

  /* Recorrido */
  const confiable = !ultimaPos || ultimaPos.ok;
  if (recorrido.length > 1) {
    ctx.strokeStyle = confiable ? color('--acento') : color('--tenue');
    ctx.lineWidth = 2;
    ctx.lineJoin = 'round';
    ctx.beginPath();
    recorrido.forEach((p, i) => {
      const [x, y] = aPx(p);
      if (i === 0) ctx.moveTo(x, y); else ctx.lineTo(x, y);
    });
    ctx.stroke();
  }

  /* Origen */
  ctx.fillStyle = color('--tenue');
  ctx.beginPath();
  ctx.arc(c, c, 3, 0, 2 * Math.PI);
  ctx.fill();

  /* Plataforma: triángulo orientado con el rumbo (0 grados = arriba, + = horario) */
  if (ultimaPos) {
    const [x, y] = aPx(ultimaPos);
    ctx.save();
    ctx.translate(x, y);
    ctx.rotate(rumboActual * Math.PI / 180);
    ctx.fillStyle = confiable ? color('--acento') : color('--aviso');
    ctx.beginPath();
    ctx.moveTo(0, -10); ctx.lineTo(7, 7); ctx.lineTo(0, 3); ctx.lineTo(-7, 7);
    ctx.closePath();
    ctx.fill();
    ctx.restore();
  }
}

window.addEventListener('resize', dibujarMapa);

mostrarConexion('mal');
conectar();
# Manual de usuario — Imago Payload Control

Imago Payload Control opera el payload **Gremsy Orus L** desde un iPad o iPhone, un teléfono o
tablet Android, o una PC con Windows o Linux: video en vivo, gimbal, cámara EO con zoom,
cámara térmica, seguimiento de objetivos y detección por IA.

Los nombres de botones y pantallas se escriben en inglés, tal como aparecen en la app.

> Este manual describe la app de iOS/iPadOS, que es la referencia. Las diferencias de Android y
> de escritorio se indican en cada sección y se resumen en
> [Diferencias por plataforma](#14-diferencias-por-plataforma).

## Contenido

1. [Antes de empezar](#1-antes-de-empezar)
2. [Instalación](#2-instalación)
3. [Conectarse al payload](#3-conectarse-al-payload)
4. [La pantalla de operación](#4-la-pantalla-de-operación)
5. [Cámara](#5-cámara)
6. [Gimbal](#6-gimbal)
7. [Seguimiento, Point y detección IA](#7-seguimiento-point-y-detección-ia)
8. [Modo térmico (barra IR)](#8-modo-térmico-barra-ir)
9. [Fotos y videos del payload (Media)](#9-fotos-y-videos-del-payload-media)
10. [Ajustes](#10-ajustes)
11. [Mandos, gamepads y HOTAS](#11-mandos-gamepads-y-hotas)
12. [Diagnóstico: HUD y registro](#12-diagnóstico-hud-y-registro)
13. [Solución de problemas](#13-solución-de-problemas)
14. [Diferencias por plataforma](#14-diferencias-por-plataforma)
15. [Visor Meta Quest 3 (experimental)](#15-visor-meta-quest-3-experimental)

---

## 1. Antes de empezar

| Plataforma | Requisito |
| --- | --- |
| iPad / iPhone | iPadOS / iOS 17 o posterior |
| Mac | macOS 14 o posterior, Apple silicon o Intel |
| Android | Android 7.0 o posterior, teléfono o tablet, en horizontal |
| Windows | Windows 10 u 11 de 64 bits |
| Linux | Distribución de 64 bits con Qt 6 y FFmpeg |

Necesita además:

- Una Orus L encendida y alcanzable por red: a través de **Herelink** (lo habitual) o por cable
  Ethernet directo.
- Su **IP** (la misma que se usa en Payload Plus; con Herelink suele ser `192.168.144.x`) y, si
  el video viene de Herelink, la dirección RTSP (normalmente
  `rtsp://192.168.43.1:8554/fpv_stream`).
- Opcional: un gamepad (Xbox, PlayStation, MFi) o un HOTAS.

## 2. Instalación

- **iPad / iPhone**: distribución interna (TestFlight o instalación desde Xcode). En la primera
  conexión iOS pide permiso de **Red local**: hay que permitirlo, o la app no podrá conectarse
  (Ajustes de iOS › Privacidad › Red local › Imago Payload, si se rechazó).
- **Mac**: abrir el `.dmg` que entrega Imago y arrastrar **Imago Payload** a Aplicaciones. Está
  firmado y notarizado por Apple, así que abre sin advertencias. En la primera conexión macOS
  pide permiso de **Red local**: hay que permitirlo (Ajustes del Sistema › Privacidad y
  seguridad › Red local, si se rechazó).
- **Android**: instalar el APK firmado que entrega Imago (permitir la instalación desde esa
  fuente cuando Android lo pida).
- **Windows**: descomprimir la carpeta entregada y ejecutar `ImagoPayloadControl.exe`. No requiere
  instalación.
- **Linux**: ejecutar `ImagoPayloadControl` desde la carpeta de compilación o el paquete
  entregado.

## 3. Conectarse al payload

### Perfiles de conexión

La app guarda **perfiles**: cada uno dice cómo llegar a un payload. Vienen tres de fábrica:

| Perfil | Uso |
| --- | --- |
| **Orus L · Herelink** | Control a la IP `192.168.144.240` por el puente Ethernet de Herelink, video desde Herelink |
| **Orus L · Direct** | Orus L por cable a `192.168.55.1`, video anunciado por el propio payload |
| **orus-sim …** | Simulador para pruebas sin hardware |

Para elegir o editar perfiles, toque el botón de **conexiones** (icono de deslizadores) en la
barra superior, o **Edit connections…** en el panel de conexión.

Campos de un perfil:

| Campo | Qué es |
| --- | --- |
| **Name** | Nombre a mostrar |
| **View only** | Solo visor: el equipo muestra el video, el HUD, el tracking y las detecciones, y no manda nada al payload (ver abajo). Apagado por defecto |
| **Payload (MAVLink)** › modo | **Payload IP**: la app envía a la IP de la Orus L (recomendado, menor latencia). **Listen (forwarded)**: la app escucha el MAVLink que reenvía Herelink (puerto 14550) |
| **Payload IP**, **MAVLink port** | IP de la Orus L y su puerto (14566) |
| **Listen port** | Solo en modo escucha (0 = 14550) |
| **Aircraft telemetry (UDP 14550)** | Solo con **Payload IP**. Escucha además en el puerto 14550 el MAVLink del avión que reenvía Herelink: altura, velocidades, batería y posición (las cifras y el mapa de la sección 4) y la parte del avión en el `.tlog`. Encendido por defecto en iPad/iPhone y Android, **apagado en PC**: si una estación de tierra en el mismo equipo escucha en 14550, cada paquete llega solo a una de las dos. Si el puerto no se puede abrir: "No aircraft telemetry: port 14550 cannot be opened (…)" |
| **Video (RTSP)** › URL | Vacío = usar el video que anuncia el payload |
| **Transport** | **Auto** (UDP; pasa a TCP solo si UDP nunca entregó nada en la conexión: dos intentos seguidos sin paquetes), **UDP** o **TCP**. Una vez que UDP funcionó, un corte posterior se espera y se reconecta por UDP: TCP sobre un enlace con pérdidas convierte cada pérdida en retraso. Si el primer intento UDP no recibe nada, el segundo intenta abrir el paso por un router con NAT (ver "Video: no RTP over UDP, opening the NAT" en problemas frecuentes); en **UDP** lo sigue haciendo en cada reconexión y nunca pasa a TCP |
| **Resync when behind** | Si el video se queda atrasado ese tiempo (300 ms, 500 ms, 1 s) durante 2 s, la app reinicia el stream para volver a vivo. **Never** lo desactiva |
| **Smoothing** | Muestra a su ritmo los cuadros que llegan en ráfagas, a cambio de hasta ese retraso (50–200 ms). **Off** = mínima latencia |
| **Advanced** › **Gimbal commands** | **Autopilot gimbal manager** (el gimbal se mueve a través de PX4; la app pide el control al conectar; **predeterminado** desde el 2026-11-30), **Gimbal v2 (direct)** (directo al gimbal, sin autopiloto de por medio), **Mount control** (protocolo antiguo). Al abrir la versión nueva, los perfiles que estaban en *Gimbal v2 (direct)* (el predeterminado anterior) pasan una sola vez a *Autopilot gimbal manager*; si se vuelve a elegir *direct*, se respeta. El perfil del simulador en el mismo equipo sigue en *direct* |
| **Set RC mode to standard** | Pone el RC de la Orus L en modo estándar al conectar |
| **Keep Wi-Fi awake (experimental)** | Envía un paquete diminuto 30 veces por segundo para que el Wi-Fi de la tablet no dormite y entregue video a saltos. El paquete va al equipo más cercano (el router o la unidad de tierra del Herelink de donde viene el video), no al payload: no ocupa el enlace de radio. Apagarlo si el video se congela |

Los cambios se aplican la próxima vez que se conecta.

**Solo visor (View only).** Para una segunda pantalla junto a la del operador (otra tablet, la
PC o el visor VR): con **View only** encendido en el perfil, el equipo ve todo lo que ve el
operador (video, actitud, mapa, cifras del avión, enlace de radio, tracking y detecciones, la
escala térmica) pero no puede mover nada: no aparecen los rieles de cámara y gimbal ni el
joystick, la barra térmica se ve pero no responde, tocar la imagen no inicia un tracking, el
gamepad no manda nada y la app nunca pide el control del gimbal manager. Arriba dice **View
only**. En **Settings** los ajustes del payload se cambian por una nota; en **Media** se puede
descargar pero no borrar. Aunque se tocara algo, el core no envía ningún comando en este modo.
En la PC, `--view-only` en la línea de comandos hace lo mismo solo para esa ejecución. En el
visor VR no aparecen los rieles, la píldora **PAYLOAD** ni los botones de la barra térmica, el
head tracking no arranca y los controles solo despejan la vista y colocan la pantalla.

**Video con buffer en View only.** Un equipo que solo mira no necesita el video al instante,
así que lo muestra con un pequeño retraso a cambio de verlo fluido: guarda los cuadros y los
enseña a su ritmo, de modo que las pausas cortas del enlace (un Wi-Fi que dormita, un bache
del radio) no se notan. El retraso se ajusta solo: unos 150 ms con un enlace parejo, crece de
inmediato hasta cubrir la pausa más larga que haya visto y vuelve a bajar despacio cuando el
enlace lleva un rato tranquilo; nunca pasa de 1 s. Si se pierden paquetes, la imagen se queda
quieta hasta el siguiente cuadro completo en lugar de verse rota. No hay nada que configurar
y no aplica al equipo que opera: sin **View only** el video se muestra siempre al llegar. Por
eso, **no apunte ni dispare un seguimiento mirando una pantalla View only**: va hasta 1 s por
detrás. Funciona igual en iPad, Android, PC y el visor VR. El retraso que aplica en cada
momento no se muestra en pantalla: queda en la grabación detallada (`.tlog`) para revisarlo
después.

### Conectar y desconectar

1. Elija el perfil en el panel central y toque **Connect**.
2. La barra superior muestra el nombre del perfil, el tiempo de ida y vuelta de los comandos
   (p. ej. "130 ms") o "waiting for payload" mientras no hay enlace.
3. Aparecen el video y los controles. Un aviso indica "Payload connected".
4. Para desconectar, toque la **X** de la barra superior.

Si la app pasa a segundo plano (iOS), se desconecta y vuelve a conectar sola al regresar.

### Inicio rápido con Herelink y un router propio

Para el montaje con un router de viaje (probado con un GL.iNet Beryl AX) cableado por USB al
Herelink de tierra, que da su propio Wi-Fi de 5 GHz a las tablets, la PC y el visor, y reparte
el video con MediaMTX. Las direcciones son las de fábrica de ese montaje: router
`192.168.8.1`, Herelink `192.168.42.129`, Orus L `192.168.144.240`.

**Una sola vez, en cada equipo.** Duplicar el perfil **Orus L · Herelink** y dejar:

| Campo | Valor |
| --- | --- |
| **Payload (MAVLink)** | **Payload IP**, `192.168.144.240`, puerto 14566 |
| **Video (RTSP)** | `rtsp://192.168.8.1:8554/herelink` (el video que reparte el router; `herelink` es el nombre que se le dio al path en MediaMTX) |
| **Transport** | **Auto** |
| **Aircraft telemetry (UDP 14550)** | Encendido |
| **View only** | Apagado solo en el equipo de quien opera la cámara; encendido en los demás |

Con **Payload IP** a través del router los datos del payload pueden llegar más despacio y con
pausas (reportado el 2026-12-16: el recuadro de seguimiento unas 6 veces por segundo, contra
18 con **Listen (forwarded)**). Si el router ya redirige el puerto UDP 14550 hacia el equipo
del operador, en ese equipo conviene un perfil **Listen (forwarded)**. Ver "el recuadro de
seguimiento va a saltos" en la sección 13.

**En cada salida, en este orden:**

1. Encender el router y esperar un minuto a que arranque.
2. Encender el Herelink y comprobar en su pantalla que hay enlace con el avión y video.
3. Conectar el cable USB del Herelink al router y activar **USB tethering** en el Herelink.
4. Conectar cada equipo al Wi-Fi del router (no al hotspot del Herelink); en tablets y
   teléfonos con SIM, apagar los datos móviles.
5. Abrir `http://192.168.8.1:8889/herelink` en un navegador: debe verse el video. Si no, el
   problema está antes de la app (tethering o MediaMTX).
6. En el equipo del operador, elegir el perfil y tocar **Connect**: nombre del perfil con el
   tiempo de respuesta (no "waiting for payload"), video, y en el HUD transporte UDP.
7. Mover el gimbal y hacer zoom. Si el gimbal no responde, **TAKE CONTROL**; si sigue sin
   moverse, cambiar **Gimbal commands** a **Gimbal v2 (direct)** y reconectar.
8. Conectar los demás equipos con su perfil **View only**: ven video y HUD, y arriba dice
   **View only**.
9. Dejar todos los equipos un minuto con video a la vez, sin congelamientos, antes de despegar.

**Si algo no sale:**

| Qué se ve | Dónde mirar |
| --- | --- |
| No hay video ni en el navegador (paso 5) | Tethering inactivo, o el router arrancó con el cable ya puesto: desconectar y reconectar el USB |
| Hay video pero "waiting for payload" | En oficina, el router tiene otra salida a internet y manda por ahí lo de la Orus L: ver "Detrás de un router propio hay video pero la Orus L no responde" en la sección 13 |
| El mapa dice "No aircraft position" y no hay cifras del avión | El router no deja pasar la telemetría que reenvía el Herelink (puerto UDP 14550): ver la sección 13 |
| Dos equipos mueven la cámara a la vez o el gimbal brinca | Solo un equipo sin **View only** |
| El recuadro de seguimiento va a saltos, o el zoom y la distancia láser tardan en actualizarse | Con **Payload IP** a través del router los datos del payload llegan más lentos: ver "el recuadro de seguimiento va a saltos" en la sección 13 |

## 4. La pantalla de operación

```
┌──────────────────────────────────────────────────────────────────────────┐
│ IMAGO  perfil · RTT  [radio] [LRF] [SD] [mando]  (actitud)(HUD)(⚙)(≡)(X)    │  barra superior
│ ┌──────┐ ┌──────────────────────────────────────────────────────────────┐│
│ │Cámara│ │ OSD de                VIDEO                        ┌───────┐ ││
│ │ foto │ │ la cámara                                          │Gimbal │ ││
│ │ vista│ │              (tocar = seguir objetivo)             │ modo  │ ││
│ │ zoom │ │                                                    │ centro│ ││
│ │      │ │                                                    │ AI    │ ││
│ └──────┘ │                                                    │joystick ││
│          │                                                    └───────┘ ││
│          └──────────────────────────────────────────────────────────────┘│
│                           (actitud)  [ barra térmica, en IR / IR + EO ]  │
└──────────────────────────────────────────────────────────────────────────┘
```

- **Barra superior**: coordenadas del objetivo (ver abajo), el **telémetro láser** (distancia,
  "LRF off" si está apagado o "LRF —" sin medida; al tocarlo abre el panel **Payload**, ver
  abajo), espacio libre en la tarjeta, mando conectado, "REC mm:ss" mientras graba, y los botones: **Gimbal attitude** (mostrar u ocultar el
  instrumento), **Network HUD**, **Media** (fotos y videos guardados en el payload, sección 9),
  **Settings** (engrane), **Connections** y **Disconnect**.
- **Enlace de radio** (chip con antena junto al perfil, p. ej. "-72 dBm · SNR 28"): la
  intensidad de la señal (RSSI) y la relación señal/ruido (SNR, en dB) del radio del Herelink,
  que este reporta cada 0.6 s. El SNR es el que mejor anticipa un corte: con un SNR alto el
  enlace está sano aunque el RSSI baje. Colores: blanco, bien; **ámbar**, débil (SNR bajo
  6 dB); **rojo**, crítico (SNR bajo 3 dB o RSSI bajo -99 dBm, la sensibilidad del Herelink).
  Al pasar a crítico sale una vez el aviso "Radio link critical: SNR … dB, RSSI … dBm". Si el
  Herelink deja de reportar más de 5 s, el chip dice **"No radio"** en rojo y sale "Radio
  link: no status from the Herelink for 5 s" (una pausa de 3–4 s pasa en todos los vuelos y no
  significa nada). En pantallas estrechas (teléfono) queda solo "SNR 28". Aparece en cuanto
  llega el primer reporte, por el enlace del Herelink o, con un perfil **Payload IP**, por
  **Aircraft telemetry**; sin Herelink no aparece.
- **Panel Payload** (tocando el chip del telémetro): los ajustes del payload que se cambian en
  vuelo, cada uno se envía al tocarlo. **LASER RANGE FINDER**: cuántas veces por segundo mide
  (**1 Hz**, **4 Hz**, **10 Hz** u **Off**). **PAYLOAD OSD**: el texto que el payload dibuja en el
  video (**Off**, **Status**, **Debug**). **The Orus L's own stream**: para el video que sirve la
  propia Orus L (no el de un Herelink), la cámara (**EO** / **IR**), el **bitrate** en Mb/s y el
  **tamaño de imagen**; como el payload no los reporta, queda iluminado lo pedido en esta
  sesión. Antes del 2026-11-19 todo esto estaba solo en **Settings**, y el telémetro debajo de
  ocho secciones.
- **Coordenadas del objetivo** (chip con alfiler, p. ej. "22.16984, -101.05302"): el punto al
  que apunta la cámara, tal como lo calcula el payload (la línea TARGET de su OSD: distancia
  del telémetro láser, ángulos del gimbal y GPS del avión). Aparece mientras el payload la
  reporta; con poco espacio (teléfono) se reduce a "TGT". Al tocarlo: **Copy coordinates**,
  **Share**, **Open in Maps** y **Mark point**, que guarda el punto con la hora. La altitud
  aparece en el título del menú. La precisión es de alrededor de 1 m en el número; la del
  punto depende del telémetro y del GPS.
- **Riel izquierdo**: cámara (sección 5). **Riel derecho**: gimbal y seguimiento (secciones 6
  y 7).
- **Video**: empieza a la derecha del riel de cámara, para que el riel no tape el texto (OSD)
  que la cámara dibuja en el borde izquierdo de la imagen. En una tablet el video queda un poco
  más chico (alrededor del 92 % en un iPad de 11"); en un teléfono solo se recorre a la
  derecha. Se puede volver al video a todo lo ancho en **Settings → Camera → Display → Keep
  the picture clear of the camera rail**.
- **Instrumento de actitud**: vista desde arriba del avión con el cono de la cámara (ancho
  según su campo de visión), anillo de rumbo (brújula cuando se conoce el rumbo del avión) y
  arco de inclinación. Debajo: **PITCH**, **YAW** (hasta ±320°, en ámbar cerca del tope) y
  **BRG** (marcación respecto al norte, cuando se conoce). Siempre está abajo al centro,
  también en modo térmico.
- **Mapa** (en tableta, abajo al centro en una tarjeta igual a la del instrumento de actitud, a
  su izquierda: una fila de instrumentos con la misma base, cifras del avión | mapa | actitud |
  barra térmica; si se oculta el instrumento de actitud, el mapa toma su lugar en el centro. En
  teléfono, abajo a la derecha junto al riel del gimbal y sobre la barra térmica cuando está):
  norte arriba, el avión al centro girado a su rumbo (un punto si no se conoce),
  el cono de la cámara y una cruz en el punto al que apunta la cámara (las coordenadas del
  objetivo). "N ↑" y "HDG 030°" (en tableta, en la fila de abajo de la tarjeta, como PITCH / YAW /
  BRG; en teléfono, arriba sobre el mapa) y abajo el crédito del mapa. Necesita la posición del
  avión: con un perfil **Payload IP**, **Aircraft telemetry** encendido (sección 3); sin ella
  dice "No aircraft position". Es translúcido hasta que se toca (o se pasa el puntero): aparecen
  sus botones, satélite / calles, acercar y alejar (zoom 10 a 18) y **Hide the map**; oculto,
  un botón tenue con el icono de mapa lo vuelve a mostrar. Tocar el mapa nunca inicia un
  seguimiento. **El mapa sale de lo guardado en el equipo**: en el Wi-Fi del payload no hay
  internet, así que hay que descargar antes la zona de vuelo (**Offline map**, sección 10);
  donde no hay nada guardado se ve una cuadrícula y "No map stored here".
- **Cifras del avión** (en tableta a la izquierda del mapa, en la misma base; en teléfono sobre
  el mapa): **ALT** (altura sobre el punto de despegue), **GS**
  (velocidad respecto al suelo), **AS** (velocidad del aire, solo si pasa de 0.5 m/s) y **BAT**
  (voltaje y porcentaje; ámbar bajo 30 %, rojo bajo 15 %). Solo aparece lo que el autopiloto
  reporta; sin nada, no se muestra.
- **Avisos**: mensajes breves de una o dos líneas arriba a la derecha de la imagen, bajo la
  barra superior y junto al riel del gimbal (información en magenta, errores en rojo); con el
  Network HUD abierto quedan debajo de él. No tapan el centro ni el instrumento. En
  **Settings → Display** se pueden ocultar todos (**Show notices**) o solo los de otros
  equipos y los de diagnóstico (sección 10).
- **Badge de video** (amarillo, arriba al centro; uno a la vez, de más a menos urgente):
  **"CATCHING UP WITH LIVE VIDEO"**, la app reinicia el stream para volver a vivo;
  **"VIDEO RECONNECTING…"**, el video se cortó y la app lo vuelve a conectar (la última imagen
  se queda en pantalla, ya no aparece el panel de conexión); **"VIDEO FROZEN x.x s"**, no ha
  llegado una imagen nueva desde hace ese tiempo (un bache del enlace: la app espera hasta 5 s
  antes de reiniciar el stream); **"VIDEO x.x s BEHIND"**, el video llega atrasado. Con
  cualquiera de ellos, no se guíe por la imagen.

## 5. Cámara

Riel izquierdo:

- **Foto / Video**: elige el modo de captura.
- **Obturador**: en foto toma una fotografía; en video inicia o detiene la grabación (en la
  tarjeta de la Orus L).
- **Vista** (menú): **EO**, **IR**, **EO + IR** (EO con IR en recuadro), **IR + EO**, **Sync**,
  **Side by side**.
- **Zoom**:
  - Mantener **+** o **−** hace zoom continuo; un toque hace zoom al menos 300 ms.
  - El **slider** entre ellos va directo a un nivel. Es logarítmico y solo se detiene en los
    niveles de la cámara (1, 2, 4 … 25× ópticos; 50 … 300× digitales, marcados en ámbar). El
    pulgar es el nivel pedido; la marca junto al riel es dónde está el lente mientras llega.
  - **Pellizcar** el video también hace zoom.
  - Rango: 25× en modo *Super resolution* o 300× en *Combined* (Settings › Zoom).

En un teléfono, el zoom ocupa una segunda columna del riel.

## 6. Gimbal

Riel derecho:

- **Joystick**: mueve el gimbal; más desviación = más velocidad. La velocidad baja
  automáticamente al acercar el zoom.
- **Mode**: **Lock** (la cámara mantiene su rumbo aunque el avión gire), **Follow** (sigue la
  nariz del avión), **Mapping** (mira hacia abajo), **Off**. Con el software del payload de
  diciembre de 2026 (v307.54 o posterior) el modo viaja en cada orden de movimiento: si
  QGroundControl u otra app también mueve el gimbal, puede cambiarle el modo. Si el modo no
  queda como lo eligió, revise que nada más esté mandando órdenes al gimbal.
- **Center**: vuelve el gimbal al frente (pitch y yaw a 0) con el reset propio del payload,
  en unos 3 s, con cualquier opción de **Gimbal commands** y aunque la app no tenga el control
  del gimbal manager (entonces va directo al gimbal). La etiqueta del resultado sale en cuanto
  el gimbal empieza a centrar.
  En **Follow**, la Orus L vuelve a inclinarse sola despacio (~0.3°/s) hasta unos −16° en el
  minuto siguiente; en **Lock** se queda al frente (pruebas en tierra del 2026-10-27).
- **P / Y**: inclinación y giro actuales; Y en ámbar cerca del tope de ±320°, con un aviso
  "Gimbal pan … near its ±320° limit". Gire en sentido contrario o centre antes de llegar al
  tope.
- **TAKE CONTROL / IN CONTROL** (solo con el perfil en *Autopilot gimbal manager*): indica quién
  maneja el gimbal a través del autopiloto. La app toma el control al conectar (salvo que lo
  tenga una estación de tierra) y lo devuelve al desconectar; toque para tomarlo o liberarlo.
  Si el control queda libre sin que usted lo haya liberado (otro dispositivo lo soltó, el
  autopiloto se reinició), la app lo vuelve a tomar sola. Si usted lo liberó, espera a que
  toque **TAKE CONTROL**. Sin el control, el joystick no mueve el gimbal; **Center** sí.
- **Head tracking** (solo en la versión experimental para visor Meta Quest 3): el gimbal
  sigue el giro de la cabeza. Se puede activar y desactivar; al activarlo no salta, y mientras
  el payload sigue un objetivo (tracking) el gimbal es del tracker. Detalles en la sección de
  esa versión.

## 7. Seguimiento, Point y detección IA

- **Tocar el video** fija el seguimiento (tracking) sobre el objeto tocado; el gimbal lo sigue
  y aparecen corchetes alrededor. Mientras sigue o lo pierde aparece **Stop track** (o
  **Lost · Stop**) para detenerlo.
- **Point**: con este botón activo, un toque solo reapunta el gimbal hacia ese punto sin seguir
  (Eagle Eye).
- **AI**: activa la detección de objetos de la Orus L; aparecen cajas con clase y confianza.
  Tocar dentro de una caja sigue ese objeto completo. El payload no informa si la detección
  está encendida y por Herelink su respuesta casi nunca vuelve (vuelo del 2026-11-13), así que
  el botón muestra lo que se pidió, y un segundo toque antes de un segundo se toma como el
  mismo toque (no como "apagar"). Si 6 s después de encenderla no ha llegado ninguna caja,
  avisa una vez: "AI detection is on, but no boxes reach the app on this link" (por Herelink
  con reenvío de PX4 no llegaron nunca en ese vuelo).
- **Tocar el video** manda el punto una sola vez: si su confirmación se pierde, la app no lo
  reenvía, porque para entonces el gimbal ya giró y el mismo punto de la imagen caería en otro
  lugar (el seguimiento parecía tomar un segundo punto un poco al lado, 2026-11-17). Si no
  pasa nada, vuelva a tocar.
- Con el software del payload v307.54 o posterior, el seguimiento ya no necesita **AI**. Ese
  software reinicia el seguimiento cada vez que recibe la orden de seguir o el botón **AI**, y
  suelta el objetivo. Por eso la app manda cada una una sola vez (antes la reenviaba si la
  confirmación tardaba, y el objetivo se perdía; prueba del 2026-12-21). Tocar **AI** mientras
  sigue un objetivo también lo suelta: vuelva a tocarlo en el video.
- Con **AI** activo la cámara solo sigue objetos que ella detecta: toque dentro de un recuadro. Para
  seguir cualquier otra cosa, apague **AI** y toque el punto.
- Puede usar el zoom mientras sigue un objetivo. Hágalo poco a poco: con saltos grandes (por ejemplo,
  de 10x a 2x) o con alguien caminando a veces lo pierde (pruebas del 2026-12-22).
- Enganche el objetivo a 1x y después acerque: con zoom, la cámara a veces lo sigue sin centrarlo.
- Si el payload acepta la orden pero su tracker no obedece, aparece "Payload accepted … Try
  changing the view, or restart the camera service in Settings." Cambiar la vista suele
  destrabarlo. Si no basta (pasa sobre todo en sesiones largas), use **Settings → Camera →
  Payload → Restart camera service…**: reinicia el software de la cámara; video, seguimiento y
  control se pierden un momento y vuelven solos. Que esto destrabe el seguimiento está por
  confirmar en campo. Un punto lejano del centro no lo
  dispara: mientras el gimbal gira hacia el objetivo, la app lo cuenta como obedecido.

## 8. Modo térmico (barra IR)

Al poner la vista en **IR** o **IR + EO**, aparece una barra abajo a la derecha, junto al
indicador de actitud, que no se mueve. En una tablet ocupa la franja negra bajo el video, sin
taparlo. La barra se adapta al espacio:

- **Tablet**: la paleta se muestra como su muestra de color (el nombre está en el menú), la
  escala de temperatura, el zoom IR y el botón **ISO** (si la cámara tiene isoterma):

```
┌────┬──────────────────────────┬─────────┬─────┐
│▮ ⌄ │ ██████████▓▓▓▓▓▓▓▓▓▓▓▓▓▓ │ − 2× +  │ ISO │
│    │ 12.4°  MEAN 23.9°  48.2° │         │35–40│
└────┴──────────────────────────┴─────────┴─────┘
```

- **Teléfono**: solo la paleta y un botón **IR** (muestra el zoom actual, p. ej. "2×", y se
  pone en color cuando la isoterma está activa). Su menú tiene **IR zoom** (1× a 8×) e **Isotherm…**
  (abre el panel de la isoterma). La escala de
  temperatura aparece solo si hay espacio, lo que casi nunca ocurre en un teléfono.
- **Sin indicador de actitud** (oculto con su botón de la barra superior): la barra ocupa todo
  el espacio entre los rieles y la paleta muestra también su nombre.

| Control | Qué hace |
| --- | --- |
| **PALETTE** | Elige la paleta de color de la imagen térmica (en la Orus L: White hot, Fulgurite, Iron red, Hot iron, Medical, Arctic, Rainbow 1, Rainbow 2, Tint, Black hot). La muestra de color indica la paleta actual |
| **Escala de temperatura** | Temperatura mínima (izquierda), media (marca y "MEAN") y máxima (derecha) de toda la imagen térmica, en °C, sobre los colores de la paleta. Si la isoterma está activa, su banda aparece remarcada en rojo |
| **− 2× +** | Zoom digital de la cámara térmica, 1× a 8× (en teléfono, en el menú **IR**) |
| **ISO** | Isoterma, siempre en la barra (ver abajo). Muestra la banda activa ("35–40°"), el umbral de la isoterma web ("≥35°"), "OFF", o "—" en gris mientras no se ha leído |

La app no ofrece la recalibración del sensor (*FFC*, *flat-field correction*): la cámara la
hace sola. Su modo y su periodo se ajustan en la página web de la cámara ("IR Camera").

### Isoterma

La isoterma resalta las temperaturas que interesan sobre la paleta. Sirve para encontrar
rápidamente personas, puntos calientes o fuego. Hay dos clases, y **ISO** abre la que tenga la
cámara:

**En la Orus L (la isoterma de su página web).** Un solo **umbral**: todo lo más caliente se
colorea. La app lee esa página sola al entrar en vista IR (y lo vuelve a intentar cada 10 s
hasta que contesta). Toque **ISO** para abrir el panel:

1. **Interruptor**: activa o desactiva la isoterma.
2. **Presets**, que se envían al tocarlos: **Warm** 20 °C, **People** 35 °C, **Hot** 100 °C y
   **Fire** 150 °C.
3. **Threshold**: un valor propio en grados enteros (0 a 550 °C); mantener **−** / **+**
   repite. **Apply** (o **Turn on**) lo envía y enciende la isoterma. Con un umbral de más de
   150 °C la cámara pasa sola a medir de −20 a 550 °C.

Se guarda en la página web del payload y se ve en el video al momento ("Isotherm saved"). Si la
página no contesta, **ISO** se ve gris con "—", el panel dice "The payload's web page does not
answer…" y sale una vez el aviso "Isotherm: the payload's web page does not answer (payload IP,
port 8000)"; sin IP del payload en el perfil, el aviso lo pide. Hasta el 2026-11-19 (en las tres
apps) **ISO** no aparecía en esta cámara y la isoterma estaba solo en **Settings**.

**En una cámara con isoterma por control (núcleo F1 de Gremsy).** Una **banda**: todo lo que
está entre dos temperaturas se colorea de negro a rojo. Toque **ISO** para abrir el panel:

1. **Interruptor**: activa o desactiva la isoterma.
2. **Presets**: **People** 35–40 °C, **Hot** 100–150 °C, **Fire** 150–550 °C. Se aplican al
   tocarlos.
3. **From / To**: banda personalizada en grados enteros (0 a 550 °C); mantener **−** / **+**
   repite.
4. **GAIN** (si la cámara lo reporta): **High** mide hasta 150 °C con más detalle; **Low** mide
   hasta 550 °C. Una banda por encima de 150 °C cambia la cámara a ganancia baja
   automáticamente.
5. **Apply / Turn on**: envía la banda a la cámara.

La app recuerda la última banda usada.

**Limitaciones**

- Gremsy documenta la isoterma por control y la ganancia solo para uno de sus núcleos
  térmicos. La app pregunta a la cámara al entrar en vista IR: si no tiene una banda, **ISO** usa la
  isoterma de la página web. La Orus L que probamos (16 de octubre de 2026) no la ofrece por
  control.
- La cámara ajusta sola el rango de color de la paleta a la escena; no existe un ajuste para
  fijar manualmente el mínimo y máximo de la escala. La isoterma es la manera de destacar una
  banda de temperaturas concreta.
- Los nombres de las paletas dependen del sensor térmico del payload. Los de la app son los
  del sensor de la Orus L, comprobados en campo. Si en otro payload el nombre no coincide con
  lo que se ve, el número de orden sí es el correcto (y se puede reportar el "IR sensor type"
  que muestra el HUD).
- Las temperaturas de la escala son de toda la imagen, no de un punto.

### Isoterma de la Orus L (Settings)

La misma isoterma web de **ISO** también está en **Settings → Thermal & stream → Isotherm
(payload web settings)**, con el rango de medición a la vista:

1. Al abrir la página se leen los valores actuales ("Reading the payload's web page…").
2. **Isotherm** (activar o no), **Threshold** (umbral en °C, 0 a 550; p. ej. 30 para
   personas) y **Measurement range** (−20 a 150 °C o −20 a 550 °C).
3. **Save to payload** guarda y el cambio se ve en el video de inmediato, sin reiniciar nada
   (aunque la página web de la cámara diga que se aplica al reiniciar).

Hace falta que el perfil de conexión tenga la IP del payload.

## 9. Fotos y videos del payload (Media)

El botón **Media** de la barra superior abre las fotos y videos guardados en la Orus L para
verlos, descargarlos y borrarlos. En escritorio se abre en su propia ventana (también con
**Ctrl+M**), así el video en vivo sigue a la vista; en iPad, iPhone y Mac ocupa la pantalla y se
cierra con **Done** (en Mac también desde el menú **Payload → Media…**, ⇧⌘M). Hay que estar
conectado: sin conexión dice "Connect to the payload to see its media.". La app lee los archivos
por la página web del payload (puerto 8000, la IP del perfil), igual que la isoterma.

**Disparos.** Cada foto de la Orus L son dos archivos, uno por cámara, con el mismo número:
`IMG_EO_205.jpeg` (la cámara visible, unos 10 MB) e `IMG_IR_205.jpeg` (la térmica, menos de
1 MB); los videos igual (`VID_EO_36.mp4` y `VID_IR_36.mp4`). La app muestra **una celda por
disparo** (marca **EO+IR**), y descargar y borrar actúan sobre los dos archivos.

**Vuelos.** A la izquierda, las capturas agrupadas en vuelos: si pasan más de 30 minutos sin
capturas, empieza otro. Cada vuelo muestra la fecha ("Oct 19"), la hora de inicio y fin
("11:02 - 11:33"), cuántas fotos y videos tiene, su tamaño y una **tira de tiempo**: una
raya por foto y una barra por video, en el momento en que se tomaron. Tocar o arrastrar sobre
la tira del vuelo elegido lleva la cuadrícula a esa captura. El botón de descarga del vuelo
(**Download flight**) baja el vuelo completo. Los archivos sin hora quedan en **No capture
time**. Las horas son las del reloj del payload, mostradas en la hora local del equipo; si el
reloj del payload está mal (el nuestro iba 8 días atrasado), las fechas lo estarán también.
Arriba, el espacio usado de la tarjeta ("17.6 of 119.1 GB") y el filtro **All | Photos |
Videos**; **Refresh** vuelve a leer la lista.

**Cuadrícula.** Un disparo por celda, en orden de captura, con la hora. Las fotos de la Orus no
traen miniatura y la EO pesa unos 10 MB, así que la celda muestra la imagen **térmica** del
mismo disparo, con la etiqueta **IR view**: sirve para reconocer la toma sin bajar 10 MB por
celda. La foto EO real se ve en la vista previa. Marcas: **EO+IR** (los dos archivos), **IR**
(un archivo térmico sin par), **TIFF** (imagen radiométrica), ▶ y tamaño en los videos (sin
miniatura), y una palomita verde cuando los dos archivos del disparo ya están en este equipo.

**Seleccionar.** En escritorio y Mac: clic selecciona, Ctrl-clic (⌘-clic en Mac) suma o quita,
Mayús-clic selecciona un rango, Ctrl+A (⌘A) todo el vuelo, Esc limpia la selección, Supr o
Retroceso pide borrar, doble clic o Enter abre la vista previa; en escritorio las flechas
mueven la selección y Espacio la marca. En iPad y iPhone: **Select** activa la selección (un
toque marca o desmarca) y **Select All** marca todo el vuelo; fuera de ese modo un toque abre la
vista previa. Clic derecho o mantener presionado abre el menú del disparo (**Download**,
**Delete…**, o "Download 6 shots" con varios). Abajo aparece la selección con el tamaño de
los dos archivos de cada disparo ("6 shots · 120.4 MB" en iPad/iPhone/Mac, "6 selected · 120.4
MB" en escritorio) con **Download**, **Delete** y **Clear**.

**Descargar.** Los archivos se guardan en una carpeta por vuelo con la fecha y hora de inicio
("2026-10-19 11-02") y el nombre que tienen en el payload; los que ya están en el equipo no se
vuelven a bajar ("Already on this device."). Mientras baja, la barra inferior muestra
"Downloading 3 of 12" (cuenta archivos: un disparo son dos), el archivo, el porcentaje, la
velocidad y **Cancel**; al terminar, "12 downloaded" y, si hubo, cuántos fallaron y por qué.
Por Herelink se bajan alrededor de 1.2–1.6 MB/s: una foto EO tarda unos 7 s y un video de
3 minutos en 4K (186 MB) unos 2 minutos.

- Escritorio: en `Imágenes/Imago Payload Control/` por omisión; el botón de carpeta del
  encabezado muestra la ruta, **Change folder…** y **Open folder**.
- iPad / iPhone: en la carpeta de la app, visible en la app Archivos (En mi iPad → Imago
  Payload Control → Media). Un archivo descargado se puede compartir desde su menú o desde la
  vista previa.
- Mac: en la carpeta Media de la app; **Show downloads in Finder** la abre.

**El video en vivo y las descargas.** Las descargas usan el mismo enlace de datos que el video.
Si el video está activo al empezar a descargar, la app pregunta ("Live video is on"):

- **Pause live video**: detiene el video mientras bajan los archivos y lo reanuda al terminar,
  cancelar o cerrar Media. Recomendado por Herelink o con archivos grandes.
- **Download alongside**: descarga con el video activo. En la prueba del 2026-10-20 (11 Mbit/s
  de descarga por Herelink) el video siguió fluido, pero con un enlace más débil puede trabarse
  o atrasarse.
- **Cancel**: no descarga.

**Borrar.** **Delete** pide confirmación ("Delete 6 shots from the payload?", "Each shot's EO
and IR files are deleted. This cannot be undone."). Se borran de la tarjeta del payload los dos
archivos de cada disparo; no hay papelera. La app comprueba después que ya no estén.

**Vista previa.** Doble clic, Enter o un toque abre el disparo en grande con el selector
**EO | IR**: EO baja la foto completa (unos 10 MB, con su avance; mientras tanto no se muestra
la térmica en su lugar), IR aparece al instante. Anterior y siguiente con flechas o
deslizando; hora, tamaño, **Download** y **Delete** (del disparo). Los
videos no se reproducen dentro de la app: se descargan y se abren con el reproductor del
equipo (**Open** en escritorio y Mac) o se comparten (iPad/iPhone). Los TIFF radiométricos se
descargan para abrirlos en un programa de análisis térmico.

**Mensajes.**

| Mensaje | Qué significa |
| --- | --- |
| "Reading the payload's media…" | Leyendo la lista |
| "No photos or videos on the payload." | La tarjeta está vacía |
| "The payload is still starting its cameras." | El payload recién encendió; la app reintenta sola cada 5 s |
| "This payload asks for a login before it shares its media." | Ese modelo pide usuario y contraseña; la app todavía no lo soporta |
| "Could not read the payload's media." / "Cannot read the payload's media" | Sin respuesta de la página web: revisar la IP del perfil y el enlace; **Try again** |
| "Live video paused while Media downloads." (escritorio, ventana principal) | La app pausó el video por las descargas |

## 10. Ajustes

Botón **Settings** (engrane). Los ajustes de la cámara se leen del payload al abrir cada
página; un guion "—" indica que aún no responde.

En iPad, iPhone y Mac la app pregunta tres veces (unos 5 segundos). Si la cámara contesta otros
ajustes pero uno no, ese ajuste se oculta: su software no lo tiene. Si no contesta ninguno, cada uno
dice "No answer" y arriba aparece un aviso con **Read again**; los cambios pueden aplicarse aun así.
Los ajustes marcados con (v307.54) necesitan ese software del payload o uno posterior, y por ahora
solo están en iPad, iPhone y Mac. Algunos solo aparecen cuando sirven: por ejemplo, **Shutter** solo
con **Exposure mode** en Shutter priority o Manual. Un deslizador se envía al soltarlo.

| Página / sección | Ajustes |
| --- | --- |
| **Display** | Keep the picture clear of the camera rail (activado por defecto; ver sección 4). **Show notices** oculta todos los avisos (los badges de video se mantienen); con avisos activos, **Warn when others command the camera** (zoom movido sin la app, comandos del autopiloto o de una estación de tierra) y **Show video and payload diagnostics** (video por TCP, "catching up", mensajes de estado del payload) se pueden apagar por separado; los avisos esenciales (enlace, comandos rechazados, foto, grabación) siguen. Todo de la app, se cambia sin conexión |
| **Payload** | **Restart camera service…** (con confirmación): reinicia el software de la cámara cuando el seguimiento deja de obedecer (sección 7). Solo con conexión |
| **Marked points** | Lista de puntos marcados (más reciente arriba; deslizar para borrar), **Share as KML (maps)** y **Share as CSV (spreadsheet)**. Se guarda en el dispositivo |
| **MAVLink log** | Detailed log (link debugging), desactivado por defecto: ver sección 12 |
| **Zoom** | Zoom mode (Combined 300× / Super resolution 25×), Zoom speed, Stable zoom |
| **Focus** | Focus mode (Auto, Manual, One-push), Focus speed, **Autofocus sensitivity** (v307.54) |
| **Exposure** (v307.54) | **Exposure mode** (Auto, Shutter priority, Iris priority, Manual) y, según el modo, **Shutter**, **Aperture**, **Gain**, **Exposure compensation** y **Gain limit**. **High sensitivity** para poca luz |
| **Image** | Defog y nivel, Stabilization (EIS) y nivel, Noise reduction, Flicker reduction, Flip image |
| **Day / night** | IR-cut filter (Auto/Manual) y su posición manual, **IR-cut threshold** (v307.54). En Android y escritorio, también Lens heater |
| **Overlay** | Payload OSD in the video (texto que la cámara dibuja en el video y en sus grabaciones) |
| **Thermal** | Palette (por nombre) y Digital zoom; los mismos que la barra térmica |
| **Isotherm (payload web settings)** | Isotherm, Threshold, Measurement range y **Save to payload** (sección 8) |
| **Stream** | Para el video que sirve la propia Orus L, no el de un Herelink (que tiene su propio codificador). **EO** / **IR** elige la cámara; para ella, **Video bitrate** (1 a 8 Mb/s; un bitrate menor pierde menos paquetes en un enlace débil, menos imagen congelada) y **Picture size** (EO: 1920×1080, 1280×720, 960×540; IR: 1280×1024 a 160×128). El payload no reporta estos ajustes: se marca lo pedido en esta sesión ("—" antes) y "now" es el bitrate que está llegando. Sin verificar en la Orus L. Antes la app mandaba el bitrate a la cámara 0, que los ejemplos de Gremsy no usan: si alguna vez se aplicó, no se sabe |
| **Laser range finder** | **Measurements per second** (en PC "Measurements"): **1 Hz**, **4 Hz**, **10 Hz** u **Off**. Se muestra lo pedido al instante y se vuelve a leer del payload 1.5 s después: por Herelink su respuesta a menudo no llega aunque el cambio se aplica (2026-11-13). Puede salir "Range finder: no response from the payload" aun así; vale lo que muestra la lectura |
| **Map** | **Show the map** (sección 4). **Offline map**: **Latitude, °**, **Longitude, °** y **Radius, km** de la zona de vuelo (se llenan con la última posición del avión), **Download satellite** / **Download street map** (zoom 11 a 16: unos 200 mosaicos por estilo para 3 km de radio, un par de minutos cada uno, de uno en uno por cortesía con el servidor; **Closest zoom too (17)** agrega el zoom más cercano, calles y edificios de cerca, con unas tres veces los mosaicos y la espera. Sin él, el mapa a zoom 17 o 18 se ve como cuadrícula), **Stop**, cuánto hay guardado y **Delete satellite** / **Delete street map** (con confirmación). **Tile sources**: dirección y crédito de cada mapa (por defecto calles de OpenStreetMap y satélite Esri World Imagery), **Save** y **Restore defaults**. Solo se guarda una dirección que empiece con `https://` (o `http://`) y tenga `{z}`, `{x}` y `{y}`; si no, la app dice qué falta. Una respuesta que no es imagen (p. ej. la página de login del Wi-Fi de un hotel) o pasa de 2 MB no se guarda: cuenta como fallo y se vuelve a pedir en la siguiente descarga. Ambos son servicios públicos para ver en línea: para uso frecuente, poner un proveedor propio. Descargar con internet, antes de ir al avión |
| **Fans** | **Lens defog** (antes "Lens heater") y **Heatsink**: Auto, encendido o apagado. En Auto, cada uno tiene su umbral (v307.54). Deje **Heatsink** en Auto: enfría la cámara |
| **Storage** (v307.54) | **Photos and videos go to**: Internal storage o SD card |
| **Visibility** (v307.54) | **Visibility enhancer** (de la cámara EO) con brillo y compensación; **Payload enhancement**, **Payload stabilization** y **Drift compensation** (del payload). Sin medir si retrasan el video: pruébelos en tierra |
| **Thermal image** (v307.54) | **Image mode**, **Tone**, **Dimming**, **Observation mode**, **Anti-striation**, **Payload enhancement**, **Payload stabilization** |
| **Spot meter** (v307.54) | Medidor de temperatura en un punto: encendido, **Units** y **Size** |
| **Gimbal** | RC input (Gremsy / Standard). Con software anterior a v307.54, Mode; con el nuevo el modo se cambia en el panel del gimbal y aquí aparecen **Mode commands from** (Autopilot, Onboard computer, SBUS: de quién acepta los modos la cámara. Con **Payload IP** y sin el gimbal manager del autopiloto, Lock y Follow necesitan **Onboard computer**; por el autopiloto funcionan con cualquiera de los dos) y **Reduce yaw drift** |
| **Gimbal speed limits** (v307.54) | **Pan limit** y **Tilt limit**, de 1 a 180 °/s: el gimbal nunca gira más rápido, pida lo que pida el joystick (medido en giro el 2026-12-22). Si la cámara se siente lenta aunque **Pan speed** sea alta, revise este límite |
| **Auto Speed (payload web settings)** | Enciende o apaga el **Auto Speed** de la cámara: baja la velocidad del gimbal conforme aumenta el zoom, para cualquier app o control. Con él encendido, la **Zoom compensation** de la app se bloquea para que no se sumen. Se guarda en la página web de la cámara, así que el perfil necesita la IP del payload. Interruptor solo en iPad, iPhone y Mac; Android y escritorio solo lo leen |
| **Sticks and on-screen joystick** | Velocidad máxima, **Fine aim** (activo por defecto: el gimbal ignora velocidades menores de 2 °/s, así que los movimientos lentos del joystick lo apuntan por ángulo y el primer tramo de la palanca ya mueve la cámara aun con zoom; al soltar se queda donde apuntaba. Al pasar de un movimiento rápido a uno lento, la cámara se detiene un momento antes de seguir despacio), **Zoom compensation**, curva (lineal a fina) y zona muerta. Zoom compensation dice cuánto baja la velocidad al hacer zoom: *None* gira igual de rápido (°/s) con cualquier zoom; *Full* mantiene la imagen moviéndose al mismo paso en pantalla; el valor indica además la velocidad de pan a fondo con zoom 10×. Por defecto 50 %. Si el **Auto Speed** de la página web del payload (GIMBAL) está encendido, la compensación se apaga sola, porque el gimbal ajusta su propia velocidad; el ajuste lo indica. Si con el zoom al máximo cuesta seguir un blanco, bájala poco a poco hacia *None*; para movimientos finos con poco zoom, sube la curva hacia *Fine* |
| **D-pad and buttons** | Velocidad fija para crucetas y botones |
| **Controller** | Asignación de botones y ejes (sección 11) |

## 11. Mandos, gamepads y HOTAS

Al conectar un mando aparece su nombre en la barra superior. Asignación por defecto:

| Entrada | Acción |
| --- | --- |
| Stick izquierdo | Gimbal (giro e inclinación) |
| Stick derecho | Zoom |
| A | Obturador |
| B | Grabar / detener |
| X | Detener seguimiento |
| Y | Detección IA on/off |
| L1 / R1 | Vista anterior / siguiente |
| Menu | Centrar gimbal |

En **Settings › Controller** cualquier botón, eje, cruceta o gatillo se puede reasignar: toque
la acción y luego mueva o presione la entrada deseada. Acciones disponibles: Shutter, Start /
stop recording, Stop tracking, AI detection on / off, Previous view, Next view, Center gimbal,
Point mode on / off, Gimbal lock / follow, Zoom in / out (mantener); ejes: Gimbal pan, Gimbal
tilt, Zoom (con opción de invertir).

En iPad solo funcionan los mandos que iPadOS reconoce como gamepad (incluidos los HOTAS que se
presentan como tal). Android y escritorio reconocen además joysticks y HOTAS genéricos.

## 12. Diagnóstico: HUD y registro

**Network HUD** (botón de indicador en la barra superior) muestra:

| Dato | Significado |
| --- | --- |
| Video, Frame rate, Bitrate | Códec y transporte, cuadros por segundo, megabits por segundo |
| Lost / late | Paquetes perdidos / llegados tarde |
| Jitter, Frame transfer | Variación de llegada y tiempo de transferencia de un cuadro |
| Frame gaps p95 / max | Separación entre cuadros (~33 ms si el enlace es parejo; valores altos = ráfagas) |
| Behind live | Retraso del video y cuántas veces se reinició para alcanzar el vivo |
| App: assemble / decode / shown | Lo que tarda la propia app |
| Corrupt / failed / skipped | Origen de una imagen congelada: paquetes perdidos, decodificador o pantalla |
| Command RTT | Ida y vuelta de los comandos |
| MAVLink rx / gaps | Mensajes recibidos / huecos |
| Others' commands | Comandos que el payload recibió de otro (autopiloto, estación de tierra) |
| Payload, IR sensor type | Modelo y versión; tipo de sensor térmico reportado |

**Record log** graba el MAVLink en un archivo `.tlog` (en iOS: app Archivos › Imago
Payload › Logs, o el botón de compartir; en Mac, además, el botón de carpeta lo muestra en
Finder). Se abre con QGroundControl o MAVExplorer y es lo que
Imago necesita para analizar un problema de campo. Por defecto el registro es **compacto**:
guarda lo que dice el payload y lo que se le ordena (comandos, respuestas, ajustes y avisos
completos; actitud del gimbal, coordenadas del objetivo y demás datos una vez por segundo), y
queda pequeño. Para investigar el enlace (video que se congela, comandos que se pierden) active
antes **Settings → Thermal & stream → MAVLink log → Detailed log (link debugging)**: guarda
todo lo que pasa por el enlace y las mediciones de video de la app, y crece rápido. Desactívelo
al terminar.

## 13. Solución de problemas

| Síntoma | Qué hacer |
| --- | --- |
| No conecta; "Network is unreachable" (iOS) | Permitir **Red local** para la app en los Ajustes de iOS |
| "waiting for payload" no cambia | Verificar estar en el Wi-Fi de Herelink, la IP y el puerto del perfil; probar el modo **Listen (forwarded)** |
| Detrás de un router propio (p. ej. un Beryl AX cableado al Herelink), **Listen (forwarded)** se queda en "waiting for payload" | El reenvío de MAVLink del Herelink llega al router y este no lo pasa a los dispositivos (reportado el 2026-11-17). Usar **Payload IP** con la IP de la Orus L. Falta entonces lo que venía del autopiloto: altitud, velocidades, batería y posición del avión (las cifras y el mapa), su parte del `.tlog`, y **Autopilot gimbal manager**. Para recuperar la telemetría en un dispositivo, redirigir en el router el puerto UDP 14550 hacia él (sin verificar): con un perfil **Payload IP** y **Aircraft telemetry** encendido (en el visor siempre), la app la escucha en ese puerto |
| Detrás de un router propio hay video pero la Orus L no responde: "waiting for payload" con **Payload IP**, no abre su página web ni **Media**, **ISO** no aparece | El router tiene además otra salida a internet (la red de la oficina por cable o por Wi-Fi) y manda por ella todo lo que va a la red de la Orus L (`192.168.144.x`), que está detrás del Herelink; el video sí llega porque la red del Herelink la tiene conectada directamente (visto el 2026-12-01 con un Beryl AX: el camino hacia `192.168.144.240` salía por la red de oficina). En campo no ocurre, porque el Herelink es la única salida. En oficina: desconectar el router de la otra red, o añadirle una ruta fija para `192.168.144.0/24` hacia el Herelink (`192.168.42.129` con USB tethering); con la ruta, la Orus L respondió enseguida. Una ruta añadida a mano por SSH se pierde al reiniciar el router |
| Detrás de un router propio, con **Payload IP** el recuadro de seguimiento va a saltos, los datos del payload tardan o la Orus L deja de responder por ratos | Reportado el 2026-12-16 con un Beryl AX: con **Listen (forwarded)** el recuadro del tracker llegaba unas 18 veces por segundo (lo normal son 20) y con **Payload IP** unas 6, con silencios; otras veces no llegaba nada. La causa no está confirmada. Qué probar, en este orden: dejar un solo equipo conectado con **Payload IP** y cerrar la app en los demás, también en los **View only** (todos salen del router con la misma dirección y puede que el payload reparta sus mensajes entre ellos), y ver si el recuadro vuelve a ir fluido; en el equipo del operador, un perfil **Listen (forwarded)** con el puerto UDP 14550 redirigido en el router hacia él. Para dejar constancia, grabar cada prueba con **Detailed log** y **Record log** (sección 12) |
| "No aircraft position" en el mapa, o no aparecen las cifras del avión | Con **Payload IP**, encender **Aircraft telemetry** en el perfil y reconectar; si sale "No aircraft telemetry: port 14550 cannot be opened", otra app del equipo (una estación de tierra) tiene ese puerto. Con **Listen (forwarded)** la telemetría llega sola si el autopiloto la manda por ese enlace |
| El mapa es una cuadrícula ("No map stored here") | No hay mosaicos guardados para esa zona o ese zoom: descargarlos en **Settings › Map › Offline map** con internet |
| El chip de radio está en ámbar o rojo | El enlace del Herelink se está degradando: acercar el avión, revisar antenas y su orientación. El rojo (SNR bajo 3 dB) es lo que se vio antes de cada corte en el vuelo del 2026-11-17 |
| "No radio" en rojo | El Herelink no ha reportado su radio en más de 5 s: el enlace probablemente se cortó. Si el video y el gimbal siguen respondiendo, el reporte se perdió y basta esperar |
| No aparece el chip de radio | No llega el reporte del Herelink: con **Payload IP**, encender **Aircraft telemetry** (lo trae el mismo reenvío); detrás de un router propio, ver la fila del router |
| "AI detection is on, but no boxes reach the app on this link" | O no llegan por ese enlace (Herelink con reenvío de PX4, 2026-11-13; probar la conexión directa a la Orus L), o la cámara no está detectando. Si hay personas o vehículos claros a la vista, abra la página web de la cámara, **CUSTOM MODELS**, elija el modelo de cada cámara en **Default Models** y pulse **Apply** (así volvió el 2026-12-22). La página no muestra cuál está activo |
| Hay control pero no video | Revisar la URL RTSP; probar **Transport** = TCP; en Android, que los datos móviles no estén tomando la ruta (la app se ata a la red del payload); en Windows, permitir la app en el firewall para redes privadas (si bloquea UDP entrante, "Video over TCP: UDP did not get through" es correcto) |
| Video a saltos | Mirar "Frame gaps" en el HUD; probar **Smoothing** 50–200 ms o **Keep Wi-Fi awake**; en laptops, desactivar el ahorro de energía del Wi-Fi. En los equipos que solo miran, usar un perfil **View only**: su buffer cubre pausas de hasta 1 s |
| "VIDEO FROZEN" o "VIDEO RECONNECTING…" repetidos | El enlace deja de entregar video por ratos (prueba 2026-11: por Herelink, tanto en Wi-Fi como en USB tethering). Bajar el bitrate en **Settings › Stream**; en Windows con tethering USB, quitar el ahorro de energía del adaptador RNDIS en el Administrador de dispositivos; grabar un `.tlog` con **Detailed log** y mirar "Frame gaps" en el HUD para el análisis |
| "Video: no RTP over UDP, opening the NAT" unos 3 s después de conectar | El primer intento no recibió video. Es lo esperado cuando hay un router propio (con NAT) entre el dispositivo y el Herelink: la app envía un paquete pequeño al servidor de video para que el router deje entrar la respuesta, y el video debe aparecer enseguida por UDP. Si después sale "Video over TCP: UDP did not get through", no funcionó. Si a partir de ese mensaje el video se detiene una y otra vez, poner **Transport** = TCP y reportarlo: no está verificado que el Herelink tolere ese paquete |
| "Video over TCP: UDP did not get through" | Solo sale una vez por conexión y solo si UDP nunca entregó nada, ni siquiera tras intentar abrir el NAT: algo bloquea UDP entrante (firewall, red). Con TCP el video funciona pero cada pérdida se vuelve retraso |
| "VIDEO … BEHIND" frecuente / "Video keeps falling behind" | El enlace no soporta el bitrate: bajarlo en **Settings › Stream** |
| El gimbal no se mueve | Revisar **Gimbal commands** del perfil; con *Autopilot gimbal manager*, tomar el control (**TAKE CONTROL**). Si alguien tocó las palancas o la rueda del Herelink, el autopiloto se queda con el control: tomarlo otra vez |
| El gimbal gira solo o brinca entre dos posiciones | Hay dos fuentes mandándole órdenes. No usar *Gimbal v2 (direct)* cuando el gimbal está detrás del autopiloto como gimbal manager (el autopiloto le sigue mandando su última orden), y no usar la app y `imago-cli` a la vez (usan la misma identidad). **CENTER** lo regresa (prueba del 2026-11-09) |
| El gimbal cambia solo entre **Lock** y **Follow**, o "Gimbal mode" no se confirma | Con el software del payload v307.54 o posterior el modo va en cada orden de movimiento: QGroundControl, el autopiloto como gimbal manager u otra app pueden cambiarlo. Deje un solo equipo mandando órdenes al gimbal y elija el modo de nuevo |
| "Zoom moved without this app" / "Others' commands" sube | Otro equipo (autopiloto, estación de tierra) está comandando el payload |
| El seguimiento no obedece | Cambiar la vista y volver a intentar; si sigue, **Settings → Camera → Restart camera service…** |
| El seguimiento suelta el objetivo a los pocos segundos | Con el payload v307.54, cualquier orden de seguir o un toque de **AI** reinicia el seguimiento. Desde la versión de la app del 2026-12-21 se mandan una sola vez. Si aún lo suelta, evite tocar **AI** mientras sigue y vuelva a tocar el objetivo |
| El slider de zoom cambia el número, pero la imagen no se acerca | Pasaba con la cámara en super resolución y **Listen (forwarded)**. Corregido el 2026-12-22: actualizar la app |
| Un modo del gimbal (lock, follow, mapping) o **CENTER** no hace nada con **Payload IP** | El ajuste "Control Flags" de la cámara está en Autopilot y el gimbal solo acepta modos del autopiloto. Usar el gimbal manager (el valor por defecto), o poner ese ajuste en "Onboard computer". Mapping no funciona a través del autopiloto |
| Al encender la isoterma toda la imagen se pone roja | Es la cámara: tarda de 2 a 6 segundos en aplicar un umbral nuevo. Después colorea solo lo más caliente que el umbral |
| Los ajustes de la cámara se quedan cargando o dicen "No answer" | Con **Listen (forwarded)** las respuestas de la Orus L a esas lecturas no llegan (0 de 17 el 2026-12-22, contra 21 de 21 por IP). Conectar con **Payload IP** (`192.168.144.240`) |
| Imagen térmica con manchas o bandas | La cámara se recalibra sola (FFC); revisar en su página web que "FFC Mode" esté en automático |
| No aparece **ISO** | La cámara no respondió a la isoterma; no está disponible en ese sensor |

## 14. Diferencias por plataforma

| Tema | iPad / iPhone | Android | Windows / Linux |
| --- | --- | --- | --- |
| Tocar el video | Toque | Toque | Clic ("Click to release" en el control del gimbal manager) |
| Zoom adicional | Pellizcar | Pellizcar | Rueda del ratón sobre el video o sobre el slider |
| Borrar un perfil o una asignación | Deslizar | Botón y confirmación | Botón y confirmación |
| Mandos | Gamepads que iPadOS reconoce | Gamepads y joysticks | Gamepads, joysticks y HOTAS (SDL2); siguen funcionando con otra ventana enfocada |
| Compartir el `.tlog` | Compartir / Archivos | Compartir | Abre la carpeta de registros |
| HUD | — | Igual que iOS | Además "Resolution" y "Decoder" |
| Avisos | Arriba a la derecha; **Show notices** y los dos filtros en Settings → Display | Igual que iOS | Igual que iOS; sin el HUD queda una línea más abajo del badge |
| Video cortado tras haber empezado | La imagen se queda con "VIDEO RECONNECTING…" o "VIDEO FROZEN x.x s" | Igual que iOS | Igual que iOS; si Media pausa el video para descargar, vuelve el panel con "Live video paused while Media downloads." |
| Pantalla completa | Siempre | Siempre | F11; Esc cierra una página |
| Barra térmica: variantes reducidas | Sin escala, queda centrada en su espacio | Sin escala, queda pegada a la derecha | Igual que Android; con el tamaño mínimo de ventana sigue cabiendo la muestra de paleta, así que el menú **IR** casi no aparece |
| Coordenadas del objetivo | **Share** (enlace de Apple Maps), **Open in Maps** abre Mapas | **Share** envía las coordenadas y un enlace de Google Maps; **Open in Maps** abre la app de mapas instalada | **Copy map link** copia un enlace de Google Maps; **Open in Maps** lo abre en el navegador |
| Marked points | Página propia; deslizar para borrar; **Share as KML / CSV** | Subpágina de Settings; botón y "Delete Point N?"; compartir KML / CSV | Lista dentro de Settings → Camera; botón y confirmación; **Save as KML (maps) and CSV (spreadsheet)** guarda los archivos y abre su carpeta |
| Restart camera service… | Confirmación | Diálogo; mientras está abierto el gamepad no mueve el gimbal | Diálogo |
| Barra térmica: panel de isoterma | Ventana flotante | Menú desplegable; mientras está abierto el gamepad no mueve el gimbal | Ventana flotante |
| Red | — | Se ata a la red del payload y mantiene el Wi-Fi en baja latencia | Ahorro de energía del Wi-Fi según el sistema |
| Mapa: dónde se descarga | **Settings › Camera › Map**: **Show the map** y el enlace **Offline map** | Pestaña **Map** de Settings | Pestaña **Map** de Settings |
| Mapa: mosaico que falta en vuelo | Lo pide a internet como mucho una vez por minuto, si hay | Nunca lo pide: solo lo descargado | Como iOS (dos a la vez como máximo) |
| Mapa y cifras del avión | En iPad, una fila abajo al centro: cifras (una por línea), mapa en una tarjeta igual a la del instrumento de actitud, actitud y barra térmica; en iPhone, cifras sobre un mapa de 132 pt abajo a la derecha | En tableta, la misma fila que el iPad; en teléfono, las cifras en una píldora sobre un mapa de 136 dp | En ventana grande, la misma fila que el iPad; en ventana compacta, píldora sobre un mapa de 190 px; la rueda del ratón sobre el mapa cambia el zoom |
| Enlace de radio (RSSI y SNR del Herelink) | Chip en la barra superior y aviso al volverse crítico o perderse | Igual | Igual |
| Isoterma de la Orus L (página web) | **ISO** en la barra térmica, con presets y umbral (popover, umbral con − / +) | Igual, en un menú desplegable; mientras está abierto el gamepad no mueve el gimbal | Igual, en una ventana emergente; el umbral se escribe en un campo numérico |
| Telémetro, stream y OSD en vuelo | Panel **Payload** desde el chip del telémetro | Igual, en un menú desplegable | Igual, en una ventana emergente (clic en el chip) |
| **Aircraft telemetry** por defecto | Encendido | Encendido | Apagado (una estación de tierra en la misma PC escucha en 14550) |
| Mapa: **Tile sources** | **Save**; acepta `https://` o `http://` | **Apply** y **Cancel**; solo `https://` (Android no permite `http://`) | **Save**; acepta `https://` o `http://` |
| Media | Pantalla completa; en iPad la lista de vuelos al lado, en iPhone primero los vuelos; **Select** para seleccionar; "6 shots · …"; descargas en la app Archivos (Mac Catalyst: **Show downloads in Finder**; la app de iPad en la Mac: `~/Library/Containers/…/Data/Documents/Media`) | Todavía no existe | Ventana propia (Ctrl+M); clic, Ctrl-clic, Mayús-clic y teclado; "6 selected · …"; carpeta de descarga elegible; los TIFF no tienen vista previa |

**Mac.** Es la misma app de iPad, con estas diferencias:

- Ventana que se puede agrandar o achicar (mínimo 1000 × 640) y pantalla completa desde el botón
  verde o con ⌃⌘F.
- Clic en lugar de toque. Zoom con la rueda del ratón o deslizando dos dedos en el trackpad
  sobre el video (se detiene 250 ms después del último paso), o pellizcando en el trackpad.
- Menú **Payload**: **Connections…** (⌘K), **Recenter gimbal** (⌘R), **Stop tracking** (⌘.) y
  **Media…** (⇧⌘M).
  **Settings…** está en el menú de la app (⌘,).
- Al minimizar u ocultar la ventana sigue conectada (también la grabación del registro); al
  pasar a otra app, el gimbal y el zoom se detienen como en iOS. Mientras está conectada, la
  Mac y su pantalla no se duermen.
- Registros y puntos marcados: botones para mostrarlos en Finder (**Show KML and CSV in Finder**
  en Marked points), además de compartir.

## 15. Visor Meta Quest 3 (experimental)

Una versión reducida de la app para operar con el visor puesto: el video en una pantalla
virtual grande, fija en la habitación, los mandos Touch para gimbal, zoom, foto, grabación,
vista y seguimiento, y **head tracking**: el gimbal sigue el giro de la cabeza. De los ajustes
del payload tiene los que se cambian en vuelo: paleta IR, interruptor de la isoterma,
frecuencia del telémetro y el stream propio de la Orus L (**ISO** y **Camera**, más abajo).
Todo lo demás (ajustes de cámara, umbral de la isoterma, Media) se hace desde la app de iPad,
Android o PC.
Todavía no se ha probado en un visor real: es la primera versión, pensada para empezar las
pruebas.

**Instalar.** El visor en modo desarrollador y por USB: `adb install -r app-debug.apk` (el
APK lo genera el CI: artefacto `imago-payload-quest-debug-apk`). Aparece en **Library →
Unknown sources** como "Imago Payload VR".

**Actualizar sin perder el mapa.** Instalar la versión nueva **encima** de la anterior
(`adb install -r`), sin desinstalar: al desinstalar, el visor borra lo que la app guardó
(mapa descargado, perfiles y logs). Esto funciona cuando el APK viene firmado con la llave fija
de Imago; si `adb` responde `INSTALL_FAILED_UPDATE_INCOMPATIBLE`, el APK trae otra firma y no
queda más que desinstalar (y volver a descargar el mapa). La primera versión con llave fija
pide esa última desinstalación.

**Dos modos: panel y VR.** La app abre como una **ventana 2D** (como cualquier app en el
visor), con el mismo aspecto de la app de tableta: a la izquierda la lista de perfiles
(**Add profile**, **Delete**) y el botón **ENTER VR**; a la derecha los ajustes del perfil
elegido, que se escriben con el teclado del sistema: nombre, **MAVLink** (*Payload IP* o
*Listen (forwarded)*), IP y puertos, **Video URL**, **Video transport**, **Gimbal commands**
(*Gimbal v2 (direct)*, *Mount control*, *Autopilot gimbal manager*), **Keep Wi-Fi awake**;
**Log** (*Record log*, *Detailed log*); **Video** (reinicio por retraso y suavizado, en ms);
**Head tracking** (modo *Angle* o *Rate*, encendido al conectar, ganancia, velocidad máxima,
zona muerta, suavizado, escalado con el zoom, rango de giro, *Clutch*), **Comfort**
(*Vignette*), **Joystick** (velocidades máximas, zona muerta, expo, reducción con el zoom,
velocidad de ajuste con el head tracking, *Fine aim*) y **Screen** (*Follows the head*,
*Passthrough*, oscurecimiento de la habitación, distancia, ancho y grados bajo la vista).
Al final, **Offline map** (vale para todos los perfiles): latitud, longitud y radio de la
zona de vuelo, y **Download satellite** / **Download street map**, que bajan al visor el
mapa de esa zona (zoom 11 a 16, unos 200 mosaicos por estilo para 3 km y un par de minutos;
con **Closest zoom too (17)** también el 17, unos 700 y varios minutos) mientras el visor
tiene internet. Después de un vuelo la última posición del avión ya viene puesta.
Muestra cuánto hay guardado y permite borrarlo, y **Show the map in VR** lo enciende o apaga.
La ventana se abre apaisada; si queda estrecha, los ajustes pasan debajo de la lista de
perfiles y todo se desplaza en una sola columna (hasta el 2026-11-11 el visor la abría del
tamaño de un teléfono y los ajustes del enlace no cabían: no se veían). Un perfil incompleto
muestra el motivo en ámbar y no deja entrar. **ENTER VR** pasa al modo inmersivo con ese
perfil; la **✕** de su barra superior vuelve al panel (el enlace con el payload solo existe
en VR: al salir se corta y al entrar se vuelve a conectar). Los perfiles se guardan en
`/sdcard/Android/data/aero.imago.payloadcontrol.quest/files/profiles.json`, que también se
puede leer o reemplazar con `adb`. El visor debe estar en la red del payload (el Wi-Fi de la
unidad de tierra Herelink, o la red de la Orus L).

**La pantalla.** Se coloca delante de donde mira la cabeza al arrancar, un poco por debajo de
la vista, y se queda fija: mover la cabeza no la mueve, lo que evita el mareo con la latencia
del enlace. Clic del stick derecho, o **Bring in front** en la hoja **VR**, la
vuelve a poner al frente. Alrededor del video está la interfaz de las otras apps, con su
mismo estilo (tipografías, iconos, controles activos en degradado magenta), y se maneja
**apuntando con el mando derecho y apretando el gatillo** (el puntero es el anillo ámbar):

- **Aspecto**: los paneles son de cristal semitransparente (se ve la habitación a través),
  flotan unos centímetros por delante del video y los dos rieles están girados hacia usted,
  como una cabina; el video tiene las esquinas redondeadas y un marco fino. Los botones se
  iluminan bajo el puntero y se encogen un poco mientras se aprieta el gatillo. Los rieles
  se atenúan a los 4 s de no apuntarlos, para dejar limpio el video, y vuelven en cuanto el
  puntero se acerca.
- **Hoja VR** (botón **VR** de la barra superior): lo que hace cómodo el visor y se ajusta
  antes de volar, no durante. **Room around the screen** (*passthrough*, como en las apps de
  video del visor): **Clear** (la habitación tal cual), **Dimmed** o **Dark** (negro total,
  solo la pantalla), y **Dimming** (− / +, de 5 % a 95 %) fija cuánto atenúa. **Screen with
  head tracking on**: **Follows the head** o **Stays in the room**, y **Bring in front**.
  **Head-tracking comfort**: **Clutch** y **Vignette** (ver Head tracking). Cambia al
  instante y vale para la sesión; los valores de arranque son los del panel 2D (**Room
  dimming** 0.35 por defecto). Sin *Passthrough* en el perfil, o si el visor no lo ofrece,
  no hay botones de habitación y el fondo es oscuro. Hasta el 2026-11-19 la habitación era un
  botón redondo con un sol, y la comodidad estaba en el riel derecho.
- **Mover y escalar la pantalla**, como las ventanas del visor: abajo, en cada extremo, hay
  una **esquina**; apuntarla, apretar el gatillo y arrastrar agranda o achica la pantalla
  (el video y toda la interfaz con él). Junto a la esquina derecha, la **barra con las cuatro
  flechas** la mueve: con el gatillo apretado va adonde apunte el mando, y el stick derecho la
  aleja o la acerca. Al soltar el gatillo se queda ahí. El tamaño, la distancia y la altura
  que deje son los que usan después el seguimiento de la cabeza y el botón de traerla al
  frente; valen para la sesión (los de arranque están en el panel 2D).
- **Barra superior**: **IMAGO**, la píldora del perfil con un punto verde (enlace) o ámbar
  ("waiting for payload"), que al pulsarla abre **Connections**, y **LOG**. Luego los datos,
  de más a menos importante: **REC mm:ss**, **OTHER IN CONTROL**, el **enlace de radio** del
  Herelink (RSSI y SNR, como en las otras apps: ámbar débil, rojo crítico o "No radio"), el
  **telémetro** (distancia, "LRF off" si está apagado, "LRF —" sin medida; al pulsarlo abre la
  hoja **Payload**, donde se cambia su frecuencia), espacio en la tarjeta, y fps y bitrate. Lo
  que no cabe entero se omite, empezando por el final (antes un dato se cortaba a la mitad y
  **REC** llegó a quedar fuera). A la derecha, los botones con su nombre: **VR**, **Payload**
  (telémetro y stream, ver abajo) y **Controls** (velocidades del stick), luego la **vista
  despejada** y **✕** (volver al panel 2D). Los ángulos del gimbal están en el indicador de
  posición de la cámara.
- **Riel izquierdo (cámara)**: **PHOTO**, **RECORD / STOP**, vista **EO**, **IR**, **EO+IR**,
  **IR+EO**, zoom **+** y **−** (mantener el gatillo; el nivel va entre los dos, en ámbar
  sobre 25×) y **AUTOFOCUS**.
- **Posición de la cámara** (debajo del riel izquierdo, fuera de la imagen): el mismo
  indicador de las otras apps. El avión visto desde arriba con la nariz hacia arriba, el
  **cono** magenta hacia donde mira la cámara (tan ancho como su campo de visión), el anillo
  como **brújula** cuando se conoce el rumbo del avión (la N en magenta) y, a la derecha, el
  **arco de pitch** de 30° arriba a 90° abajo. Debajo, **P** (pitch), **Y** (giro, hasta
  ±320°; en ámbar cerca del tope) y el rumbo de la cámara respecto al norte cuando se conoce.
  No se atenúa con los rieles.
- **Riel derecho**, de lo más usado a lo menos: **GIMBAL** (**LOCK**, **FOLLOW**, **MAPPING**,
  **CENTER** y, con el gimbal manager, **TAKE CONTROL / IN CONTROL**); **HEAD TRACKING**
  (**HEAD ON / OFF** y **RECENTRE**); **TRACKING** (**STOP** y **AI**). *Screen follows*,
  *Clutch* y *Vignette* están en la hoja **VR**.
- **Vista despejada** (botón **menu** del mando izquierdo, o el botón de pantalla completa
  de la barra superior): oculta rieles, barras y agarres y deja solo la imagen con sus avisos
  (recuadro de tracking, detecciones, mensajes), el indicador de posición de la cámara y
  **REC** si está grabando. Los mandos siguen funcionando igual. El mismo botón **menu**, o
  el botón tenue que queda arriba a la derecha, devuelve la interfaz.
- **Mapa** (esquina inferior derecha de la imagen): norte arriba, el avión en el centro
  girado a su rumbo (**HDG**), el cono hacia donde mira la cámara y, cuando el payload lo
  calcula, una retícula en el punto que la cámara está mirando. Es translúcido hasta que se
  le apunta; entonces aparecen sus botones: **✕** lo guarda (queda un botón tenue en la
  esquina para sacarlo), satélite / calles, y **+ / −** para acercar o alejar. Lo que se deja
  queda guardado. Necesita la telemetría del avión que reenvía el Herelink (puerto UDP
  14550): un perfil *Listen (forwarded)* la recibe por su propio enlace, y un perfil
  **Payload IP** la escucha aparte, en ese mismo puerto, sin dejar de mandar la cámara por su
  IP. Detrás de un router propio no llega a ninguno de los dos mientras el router no la deje
  pasar (ver problemas frecuentes); sin
  posición dice *No aircraft position*. **El mapa sale de lo guardado en el visor**: en la
  Wi-Fi del payload no hay internet, así que hay que descargar la zona antes (panel 2D,
  **Offline map**); donde no hay nada guardado se ve una cuadrícula.
- **Aviso de enlace de radio**: con el enlace crítico aparece abajo en la imagen, en rojo,
  **RADIO LINK CRITICAL** con el SNR y el RSSI; si el Herelink deja de reportar más de 5 s,
  **RADIO LINK LOST**. Se ven también en la vista despejada.
- **Aviso de tope de giro**: cuando el gimbal se acerca a su tope mecánico (±320°; con el
  seguimiento de cabeza se enrolla sin notarlo) aparece abajo en la imagen, en ámbar,
  **GIMBAL NEAR ITS PAN LIMIT** con los grados y hacia dónde girar para desenrollarlo
  (*turn back left / right*), y vibran los dos mandos; vuelven a vibrar cada 5° más.
- **Barra inferior**: estado del head tracking (el del tracker se ve en el recuadro sobre la
  imagen y en **STOP**); a la derecha, los **datos del avión** cuando el autopiloto comparte
  el enlace (Herelink reenviando su telemetría): **ALT** (altura sobre el punto de despegue),
  **GS** y **AS** (velocidad respecto al suelo y al aire, m/s; AS solo si hay sensor) y
  **BAT** (voltaje y porcentaje; ámbar bajo 30 %, rojo bajo 15 %). Si el enlace no trae esa
  telemetría, no aparecen; con una vista que incluye IR, la **barra térmica**: la paleta
  (**‹ nombre ›**), el zoom IR (**− 2× +**, de 1× a 8×), **ISO** y **°C**; si no, la leyenda de
  los mandos. **FFC** ya no está: la cámara se recalibra sola (como en las otras apps).
- **ISO** (barra térmica): enciende y apaga la isoterma de la Orus L, que colorea todo lo
  más caliente que el umbral. Dice **ISO off** o, encendida, **ISO 30 °C** con el umbral.
  **°C**, a su lado, abre la hoja **Isotherm**: **Off** / **On**; **presets**, que se envían
  al pulsarlos: **20 °C**, **35 °C · People**, **100 °C · Hot** y **150 °C · Fire**; y un
  **valor propio**: **−10**, **−1**, **+1** y **+10** lo ajustan, y **Apply** lo envía (y
  enciende la isoterma). Arriba del valor se lee el rango que mide la cámara: un umbral de
  más de 150 °C pasa solo al rango de −20 a 550 °C.
  La isoterma vive en la página de ajustes del payload (la IP del perfil, puerto 8000).
  Mientras el visor no la ha leído, **ISO** se ve gris y al pulsarlo abre la hoja, que dice
  por qué: "Reading the payload's web page…" o, si no contesta, "The payload's web page does
  not answer". Eso también sale una vez como aviso. Con un perfil *Listen (forwarded)* hay que
  escribir también la **Payload IP**: sin ella sale "Isotherm: needs the payload's address in
  the profile". Hasta el 2026-11-19 el botón desaparecía sin aviso cuando la página no
  contestaba.
- **Payload** (botón de la barra superior, o el chip del telémetro): los ajustes del payload
  que no tienen sitio en los rieles. Cada pulsación se envía al momento. (Hasta el
  2026-11-19 era el botón redondo de la cámara de video, "Camera".)
  - **Laser range finder**: cuántas veces por segundo mide el telémetro, **1 Hz**, **4 Hz**,
    **10 Hz**, u **Off**. Queda encendido el que la cámara dice tener.
  - **The Orus L's own stream**: el video que la Orus L sirve ella misma, el que se ve con una
    conexión directa a la Orus L. No cambia el video del Herelink, que tiene su propio
    codificador. Se elige la cámara (**EO** o **IR**) y, para ella, **Bitrate** (1, 2, 3, 4, 6
    u 8 Mb/s; al lado, lo que está llegando ahora) y **Picture size** (EO: 1920 × 1080,
    1280 × 720, 960 × 540; IR: de 1280 × 1024 a 160 × 128). El payload no informa de estos
    ajustes, así que queda encendido lo que se pidió en esta sesión, no lo que la cámara tiene.
    Sin verificar todavía en una Orus L real: si al cambiarlos no cambia ni el bitrate medido
    ni el tamaño de la imagen, repórtelo.
- **Sobre el video**: gatillo sobre la imagen = seguir ese objeto (como tocar en la tablet);
  la caja de seguimiento (magenta) y las detecciones IA (verde); el badge amarillo de video
  (**NO LINK**, **VIDEO RECONNECTING…**, **VIDEO x.x s BEHIND**); los avisos arriba a la
  derecha (foto tomada, comando rechazado, enlace caído).
- **Connections** (al pulsar el perfil): la lista de perfiles (pulsar uno conecta), **Gimbal
  commands** (*Gimbal v2 (direct)*, *Mount control*, *Gimbal manager*), **Head tracking**
  (*Angle* o *Rate*; con Angle el escalado con el zoom, con Rate su ganancia), **Detailed
  log**, **Disconnect** y **Close** (la habitación pasó a la hoja **VR**). Lo que se
  quiera conservar se escribe después en el panel 2D.

**Head tracking.** La idea: gira la cabeza un ángulo y el gimbal va a ese mismo ángulo y se
queda ahí. **A** (o **HEAD** en el riel derecho) lo activa y desactiva. Al activarlo el gimbal
**no salta**: donde mira la cabeza en ese momento se corresponde con donde apunta el gimbal; a
partir de ahí, girar la cabeza gira el gimbal lo mismo (pitch y yaw; el roll no se usa). Clic
del stick izquierdo, o **RECENTRE**, hace que donde mira la cabeza ahora sea la nariz del avión
y el horizonte. Con el head tracking activo, el stick derecho ya no mueve el gimbal con
libertad: lo **desplaza** despacio (ajuste fino), para mirar la pantalla y aun así apuntar un
poco a un lado. Si se quita el visor el gimbal se detiene y se queda donde está; vuelve a
seguir al ponérselo. Mientras el payload **sigue un objetivo**, el gimbal es del tracker
("held by the tracker"); al parar el seguimiento (**B**) vuelve a seguir la cabeza. En un giro
rápido de cabeza el gimbal va por detrás (su velocidad es la suya) y llega en uno o dos
segundos; la barra inferior muestra el error en grados.

**En LOCK, respecto al suelo.** Con el gimbal en **LOCK**, la cabeza mueve la cámara respecto
a una dirección fija en tierra (adonde apuntaba la nariz al encender el head tracking o al
recentrar), no respecto al avión: si el avión orbita, con la cabeza quieta la cámara sigue
mirando al mismo punto. En **FOLLOW** es respecto a la nariz, como antes. Lo mismo vale para
el **Fine aim** del joystick: en LOCK el ajuste fino se hace sobre el punto que la cámara
estaba mirando y ya no se va con el giro del avión (vuelo del 2026-11-13: al primer toque
del stick con zoom la imagen saltaba y se perdía el punto).

**La pantalla va con la cabeza.** Con el head tracking activo la pantalla ya no se queda en
la habitación: acompaña a la cabeza (derecha, un poco suavizada), porque si no quedaría fuera
de la vista al primer giro. **Follows the head / Stays in the room** en la hoja **VR** lo cambia; al
apagar el head tracking la pantalla se queda donde está.

**Contra el mareo.** Marea que la imagen se mueva sin que se mueva la cabeza, o que se mueva
tarde. La app tiene tres ayudas:

- **Viñeta** (**Vignette** en la hoja **VR**, activada): mientras la cabeza gira deprisa se
  oscurece el borde de la imagen, y vuelve al parar.
- **Embrague** (**Clutch** en la hoja **VR**, apagado de fábrica): con él, la cámara sigue a
  la cabeza **solo mientras se mantiene apretado el grip izquierdo**. Al soltarlo la cámara y
  la pantalla se quedan donde están y se puede mirar a otro lado o descansar el cuello; al
  volver a apretar sigue desde ahí, sin saltos. Con el embrague activado el grip izquierdo deja
  de ser CENTER (que sigue en el riel).
- **Habitación visible**: seguir la cabeza a oscuras es lo que más marea. Si pone la
  habitación en **Dark** con el head tracking activo, la barra inferior avisa **"Room dark:
  more motion sickness"** y sale un aviso; la hoja **VR** la devuelve a atenuada o clara.

**Con zoom, la cabeza mueve menos.** Con la cámara en zoom, un giro de cabeza de siempre
barría demasiado terreno. El giro se escala con el zoom como el joystick de las otras apps:
con **Scaling with zoom** al 100 % (el valor de fábrica), a 10× diez grados de cabeza son un
grado de gimbal, de modo que la imagen se desplaza en pantalla lo mismo a cualquier zoom; al
0 % el gimbal gira siempre lo que gira la cabeza; 50 % es intermedio. Se ajusta en
**Connections** (− / +, donde también se ve el factor del momento, "now ×0.10") o en el panel
2D. Cambiar el zoom con la cabeza quieta no mueve el gimbal. Después de trabajar con zoom,
"mirar al frente" ya no coincide con la nariz del avión: **RECENTRE** lo vuelve a alinear.

**Joystick.** El stick derecho usa **Fine aim** como las otras apps (los movimientos lentos
van como ángulos, porque la Orus L ignora velocidades menores de ~2°/s) y deja de reducir la
velocidad con el zoom cuando el payload tiene **Auto Speed** activado, que ya lo hace por su
cuenta.

**Controls** (botón de ajustes de la barra superior): las velocidades del stick derecho, con
deslizadores como en las otras apps. Se apunta al deslizador, se mantiene el gatillo y se
arrastra; actúa al momento, y al soltar queda guardado en el perfil.

- **Top speed**: velocidad a fondo con zoom 1× (10 a 120 °/s).
- **Slower with zoom**: cuánto baja la velocidad al hacer zoom (0 %: igual con cualquier zoom;
  100 %: la imagen se mueve al mismo paso en pantalla). A la derecha dice la velocidad a fondo
  con el zoom actual. Para seguir un punto con mucho zoom, subirlo (80-100 %): a 20× deja el
  fondo del stick en 3-5 °/s. En el vuelo del 2026-11-13, con 50 %, a 16-30× el stick mandaba
  entre 2 y 7 °/s, es decir, el campo de visión entero por segundo.
- **Curve**: 0 % lineal; hacia 100 % el centro del stick es más fino. Predeterminada en 20 %
  desde el 2026-11-30 (era 55 %); una curva guardada que seguía en 55 % pasa una vez a 20 %.
- **Fine aim below**: hasta qué velocidad los movimientos van por ángulos (suaves y exactos);
  *off* lo apaga. 2 °/s es el mínimo que el gimbal obedece como velocidad; subirlo (por
  ejemplo a 4-6 °/s) hace que más recorrido del stick sea fino. *(Por encima de 2 °/s no está
  probado en vuelo con el joystick; el head tracking usa ángulos a velocidades mayores.)*

**AI.** El botón **AI** del riel derecho muestra lo que se pidió (el payload no informa de su
estado y su confirmación casi nunca vuelve por el Herelink), y un segundo toque en menos de
un segundo no lo apaga. Por el Herelink con reenvío de PX4 los recuadros de detección **no
llegan** al visor (vuelo del 2026-11-13: ni uno en 33 minutos, con la detección confirmada);
la app lo avisa a los 6 segundos. *(Sin comprobar si conectado directo a la IP del payload
llegan.)*

Hay dos modos, en **Connections** (o en el panel 2D):

- **Angle** (el recomendado y el de fábrica): la app le manda al gimbal el ángulo de la cabeza
  30 veces por segundo. Es lo que la Orus L sigue con exactitud. Necesita **Gimbal commands**
  en *Gimbal v2 (direct)* o *Gimbal manager*; con *Mount control* avisa "angles need Gimbal v2
  or the gimbal manager". Con el gimbal manager hay que tener el control (**IN CONTROL**).
- **Rate**: la app manda velocidades y corrige con la actitud que reporta el gimbal. Con la
  Orus L funciona mal: el gimbal responde con retraso, y en las pruebas del 2026-11-09 y
  2026-11-10 se pasó del ángulo de la cabeza hasta el tope ("gimbal moved away"). Queda para
  gimbals que no aceptan ángulos, con una ganancia baja (0.6; − / + en Connections).

Si el gimbal no llega al ángulo (se queda a más de 15° durante 6 s: sin control, motores
apagados) la app para sola y avisa **HEAD TRACKING STOPPED · the gimbal did not move** (los dos
mandos vibran); recentrar, o pulsar **A** dos veces, lo vuelve a intentar. Los perfiles
guardados antes de este cambio pasan solos al modo Angle.

**Control del gimbal.** Con **Gimbal commands** en *Gimbal manager* aparece en el riel derecho
**TAKE CONTROL / IN CONTROL**, como en las tabletas: indica quién maneja el gimbal a través
del autopiloto y al pulsarlo lo toma o lo libera. La app toma el control al conectar (salvo
que lo tenga una estación de tierra); si usted lo libera, no lo retoma sola. El tipo de
comandos (*Gimbal v2 (direct)*, *Mount control*, *Gimbal manager*) se cambia en vuelo desde
**Connections**; vale para esa sesión, el del perfil se guarda en el panel 2D.

**Registro (`.tlog`).** Como en las otras apps, la app graba el MAVLink de la sesión en un
`.tlog` (se abre con QGroundControl o MAVExplorer). Con **Record log** activado en el panel
2D (de fábrica), cada sesión empieza grabando; en VR, el botón **LOG** de la barra superior, junto al perfil, está siempre a mano:
con el punto rojo y el tiempo (**LOG mm:ss**) está grabando; pulsarlo lo detiene, y pulsarlo
otra vez empieza un archivo nuevo. **Detailed log** (en **Connections** y en el panel,
activado de fábrica) guarda todos los mensajes y las medidas de la app, lo que hace falta para analizar
un problema; apagado queda el registro compacto de las otras apps, mucho más pequeño. Los
archivos quedan en el visor
(`/sdcard/Android/data/aero.imago.payloadcontrol.quest/files/logs/quest-<hora>.tlog`, los 12
últimos): se sacan con `adb pull` de esa carpeta o por MTP desde una computadora.

**Etiquetas en los mandos.** Al mirar un mando aparece flotando sobre él una tarjeta con su
dibujo y lo que hace cada botón (sirve sobre todo con la habitación a oscuras, cuando los
mandos no se ven); al dejar de mirarlo se desvanece. Se apaga en **Controls** (**Labels on
the controllers**) o en el panel 2D.

**Grabar la pantalla sin salir de VR.** Es función del visor, no de la app: pulsar el botón
**Meta** del mando derecho y, en el menú que aparece, **Cámara › Grabar video**; se detiene
igual. La app sigue funcionando debajo del menú y se vuelve a ella cerrándolo. El video queda
en la galería del visor y se pasa al teléfono con la app Meta Horizon o por USB
(`Oculus/VideoShots`). *(Sin probar con esta app: si la habitación del passthrough sale en la
grabación depende del sistema. El sistema tiene además atajos con el botón Meta y el gatillo,
que cambian con sus versiones.)*

**Mandos.**

| Entrada | Acción |
| --- | --- |
| Stick derecho | Gimbal (velocidad según zoom); con head tracking, ajuste fino |
| Stick izquierdo arriba / abajo | Zoom in / out |
| A | Head tracking on / off |
| B | Parar el seguimiento |
| Gatillo derecho | Pulsar el botón bajo el puntero; sobre el video, seguir ese objeto |
| Grip derecho | Apuntar la cámara ahí (Point / Eagle Eye) |
| X | Foto |
| Y | Grabar / parar |
| Gatillo izquierdo | Siguiente vista (EO+IR, EO, IR, IR+EO) |
| Grip izquierdo | CENTER (reset del gimbal); con **Clutch** activado, mantenerlo para que la cámara siga a la cabeza |
| Clic stick izquierdo | Recentrar el head tracking (cabeza = nariz) |
| Clic stick derecho | Poner la pantalla al frente |
| Menu (izquierdo) | Vista despejada: oculta o muestra la interfaz (los perfiles se cambian en **Connections**) |

Al abrir el menú del sistema del visor, la app deja de recibir los mandos y detiene el gimbal
y el zoom, como al perder el foco en las otras apps.

Alrededor de la pantalla se ve la habitación con las cámaras del visor (*passthrough*; se
apaga con `"passthrough": false` en el perfil, y queda oscuro si el visor no lo ofrece). Los
mandos vibran brevemente al pulsar **A**, al iniciar un seguimiento, al tomar una foto y al
recentrar.

**Límites de esta versión.** Sin manos sin mando, sin Media, sin el slider de zoom ni los
ajustes de cámara (Settings), sin instrumento de actitud ni coordenadas del objetivo. El
panel 2D y el paso entre panel y VR aún no se han probado en un visor. El head tracking necesita que
el gimbal reporte su yaw respecto a la nariz; en modo **Lock** con yaw respecto al norte y
sin rumbo del avión, espera ("waiting for the gimbal").

<div align="center">

<img src="res/windcp-logo.png" alt="WinDCP" width="420">

<p><b>Creación, reproducción y verificación de DCP en Windows, sin conexión y con aceleración por GPU NVIDIA.</b></p>

<p>
  <img alt="Windows x64" src="https://img.shields.io/badge/Windows-x64-2C2D31?style=flat-square&logo=windows&logoColor=white">
  <img alt="Versión 1.0.0" src="https://img.shields.io/badge/versi%C3%B3n-1.0.0-2C2D31?style=flat-square">
  <img alt="CUDA y nvJPEG2000" src="https://img.shields.io/badge/GPU-CUDA%20%7C%20nvJPEG2000-76B900?style=flat-square&logo=nvidia&logoColor=white">
  <img alt="Español | English" src="https://img.shields.io/badge/interfaz-Espa%C3%B1ol%20%7C%20English-60CDFF?style=flat-square">
  <img alt="GPL-3.0-or-later" src="https://img.shields.io/badge/licencia-GPL--3.0--or--later-2C2D31?style=flat-square">
</p>

<p><a href="README.md">English</a> &nbsp;·&nbsp; <b>Español</b></p>

<img src="res/screenshots/es/main.png" alt="Convertidor de WinDCP" width="860">

</div>

## Descripción

Un **DCP** (*Digital Cinema Package*) es el conjunto de archivos que reproduce el proyector de una sala de cine. WinDCP
convierte un archivo de vídeo, una secuencia de imágenes o un montaje en un DCP SMPTE o Interop, lo reproduce y lo
comprueba. Todo el proceso se realiza en el equipo local; la aplicación no tiene funciones de red.

La conversión de color y el escalado se ejecutan en **CUDA**, y el JPEG 2000 se codifica y decodifica en la GPU con
**nvJPEG2000**. Sin una GPU compatible se utiliza la CPU (OpenJPEG y FFmpeg). WinDCP está pensado para producciones
personales, estudiantiles e independientes.

> [!IMPORTANT]
> WinDCP no está certificado, y sus DCP y KDM no se han validado en un servidor de cine. Conviene probar cada DCP en la
> sala antes de una proyección o una entrega.

## Aspectos destacados

| | |
|---|---|
| **Tres programas** | Un convertidor completo, un reproductor independiente y un verificador independiente. |
| **Aceleración por GPU** | Decodificación de vídeo con NVDEC, color en CUDA y JPEG 2000 con nvJPEG2000. |
| **Línea de tiempo** | Recorte, corte y ordenación de clips, sonido, subtítulos, marcadores y bobinas. |
| **Sonido** | 5.1 y 7.1, matriz de canales, análisis de sonoridad, *upmix* y pistas HI y VI-N. |
| **Texto** | Subtítulos, *closed captions*, subtítulos quemados y vídeo de lengua de signos. |
| **Seguridad** | Cifrado AES-128, firmas, KDM y DKDM. |
| **Interfaz** | Tema oscuro, en español e inglés: sigue el idioma de Windows o el que se elija en cada programa. |

## Programas

| Programa | Función |
|---|---|
| `WinDCP.exe` | Convertidor con monitor, línea de tiempo, reproductor, herramientas de DCP y verificación. |
| `WinDCPPlayer.exe` | Reproductor de DCP: imagen, sonido, subtítulos, *closed captions*, KDM / OV, lista y pantalla completa. |
| `WinDCPVerifier.exe` | Verificador de DCP: veredicto, lista de errores y avisos, e informe HTML. |

Los tres programas comparten los ajustes, incluido el idioma de la interfaz.

## Requisitos

| | |
|---|---|
| **Sistema** | Windows de 64 bits |
| **GPU** (opcional) | GPU NVIDIA, series GeForce RTX 20 / GTX 16 o posteriores, con el controlador actualizado |
| **Espacio en disco** | Hasta unos 110 GB por hora de película a 250 Mbit/s |

WinDCP se desarrolló, compiló y probó en un PC con Windows 11 x64, un procesador Intel Core i7-12700K y una tarjeta NVIDIA
GeForce RTX 3090.

## Primeros pasos

1. Extraer `WinDCP-1.0.0-win-x64.zip` en cualquier carpeta. El paquete es portable: no hay instalador ni componentes
   adicionales. Los ajustes se guardan en `%APPDATA%\WinDCP`.
2. Abrir el programa que se necesite.

**Crear un DCP**

1. En `WinDCP.exe`, elegir el archivo en la pestaña **Origen**, o arrastrarlo a la ventana, y escribir el título. Se
   pueden soltar vídeos, subtítulos, proyectos y carpetas DCP.
2. En **Imagen**, revisar el contenedor (Flat, Scope o completo), la resolución y los fotogramas por segundo.
3. En **Sonido** y **Subtítulos**, elegir las pistas.
4. En **Crear DCP**, leer la comprobación de entrega e iniciar la
   conversión.

El paquete terminado se verifica automáticamente y se escribe una ficha (`<carpeta del DCP>_SHEET.txt`) junto a él. El resultado de la verificación se añade al final de la ficha; los paquetes sin ficha (desactivada, o versiones) reciben `<carpeta del DCP>_VERIFICATION.txt`. En [Carpeta entregable](#carpeta-entregable) están todos los archivos que se escriben.

**Reproducir o verificar un DCP:** arrastrar su carpeta a `WinDCPPlayer.exe` o a `WinDCPVerifier.exe`.

## Funciones

### Convertidor

- **Entrada:** cualquier vídeo o audio que lea FFmpeg, imágenes fijas y secuencias (PNG, JPEG, TIFF, BMP, DPX, EXR,
  WebP), u otro DCP, que se copia sin recodificar. Se puede cortar, reordenar y fundir en la línea de tiempo;
  solo se codifican de nuevo las imágenes en negro y las de los fundidos, y se le aplican el volumen y los silencios.
- **Imagen:** JPEG 2000 Cinema 2K / 4K, DCI XYZ de 12 bits; contenedores Flat, Scope y completo; escalado, recorte
  (manual o automático), desentrelazado, rotación y píxel no cuadrado; 2D y 3D; LUT `.cube` / `.3dl`, gama, gamut,
  ajustes de color, fundidos y filtros de FFmpeg.
- **Sonido:** 48 o 96 kHz, PCM de 24 bits, 5.1 y 7.1 DS con etiquetas MCA; matriz de canales, ganancia, retardo,
  normalización, análisis de sonoridad (LUFS, Leq(m), pico real), *upmix* y pistas HI y VI-N.
- **Nivelado de sonoridad:** suaviza en dos pasadas las grandes diferencias de rango dinámico (suave, medio o fuerte),
  sobre la suma de los canales o canal por canal, con sonoridad objetivo, techo de pico y vista previa de antes y después.
  ISDCF no fija una sonoridad para largometrajes: conviene usar la que pida la sala o el festival.
- **Texto:** subtítulos SRT, WebVTT, ASS, XML o MXF con estilo, fuente e idioma; sin límite de idiomas adicionales, cada uno como
  versión (VF) que conserva las pistas de *closed captions*; pistas bilingües; *closed captions*; subtítulos quemados (incluidos PGS y DVD); vídeo de lengua de signos. Los bloques
  solapados se marcan en la línea de tiempo y se corrigen de uno en uno o todos a la vez, en un .srt nuevo que deja el original intacto.
- **Paquete:** SMPTE o Interop, metadatos, clasificación por edades, nombre ISDCF, bobinas y marcadores (FFOC, FFMC,
  FFEC y otros).
- **Cifrado:** AES-128 con CPL y PKL firmadas, KDM, DKDM y base de datos de salas con su huso horario.

### Monitor y línea de tiempo

- Monitor visible en todas las páginas, en modo **Programa** (la fuente con los ajustes actuales) o **DCP** (el paquete
  terminado), con osciloscopio y guías de zona segura. El modo Programa reproduce imagen y sonido.
- **Monitorización multicanal:** en una salida que Windows tenga configurada como 5.1 o 7.1, los dos modos del monitor y
  el reproductor envían cada canal del DCP a su altavoz; en una salida estéreo los canales se mezclan. HI y VI-N no se
  reproducen.
- Una fuente estéreo no necesita un 2.0: va en L y R de un DCP 5.1 y los demás canales quedan en silencio.
- **Solo y silencio:** cada pista de sonido de la línea de tiempo y cada canal del mezclador tienen S y M. M silencia el
  canal en el DCP; S (solo) es únicamente para escuchar y no cambia el DCP.
- **Registro:** una tarjeta por problema, en lenguaje claro, con el detalle técnico listo para copiar y un enlace a los
  [issues de GitHub](https://github.com/Mixomo/WinDCP/issues).
- **Sonidos de aviso:** uno distinto para cada tipo de aviso y para una conversión que termina, se pausa, se aborta o
  falla. Se pueden escuchar y desactivar en Ajustes.
- Al abrir un DCP en el monitor se carga en la línea de tiempo en modo de solo lectura. Para editarlo, se importa su
  carpeta desde **Origen**. No se pueden cargar a la vez un archivo de vídeo y un DCP; WinDCP pregunta antes de cambiar
  uno por otro.
- En pantalla completa, al acercar el puntero al borde inferior aparecen los controles con un fundido; las flechas avanzan
  un fotograma.
- La línea de tiempo arranca plegada; la flecha junto a su nombre la despliega.
- Línea de tiempo no lineal: recortar, cortar, mover y dejar huecos; imán; sonido vinculado o separado; pistas de
  subtítulos, marcadores y cortes de bobina; deshacer; un candado que la protege de cambios. Un DCP abierto en modo de
  solo lectura se puede recorrer desde ella.
- Vúmetros por canal y maestro en el monitor y, si se activan, junto a las pistas: verde, amarillo, naranja y rojo según
  el nivel; el canal que satura se nombra y su lectura queda en rojo hasta borrar el aviso.
- Mezclador de audio con ganancia post-fader por canal y maestra, aplicada a lo que se escucha y al DCP.
- Vista previa del estilo de subtítulos con la fuente que irá en el DCP, encuadrada como en el DCP o con texto grande,
  sobre varios fondos.

### Ayuda y avisos

- Un asistente paso a paso enumera los errores y consejos del proyecto, lleva a cada ajuste y cuenta lo completado. Los
  campos de idioma, territorio y clasificación ofrecen los códigos habituales y también admiten texto libre.

### Proyectos y herramientas

- Proyectos (`.wdcp`), un preset incluido **Punto de partida (DCP estándar)** (SMPTE, 2K, 24 fps, Flat o Scope según la
  imagen, 250 Mbit/s, 5.1 a 48 kHz, sin cifrar, nombre ISDCF), presets propios, cola por lotes y reanudación de conversiones interrumpidas.
- Herramientas integradas: J2K + WAV a DCP, extracción de MXF, ensamblado, reempaquetado, versiones (VF), combinación,
  copia verificada, edición de metadatos, exportación a MP4 / ProRes / WAV / PNG / TIFF / DPX y certificados.

### Reproductor

- DCP SMPTE e Interop, DCP cifrados (con KDM o `_KEYS.txt`) y versiones con su original (OV).
- Subtítulos y *closed captions*, medidor por canal, osciloscopio (luma, RGB, vectorscopio), ir a un código de tiempo,
  salida de sonido seleccionable, lista de reproducción y pantalla completa en el monitor elegido.

| Tecla | Acción |
|---|---|
| `Espacio` | Reproducir / pausar |
| `←` `→` | Un fotograma (con `Mayús`, un segundo) |
| `Inicio` | Volver al principio |
| `F` | Pantalla completa |
| `Esc` | Salir de pantalla completa |
| `Ctrl+O` | Elegir carpeta (WinDCP Player) |

### Verificador

Comprueba ASSETMAP, PKL y CPL; tamaños y hashes SHA-1; los MXF; el perfil y la tasa de bits JPEG 2000; el sonido (con
aviso si una pista está en silencio o satura); subtítulos y *closed captions*; firmas; y reglas SMPTE Bv2.1 e ISDCF.

- Veredicto: **superada**, **superada con avisos** o **fallida**.
- **Información del DCP** en cuanto se elige la carpeta: título, duración, tamaño, cifrado, resolución, relación de aspecto,
  fotogramas por segundo, bitrate medio, canales y configuración de sonido, pistas de subtítulos y CC, y marcadores.
- Las firmas escritas por WinDCP se comprueban; las de otros programas se indican como presentes pero sin comprobar.
- Fotogramas verificados, tiempo transcurrido y restante, y pausa. Imagen y hashes se comprueban en paralelo.
- Filtros de errores, avisos y detalles; copia del resultado; informe HTML con la tasa de bits de cada bobina.
- Barra de progreso y cancelación (`Esc`).

El verificador no es un validador certificado y no comprueba las KDM. Tampoco puede determinar si la imagen o el sonido
originales se interpretaron correctamente al crear el DCP; para eso es necesario verlo y escucharlo.

## Guía detallada

Esta guía recorre la interfaz de arriba abajo. Los nombres están escritos tal como aparecen en pantalla en español. Al
pasar el puntero sobre un control se muestra una explicación breve.

<details>
<summary><b>La ventana</b></summary>

| Zona | Qué contiene |
|---|---|
| **Barra lateral** (izquierda) | Las páginas: **Proyecto**, **Cola**, **Herramientas**, **Buenas prácticas**, **Ajustes**, **Acerca de** y **Registro**, con la versión debajo. Un punto verde en **Buenas prácticas** avisa de consejos para el proyecto actual. |
| **Página** (centro) | Los ajustes de la página elegida. **Proyecto** se divide en ocho pestañas, pensadas para recorrerse en orden: Origen, Imagen, Sonido, Subtítulos, Paquete, Bobinas, Metadatos y Crear DCP. |
| **Monitor** (derecha) | Siempre visible en todas las páginas. Se ensancha arrastrando su borde izquierdo. |
| **Línea de tiempo** (abajo) | Aparece en **Proyecto**. Arranca plegada; la flecha junto a su nombre la despliega y su borde superior cambia la altura. |

Durante una conversión aparece arriba una pequeña barra de progreso; un clic lleva a **Crear DCP**.

Los campos numéricos tienen botones **−** y **+**: manteniéndolos se repiten y con `Ctrl` avanzan a pasos grandes.

</details>

<details>
<summary><b>Barra de proyecto: proyectos y presets</b></summary>

| Control | Uso |
|---|---|
| Lista **Proyecto** | Proyectos recientes (`.wdcp`). **Guardar como...** crea una copia con otro nombre. |
| Proyecto nuevo / Abrir proyecto / Guardar proyecto | Los tres botones junto a la lista. `Ctrl+S` guarda. |
| Lista **Preset** | Aplica un conjunto de ajustes guardado. Un preset solo lleva ajustes: los archivos (entrada, subtítulos, fuente, LUT), la línea de tiempo y los títulos se quedan como están. |
| **Punto de partida (DCP estándar)** | Preset incluido: SMPTE, 2K, 24 fps, Flat (Scope si la imagen es panorámica), 250 Mbit/s, 5.1 a 48 kHz, sin cifrar, nombre ISDCF. No toca archivos, títulos ni subtítulos. |
| Preset nuevo (+) | Guarda los ajustes actuales con un nombre nuevo. |
| Guardar preset | Con un preset propio elegido, lo sobrescribe; si no, pide un nombre. |
| Borrar preset | Borra el preset elegido, con confirmación. |

Al dejar un proyecto con cambios se pregunta si **Guardar**, **Descartar** o **Cancelar**. Al cerrar WinDCP con cambios sin guardar se avisa, con sonido, y se ofrece **Salir**, **Guardar y salir** o **Cancelar**.

</details>

<details>
<summary><b>Pestaña Origen</b></summary>

**Archivo principal**

| Ajuste | Uso |
|---|---|
| **Archivo de entrada** | Vídeo con audio, solo audio, una imagen o una secuencia. Se escribe la ruta, se usa **Examinar** o se arrastra a la ventana. Debajo: tamaño, fps, códec, duración y número de pistas de audio, de subtítulos y capítulos. |
| **Usar la carpeta de un DCP...** | Toma un DCP ya hecho como fuente; imagen y sonido se copian sin recodificar. Sus marcadores de CPL se importan en **Bobinas**, donde se pueden editar. |
| **Claves de los DCP** | Para un DCP de origen cifrado: un `_KEYS.txt` o un KDM dirigido a WinDCP. |
| **Original (OV) de una versión** | Solo para una VF. Las carpetas vecinas se buscan solas. |
| **Carpeta de salida** | Aquí se crea la carpeta del DCP con todos sus archivos. |
| **Título** | Nombre del contenido en el CPL y, si no se escribe otro en **Metadatos**, el título completo. |
| **Nombre del paquete** | **Nombre simple**, **Convención ISDCF** o **Plantilla propia** (`%t` título, `%K` tipo, `%r` 2K/4K, `%c` contenedor, `%a` F/S/C, `%f` fps, `%s` estándar, `%d` fecha, `%l` idioma). |
| **Recorte (segundos)** | Inicio y fin del DCP en el archivo fuente; fin 0 = hasta el final. |

**Este clip: repetir y ajustes propios**

- **Repetir:** el archivo principal se reproduce ese número de veces seguidas.
- **Negro antes / después · fundido de entrada / salida:** en segundos.
- **Ignorar el vídeo:** solo se usan sonido y subtítulos; la imagen queda en negro.
- **Forzar la cadencia de la fuente:** para archivos con metadatos erróneos; 0 mantiene la del archivo.
- **Ajustes propios de este clip:** recorte en píxeles, brillo, contraste, saturación, gamma, nivel de sonido y cadena de filtros FFmpeg solo para este clip.

**Programa: más clips** — **Añadir clip** y **Añadir DCP** colocan más contenido después del archivo principal. Cada clip
tiene su inicio y fin, repeticiones, pista de audio, pista de subtítulos, las opciones de tiempo e imagen anteriores y
botones para subirlo o quitarlo (el archivo no se borra). Todos se adaptan al formato del DCP.

**Usar un DCP como contenido**

- El proyecto debe tener el mismo contenedor, resolución, fps, modo 2D / 3D y frecuencia de muestreo.
- El clip se puede recortar y admite negro, fundidos, volumen y silencios; solo se vuelve a codificar lo negro y lo fundido.
- No se le aplican ajustes de imagen, cambio de velocidad, subtítulos grabados, pistas independientes de sonido o subtítulos ni archivos de audio añadidos.
- No se mezclan clips DCP con un archivo de vídeo; WinDCP pregunta antes de sustituir uno por otro.
- Solo se lee la primera composición. En una versión (VF) hay que indicar el original (OV).

</details>

<details>
<summary><b>Pestaña Imagen</b></summary>

**Formato DCP**

| Ajuste | Opciones |
|---|---|
| **Resolución** | **2K** (hasta 2048×1080, la más compatible) o **4K** (hasta 4096×2160). |
| **Contenedor** | **Flat 1.85** (el normal para vídeo 16:9), **Scope 2.39** o **Full 1.90** (poco usado). |
| **Fotogramas por segundo** | 24, 25, 30, 48, 50, 60, 96, 100, 120, 16 o 20. El 24 se reproduce en todas partes; 4K se limita a 24, 25 y 30. |

- **Modo de escala:** **Ajustar** (entra entero, con barras), **Rellenar** (cubre el contenedor recortando), **Estirar** (deforma) o **Personalizado** (zoom y desplazamiento horizontal / vertical).
- **Recorte de imagen (píxeles):** izquierda, derecha, arriba y abajo de la fuente.
- **Detectar bandas negras automáticamente:** las busca y recorta al convertir (no se ve en el monitor).
- **Relación de aspecto de la fuente:** 0 usa la del archivo; sirve para vídeo anamórfico o de píxel no cuadrado.

**Imagen**

- **Rango y matriz de color:** automático, limitado 16–235 o completo 0–255; BT.601 o BT.709.
- **Cambio de velocidad:** muestra cada fotograma fuente una vez a la velocidad del DCP (23,976 → 24, 25 → 24); el sonido acompaña.

**Fundidos y velocidad de bits**

- **Fundidos:** desde negro y a negro, de imagen y sonido, en segundos. La imagen se funde tal como se ve: a mitad del fundido se ve con la mitad de brillo.
- **Velocidad de bits máxima:** límite del JPEG 2000 en Mbit/s, hasta 250.

**Color: gamma, gamut, ajustes y LUT**

- **Gamma y gamut de origen:** cómo se leen los colores del archivo antes de pasarlos a XYZ. Gamma 2.2 es lo habitual; 2.4 para material corregido en sala oscura; también Rec.709, sRGB, 2.6 y lineal. Gamut: Rec.709, Rec.2020, P3, DCI-P3 o propio.
- **Primarias y punto blanco:** coordenadas CIE x, y de rojo, verde, azul y blanco.
- **Ajustes:** brillo, contraste, saturación y gamma, con **Restablecer**.
- **LUT 3D (.cube, .3dl):** se aplica después de los ajustes. El vídeo HDR (PQ / HLG) **exige** una LUT de HDR a Rec.709; sin ella la conversión no empieza.

**3D estereoscópico**

- **Origen 3D:** **2D**, **Lado a lado**, **Arriba y abajo**, **Dos archivos** (la entrada es el ojo izquierdo; se elige el derecho, con igual duración y velocidad) o fotogramas **Alternos**.
- **Intercambiar ojos (derecho primero)** y la salida: **DCP 3D**, **2D: ojo izquierdo** o **2D: ojo derecho**. El 3D se escribe como SMPTE.

**Filtros de imagen** — **Desentrelazar**, **Reducir ruido**, **Enfocar**, **Espejo horizontal**, **Espejo vertical** y un
**Filtro propio** (cualquier cadena de FFmpeg, por ejemplo `eq=gamma=1.1,hue=s=0.9`).

</details>

<details>
<summary><b>Pestaña Sonido</b></summary>

**Pista y formato de sonido**

| Ajuste | Uso |
|---|---|
| **Pista de audio** | Pista del archivo que se usa como sonido del DCP; la automática elige la mejor. |
| **Distribución** | **5.1** (L R C LFE Ls Rs) o **7.1** DS (L R C LFE Lss Rss Lrs Rrs). Un vídeo estéreo va en L y R de un DCP 5.1 y el resto en silencio, lo correcto en cine. |
| **Frecuencia de muestreo** | **48 kHz** (habitual) o **96 kHz** (no todos los servidores lo reproducen). |
| **Canales** | **Tal cual**, **Solo L R**, **Solo C**, **Intercambiar L / R**, **L R copiado a surround** o **Personalizado**, donde cada salida toma un canal fuente (−1 = silencio). |
| **Matriz con ganancias** | Cada canal del DCP (fila) suma canales de la fuente (columnas) con una ganancia en dB por celda; −99 = nada. |
| **Upmix** | Para mono o estéreo: **No**, **Matriz**, **Mid-side**, **Por bandas**, **Surround con retardo**, **LtRt lógico** o **FreeSurround** (5.1 o 7.1, entrada estéreo, LFE bajo 120 Hz a −10 dB). Conviene escucharlo antes de entregar; no son decodificadores Dolby. |

Cualquier códec de entrada (AAC, AC-3, E-AC-3, DTS, TrueHD, FLAC, Opus, PCM, MP3...) se escribe como PCM de 24 bits. El
MXF lleva 8 canales en 5.1 y 16 en 7.1, con los surround traseros en el 11 y el 12 (ISDCF Doc 4).

**Normalización natural de la dinámica** acerca los pasajes muy suaves y muy fuertes sin distorsionar, en dos pasadas.

- **Intensidad:** No, Suave, Media o Fuerte.
- **Cómo se aplica:** sobre la **Suma de todos los canales** (conserva el equilibrio) o a **Cada canal**.
- **Objetivo y techo:** sonoridad media en LUFS y pico máximo.
- **Previsualizar / Analizar:** sonoridad, diferencia entre pasajes suaves y fuertes y pico, antes y después, sin escribir nada. Las cifras y los gráficos aparecen también al reproducir el programa en el monitor.

**Archivos de audio por canal (stems)** — **Añadir archivo de audio** mezcla archivos sueltos en los canales del DCP que se
elijan, cada uno con su ganancia. Aquí se añaden también **HI** (refuerzo para sordera) y **VI-N** (audiodescripción).

**Lengua de signos (canal 15)** — el vídeo del intérprete y su código ISO 639-3 (`ssp` española, `aed` argentina, `ase`
estadounidense, `bfi` británica). Se codifica en VP9 480×640 a 24 fps (ISDCF Doc 13); solo SMPTE y 48 kHz.

**Nivel y sincronía**

- **Ganancia y retardo:** ganancia en dB y retardo en ms (negativo = adelanta).
- **Calculadora de fader (CP650 / CP750):** la ganancia para una mezcla que solo suena bien en un fader distinto del deseado; **Aplicar** la suma.
- **Medir sonido:** sonoridad integrada (LUFS), pico y ganancia hasta el objetivo.
- **Forma de onda:** **Calcular forma de onda** dibuja la pista; en rojo las muestras cerca del máximo y en oscuro lo que queda fuera del recorte.

</details>

<details>
<summary><b>Pestaña Subtítulos</b></summary>

**Origen de los subtítulos**

- **Subtítulos:** **Ninguno**, **Archivo** (SRT, VTT, ASS, SSA, XML / MXF de DCP, SUP, IDX/SUB; con el tiempo del vídeo fuente) o **Pista del vídeo**.
- **Grabar en la imagen:** los dibuja en la imagen y no se pueden apagar. Es la única opción para subtítulos de imagen (PGS / DVD).

**Otros idiomas de subtítulos** — una composición lleva una sola pista de subtítulos. Cada idioma que se añada con **Añadir
idioma** (archivo, código, desfase) genera una versión (VF) junto al DCP principal, que reutiliza su imagen y sonido y
conserva los closed captions. Se entregan el principal y sus versiones.

**Closed captions** — pista de texto aparte que se muestra en un dispositivo personal. Origen (ninguno, archivo o pista del
vídeo), idioma y **Añadir pista** para más idiomas con su desfase.

**Subtítulos ya presentes en el vídeo** — el idioma pintado en la imagen; solo se anota en el nombre ISDCF.

**Estilo de subtítulos**

| Ajuste | Uso |
|---|---|
| **Texto** | Tamaño en puntos (42 es lo habitual), color y cursiva. |
| **Efecto** | Ninguno, borde o sombra, y su color. |
| **Posición** | Abajo, arriba o medio; izquierda, centro o derecha; distancia al borde (%) y ajuste de sincronía (s). |
| **Ajuste fino** | Desplazamiento horizontal, interlineado y anchura de la letra. |
| **Fundidos** | Entrada y salida de cada subtítulo. |
| **Fuente instalada** / **Archivo de fuente propio** | La fuente TrueType u OpenType que se incrusta en el DCP. Por defecto, **Liberation Sans**, incluida con WinDCP (libre, SIL OFL 1.1). Si elige otra, compruebe su licencia. |
| **Idioma de los subtítulos** | Etiqueta que se escribe en el DCP y en su nombre. |
| **Más idiomas en la misma pista** | Solo para subtítulos bilingües que muestran varios idiomas a la vez. |

La **Vista previa del estilo** muestra el texto con la fuente elegida, como **Encuadre del DCP** o **Texto grande**, sobre
fondo negro, gris, claro, blanco, verde o degradado, con tamaño de marco ajustable.

</details>

<details>
<summary><b>Pestaña Paquete</b></summary>

| Ajuste | Uso |
|---|---|
| **Estándar** | **SMPTE** (actual) o **Interop** (solo salas antiguas). |
| **Tipo de contenido** | Largometraje, cortometraje, tráiler, prueba, transición, calificación por edades, avance, normas de sala, anuncio de servicio público, publicidad, clip, promoción, cartela 3D, episodio, resumen o evento. |
| **Nombre del paquete** | El mismo ajuste que en **Origen**. |
| **Emisor y creador**, **Anotación y versión** | Campos del CPL; con la anotación vacía se usa el título. |
| **Cifrar** | AES-128 en imagen, sonido y subtítulos, con CPL y PKL firmados; las claves se guardan junto a la carpeta del DCP. |
| **Pistas cifradas** | Se puede dejar sin cifrar imagen, sonido o texto (el DCP deja de cumplir Bv2.1). En Interop los subtítulos nunca se cifran. |
| **Firmar** | Firma CPL y PKL sin cifrar. |
| **Verificar al terminar** | Comprueba hashes, MXF, perfil JPEG 2000 y duraciones del DCP creado. |
| **Hoja de carátula** y plantilla | Texto junto al DCP con título, formato, idiomas, duración, tamaño y marcadores. Los marcadores para una plantilla propia se listan en pantalla. |
| **Título en los nombres de archivo** | CPL, PKL y MXF llevan el título además del identificador. |
| **Sin etiquetas de canal (MCA)** | Solo para servidores antiguos que las rechazan. |

</details>

<details>
<summary><b>Pestaña Bobinas</b></summary>

- **Dividir en bobinas:** **Una sola**, **Cada N s** (1200 s = 20 minutos) o **En cortes** (tiempos en segundos o MM:SS separados por comas; **Usar posición actual del cabezal** añade uno).
- **Cortes automáticos:** **En cada clip** (si el programa tiene más clips) o **En cada capítulo** (si el archivo tiene capítulos).
- **Marcadores del CPL** (SMPTE): FFOC y LFOC se añaden siempre. **Añadir marcador** o **Marcador en la posición del cabezal** añaden FFTC / LFTC (títulos), FFOI / LFOI (intermedio), FFEC / LFEC (créditos finales) y FFMC / LFMC (créditos móviles), cada uno con su tiempo y una anotación opcional.

</details>

<details>
<summary><b>Pestaña Metadatos</b></summary>

**Identificación y versión:** título completo (o **Igual que el título de Origen**) y su idioma; idioma del audio;
territorio de estreno; número y estado de la versión (final, temporal o previa).

**Distribución y exhibición:** cadena y distribuidor; instalación y estudio; luminancia prevista (14 fL es la estándar) en
foot-lamberts o cd/m²; **Calificaciones por edades** (varias posibles: se elige el país o sistema en la lista, tomada del registro de calificaciones de ISDCF, y después su etiqueta; también se puede escribir otra dirección y etiqueta); **Versiones de
contenido alternativas** (SMPTE).

**Nombre ISDCF:** **Usar el nombre ISDCF** compone título, tipo y versión, formato, idiomas, territorio y calificación,
audio, resolución, estudio, fecha, instalación, estándar y paquete. **Marcas del nombre:** **Red band**, **Versión 2D de
una 3D** y **Texto quemado para sordos (OCAP)**.

Los campos de idioma, territorio y calificación ofrecen los códigos habituales y admiten texto escrito a mano.

</details>

<details>
<summary><b>Pestaña Crear DCP</b></summary>

- **Progreso:** estado (en espera, convirtiendo, en pausa, terminada, abortada o con error), fotogramas hechos, tiempo transcurrido y restante, y los fotogramas en el monitor. Al terminar: **Abrir carpeta**, **Verificar** y **Reproducir**.
- **Crear DCP** y **A la cola.** Durante la conversión: **Pausar** / **Reanudar** (mientras se convierten fotogramas o se verifica el DCP) y **Abortar**. La verificación final muestra el mismo panel que la herramienta Verificar: progreso, veredicto, resultados e informe HTML.
- **Abortar** pregunta: **Abortar y conservar el progreso**, **Abortar y eliminar la conversión** o **Seguir convirtiendo**. Los paquetes cifrados no se pueden reanudar. Al volver a abrir el proyecto se ven los fotogramas ya hechos, y **Reanudar DCP** continúa en la misma carpeta, también otro día; si se cambian los ajustes, se empieza de nuevo.
- **Para este proyecto (no es obligatorio):** problemas y consejos para los ajustes actuales, con **Descartar todo**, **Volver a mostrar lo descartado** y el botón **Asistente paso a paso** debajo.
- **Conversión:** **JPEG 2000 en la GPU (CUDA)** (apagado usa la CPU), **Ponderación visual** (solo CPU, mucho más lenta) y **Reanudar un intento interrumpido** (abortadas conservando el progreso, o con bobinas; sin cifrar).

El paquete terminado se verifica solo (salvo que se desactive) y se escribe junto a él una hoja de carátula.

</details>

<details>
<summary><b>Monitor: Programa</b></summary>

Vista en directo, con imagen y sonido, de lo que se va a convertir con los ajustes actuales.

- **Barra de posición** y botones: volver al principio, un fotograma atrás, reproducir / pausa, un fotograma adelante y pantalla completa.
- **Volumen** (solo de escucha), código de tiempo e **ir a HH:MM:SS:FF** (también SS:FF o número de fotograma).
- **Vúmetros** por canal y maestro.
- **Subtítulos** (solo en la vista), **Guías** (zonas seguras y marcos 1.85 / 2.39) y el **osciloscopio**: Sin osciloscopio, Forma de onda, Parade RGB o Vectorscopio.
- **Salida de sonido:** la predeterminada de Windows u otra. Una salida configurada como 5.1 o 7.1 en Windows recibe cada canal en su altavoz; una estéreo recibe una mezcla. HI y VI-N no se reproducen.
- Con varios clips, una lista elige cuál se ve. Los clips DCP ofrecen **Verlo en el monitor DCP**.

El monitor Programa no muestra closed captions, 3D ni cambios de velocidad.

A **pantalla completa** los controles aparecen, con un fundido, al acercar el puntero abajo; las flechas avanzan un
fotograma; se sale con `Esc` o doble clic.

</details>

<details>
<summary><b>Monitor: DCP</b></summary>

Reproductor de DCP ya creados.

| Control | Uso |
|---|---|
| **Carpeta del DCP**, examinar, **Abrir** | Abre un DCP; se carga en la línea de tiempo en solo lectura. |
| **KDM y OV** | Un KDM o `_KEYS.txt` para DCP cifrados y la carpeta del original de una versión. |
| Posición, reinicio, ±1 fotograma, reproducir, ir a, volumen | Transporte. `Espacio`, `←` `→` (con `Mayús`, un segundo), `Inicio`. |
| **Calidad de imagen** | Automática, media resolución o resolución completa. |
| Vista 3D | Ojo izquierdo, ojo derecho, lado a lado, arriba / abajo o anaglifo rojo / cian. |
| Pista de closed captions | Se muestra junto a la imagen, o **Sin CC**. |
| **Lista de subtítulos** | Todos con su tiempo; un clic salta a él. |
| **Probar este archivo sobre el DCP** | Prueba unos subtítulos sin modificar el DCP. |
| **Guías**, **GPU** | Zonas seguras; decodificación NVIDIA sí o no. |
| **Salida de sonido**, **Retardo del sonido** | Dispositivo de escucha y compensación de retardo. |
| **Bitrate de imagen** | Gráfico a lo largo del DCP, con máximo y media frente al límite de 250. |
| **Perfil del monitor** | Señal Rec.709, monitor sRGB o monitor de gama amplia (P3). |
| **Pantalla completa en** | Pantalla que se usa a pantalla completa. |
| **Lista (SPL)** | Varios DCP seguidos: **Añadir DCP**, **Añadir el abierto**, subir, quitar, reproducir desde cualquiera, **Reproducir lista**, **Guardar** y **Abrir lista**. |

Para editar un DCP hay que importar su carpeta desde **Origen**.

</details>

<details>
<summary><b>Línea de tiempo</b></summary>

**Barra de herramientas**, de izquierda a derecha:

| Botón | Uso |
|---|---|
| Flecha | Pliega o despliega la línea de tiempo. |
| Deshacer | `Ctrl+Z`, en cualquier parte de la página de proyecto: un cambio por vez, hecho en la línea de tiempo o en cualquier pestaña. |
| Marca | Pone una marca en el cursor (FFOC; se cambia con clic derecho). |
| Cortar bobina | Corta una bobina en el cursor. |
| Candado | Bloquea la línea de tiempo para no mover ni cortar sin querer. |
| Vúmetros / Mezclador | Vúmetros junto a las pistas; mezclador de audio. |
| Imán | Activado: los clips van juntos. Desactivado: se permiten huecos, que serán negro y silencio en el DCP. |
| **Enlazadas / Pistas sueltas** | El sonido y los subtítulos siguen a la imagen, o se cortan y mueven por separado. Al volver a enlazar se pierden esos cortes. |
| Código de tiempo | Cabezal y duración total. |
| Altura, zoom, ver todo, ayuda | Pistas más bajas / altas, alejar / acercar, el programa entero y un resumen de gestos. |

**Pistas:** **Vídeo** (tira de fotogramas), una pista por canal de sonido con forma de onda y pico en dBFS, **HI**, **VI-N**,
**Signos**, **Subtítulos** (y otros idiomas), **closed captions**, **Marcas** y **Bobinas**. Las pistas vacías ofrecen
añadir su contenido. Cada pista de sonido tiene **S** (solo, para escuchar) y **M** (silencio en el DCP).

**Ratón**

- Arrastre los bordes de un clip para recortarlo (con `Ctrl`: negro antes o después) y los puntos blancos para los fundidos. El monitor muestra el negro y los fundidos de imagen.
- Arrastre un clip añadido para cambiar el orden; arrastre subtítulos, marcas y cortes de bobina para moverlos.
- Mientras se arrastra cualquier elemento (recortes, fundidos, clips, trozos de sonido, subtítulos, marcas, cortes de bobina) el monitor recorre los fotogramas con él.
- Al empezar una conversión, la línea de tiempo se despliega, vuelve al inicio y a la pista de vídeo, y el cabezal sigue los fotogramas escritos.
- El borde inferior del nombre de una pista cambia su altura (doble clic: la de siempre).
- `Ctrl`+rueda hace zoom, `Alt`+rueda cambia la altura, `Mayús`+rueda o el botón central desplazan.

El **clic derecho** ofrece, según lo que haya bajo el puntero: inicio y fin, negro antes y después, fundidos, hueco antes;
cortar en el cabezal, recortar inicio o final hasta aquí, cerrar el hueco, 2 s de negro, fundidos de 1 s, ignorar el
vídeo, copiar y pegar ajustes del clip, quitar negro, fundidos y recorte, quitar el clip; eliminar un trozo, una marca o un
corte de bobina; poner una marca o un corte de bobina; corregir un subtítulo solapado o todos los de la pista.

**Teclas:** `Espacio` reproducir / pausa, `S` cortar, `←` `→` un fotograma (`Mayús`: un segundo), `↑` `↓` corte anterior /
siguiente, `Supr` eliminar, `Ctrl+Z` deshacer.

Un DCP abierto desde el monitor queda en **solo lectura**: se recorre pero no se edita. Su imagen se ve en miniaturas en
la pista de vídeo, y se muestran sus propias pistas de subtítulos, CC y sonido (si está cifrado, solo con su clave). Los canales de stems se dibujan en
otro color.

</details>

<details>
<summary><b>Vúmetros y mezclador de audio</b></summary>

- Los vúmetros muestran el pico por canal y maestro en dBFS, en verde, amarillo, naranja y rojo según el nivel. Un canal saturado se nombra y su número queda en rojo hasta hacer clic.
- **Mezclador de audio:** ganancia post fader por canal y un maestro, aplicada a lo que se oye **y al DCP**. Doble clic en un fader: 0 dB; −60 es silencio. **S** / **M** por canal, **Todo a 0 dB**, **Borrar avisos** y **Quitar solos**.

</details>

<details>
<summary><b>Asistente</b></summary>

Se abre desde **Buenas prácticas** o desde las sugerencias de **Crear DCP**. Lista **errores** (falta el archivo de entrada
o la carpeta de salida, clips ilegibles, archivos de subtítulos, fuente, stems o lengua de signos que no existen, falta el
título), **advertencias** y **consejos** del proyecto actual, con la cuenta de los completados. **Ir al punto** abre la
pestaña y señala el ajuste; **Descartar** aparta un aviso que no es obligatorio, que también desaparece de Buenas prácticas y de su luz verde; **Volver a mostrar lo descartado** los recupera. En Buenas prácticas, debajo de las sugerencias, están **Descartar todo** y **Volver a mostrar lo descartado**.

Los bloques de subtítulos solapados, o a menos de 2 fotogramas, se listan con su tiempo y texto: **Ver** va a uno,
**Corregir** lo arregla y **Corregir todos** arregla la pista, en un `.srt` nuevo que no toca el original.

</details>

<details>
<summary><b>Cola</b></summary>

Los trabajos guardados con **A la cola** se convierten uno tras otro. Cada uno muestra su estado: en espera, en curso,
hecho, fallido o cancelado. **Ejecutar cola**, **Vaciar terminados**, **Detener cola** (cancela el trabajo actual y no
sigue) y un botón para quitar cada trabajo.

</details>

<details>
<summary><b>Herramientas</b></summary>

Cada herramienta muestra debajo su resultado, con **Cancelar** mientras trabaja.

| Pestaña | Qué hace |
|---|---|
| **J2K + WAV a DCP** | Crea un DCP desde una carpeta de fotogramas `.j2c` / `.j2k` / `.jp2` y un WAV opcional de 48 kHz (16, 24 o 32 bits, hasta 16 canales). Carpeta de salida, título, estándar, tipo y fps. |
| **Extraer de MXF** | Imagen a un `.j2c` por fotograma, sonido a WAV de 24 bits, subtítulos a XML y fuentes. Con clave o `_KEYS.txt` si está cifrado. |
| **Ensamblar DCP** | Escribe CPL, PKL, ASSETMAP y VOLINDEX a partir de MXF existentes: imagen (obligatoria), sonido y subtítulos, una o varias bobinas. Los MXF cifrados siguen cifrados. |
| **Subtítulos a DCP** | Convierte SRT, VTT o ASS en subtítulos de DCP, SMPTE (XML + MXF con la fuente) o Interop (XML + fuente), con el estilo de la pestaña **Subtítulos**. |
| **KDM** | Ver más abajo. |
| **Certificados** | **Crear o cargar la cadena** (raíz, intermedio, hoja y huella), **Exportar** e **Importar** cadena y clave, abrir carpeta, **Renovar certificados** (con confirmación) y **Exportar mi certificado**. |
| **Verificar** | Muestra la información del DCP en cuanto se elige la carpeta; comprueba un DCP con barra de progreso, veredicto y resultados filtrables, guarda un **informe HTML** y calcula la **huella SHA-1** de un archivo como la escribe un PKL. |
| **DCP a DCP** | **Reempaquetar**, **Versión (VF)**, **Combinar** y **MPEG-2**. |
| **Copiar y exportar** | **Copiar y verificar**, **Exportar** y **Editar los metadatos**. |

**KDM**

- **Tipo de KDM:** Modified Transitional 1 (habitual), Multiple Modified Transitional 1, DCI Any o DCI Specific. Se pueden añadir **dispositivos de confianza**.
- **Nombre de los KDM** (plantilla con `{title}`, `{cinema}`, `{screen}`, `{recipient}`, `{from}`, `{to}`) y **carpeta de salida**.
- **DCP cifrado**, **Certificado de la sala** (PEM o CER, RSA 2048), **Validez** en la hora local de la sala con su huso respecto a UTC, y **marcas forenses** de imagen y audio.
- **Generar KDM**, o **Generar DKDM**: un KDM dirigido al certificado de WinDCP (válido de 2000 a 2099) que conserva las claves sin la carpeta.
- **Salas guardadas:** cada sala con certificado, huso, lugar o nota y dispositivos de confianza; **Añadir sala** o **Añadir carpeta** de certificados. **Generar KDM para las marcadas**, de uno o varios DCP o DKDM, opcionalmente con una carpeta o un ZIP por cine. Las fechas se leen como hora local de cada sala; hay que indicar el huso vigente en esas fechas.
- **KDM desde el DKDM:** un KDM sin necesitar el DCP.

**DCP a DCP**

- **Reempaquetar:** reescribe un DCP sin recodificar, para cambiar entre Interop y SMPTE, cifrar, firmar o renombrar. Se elige la composición (CPL) si hay varias.
- **Versión (VF):** un CPL nuevo que apunta a la imagen y sonido del original y añade subtítulos o sonido. Se entrega junto con el original.
- **Combinar:** une las bobinas de varios DCP en el orden indicado, o mantiene cada uno como composición aparte. Deben coincidir fps, tamaño y reparto de sonido.
- **DCP MPEG-2:** vuelve a codificar un DCP como MPEG-2 1920×1080 para equipos anteriores a DCI (con sonido, sin subtítulos, a 24, 25 o 30 fps). **Envolver un .m2v** mete en MXF un flujo existente. El reproductor de WinDCP no los abre.

**Copiar y exportar**

- **Copiar un DCP a un disco y verificarlo:** copia, vuelve a leer y compara con las huellas del PKL.
- **Exportar:** `.mp4` (copia de revisión H.264), `.mov` (ProRes), `.wav` (todos los canales), `.png` / `.tif` / `.dpx` (un archivo por fotograma). Ancho del vídeo, AAC estéreo o AC-3 5.1, tramo, código de tiempo quemado y claves. No dibuja los subtítulos.
- **Editar los metadatos:** título, anotación, emisor, creador y tipo, en una carpeta nueva; no para DCP cifrados o firmados.

</details>

<details>
<summary><b>Buenas prácticas</b></summary>

Los consejos **Para este proyecto**, el botón **Asistente paso a paso** (disponible cuando hay algo cargado), una tarjeta **Carpetas y entrega de este proyecto** (qué carpetas y archivos producen las pistas y opciones actuales, qué se entrega, qué se conserva y cómo) y recomendaciones fijas en siete grupos: **Imagen**
(entrada en SDR, contenedores, fps, velocidad de bits, 2K y 5.1 como base), **Sonido** (orden y número de canales, PCM de
24 bits, picos), **Subtítulos en pantalla** (tiempos, líneas y peso de la fuente), **Subtítulos cerrados**, **Paquete y
nombre** (SMPTE, nomenclatura, idioma, marcadores, bobinas), **Disco y entrega** (disco rápido, disco de entrega ext2 /
ext3, no renombrar archivos, cifrado y KDM, caducidad del certificado) y **Antes de entregar** (validar y no repartir las
claves).

</details>

<details>
<summary><b>Ajustes</b></summary>

- **Idioma:** Automático (Windows), inglés o español, común a los tres programas.
- **Sonidos de aviso:** activados o no, con botones para escuchar cada uno: mensaje, consejo, advertencia, error, terminado, pausa, continuar, abortado y fallo del DCP.
- **Escala de la interfaz**, **Escala de fuente** y **Tipografía** (Segoe UI o una TrueType instalada).

</details>

<details>
<summary><b>Acerca de</b></summary>

Versión, autor, qué es un DCP, especificaciones DCP (ISDCF), texto de la GPL v3, avisos de terceros, licencia de NVIDIA
CUDA y la lista de bibliotecas incluidas con sus enlaces y licencias. Los enlaces se abren en el navegador.

</details>

<details>
<summary><b>Registro</b></summary>

**Todo** o solo **Problemas**. Cada problema tiene una ficha en palabras claras con su **Detalle técnico** y **Copiar**,
además de **Copiar todo**, **Limpiar** e **Informar en GitHub**. Antes de publicar el texto copiado, compruebe que no lleve
rutas o nombres privados.

</details>

<details>
<summary><b>Avisos, diálogos y arrastrar y soltar</b></summary>

- Los avisos flotantes (información, consejo, advertencia, error) informan del inicio, fin y aborto de las conversiones y señalan consejos nuevos. Al pulsar uno se va al ajuste al que se refiere, a Buenas prácticas o al Registro; la cruz solo lo descarta.
- Cerrar la ventana durante una conversión pregunta qué hacer con el progreso: **Conservar y salir**, **Eliminar y salir** o **Seguir convirtiendo**.
- Se pueden soltar en la ventana archivos de vídeo, audio, imagen, subtítulos y proyecto, y carpetas DCP. Nada cambia durante una conversión.
- Cargar un vídeo con un DCP montado, o al revés, pide confirmación.

</details>

<details>
<summary><b>WinDCP Player</b></summary>

El reproductor de DCP como programa aparte: se abre una carpeta (`Ctrl+O`), se arrastra a la ventana o se pasa por línea de
comandos. Tiene los controles descritos en **Monitor: DCP**, con KDM / OV, closed captions, lista de
reproducción y pantalla completa, además del idioma y **Acerca de**. `F` entra en pantalla completa y `Esc` sale. Los
errores aparecen como avisos flotantes con su sonido.

</details>

<details>
<summary><b>WinDCP Verifier</b></summary>

1. Arrastre una carpeta DCP a la ventana o use **Examinar**: a la derecha aparece la **Información del DCP**. Después pulse
   **Verificar** (nunca empieza sola; **Cancelar** o `Esc` la detienen).
2. Lea el veredicto: **SUPERADA**, **SUPERADA CON AVISOS** o **FALLIDA**, con el número de comprobaciones, errores y avisos.
3. Filtre **Errores**, **Avisos** y **Detalles**; **Copiar resultado** o **Guardar informe HTML**.
4. **Pausar** y **Reanudar** detienen la comprobación donde está; mientras dura, los controles del monitor esperan, salvo la pantalla completa.
5. El **Monitor** de la derecha recorre los fotogramas mientras se comprueba el DCP; después se puede reproducir o recorrer. Los paquetes cifrados solo se ven con su clave.

**DCP cifrados.** Sin su clave se comprueban igualmente la estructura, los tamaños y los hashes, y un aviso dice que lo de dentro (imagen, sonido, subtítulos) no se ha revisado. Una KDM solo abre el contenido entre sus fechas de validez. Indique una KDM hecha para WinDCP o el archivo `_KEYS.txt` en el campo de claves (el que está junto a la carpeta se encuentra solo). En la línea de tiempo un DCP sin clave lo dice en cada pista; una clave de otra composición se avisa como tal.

El final de una verificación, la pausa y la reanudación tienen su sonido y un aviso flotante. Obedecen a **Sonidos de
aviso** de los ajustes de WinDCP.

Los resultados quedan en el idioma en que se hicieron; verifique de nuevo tras cambiarlo.

</details>

## Carpeta entregable

WinDCP escribe, dentro de la carpeta de salida elegida:

```
<carpeta de salida>\
├─ <nombre>\                el DCP: se entrega la carpeta completa
│  ├─ ASSETMAP.xml           índice de los archivos de la carpeta
│  ├─ VOLINDEX.xml           índice del volumen
│  ├─ PKL_<id>.xml           lista de empaquetado: tamaño y hash SHA-1 de cada archivo
│  ├─ CPL_<id>.xml           composición: bobinas, orden, marcadores y metadatos
│  ├─ PIC_1_<id>.mxf         imagen (JPEG 2000)
│  ├─ SND_1_<id>.mxf         sonido (PCM)
│  └─ SUB_1_<id>.mxf         subtítulos, con la fuente dentro (solo si hay pista de subtítulos)
├─ <nombre>_SHEET.txt        ficha y resultado de la verificación: no forma parte del DCP
└─ <nombre>_KEYS.txt         claves de contenido, solo si va cifrado: SECRETO, no se entrega nunca
```

`<nombre>` es el nombre ISDCF si esa opción está activada, la plantilla de nombre si hay una y, si no,
`<título>_<2K|4K>_<contenedor>_<fps>fps`.

| Caso | Qué cambia |
|---|---|
| **Varias bobinas** | Un archivo `PIC_`, `SND_` y `SUB_` por bobina, numerados `_1_`, `_2_`… |
| **Interop** | `ASSETMAP` y `VOLINDEX` van sin `.xml`; los subtítulos son `SUB_…xml` con la fuente aparte, `FONT_…ttf` (u `.otf`). |
| **Subtítulos cerrados (CCAP)** | `CC_1_<id>.mxf` (`.xml` en Interop) por bobina; una segunda pista es `CC_2_1_<id>`. |
| **Subtítulos grabados en la imagen** | No hay archivo de subtítulos: forman parte de la imagen. |
| **Origen sin sonido** | El archivo de sonido se escribe igualmente, en silencio. |
| **3D** | Los mismos archivos; el MXF de imagen contiene los dos ojos. |
| **5.1, 7.1, HI, VI-N, vídeo de lengua de signos** | Todo dentro del MXF de sonido. |
| **Cifrado o firmado** | Los mismos archivos; la firma va dentro del CPL y el PKL. |
| **Título en los nombres de archivo** | Los nombres `PIC_`, `SND_`, `SUB_`, `CPL_` y `PKL_` llevan el título además del identificador. |
| **Sin ficha** | `<nombre>_VERIFICATION.txt` en lugar de la ficha. |
| **Otro idioma de subtítulos (versión, VF)** | Una segunda carpeta junto a la primera, terminada en `_VF`, con su propio `ASSETMAP`, `VOLINDEX`, `PKL`, `CPL` y el nuevo `SUB_` (y `FONT_` en Interop). No lleva imagen ni sonido: **se entrega junto con el original (OV)**. Recibe `<nombre VF>_VERIFICATION.txt`, y `<nombre VF>_KEYS.txt` si va cifrada. |

Mientras una conversión está sin terminar, la carpeta contiene además `_windcp_resume.txt` y puede contener
archivos `_windcp_partial_*.mxf`, que sirven para reanudarla. Un paquete terminado no tiene ninguno: no entregue una
carpeta que aún los contenga.

Las KDM no forman parte del DCP: se crean aparte y se envían a cada sala.

## Cifrado y KDM

`--encrypt` cifra imagen, sonido y subtítulos (AES-128 con HMAC) y firma la CPL y la PKL. En los paquetes Interop, los
subtítulos XML quedan sin cifrar. Las claves de contenido se escriben en `<carpeta del DCP>_KEYS.txt`: **este archivo es
secreto y no se entrega**. `--kdm` convierte esas claves en una KDM para una sala, a partir del certificado de su servidor
o proyector.

La cadena de certificados de firma se crea en `%APPDATA%\WinDCP\certs` la primera vez y no la emite ninguna autoridad
certificadora. **Conviene guardar una copia de esa carpeta:** sin ella no se pueden abrir las DKDM existentes.

## Línea de comandos

```text
WinDCP.exe --convert <entrada> <carpeta> <título> <fps> <2k|4k> <flat|scope|full> [inicio fin bobina subtítulos] [opciones]
WinDCP.exe --project <archivo.wdcp> [opciones]
WinDCP.exe --batch <lista.txt>
WinDCP.exe --probe <archivo>

WinDCPPlayer.exe <carpeta del DCP> [--autoplay] [--mute]

WinDCPVerifier.exe <carpeta del DCP>
WinDCPVerifier.exe --verify <carpeta del DCP> [--lang es|en]
WinDCPVerifier.exe --report <carpeta del DCP> <informe.html> [--lang es|en]
```

`--verify` devuelve `0` si no hay errores y `1` si los hay. La lista completa de comandos y opciones está en la
[versión en inglés](README.md#command-line).

## Compilación desde el código fuente

Requiere Visual Studio 2022 (carga de trabajo *Desarrollo para el escritorio con C++*), CMake y CUDA Toolkit
(`CUDA_PATH`). La primera compilación descarga FFmpeg, Dear ImGui, OpenJPEG, expat y nvJPEG2000.

```bat
build.bat              :: compila en build\Release
build.bat release      :: compilación limpia y ZIP portable en dist\
```

Pruebas: `tools\selftest.ps1 -Clip <vídeo>` (de larga duración; usa además el verificador de DCP-o-matic si está
instalado) y `tools\gui_smoke_test.ps1`. `tools\verify_xml_signature.ps1` comprueba de forma independiente las firmas de
CPL, PKL y KDM.

## Limitaciones conocidas

- Sin funciones de red: no envía KDM ni se conecta con un TMS.
- Sin Dolby Atmos ni otro sonido inmersivo.
- El vídeo HDR (PQ / HLG) requiere una LUT que lo convierta a SDR; sin ella la conversión se detiene. Se recomienda usar un vídeo exportado directamente en SDR.

## Licencia

WinDCP, de **Ezequiel Casas (Mixomo)** (<https://github.com/Mixomo>), es software libre bajo
[GPL-3.0-or-later](LICENSE), con un permiso adicional (sección 7) para combinarlo con las bibliotecas CUDA y nvJPEG2000 de
NVIDIA, que son gratuitas pero no de código abierto. Se distribuye **sin ninguna garantía**.

Software de terceros: FFmpeg (LGPL-3.0), asdcplib (BSD-3-Clause), OpenJPEG (BSD-2-Clause), expat (MIT), Dear ImGui (MIT),
LtRt Matrix Decoder (GPL-3.0-or-later), FreeSurround de Christian Kothe (GPL-2.0-or-later, tomado de
[RetroSurround](https://github.com/codanric/RetroSurround)), KISS FFT (BSD-3-Clause) y componentes de NVIDIA. Véase [NOTICE.md](NOTICE.md).

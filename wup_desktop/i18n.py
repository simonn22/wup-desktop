# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
i18n: idiomas de la interfaz grafica / GUI languages.

El idioma de origen es el espanol: en el codigo, cada texto visible va envuelto en tr("texto en espanol")
y, si el idioma activo es el ingles, se sustituye por su traduccion de EN. Si un texto no esta en EN,
se muestra tal cual (en espanol): tests/test_i18n.py comprueba que no falte ninguno.

The source language is Spanish: every visible string in the code is wrapped in tr("Spanish text") and,
when English is active, replaced by its translation in EN. A missing entry falls back to the Spanish text
(tests/test_i18n.py checks that none is missing).

Para anadir un idioma: anade su codigo a LANGS y un diccionario como EN / To add a language: add its code
to LANGS and a dictionary like EN.
"""
import os

LANGS = {"es": "Español", "en": "English"}
_current = "es"


def detect():
    """Idioma del sistema: espanol si el locale empieza por 'es'; ingles en cualquier otro caso."""
    for var in ("LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"):
        value = os.environ.get(var, "")
        if value:
            return "es" if value.split(":")[0].lower().startswith("es") else "en"
    return "en"


def set_language(code):
    global _current
    _current = code if code in LANGS else "es"


def current():
    return _current


def tr_in(code, text):
    """Traduce `text` al idioma `code` (sin depender del idioma activo)."""
    return EN.get(text, text) if code == "en" else text


def tr(text):
    """Traduce `text` (en espanol) al idioma activo."""
    return tr_in(_current, text)


EN = {
    'El proceso no respondio: se fuerza el cierre.':
        'The process did not respond: forcing it to close.',
    'Proceso terminado (codigo {code}).':
        'Process finished (code {code}).',
    'No se pudo ejecutar {python}. Indica otro con WUP_PYTHON=/ruta/python3.':
        'Could not run {python}. Specify another one with WUP_PYTHON=/path/to/python3.',
    'Sin datos del GamePad.\nInicia un modo (o conecta solo para calibrar).':
        'No GamePad data.\nStart a mode (or connect just to calibrate).',
    'Izq.':
        'Left',
    'Der.':
        'Right',
    'Táctil: ({x}, {y})':
        'Touch: ({x}, {y})',
    'Táctil: —':
        'Touch: —',
    'Giroscopio (°/s con la escala actual)  |  Acelerómetro (g): ':
        'Gyroscope (°/s at the current scale)  |  Accelerometer (g): ',
    'Monitor real':
        'Real monitor',
    'Ventana concreta (sin táctil)':
        'Specific window (no touch)',
    'Monitor virtual (portal / escritorio, reducido a 854×480)':
        'Virtual monitor (portal / desktop, scaled down to 854×480)',
    'Monitor virtual nativo 854×480 (experimental)':
        'Native 854×480 virtual monitor (experimental)',
    'Wayland: usa el monitor virtual del portal (KDE Plasma, GNOME) o crea una salida headless en Sway/Hyprland.':
        'Wayland: uses the portal virtual monitor (KDE Plasma, GNOME) or creates a headless output on Sway/Hyprland.',
    'Wayland: crea un monitor virtual de 854×480 reales (krfb en KDE, portal en GNOME, headless en Sway/Hyprland).':
        'Wayland: creates a native 854×480 virtual monitor (krfb on KDE, portal on GNOME, headless on Sway/Hyprland).',
    'Monitor al que asignar el táctil (en X11 también elige qué monitor capturar si tienes varios).':
        'Monitor to map touch input to (on X11 this also selects which monitor to capture if you have multiple).',
    'Solo mando (imagen fija en el GamePad)':
        'Gamepad only (still image on the GamePad)',
    'Qué mostrar en el GamePad':
        'What to show on the GamePad',
    'Recordar el monitor elegido anteriormente':
        'Remember the previously chosen monitor',
    'Escalado por GPU (VA-API / vapostproc, con respaldo automático a CPU)':
        'GPU scaling (VA-API / vapostproc, with automatic CPU fallback)',
    'Reduce el uso de CPU escalando la captura en la GPU cuando el driver VA-API lo soporta.':
        'Reduces CPU usage by scaling the capture on the GPU when the VA-API driver supports it.',
    'Bitrate máx.:':
        'Max bitrate:',
    'Ancho de banda máximo del vídeo H.264 (bájalo si notas cortes en Wi-Fi saturado).':
        'Maximum H.264 video bandwidth (lower it if you get stutters on congested Wi-Fi).',
    'Calidad (CRF):':
        'Quality (CRF):',
    'Factor de calidad x264: menor = más nitidez, mayor = menos CPU y tráfico (por defecto 18).':
        'x264 quality factor: lower = sharper, higher = less CPU and bandwidth (default 18).',
    'Imagen para «solo mando»:':
        'Image for “gamepad only”:',
    '(imagen por defecto: silueta de un mando)':
        '(default image: a controller silhouette)',
    'Elegir…':
        'Choose…',
    'Quitar':
        'Remove',
    'Apagar la pantalla del GamePad en «solo mando» (se enciende al cerrar; con los controles de escritorio, modificador + ZL la alterna)':
        'Turn off the GamePad screen in “gamepad only” (it turns back on when closed; with desktop controls, modifier + ZL toggles it)',
    'Audio':
        'Audio',
    'Enviar el audio del PC al GamePad (la salida predeterminada)':
        'Send the PC audio to the GamePad (the default output)',
    'Usar una salida virtual «WUP GamePad» (el PC deja de sonar para las aplicaciones que mandes a ella desde el mezclador)':
        'Use a virtual “WUP GamePad” output (the PC stops playing the applications you send to it from the mixer)',
    'Ponerla como salida predeterminada mientras dure la sesión':
        'Make it the default output for the duration of the session',
    'Fuente concreta:':
        'Specific source:',
    '(Salida predeterminada)':
        '(Default output)',
    'Actualizar':
        'Refresh',
    'Entradas':
        'Inputs',
    'Crear mando virtual, giroscopio (servidor DSU) y táctil':
        'Create virtual gamepad, gyroscope (DSU server) and touch',
    'Usar el táctil del GamePad como pantalla táctil del escritorio':
        'Use the GamePad touch screen as a desktop touch screen',
    'Probar la vibración: el GamePad vibra 3 veces al conectar':
        'Test rumble: the GamePad vibrates 3 times on connect',
    'Reconectar solo si se pierde el GamePad':
        'Reconnect automatically if the GamePad is lost',
    'Controles de escritorio con una tecla modificadora del GamePad':
        'Desktop controls with a GamePad modifier key',
    'Modificador solo: lanzador. + PLUS/MINUS volumen, X silencio, A play/pausa, izquierda/derecha pista, R3 captura, arriba/abajo brillo, ZL pantalla, L3 modo ratón.':
        'Modifier alone: launcher. + PLUS/MINUS volume, X mute, A play/pause, left/right track, R3 screenshot, up/down brightness, ZL screen, L3 mouse mode.',
    'TV (recomendado: ningún juego la usa)':
        'TV (recommended: no game uses it)',
    'HOME (deja de llegar a los juegos)':
        'HOME (no longer reaches games)',
    'Tecla modificadora:':
        'Modifier key:',
    'Posiciones de un mando Xbox (recomendado)':
        'Xbox controller positions (recommended)',
    'Letras impresas del GamePad':
        'Letters printed on the GamePad',
    'Botones A/B/X/Y:':
        'A/B/X/Y buttons:',
    'Zona muerta sticks:':
        'Stick dead zone:',
    '180 Hz (baja latencia, recomendado)':
        '180 Hz (low latency, recommended)',
    '200 Hz (máxima respuesta)':
        '200 Hz (maximum responsiveness)',
    '60 Hz (clásico)':
        '60 Hz (classic)',
    'Frecuencia entrada / DSU:':
        'Input / DSU rate:',
    'Modulación PWM de la vibración del GamePad (0 % la desactiva).':
        'Software PWM modulation for GamePad rumble (0% disables it).',
    'Intensidad vibración:':
        'Rumble strength:',
    '(Automático)':
        '(Automatic)',
    'Salida del táctil:':
        'Touch output:',
    'Iniciar':
        'Start',
    'Detener':
        'Stop',
    'Comprobar sistema':
        'Check system',
    'Comprobando el sistema…':
        'Checking system…',
    'No se pudo ejecutar el diagnóstico ({err}).':
        'Could not run diagnostics ({err}).',
    'Batería: —':
        'Battery: —',
    'Batería: {pct} % (cargando)':
        'Battery: {pct}% (charging)',
    'Batería: {pct} % (enchufado)':
        'Battery: {pct}% (plugged in)',
    'Batería: {pct} %':
        'Battery: {pct}%',
    'Brillo:':
        'Brightness:',
    'Apagar pantalla':
        'Turn screen off',
    'Encender pantalla':
        'Turn screen on',
    'Probar vibración':
        'Test rumble',
    'Aviso: batería baja en el GamePad ({pct} %).':
        'Warning: GamePad battery is low ({pct}%).',
    'Asistente de calibración de movimiento':
        'Motion calibration wizard',
    'Corregir también los ejes del giroscopio (--fix-gyro)':
        'Also fix gyroscope axes (--fix-gyro)',
    'Por defecto solo corrige el acelerómetro y afina la escala; márcalo si el giroscopio también tiene los ejes cambiados.':
        'By default it only fixes the accelerometer and refines the scale; check this if the gyroscope axes are also swapped.',
    'Este asistente mide 3 posturas quietas (~2 s cada una) y 12 s de giros suaves por DSU para calcular automáticamente el mapa de ejes y la escala.\n\nSi el GamePad no está conectado todavía, se iniciará automáticamente en modo solo mando.':
        'This wizard measures 3 still poses (~2 s each) and 12 s of gentle rotations over DSU to automatically calculate the axis map and scale.\n\nIf the GamePad is not connected yet, it will start automatically in gamepad-only mode.',
    'Iniciar asistente':
        'Start wizard',
    'Aplicar y guardar':
        'Apply and save',
    'Cerrar':
        'Close',
    'Postura 1/3: pon el GamePad plano sobre la mesa, boca arriba (pantalla hacia el techo). Quieto ~2 s…':
        'Pose 1/3: place the GamePad flat on a table, face up (screen facing the ceiling). Hold still ~2 s…',
    'Postura 2/3: pon el GamePad vertical, con el borde SUPERIOR (L/R y ZL/ZR) apuntando al techo. Quieto ~2 s…':
        'Pose 2/3: hold the GamePad upright, with the TOP edge (L/R and ZL/ZR) pointing to the ceiling. Hold still ~2 s…',
    'Postura 3/3: pon el GamePad vertical, con el borde IZQUIERDO apuntando al techo. Quieto ~2 s…':
        'Pose 3/3: hold the GamePad upright, with the LEFT edge pointing to the ceiling. Hold still ~2 s…',
    'Esperando datos DSU del GamePad…':
        'Waiting for DSU data from the GamePad…',
    'No llegan datos DSU. Comprueba que el GamePad esté conectado y con el mando virtual activo.':
        'No DSU data received. Check that the GamePad is connected and virtual input is enabled.',
    'No se detectó una postura estable. Sujeta el GamePad quieto y vuelve a intentarlo.':
        'Could not detect a stable pose. Hold the GamePad steady and try again.',
    'Ahora gira el GamePad con suavidad en todas direcciones (cabecear, girar, inclinar) durante 12 s…':
        'Now gently rotate the GamePad in all directions (pitch, yaw, roll) for 12 s…',
    'Calibración completada.\nEjes giro: {gmap} (invertir: {gf}) · Escala: {scale:.1f}\nEjes acelerómetro: {amap} (invertir: {af})\nError medio de gravedad: {err:.2f} g':
        'Calibration complete.\nGyro axes: {gmap} (invert: {gf}) · Scale: {scale:.1f}\nAccelerometer axes: {amap} (invert: {af})\nMean gravity error: {err:.2f} g',
    'Asistente automático (3 posturas + giros)…':
        'Auto wizard (3 poses + rotations)…',
    'Detenido':
        'Stopped',
    'Imagen para el GamePad':
        'Image for the GamePad',
    'Imágenes (*.png *.jpg *.jpeg *.bmp *.webp *.rgba);;Todos los archivos (*)':
        'Images (*.png *.jpg *.jpeg *.bmp *.webp *.rgba);;All files (*)',
    '<b>Cómo calibrar</b><br>1) Deja el mando quieto un momento: el sesgo se mide solo (abajo verás «calibrado»).<br>2) Pulsa «Poner a cero» y gira el mando <b>una vuelta completa (360°)</b> sobre un solo eje, con calma. Pulsa «Calcular escala».<br>3) Comprueba: gira 90° y mira que marque ≈ 90°. Si en el emulador se mueve al revés, invierte ese eje. Guarda y aplica.':
        '<b>How to calibrate</b><br>1) Leave the controller still for a moment: the bias is measured automatically (you will see “calibrated” below).<br>2) Press “Reset to zero” and rotate the controller <b>one full turn (360°)</b> around a single axis, slowly. Press “Calculate scale”.<br>3) Check: rotate 90° and make sure it reads ≈ 90°. If it moves the wrong way in the emulator, invert that axis. Save and apply.',
    'Conectar el GamePad solo para calibrar':
        'Connect the GamePad just to calibrate',
    'Sesgo: sin datos':
        'Bias: no data',
    'Medidor de giro':
        'Rotation meter',
    'Eje {axis}':
        'Axis {axis}',
    '<i>(grados con la escala actual · unidades crudas×s)</i>':
        '<i>(degrees at the current scale · raw units×s)</i>',
    'Poner a cero':
        'Reset to zero',
    'Calcular escala':
        'Calculate scale',
    'Giro real que hiciste:':
        'Actual rotation you made:',
    'Ajustes':
        'Settings',
    '  unidades por °/s':
        '  units per °/s',
    'Escala:':
        'Scale:',
    'Zona muerta:':
        'Dead zone:',
    'Eje del pad para cada giro:':
        'Pad axis for each rotation:',
    'El acelerómetro usa el mismo mapa que el giroscopio':
        'The accelerometer uses the same map as the gyroscope',
    'Desmárcalo si arreglaste el giro permutando ejes y la gravedad sale torcida (p. ej. CEMU cree que miras al suelo): el acelerómetro del pad puede tener otro orden de ejes. bin/wup-motion-check calcula este mapa.':
        "Uncheck it if you fixed the rotation by permuting axes and gravity comes out skewed (e.g. Cemu thinks you are looking at the floor): the pad's accelerometer can have a different axis order. bin/wup-motion-check works this map out.",
    'acel {axis} ←':
        'accel {axis} ←',
    'Eje del pad para cada eje del acelerómetro:':
        'Pad axis for each accelerometer axis:',
    'Invertir giroscopio:':
        'Invert gyroscope:',
    'Invertir acelerómetro:':
        'Invert accelerometer:',
    'Guardar y aplicar':
        'Save and apply',
    'Sesgo: calibrado ({x}, {y}, {z})':
        'Bias: calibrated ({x}, {y}, {z})',
    'Sesgo: esperando a que el mando esté quieto…':
        'Bias: waiting for the controller to be still…',
    'Aún no hay giro medido: pulsa «Poner a cero» y gira el mando.':
        'No rotation measured yet: press “Reset to zero” and rotate the controller.',
    'Escala medida: {scale:.1f} unidades por °/s (eje dominante {axis}).':
        'Measured scale: {scale:.1f} units per °/s (dominant axis {axis}).',
    ' Aviso: hubo mucho giro en otros ejes; repite girando sobre un solo eje.':
        ' Warning: there was a lot of rotation on other axes; repeat rotating around a single axis.',
    ' Pulsa «Guardar y aplicar».':
        ' Press “Save and apply”.',
    'Ejes repetidos':
        'Repeated axes',
    'Cada eje del acelerómetro debe salir de un eje distinto del pad.':
        'Each accelerometer axis must come from a different pad axis.',
    'Cada giro (pitch, yaw, roll) debe salir de un eje distinto del pad.':
        'Each rotation (pitch, yaw, roll) must come from a different pad axis.',
    'Guardado.':
        'Saved.',
    'Guardado y aplicado en vivo.':
        'Saved and applied live.',
    'Inicio':
        'Home',
    'Mando':
        'Controller',
    'Giroscopio':
        'Gyroscope',
    'Reiniciar':
        'Restart',
    'Para aplicar los cambios hay que reiniciar la conexión. ¿Reiniciar ahora?':
        'To apply the changes the connection has to be restarted. Restart now?',
    'Conectado al GamePad':
        'Connected to the GamePad',
    'Conectado · giroscopio calibrado':
        'Connected · gyroscope calibrated',
    'Buscando el GamePad… (pulsa - para abrir Stream en el Homebrew Menu)':
        'Looking for the GamePad… (press - to open Stream in the Homebrew Menu)',
    'Conexión perdida · reconectando…':
        'Connection lost · reconnecting…',
    'No se encontró ningún GamePad (¿Stream abierto, misma red?)':
        'No GamePad found (is Stream open, on the same network?)',
    'Desconectado':
        'Disconnected',
    'Buscando el GamePad…':
        'Looking for the GamePad…',
    'Idioma':
        'Language',
    'El idioma cambiará la próxima vez que abras la aplicación.':
        'The language will change the next time you open the application.',
    'Perfil:':
        'Profile:',
    'Cargar':
        'Load',
    'Guardar como…':
        'Save as…',
    'Borrar':
        'Delete',
    '(Configuración actual)':
        '(Current settings)',
    'Preset: {name}':
        'Preset: {name}',
    'CEMU / Wii U (monitor virtual + táctil + audio + letras Nintendo)':
        'Cemu / Wii U (virtual monitor + touch + audio + Nintendo letters)',
    'Solo mando + auriculares (pantalla apagada + Xbox + audio exclusivo)':
        'Gamepad only + headphones (screen off + Xbox + exclusive audio)',
    'Segunda pantalla / Escritorio (monitor virtual + táctil + controles)':
        'Second screen / Desktop (virtual monitor + touch + desktop controls)',
    'Guardar perfil':
        'Save profile',
    'Nombre del perfil:':
        'Profile name:',
    'Perfil «{name}» guardado.':
        'Profile “{name}” saved.',
    'Perfil «{name}» borrado.':
        'Profile “{name}” deleted.',
    'Perfil «{name}» cargado.':
        'Profile “{name}” loaded.',
    'Minimizar a la bandeja del sistema al cerrar la ventana':
        'Minimize to the system tray when closing the window',
    'Mostrar / Ocultar ventana':
        'Show / Hide window',
    'Perfiles':
        'Profiles',
    'Brillo':
        'Brightness',
    'Salir':
        'Quit',
    'Modo ratón activado (stick izq.: cursor, der.: rueda, A/ZR: izq., B/ZL: der).':
        'Mouse mode enabled (left stick: cursor, right: scroll, A/ZR: left click, B/ZL: right click).',
    'Modo ratón desactivado.':
        'Mouse mode disabled.',
    'Desplegar todo':
        'Expand all',
    'Contraer todo':
        'Collapse all',
    'Calidad de vídeo':
        'Video quality',
    'Conexión y aplicación':
        'Connection & app',
    'Registro de actividad':
        'Activity log',
    'Sin mensajes':
        'No messages',
    'Ventana':
        'Window',
    'Monitor virtual':
        'Virtual monitor',
    'Nativo 854×480':
        'Native 854×480',
    'Solo mando':
        'Gamepad only',
    'Pantalla apagada':
        'Screen off',
    'Sin vídeo':
        'No video',
    'Desactivado':
        'Disabled',
    'Salida virtual (predeterminada)':
        'Virtual output (default)',
    'Salida virtual':
        'Virtual output',
    'Salida predeterminada':
        'Default output',
    'Táctil':
        'Touch',
    'Atajos':
        'Shortcuts',
    'Reconexión automática':
        'Auto reconnect',
    'Bandeja':
        'Tray',
    'Manual':
        'Manual',
    'Cómo calibrar':
        'How to calibrate',
    'Guía paso a paso':
        'Step-by-step guide',
}

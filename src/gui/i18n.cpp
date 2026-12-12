// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "gui/i18n.h"

#include <unordered_map>

#include <QLocale>

namespace wup::i18n {

namespace {

std::string g_lang = "es";

const std::unordered_map<std::string, const char*>& en_table() {
    static const std::unordered_map<std::string, const char*> kEn = {
        {"Sin datos del GamePad.\nInicia un modo (o conecta solo para calibrar).",
         "No GamePad data.\nStart a mode (or connect just to calibrate)."},
        {"Izq.", "Left"},
        {"Der.", "Right"},
        {"Táctil: (%1, %2)", "Touch: (%1, %2)"},
        {"Táctil: —", "Touch: —"},
        {"Giroscopio (°/s con la escala actual)  |  Acelerómetro (g): ",
         "Gyroscope (°/s at the current scale)  |  Accelerometer (g): "},
        {"Monitor real", "Real monitor"},
        {"Ventana concreta (sin táctil)", "Specific window (no touch)"},
        {"Monitor virtual (854×480)", "Virtual monitor (854×480)"},
        {"Monitor virtual nativo 854×480 (experimental)", "Native 854×480 virtual monitor (experimental)"},
        {"Solo mando (imagen fija en el GamePad)", "Gamepad only (still image on the GamePad)"},
        {"Qué mostrar en el GamePad", "What to show on the GamePad"},
        {"Recordar el monitor elegido anteriormente", "Remember the previously chosen monitor"},
        {"Escalado por GPU (VA-API / D3D11, con respaldo automático a CPU)",
         "GPU scaling (VA-API / D3D11, with automatic CPU fallback)"},
        {"Bitrate máx.:", "Max bitrate:"},
        {"Calidad (CRF):", "Quality (CRF):"},
        {"Imagen para «solo mando»:", "Image for “gamepad only”:"},
        {"(imagen por defecto: silueta de un mando)", "(default image: a controller silhouette)"},
        {"Elegir…", "Choose…"},
        {"Quitar", "Remove"},
        {"Apagar la pantalla del GamePad en «solo mando»", "Turn off the GamePad screen in “gamepad only”"},
        {"Audio", "Audio"},
        {"Enviar el audio del PC al GamePad", "Send PC audio to the GamePad"},
        {"Usar una salida virtual «WUP GamePad» (el PC deja de sonar)",
         "Use a virtual “WUP GamePad” output (PC stops playing)"},
        {"Ponerla como salida predeterminada mientras dure la sesión",
         "Make it the default output for the duration of the session"},
        {"Fuente concreta:", "Specific source:"},
        {"(Salida predeterminada)", "(Default output)"},
        {"Actualizar", "Refresh"},
        {"Entradas", "Inputs"},
        {"Crear mando virtual, giroscopio (servidor DSU) y táctil",
         "Create virtual gamepad, gyroscope (DSU server) and touch"},
        {"Usar el táctil del GamePad como pantalla táctil del escritorio",
         "Use the GamePad touch screen as a desktop touch screen"},
        {"Probar la vibración: el GamePad vibra 3 veces al conectar",
         "Test rumble: the GamePad vibrates 3 times on connect"},
        {"Reconectar solo si se pierde el GamePad", "Reconnect automatically if the GamePad is lost"},
        {"Controles de escritorio con una tecla modificadora del GamePad",
         "Desktop controls with a GamePad modifier key"},
        {"TV (recomendado: ningún juego la usa)", "TV (recommended: no game uses it)"},
        {"HOME (deja de llegar a los juegos)", "HOME (no longer reaches games)"},
        {"Tecla modificadora:", "Modifier key:"},
        {"Posiciones de un mando Xbox (recomendado)", "Xbox controller positions (recommended)"},
        {"Letras impresas del GamePad", "Letters printed on the GamePad"},
        {"Botones A/B/X/Y:", "A/B/X/Y buttons:"},
        {"Zona muerta sticks:", "Stick dead zone:"},
        {"180 Hz (baja latencia, recomendado)", "180 Hz (low latency, recommended)"},
        {"200 Hz (máxima respuesta)", "200 Hz (maximum responsiveness)"},
        {"60 Hz (clásico)", "60 Hz (classic)"},
        {"Frecuencia entrada / DSU:", "Input / DSU rate:"},
        {"Intensidad vibración:", "Rumble strength:"},
        {"(Automático)", "(Automatic)"},
        {"Salida del táctil:", "Touch output:"},
        {"Iniciar", "Start"},
        {"Detener", "Stop"},
        {"Comprobar sistema", "Check system"},
        {"Comprobando el sistema…", "Checking system…"},
        {"Batería: —", "Battery: —"},
        {"Batería: %1 % (cargando)", "Battery: %1% (charging)"},
        {"Batería: %1 % (enchufado)", "Battery: %1% (plugged in)"},
        {"Batería: %1 %", "Battery: %1%"},
        {"Brillo:", "Brightness:"},
        {"Apagar pantalla", "Turn screen off"},
        {"Encender pantalla", "Turn screen on"},
        {"Probar vibración", "Test rumble"},
        {"Asistente de calibración de movimiento", "Motion calibration wizard"},
        {"Corregir también los ejes del giroscopio (--fix-gyro)", "Also fix gyroscope axes (--fix-gyro)"},
        {"Este asistente mide 3 posturas quietas (~2 s cada una) y 12 s de giros suaves por DSU para calcular automáticamente el mapa de ejes y la escala.\n\nSi el GamePad no está conectado todavía, se iniciará automáticamente en modo solo mando.",
         "This wizard measures 3 still poses (~2 s each) and 12 s of gentle rotations over DSU to automatically calculate the axis map and scale.\n\nIf the GamePad is not connected yet, it will start automatically in gamepad-only mode."},
        {"Iniciar asistente", "Start wizard"},
        {"Aplicar y guardar", "Apply and save"},
        {"Cerrar", "Close"},
        {"Postura 1/3: pon el GamePad plano sobre la mesa, boca arriba (pantalla hacia el techo). Quieto ~2 s…",
         "Pose 1/3: place the GamePad flat on a table, face up (screen facing the ceiling). Hold still ~2 s…"},
        {"Postura 2/3: pon el GamePad vertical, con el borde SUPERIOR (L/R y ZL/ZR) apuntando al techo. Quieto ~2 s…",
         "Pose 2/3: hold the GamePad upright, with the TOP edge (L/R and ZL/ZR) pointing to the ceiling. Hold still ~2 s…"},
        {"Postura 3/3: pon el GamePad vertical, con el borde IZQUIERDO apuntando al techo. Quieto ~2 s…",
         "Pose 3/3: hold the GamePad upright, with the LEFT edge pointing to the ceiling. Hold still ~2 s…"},
        {"Esperando datos DSU del GamePad…", "Waiting for DSU data from the GamePad…"},
        {"No llegan datos DSU. Comprueba que el GamePad esté conectado y con el mando virtual activo.",
         "No DSU data received. Check that the GamePad is connected and virtual input is enabled."},
        {"No se detectó una postura estable. Sujeta el GamePad quieto y vuelve a intentarlo.",
         "Could not detect a stable pose. Hold the GamePad steady and try again."},
        {"Ahora gira el GamePad con suavidad en todas direcciones (cabecear, girar, inclinar) durante 12 s…",
         "Now gently rotate the GamePad in all directions (pitch, yaw, roll) for 12 s…"},
        {"Asistente automático (3 posturas + giros)…", "Auto wizard (3 poses + rotations)…"},
        {"Detenido", "Stopped"},
        {"Imagen para el GamePad", "Image for the GamePad"},
        {"Imágenes (*.png *.jpg *.jpeg *.bmp *.webp *.rgba);;Todos los archivos (*)",
         "Images (*.png *.jpg *.jpeg *.bmp *.webp *.rgba);;All files (*)"},
        {"Conectar el GamePad solo para calibrar", "Connect the GamePad just to calibrate"},
        {"Sesgo: sin datos", "Bias: no data"},
        {"Medidor de giro", "Rotation meter"},
        {"Poner a cero", "Reset to zero"},
        {"Calcular escala", "Calculate scale"},
        {"Giro real que hiciste:", "Actual rotation you made:"},
        {"Ajustes", "Settings"},
        {"  unidades por °/s", "  units per °/s"},
        {"Escala:", "Scale:"},
        {"Zona muerta:", "Dead zone:"},
        {"Eje del pad para cada giro:", "Pad axis for each rotation:"},
        {"El acelerómetro usa el mismo mapa que el giroscopio",
         "The accelerometer uses the same map as the gyroscope"},
        {"Eje del pad para cada eje del acelerómetro:", "Pad axis for each accelerometer axis:"},
        {"Invertir giroscopio:", "Invert gyroscope:"},
        {"Invertir acelerómetro:", "Invert accelerometer:"},
        {"Guardar y aplicar", "Save and apply"},
        {"Sesgo: calibrado (%1, %2, %3)", "Bias: calibrated (%1, %2, %3)"},
        {"Sesgo: esperando a que el mando esté quieto…", "Bias: waiting for the controller to be still…"},
        {"Aún no hay giro medido: pulsa «Poner a cero» y gira el mando.",
         "No rotation measured yet: press “Reset to zero” and rotate the controller."},
        {"Ejes repetidos", "Repeated axes"},
        {"Cada eje del acelerómetro debe salir de un eje distinto del pad.",
         "Each accelerometer axis must come from a different pad axis."},
        {"Cada giro (pitch, yaw, roll) debe salir de un eje distinto del pad.",
         "Each rotation (pitch, yaw, roll) must come from a different pad axis."},
        {"Guardado.", "Saved."},
        {"Guardado y aplicado en vivo.", "Saved and applied live."},
        {"Inicio", "Home"},
        {"Mando", "Controller"},
        {"Giroscopio", "Gyroscope"},
        {"Conectado al GamePad", "Connected to the GamePad"},
        {"Conectado · giroscopio calibrado", "Connected · gyroscope calibrated"},
        {"Buscando el GamePad… (pulsa - para abrir Stream en el Homebrew Menu)",
         "Looking for the GamePad… (press - to open Stream in the Homebrew Menu)"},
        {"Conexión perdida · reconectando…", "Connection lost · reconnecting…"},
        {"No se encontró ningún GamePad (¿Stream abierto, misma red?)",
         "No GamePad found (is Stream open, on the same network?)"},
        {"Desconectado", "Disconnected"},
        {"Idioma", "Language"},
        {"El idioma cambiará la próxima vez que abras la aplicación.",
         "The language will change the next time you open the application."},
        {"Perfil:", "Profile:"},
        {"Cargar", "Load"},
        {"Guardar como…", "Save as…"},
        {"Borrar", "Delete"},
        {"(Configuración actual)", "(Current settings)"},
        {"Guardar perfil", "Save profile"},
        {"Nombre del perfil:", "Profile name:"},
        {"Minimizar a la bandeja del sistema al cerrar la ventana",
         "Minimize to the system tray when closing the window"},
        {"Mostrar / Ocultar ventana", "Show / Hide window"},
        {"Perfiles", "Profiles"},
        {"Brillo", "Brightness"},
        {"Salir", "Quit"},
        {"Calidad de vídeo", "Video quality"},
        {"Conexión y aplicación", "Connection & app"},
        {"Registro de actividad", "Activity log"},
        {"Cómo calibrar", "How to calibrate"},
        {"Guía paso a paso", "Step-by-step guide"},
        {"<b>Cómo calibrar</b><br>1) Deja el mando quieto un momento: el sesgo se mide solo (abajo verás «calibrado»).<br>2) Pulsa «Poner a cero» y gira el mando <b>una vuelta completa (360°)</b> sobre un solo eje, con calma. Pulsa «Calcular escala».<br>3) Comprueba: gira 90° y mira que marque ≈ 90°. Si en el emulador se mueve al revés, invierte ese eje. Guarda y aplica.",
         "<b>How to calibrate</b><br>1) Leave the controller still for a moment: the bias is measured automatically (you will see “calibrated” below).<br>2) Press “Reset to zero” and rotate the controller <b>one full turn (360°)</b> around a single axis, slowly. Press “Calculate scale”.<br>3) Check: rotate 90° and make sure it reads ≈ 90°. If it moves the wrong way in the emulator, invert that axis. Save and apply."},
        {"CEMU / Wii U (monitor virtual + táctil + audio + letras Nintendo)",
         "Cemu / Wii U (virtual monitor + touch + audio + Nintendo letters)"},
        {"Solo mando + auriculares (pantalla apagada + Xbox + audio exclusivo)",
         "Gamepad only + headphones (screen off + Xbox + exclusive audio)"},
        {"Segunda pantalla / Escritorio (monitor virtual + táctil + controles)",
         "Second screen / Desktop (virtual monitor + touch + desktop controls)"},
        {"Eje %1", "Axis %1"},
        {"Perfil cargado: %1", "Profile loaded: %1"},
        {"Perfil guardado: %1", "Profile saved: %1"},
        {"Escala: %1 (%2)", "Scale: %1 (%2)"},
        {"Borrar perfil", "Delete profile"},
        {"¿Seguro que quieres borrar el perfil «%1»?", "Are you sure you want to delete the profile “%1”?"},
        {"Limpiar restos", "Clean leftovers"},
        {"Monitor a capturar:", "Monitor to capture:"},
        {"Ventana a capturar:", "Window to capture:"},
        {"(Monitor principal / portal)", "(Primary monitor / portal)"},
        {"(Ventana activa / elegir)", "(Active window / pick)"},
        {"Listo\nGiroscopio: %1 (invertir: %2) · Escala: %3\nAcelerómetro: %4 (invertir: %5)\nError: %6 g",
         "Ready\nGyroscope: %1 (flip: %2) · Scale: %3\nAccelerometer: %4 (flip: %5)\nError: %6 g"},
        {"No se pudieron capturar suficientes datos de movimiento.",
         "Could not capture enough motion data."},
        {"Iniciando captura…", "Starting capture…"},
        {"Captura de vídeo detenida: %1", "Video capture stopped: %1"},
    };
    return kEn;
}

} // namespace

std::string detect() {
    const QLocale loc = QLocale::system();
    return (loc.language() == QLocale::Spanish) ? "es" : "en";
}

void set_language(const std::string& code) {
    g_lang = (code == "en" || code == "es") ? code : "es";
}

std::string current() {
    return g_lang;
}

QString tr(const char* spanish_text) {
    if (!spanish_text) return {};
    if (g_lang == "en") {
        const auto& tbl = en_table();
        auto it = tbl.find(spanish_text);
        if (it != tbl.end()) return QString::fromUtf8(it->second);
    }
    return QString::fromUtf8(spanish_text);
}

QString tr(const std::string& spanish_text) {
    return tr(spanish_text.c_str());
}

} // namespace wup::i18n

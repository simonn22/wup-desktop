#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
WUP Desktop (GUI): abre y configura wup-desktop sin tocar la terminal.

  Inicio       elegir modo (monitor, ventana, monitor virtual, solo mando), opciones, iniciar/detener y registro
  Mando        monitor en vivo: sticks, tactil, botones y giroscopio
  Giroscopio   medidor de giro, calculo de la escala, ejes y zona muerta

La GUI no toca el codigo que captura/envia: lanza bin/wup-desktop como proceso aparte y lee
las lineas "T ..." (entrada del pad) y "S ..." (estado) que imprime desktop2pad.

Dependencias: PySide6 (sudo dnf install python3-pyside6, o pip install --user PySide6)
              y las del lanzador (python3-gobject, GStreamer...). Ver build.sh.

GPL-3.0-or-later
"""
import os
import sys
import threading
import time

from PySide6.QtCore import QEvent, QPointF, QProcess, QRectF, Qt, QTimer, Signal, QObject
from PySide6.QtGui import QAction, QColor, QIcon, QPainter, QPalette, QPen, QPixmap
from PySide6.QtWidgets import (
    QApplication, QCheckBox, QComboBox, QDialog, QDoubleSpinBox, QFileDialog, QFormLayout,
    QFrame, QGridLayout, QHBoxLayout, QInputDialog, QLabel, QLineEdit, QMainWindow, QMenu,
    QMessageBox, QPlainTextEdit, QProgressBar, QPushButton, QRadioButton, QScrollArea,
    QSizePolicy, QSpinBox, QSystemTrayIcon, QTabWidget, QToolButton, QVBoxLayout, QWidget,
)

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from wup_desktop import ROOT, core as wupcore, doctor as wupdoctor, i18n, motion_check  # noqa: E402
from wup_desktop.i18n import tr  # noqa: E402

LAUNCHER = os.path.join(ROOT, "bin", "wup-desktop")
# El lanzador necesita PyGObject/GStreamer del sistema: usa el python3 de /usr/bin si existe
PYTHON = os.environ.get("WUP_PYTHON") or ("/usr/bin/python3" if os.path.exists("/usr/bin/python3")
                                          else sys.executable)
STICK_MAX = 1100.0


# ------------------------------------------------------------------ backend

class Backend(QObject):
    """Ejecuta bin/wup-desktop y traduce su salida en senales."""
    log = Signal(str)
    telemetry_batch = Signal(list)
    status = Signal(list)
    state_changed = Signal(bool)          # True = en marcha

    def __init__(self, parent=None):
        super().__init__(parent)
        self.proc = None
        self.forced_gamepad = False
        self._out = b""
        self._err = b""

    @property
    def running(self):
        return self.proc is not None and self.proc.state() != QProcess.ProcessState.NotRunning

    def start(self, args, forced_gamepad=False):
        if self.running:
            return
        self.forced_gamepad = forced_gamepad
        self._out = self._err = b""
        self.proc = QProcess(self)
        self.proc.readyReadStandardOutput.connect(self._read_out)
        self.proc.readyReadStandardError.connect(self._read_err)
        self.proc.finished.connect(self._finished)
        self.proc.errorOccurred.connect(self._error)
        self.log.emit("» " + " ".join([PYTHON, LAUNCHER] + args))
        self.proc.start(PYTHON, [LAUNCHER] + args)
        self.state_changed.emit(True)

    def stop(self):
        if self.running:
            self.proc.terminate()
            QTimer.singleShot(6000, self._kill_if_alive)

    def _kill_if_alive(self):
        if self.running:
            self.log.emit(tr("El proceso no respondio: se fuerza el cierre."))
            self.proc.kill()

    @staticmethod
    def _lines(buf, data):
        buf += data
        parts = buf.split(b"\n")
        return parts[:-1], parts[-1]

    def _read_out(self):
        lines, self._out = self._lines(self._out, bytes(self.proc.readAllStandardOutput()))
        samples = []
        for raw in lines:
            line = raw.decode(errors="replace")
            parsed = wupcore.parse_line(line)
            if parsed is None:
                self.log.emit(line)
            elif parsed[0] == "T":
                samples.append(parsed[1])
            else:
                self.status.emit(parsed[1])
        if samples:
            self.telemetry_batch.emit(samples)

    def _read_err(self):
        lines, self._err = self._lines(self._err, bytes(self.proc.readAllStandardError()))
        for raw in lines:
            line = raw.decode(errors="replace")
            if "PyGIDeprecationWarning" in line or "PyGIWarning" in line:
                continue
            self.log.emit(line)

    def _finished(self, code, _status):
        self.log.emit(tr("Proceso terminado (codigo {code}).").format(code=code))
        self.state_changed.emit(False)

    def _error(self, err):
        if err == QProcess.ProcessError.FailedToStart:
            self.log.emit(tr("No se pudo ejecutar {python}. Indica otro con WUP_PYTHON=/ruta/python3.").format(python=PYTHON))
            self.state_changed.emit(False)


# ---------------------------------------------------------------- monitor

class PadView(QWidget):
    """Dibuja el estado del mando a partir de la telemetria."""
    ORDER = ["↑", "↓", "←", "→", "A", "B", "X", "Y", "L", "R", "ZL", "ZR", "+", "−", "HOME", "L3", "R3"]

    def __init__(self):
        super().__init__()
        self.setMinimumSize(640, 380)
        self.sample = None
        self.scale = 131.0
        self.deadzone = 0.08
        self._last_paint_t = 0.0
        self._last_key = None
        self._mask = {name: bit for bit, name in wupcore.BUTTONS.items()}

    def set_sample(self, sample, scale, deadzone=0.08):
        prev_btn = None if self.sample is None else self.sample["buttons"]
        self.sample = sample
        self.scale = scale
        self.deadzone = deadzone
        key = (
            sample["buttons"], sample["lx"], sample["ly"], sample["rx"], sample["ry"],
            sample["touched"], sample["tx"], sample["ty"],
            sample["gyro"], sample["accel"], sample["bias"], sample["calibrated"],
            scale, deadzone,
        )
        if key == self._last_key:
            return
        now = time.monotonic()
        if sample["buttons"] != prev_btn or now - self._last_paint_t >= 0.033:
            self._last_paint_t = now
            self._last_key = key
            self.update()

    def _stick(self, p, cx, cy, r, x, y, label, pen_ring, pen_dash, accent, text):
        p.setPen(pen_ring)
        p.setBrush(Qt.BrushStyle.NoBrush)
        p.drawEllipse(QPointF(cx, cy), r, r)
        if self.deadzone > 0:
            p.setPen(pen_dash)
            p.drawEllipse(QPointF(cx, cy), r * self.deadzone, r * self.deadzone)
        dx = max(-1.0, min(1.0, x / STICK_MAX)) * r
        dy = max(-1.0, min(1.0, y / STICK_MAX)) * r
        p.setPen(Qt.PenStyle.NoPen)
        p.setBrush(accent)
        p.drawEllipse(QPointF(cx + dx, cy - dy), 9, 9)
        p.setPen(text)
        p.drawText(QRectF(cx - r, cy + r + 4, 2 * r, 18), Qt.AlignmentFlag.AlignCenter,
                   f"{label}  ({int(x)}, {int(y)})")

    def paintEvent(self, _event):
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)
        pal = self.palette()
        w, h = self.width(), self.height()
        s = self.sample
        text = pal.color(QPalette.ColorRole.Text)
        hi_text = pal.color(QPalette.ColorRole.HighlightedText)
        accent = pal.color(QPalette.ColorRole.Highlight)
        mid = pal.color(QPalette.ColorRole.Mid)

        if s is None:
            p.setPen(text)
            p.drawText(self.rect(), Qt.AlignmentFlag.AlignCenter,
                       tr("Sin datos del GamePad.\nInicia un modo (o conecta solo para calibrar)."))
            return

        pen_mid_1 = QPen(mid, 1)
        pen_mid_2 = QPen(mid, 2)
        pen_dash = QPen(mid, 1, Qt.PenStyle.DashLine)

        r = min(w, h) * 0.13
        self._stick(p, w * 0.14, h * 0.30, r, s["lx"], s["ly"], tr("Izq."), pen_mid_2, pen_dash, accent, text)
        self._stick(p, w * 0.86, h * 0.30, r, s["rx"], s["ry"], tr("Der."), pen_mid_2, pen_dash, accent, text)

        # pantalla tactil 854x480
        tw = w * 0.42
        th = tw * 480.0 / 854.0
        tx0, ty0 = (w - tw) / 2, h * 0.06
        p.setPen(pen_mid_2)
        p.setBrush(Qt.BrushStyle.NoBrush)
        p.drawRoundedRect(QRectF(tx0, ty0, tw, th), 8, 8)
        if s["touched"]:
            p.setPen(Qt.PenStyle.NoPen)
            p.setBrush(accent)
            p.drawEllipse(QPointF(tx0 + s["tx"] / 853.0 * tw, ty0 + s["ty"] / 479.0 * th), 8, 8)
        p.setPen(text)
        p.drawText(QRectF(tx0, ty0 + th + 2, tw, 18), Qt.AlignmentFlag.AlignCenter,
                   tr("Táctil: ({x}, {y})").format(x=s["tx"], y=s["ty"]) if s["touched"] else tr("Táctil: —"))

        # botones
        bw, bh = 52, 28
        per_row = max(1, int((w - 20) // (bw + 6)))
        y0 = h * 0.60
        for i, name in enumerate(self.ORDER):
            col, row = i % per_row, i // per_row
            rect = QRectF(10 + col * (bw + 6), y0 + row * (bh + 6), bw, bh)
            on = bool(s["buttons"] & self._mask[name])
            p.setPen(pen_mid_1)
            p.setBrush(accent if on else Qt.BrushStyle.NoBrush)
            p.drawRoundedRect(rect, 6, 6)
            p.setPen(hi_text if on else text)
            p.drawText(rect, Qt.AlignmentFlag.AlignCenter, name)

        # giroscopio: (gyro - sesgo) en grados/segundo, +-360
        gy0 = h * 0.60 + 3 * (bh + 6) + 14
        p.setPen(text)
        p.drawText(QRectF(10, gy0 - 20, w - 20, 18), Qt.AlignmentFlag.AlignLeft,
                   tr("Giroscopio (°/s con la escala actual)  |  Acelerómetro (g): ")
                   + "  ".join(f"{a / 8200.0:+.2f}" for a in s["accel"]))
        bar_w = w - 120
        for i, ax in enumerate("XYZ"):
            dps = (s["gyro"][i] - s["bias"][i]) / self.scale if s["calibrated"] else 0.0
            y = gy0 + i * 20
            p.setPen(text)
            p.drawText(QRectF(10, y, 20, 16), Qt.AlignmentFlag.AlignCenter, ax)
            p.setPen(pen_mid_1)
            p.setBrush(Qt.BrushStyle.NoBrush)
            p.drawRect(QRectF(36, y + 2, bar_w, 12))
            frac = max(-1.0, min(1.0, dps / 360.0))
            p.setPen(Qt.PenStyle.NoPen)
            p.setBrush(accent)
            cx = 36 + bar_w / 2
            p.drawRect(QRectF(min(cx, cx + frac * bar_w / 2), y + 3, abs(frac) * bar_w / 2, 10))
            p.setPen(text)
            p.drawText(QRectF(40 + bar_w, y, 70, 16), Qt.AlignmentFlag.AlignLeft, f"{dps:+7.1f}")


# ----------------------------------------------------------- secciones desplegables

APP_STYLESHEET = """
QFrame#collapsibleSection {
    border: 1px solid palette(mid);
    border-radius: 6px;
    background-color: palette(window);
}
QFrame#collapsibleHeader {
    background-color: palette(alternate-base);
    border-top-left-radius: 5px;
    border-top-right-radius: 5px;
}
QFrame#collapsibleHeader[collapsed="true"] {
    border-bottom-left-radius: 5px;
    border-bottom-right-radius: 5px;
}
QToolButton#collapsibleToggle {
    font-weight: 600;
    text-align: left;
    border: none;
    padding: 2px 4px;
    background: transparent;
}
QLabel#collapsibleSummary {
    color: palette(placeholder-text);
    font-size: 9pt;
}
QFrame#collapsibleSep {
    color: palette(mid);
    max-height: 1px;
}
QFrame#controlPanel {
    border: 1px solid palette(mid);
    border-radius: 6px;
    background-color: palette(alternate-base);
}
QFrame#subPanel {
    border: none;
    border-left: 3px solid palette(highlight);
    padding-left: 6px;
}
QPushButton#primaryBtn {
    font-weight: 600;
    padding: 5px 16px;
}
QLabel#statusLabel {
    font-weight: 600;
}
"""


class CollapsibleSection(QFrame):
    """Seccion desplegable con cabecera clicable, flecha y resumen compacto."""
    toggled = Signal(bool)

    def __init__(self, title, expanded=True, parent=None):
        super().__init__(parent)
        self._expanded = bool(expanded)
        self.setObjectName("collapsibleSection")
        self.setFrameShape(QFrame.Shape.StyledPanel)
        self.setFrameShadow(QFrame.Shadow.Plain)
        self.setSizePolicy(QSizePolicy.Policy.Preferred, QSizePolicy.Policy.Maximum)

        outer = QVBoxLayout(self)
        outer.setContentsMargins(0, 0, 0, 0)
        outer.setSpacing(0)

        self._header = QFrame(self)
        self._header.setObjectName("collapsibleHeader")
        self._header.setSizePolicy(QSizePolicy.Policy.Preferred, QSizePolicy.Policy.Fixed)
        hlay = QHBoxLayout(self._header)
        hlay.setContentsMargins(10, 6, 10, 6)
        hlay.setSpacing(8)

        self._toggle_btn = QToolButton(self._header)
        self._toggle_btn.setObjectName("collapsibleToggle")
        self._toggle_btn.setToolButtonStyle(Qt.ToolButtonStyle.ToolButtonTextBesideIcon)
        self._toggle_btn.setAutoRaise(True)
        self._toggle_btn.setCheckable(True)
        self._toggle_btn.setText(title)
        self._toggle_btn.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Fixed)
        self._toggle_btn.clicked.connect(self._on_clicked)

        self._summary_lbl = QLabel("", self._header)
        self._summary_lbl.setObjectName("collapsibleSummary")
        self._summary_lbl.setAlignment(Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter)

        hlay.addWidget(self._toggle_btn, 1)
        hlay.addWidget(self._summary_lbl, 0)
        outer.addWidget(self._header)

        self._sep = QFrame(self)
        self._sep.setObjectName("collapsibleSep")
        self._sep.setFrameShape(QFrame.Shape.HLine)
        self._sep.setFrameShadow(QFrame.Shadow.Plain)
        outer.addWidget(self._sep)

        self.body = QWidget(self)
        self.body.setObjectName("collapsibleBody")
        self.body_layout = QVBoxLayout(self.body)
        self.body_layout.setContentsMargins(12, 10, 12, 12)
        self.body_layout.setSpacing(8)
        outer.addWidget(self.body)

        self._header.installEventFilter(self)
        self._summary_lbl.installEventFilter(self)
        self.set_expanded(self._expanded, emit=False)

    @property
    def expanded(self):
        return self._expanded

    def set_summary(self, text):
        self._summary_lbl.setText(text)

    def set_expanded(self, expanded, emit=True):
        self._expanded = bool(expanded)
        self._toggle_btn.setChecked(self._expanded)
        self._toggle_btn.setArrowType(
            Qt.ArrowType.DownArrow if self._expanded else Qt.ArrowType.RightArrow
        )
        self._sep.setVisible(self._expanded)
        self.body.setVisible(self._expanded)
        self._header.setProperty("collapsed", not self._expanded)
        st = self._header.style()
        if st is not None:
            st.unpolish(self._header)
            st.polish(self._header)
        self.updateGeometry()
        if emit:
            self.toggled.emit(self._expanded)

    def _on_clicked(self):
        self.set_expanded(not self._expanded)

    def eventFilter(self, obj, event):
        if obj in (self._header, self._summary_lbl) and event.type() == QEvent.Type.MouseButtonRelease:
            self.set_expanded(not self._expanded)
            return True
        return super().eventFilter(obj, event)


# ------------------------------------------------------------------ pestanas

class _DeviceSignals(QObject):
    audio_ready = Signal(list)
    outputs_ready = Signal(list)


class HomeTab(QWidget):
    def __init__(self, win):
        super().__init__()
        self.win = win
        cfg = win.cfg
        self._audio_refreshing = False
        self._outputs_refreshing = False
        self._dev_sig = _DeviceSignals(self)
        self._dev_sig.audio_ready.connect(self._on_audio_sources_ready)
        self._dev_sig.outputs_ready.connect(self._on_outputs_ready)
        lay = QVBoxLayout(self)
        lay.setContentsMargins(10, 10, 10, 10)
        lay.setSpacing(10)

        # Barra superior fija: perfiles y control rapido de desplegables
        prow = QHBoxLayout()
        prow.setSpacing(6)
        prow.addWidget(QLabel(tr("Perfil:")))
        self.profile_box = QComboBox()
        self.profile_box.currentIndexChanged.connect(self._update_profile_buttons)
        self.profile_load = QPushButton(tr("Cargar"))
        self.profile_load.clicked.connect(self._load_selected_profile)
        self.profile_save = QPushButton(tr("Guardar como…"))
        self.profile_save.clicked.connect(self._save_profile_as)
        self.profile_del = QPushButton(tr("Borrar"))
        self.profile_del.clicked.connect(self._delete_selected_profile)
        self.toggle_all_btn = QPushButton(tr("Desplegar todo"))
        self.toggle_all_btn.clicked.connect(self._toggle_all_sections)
        prow.addWidget(self.profile_box, 1)
        prow.addWidget(self.profile_load)
        prow.addWidget(self.profile_save)
        prow.addWidget(self.profile_del)
        prow.addSpacing(8)
        prow.addWidget(self.toggle_all_btn)
        lay.addLayout(prow)

        # Area central desplazable con secciones desplegables
        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.Shape.NoFrame)
        scroll_content = QWidget()
        slay = QVBoxLayout(scroll_content)
        slay.setContentsMargins(0, 0, 4, 0)
        slay.setSpacing(10)

        # 1. Que mostrar en el GamePad (desplegado por defecto)
        self.sec_mode = CollapsibleSection(tr("Qué mostrar en el GamePad"), expanded=True)
        bl = self.sec_mode.body_layout
        bl.setSpacing(6)
        self.modes = {}
        for key, label in wupcore.MODES.items():
            rb = QRadioButton(tr(label))
            rb.setChecked(cfg.mode == key)
            self.modes[key] = rb
            bl.addWidget(rb)
        self.modes["virtual"].setToolTip(
            tr("Wayland: usa el monitor virtual del portal (KDE Plasma, GNOME) o crea una salida headless en Sway/Hyprland."))
        self.modes["native"].setToolTip(
            tr("Wayland: crea un monitor virtual de 854×480 reales (krfb en KDE, portal en GNOME, headless en Sway/Hyprland)."))

        self.remember_source = QCheckBox(tr("Recordar el monitor elegido anteriormente"))
        self.remember_source.setChecked(cfg.remember_source)
        bl.addSpacing(2)
        bl.addWidget(self.remember_source)

        self._gamepad_sub = QFrame()
        self._gamepad_sub.setObjectName("subPanel")
        gplay = QVBoxLayout(self._gamepad_sub)
        gplay.setContentsMargins(10, 4, 0, 4)
        gplay.setSpacing(6)
        self.screen_off = QCheckBox(tr("Apagar la pantalla del GamePad en «solo mando» "
                                    "(se enciende al cerrar; con los controles de escritorio, modificador + ZL la alterna)"))
        self.screen_off.setChecked(cfg.screen_off)
        gplay.addWidget(self.screen_off)
        row = QHBoxLayout()
        row.addWidget(QLabel(tr("Imagen para «solo mando»:")))
        self.image = QLineEdit(cfg.image)
        self.image.setPlaceholderText(tr("(imagen por defecto: silueta de un mando)"))
        self.browse = QPushButton(tr("Elegir…"))
        self.browse.clicked.connect(self._pick_image)
        self.clear = QPushButton(tr("Quitar"))
        self.clear.clicked.connect(lambda: self.image.setText(""))
        for wdg in (self.image, self.browse, self.clear):
            row.addWidget(wdg)
        gplay.addLayout(row)
        bl.addWidget(self._gamepad_sub)
        slay.addWidget(self.sec_mode)

        # 2. Calidad de video (plegado por defecto)
        self.sec_video = CollapsibleSection(tr("Calidad de vídeo"), expanded=False)
        vl = self.sec_video.body_layout
        self.hw_scale = QCheckBox(tr("Escalado por GPU (VA-API / vapostproc, con respaldo automático a CPU)"))
        self.hw_scale.setToolTip(tr("Reduce el uso de CPU escalando la captura en la GPU cuando el driver VA-API lo soporta."))
        self.hw_scale.setChecked(cfg.hw_scale)
        vl.addWidget(self.hw_scale)
        vrow = QHBoxLayout()
        vrow.addWidget(QLabel(tr("Bitrate máx.:")))
        self.video_kbps = QSpinBox()
        self.video_kbps.setRange(2000, 15000)
        self.video_kbps.setSingleStep(1000)
        self.video_kbps.setSuffix(" kbps")
        self.video_kbps.setValue(max(2000, min(15000, int(cfg.video_kbps))))
        self.video_kbps.setToolTip(tr("Ancho de banda máximo del vídeo H.264 (bájalo si notas cortes en Wi-Fi saturado)."))
        vrow.addWidget(self.video_kbps)
        vrow.addSpacing(12)
        vrow.addWidget(QLabel(tr("Calidad (CRF):")))
        self.video_crf = QSpinBox()
        self.video_crf.setRange(12, 30)
        self.video_crf.setSingleStep(1)
        self.video_crf.setValue(max(12, min(30, int(cfg.video_crf))))
        self.video_crf.setToolTip(tr("Factor de calidad x264: menor = más nitidez, mayor = menos CPU y tráfico (por defecto 18)."))
        vrow.addWidget(self.video_crf)
        vrow.addStretch(1)
        vl.addLayout(vrow)
        slay.addWidget(self.sec_video)

        # 3. Audio (plegado por defecto)
        self.sec_audio = CollapsibleSection(tr("Audio"), expanded=False)
        sl = self.sec_audio.body_layout
        self.audio = QCheckBox(tr("Enviar el audio del PC al GamePad (la salida predeterminada)"))
        self.audio.setChecked(cfg.audio)
        sl.addWidget(self.audio)
        self._audio_sub = QFrame()
        self._audio_sub.setObjectName("subPanel")
        aslay = QVBoxLayout(self._audio_sub)
        aslay.setContentsMargins(10, 4, 0, 4)
        aslay.setSpacing(6)
        self.audio_sink = QCheckBox(tr("Usar una salida virtual «WUP GamePad» (el PC deja de sonar para las "
                                    "aplicaciones que mandes a ella desde el mezclador)"))
        self.audio_sink.setChecked(cfg.audio_sink)
        aslay.addWidget(self.audio_sink)
        self.audio_sink_default = QCheckBox(tr("Ponerla como salida predeterminada mientras dure la sesión"))
        self.audio_sink_default.setChecked(cfg.audio_sink_default)
        aslay.addWidget(self.audio_sink_default)
        arow = QHBoxLayout()
        arow.addWidget(QLabel(tr("Fuente concreta:")))
        self.audio_device = QComboBox()
        self.audio_device.setEditable(True)
        self.audio_device.addItem(tr("(Salida predeterminada)"), "")
        if cfg.audio_device:
            self.audio_device.addItem(cfg.audio_device, cfg.audio_device)
            self.audio_device.setCurrentIndex(1)
        self.audio_refresh = QPushButton(tr("Actualizar"))
        self.audio_refresh.clicked.connect(self._refresh_audio_sources)
        arow.addWidget(self.audio_device, 1)
        arow.addWidget(self.audio_refresh)
        aslay.addLayout(arow)
        sl.addWidget(self._audio_sub)
        slay.addWidget(self.sec_audio)

        # 4. Entradas: mando, tactil y controles de escritorio (plegado por defecto)
        self.sec_inputs = CollapsibleSection(tr("Entradas"), expanded=False)
        ol = self.sec_inputs.body_layout
        self.use_input = QCheckBox(tr("Crear mando virtual, giroscopio (servidor DSU) y táctil"))
        self.use_input.setChecked(cfg.input)
        ol.addWidget(self.use_input)

        self._inputs_sub = QFrame()
        self._inputs_sub.setObjectName("subPanel")
        islay = QVBoxLayout(self._inputs_sub)
        islay.setContentsMargins(10, 4, 0, 4)
        islay.setSpacing(6)
        self.use_touch = QCheckBox(tr("Usar el táctil del GamePad como pantalla táctil del escritorio"))
        self.use_touch.setChecked(cfg.touch)
        self.desktop = QCheckBox(tr("Controles de escritorio con una tecla modificadora del GamePad"))
        self.desktop.setToolTip(tr("Modificador solo: lanzador. + PLUS/MINUS volumen, X silencio, A play/pausa, "
                                "izquierda/derecha pista, R3 captura, arriba/abajo brillo, ZL pantalla, L3 modo ratón."))
        self.desktop.setChecked(cfg.desktop_controls)
        self.desktop_key = QComboBox()
        self.desktop_key.addItems([tr("TV (recomendado: ningún juego la usa)"), tr("HOME (deja de llegar a los juegos)")])
        self.desktop_key.setCurrentIndex(1 if cfg.desktop_key == "home" else 0)
        self.rumble = QCheckBox(tr("Probar la vibración: el GamePad vibra 3 veces al conectar"))
        self.rumble.setChecked(cfg.rumble_test)
        islay.addWidget(self.use_touch)
        islay.addWidget(self.desktop)
        krow = QHBoxLayout()
        krow.addSpacing(20)
        krow.addWidget(QLabel(tr("Tecla modificadora:")))
        krow.addWidget(self.desktop_key, 1)
        islay.addLayout(krow)

        form = QFormLayout()
        form.setSpacing(6)
        self.abxy = QComboBox()
        self.abxy.addItems([tr("Posiciones de un mando Xbox (recomendado)"), tr("Letras impresas del GamePad")])
        self.abxy.setCurrentIndex(1 if cfg.abxy_letters else 0)
        form.addRow(tr("Botones A/B/X/Y:"), self.abxy)
        self.stick_deadzone = QDoubleSpinBox()
        self.stick_deadzone.setRange(0, 40)
        self.stick_deadzone.setDecimals(0)
        self.stick_deadzone.setSingleStep(1)
        self.stick_deadzone.setSuffix(" %")
        self.stick_deadzone.setValue(cfg.stick_deadzone * 100.0)
        form.addRow(tr("Zona muerta sticks:"), self.stick_deadzone)
        self._input_hz_values = [180, 120, 200, 60]
        self.input_hz = QComboBox()
        self.input_hz.addItems([
            tr("180 Hz (baja latencia, recomendado)"),
            "120 Hz",
            tr("200 Hz (máxima respuesta)"),
            tr("60 Hz (clásico)"),
        ])
        self.input_hz.setCurrentIndex(
            self._input_hz_values.index(cfg.input_hz) if cfg.input_hz in self._input_hz_values else 0
        )
        form.addRow(tr("Frecuencia entrada / DSU:"), self.input_hz)
        self.rumble_strength = QSpinBox()
        self.rumble_strength.setRange(0, 100)
        self.rumble_strength.setSingleStep(10)
        self.rumble_strength.setSuffix(" %")
        self.rumble_strength.setValue(max(0, min(100, int(cfg.rumble_strength))))
        self.rumble_strength.setToolTip(tr("Modulación PWM de la vibración del GamePad (0 % la desactiva)."))
        form.addRow(tr("Intensidad vibración:"), self.rumble_strength)
        trow = QHBoxLayout()
        self.touch_output = QComboBox()
        self.touch_output.setEditable(True)
        self.touch_output.setToolTip(
            tr("Monitor al que asignar el táctil (en X11 también elige qué monitor capturar si tienes varios)."))
        self.touch_output.addItem(tr("(Automático)"), "")
        if cfg.touch_output:
            self.touch_output.addItem(cfg.touch_output, cfg.touch_output)
            self.touch_output.setCurrentIndex(1)
        self.touch_refresh = QPushButton(tr("Actualizar"))
        self.touch_refresh.clicked.connect(self._refresh_outputs)
        trow.addWidget(self.touch_output, 1)
        trow.addWidget(self.touch_refresh)
        form.addRow(tr("Salida del táctil:"), trow)
        islay.addLayout(form)
        islay.addWidget(self.rumble)
        ol.addWidget(self._inputs_sub)
        slay.addWidget(self.sec_inputs)

        # 5. Conexion y ventana (plegado por defecto)
        self.sec_app = CollapsibleSection(tr("Conexión y aplicación"), expanded=False)
        al = self.sec_app.body_layout
        self.reconnect = QCheckBox(tr("Reconectar solo si se pierde el GamePad"))
        self.reconnect.setChecked(cfg.reconnect)
        self.minimize_to_tray = QCheckBox(tr("Minimizar a la bandeja del sistema al cerrar la ventana"))
        self.minimize_to_tray.setChecked(cfg.minimize_to_tray)
        al.addWidget(self.reconnect)
        al.addWidget(self.minimize_to_tray)
        slay.addWidget(self.sec_app)

        slay.addStretch(1)
        scroll.setWidget(scroll_content)
        lay.addWidget(scroll, 1)

        self._config_sections = [
            self.sec_mode, self.sec_video, self.sec_audio, self.sec_inputs, self.sec_app
        ]
        for sec in self._config_sections:
            sec.toggled.connect(self._sync_toggle_all_label)

        # Panel fijo inferior: acciones principales + controles en vivo del GamePad
        ctrl_panel = QFrame()
        ctrl_panel.setObjectName("controlPanel")
        ctrl_panel.setFrameShape(QFrame.Shape.StyledPanel)
        clay = QVBoxLayout(ctrl_panel)
        clay.setContentsMargins(10, 8, 10, 8)
        clay.setSpacing(8)

        bar = QHBoxLayout()
        bar.setSpacing(8)
        self.start_btn = QPushButton(tr("Iniciar"))
        self.start_btn.setObjectName("primaryBtn")
        self.start_btn.clicked.connect(win.start_clicked)
        self.stop_btn = QPushButton(tr("Detener"))
        self.stop_btn.clicked.connect(win.backend.stop)
        self.stop_btn.setEnabled(False)
        self.doctor_btn = QPushButton(tr("Comprobar sistema"))
        self.doctor_btn.clicked.connect(self._run_doctor)
        self._doctor_proc = None
        self.status = QLabel(tr("Detenido"))
        self.status.setObjectName("statusLabel")
        bar.addWidget(self.start_btn)
        bar.addWidget(self.stop_btn)
        bar.addWidget(self.doctor_btn)
        bar.addSpacing(6)
        bar.addWidget(self.status, 1)
        clay.addLayout(bar)

        sep = QFrame()
        sep.setObjectName("collapsibleSep")
        sep.setFrameShape(QFrame.Shape.HLine)
        clay.addWidget(sep)

        live = QHBoxLayout()
        live.setSpacing(8)
        self._syncing_live = False
        self._screen_is_off = False
        self.battery_lbl = QLabel(tr("Batería: —"))
        self.brightness = QSpinBox()
        self.brightness.setRange(1, 6)
        self.brightness.setValue(3)
        self.brightness.setEnabled(False)
        self.brightness.valueChanged.connect(self._on_brightness_changed)
        self.screen_btn = QPushButton(tr("Apagar pantalla"))
        self.screen_btn.setEnabled(False)
        self.screen_btn.clicked.connect(lambda: wupcore.send_ctrl("screen toggle"))
        self.pulse_btn = QPushButton(tr("Probar vibración"))
        self.pulse_btn.setEnabled(False)
        self.pulse_btn.clicked.connect(lambda: wupcore.send_ctrl("rumble-pulse"))
        live.addWidget(self.battery_lbl)
        live.addStretch(1)
        live.addWidget(QLabel(tr("Brillo:")))
        live.addWidget(self.brightness)
        live.addWidget(self.screen_btn)
        live.addWidget(self.pulse_btn)
        clay.addLayout(live)
        lay.addWidget(ctrl_panel, 0)

        # Registro de actividad desplegable al pie
        self.sec_log = CollapsibleSection(tr("Registro de actividad"), expanded=False)
        self.sec_log.set_summary(tr("Sin mensajes"))
        self.log = QPlainTextEdit()
        self.log.setReadOnly(True)
        self.log.setMaximumBlockCount(1000)
        self.log.setMinimumHeight(130)
        self.log.setMaximumHeight(200)
        self.sec_log.body_layout.setContentsMargins(8, 8, 8, 8)
        self.sec_log.body_layout.addWidget(self.log)
        lay.addWidget(self.sec_log, 0)

        for rb in self.modes.values():
            rb.toggled.connect(self._update_enabled)
        for cb in (self.audio, self.audio_sink, self.audio_sink_default, self.use_input,
                   self.use_touch, self.desktop, self.screen_off, self.hw_scale,
                   self.reconnect, self.minimize_to_tray):
            cb.toggled.connect(self._update_enabled)
        self.video_kbps.valueChanged.connect(self._update_summaries)
        self.video_crf.valueChanged.connect(self._update_summaries)
        self.audio_device.currentIndexChanged.connect(self._update_summaries)
        self.input_hz.currentIndexChanged.connect(self._update_summaries)
        self.stick_deadzone.valueChanged.connect(self._push_live_inputs)
        self.rumble_strength.valueChanged.connect(self._push_live_inputs)
        self.abxy.currentIndexChanged.connect(self._push_live_inputs)
        self.abxy.currentIndexChanged.connect(self._update_summaries)
        self._refresh_profiles()
        self._update_enabled()
        self._sync_toggle_all_label()
        QTimer.singleShot(0, self._refresh_all_devices)

    def _toggle_all_sections(self):
        any_closed = any(not sec.expanded for sec in self._config_sections)
        for sec in self._config_sections:
            sec.set_expanded(any_closed, emit=False)
        self._sync_toggle_all_label()

    def _sync_toggle_all_label(self, *_):
        all_open = all(sec.expanded for sec in self._config_sections)
        self.toggle_all_btn.setText(tr("Contraer todo") if all_open else tr("Desplegar todo"))

    def _refresh_profiles(self, select=None):
        self.profile_box.clear()
        self.profile_box.addItem(tr("(Configuración actual)"), ("", ""))
        for key, (label, _) in wupcore.BUILTIN_PRESETS.items():
            self.profile_box.addItem(tr("Preset: {name}").format(name=tr(label)), ("preset", key))
        for name in wupcore.list_profiles():
            self.profile_box.addItem(name, ("user", name))
        if select:
            idx = self.profile_box.findData(select)
            if isinstance(idx, int) and idx >= 0:
                self.profile_box.setCurrentIndex(idx)
        self._update_profile_buttons()

    def _update_profile_buttons(self, *_):
        data = self.profile_box.currentData()
        kind = data[0] if isinstance(data, tuple) and len(data) == 2 else ""
        self.profile_load.setEnabled(kind in ("preset", "user"))
        self.profile_del.setEnabled(kind == "user")

    def _load_selected_profile(self):
        data = self.profile_box.currentData()
        if not isinstance(data, tuple) or len(data) != 2 or not data[0]:
            return
        self.win.apply_profile(data[1])

    def _save_profile_as(self):
        name, ok = QInputDialog.getText(self, tr("Guardar perfil"), tr("Nombre del perfil:"))
        if not ok or not isinstance(name, str) or not name.strip():
            return
        self.collect()
        try:
            saved = wupcore.save_profile(name, self.win.cfg)
        except ValueError:
            return
        self._refresh_profiles(select=("user", saved))
        self.win.rebuild_tray_profiles()
        self.append_log(tr("Perfil «{name}» guardado.").format(name=saved))

    def _delete_selected_profile(self):
        data = self.profile_box.currentData()
        if not isinstance(data, tuple) or len(data) != 2 or data[0] != "user":
            return
        name = data[1]
        if wupcore.delete_profile(name):
            self._refresh_profiles()
            self.win.rebuild_tray_profiles()
            self.append_log(tr("Perfil «{name}» borrado.").format(name=name))

    def load_from_cfg(self):
        cfg = self.win.cfg
        self._syncing_live = True
        try:
            for key, rb in self.modes.items():
                rb.setChecked(cfg.mode == key)
            self.remember_source.setChecked(cfg.remember_source)
            self.hw_scale.setChecked(cfg.hw_scale)
            self.video_kbps.setValue(max(2000, min(15000, int(cfg.video_kbps))))
            self.video_crf.setValue(max(12, min(30, int(cfg.video_crf))))
            self.image.setText(cfg.image)
            self.screen_off.setChecked(cfg.screen_off)
            self.audio.setChecked(cfg.audio)
            self.audio_sink.setChecked(cfg.audio_sink)
            self.audio_sink_default.setChecked(cfg.audio_sink_default)
            self.use_input.setChecked(cfg.input)
            self.use_touch.setChecked(cfg.touch)
            self.reconnect.setChecked(cfg.reconnect)
            self.desktop.setChecked(cfg.desktop_controls)
            self.desktop_key.setCurrentIndex(1 if cfg.desktop_key == "home" else 0)
            self.rumble.setChecked(cfg.rumble_test)
            self.minimize_to_tray.setChecked(cfg.minimize_to_tray)
            self.abxy.setCurrentIndex(1 if cfg.abxy_letters else 0)
            self.stick_deadzone.setValue(cfg.stick_deadzone * 100.0)
            self.rumble_strength.setValue(max(0, min(100, int(cfg.rumble_strength))))
            self.input_hz.setCurrentIndex(
                self._input_hz_values.index(cfg.input_hz) if cfg.input_hz in self._input_hz_values else 0
            )
            if cfg.audio_device:
                idx = self.audio_device.findData(cfg.audio_device)
                if isinstance(idx, int) and idx >= 0:
                    self.audio_device.setCurrentIndex(idx)
                else:
                    self.audio_device.addItem(cfg.audio_device, cfg.audio_device)
                    self.audio_device.setCurrentIndex(self.audio_device.count() - 1)
            else:
                self.audio_device.setCurrentIndex(0)
            if cfg.touch_output:
                idx = self.touch_output.findData(cfg.touch_output)
                if isinstance(idx, int) and idx >= 0:
                    self.touch_output.setCurrentIndex(idx)
                else:
                    self.touch_output.addItem(cfg.touch_output, cfg.touch_output)
                    self.touch_output.setCurrentIndex(self.touch_output.count() - 1)
            else:
                self.touch_output.setCurrentIndex(0)
        finally:
            self._syncing_live = False
        self._update_enabled()

    def _on_brightness_changed(self, value):
        if self._syncing_live or not self.win.pad_connected:
            return
        wupcore.send_ctrl(f"backlight {int(value)}")

    def _push_live_inputs(self, *_):
        if self._syncing_live or not self.win.pad_connected:
            return
        dz = self.stick_deadzone.value() / 100.0
        strength = int(self.rumble_strength.value())
        letters = 1 if self.abxy.currentIndex() == 1 else 0
        self.win.cfg.stick_deadzone = dz
        self.win.cfg.rumble_strength = strength
        self.win.cfg.abxy_letters = bool(letters)
        wupcore.send_ctrl(f"stick-deadzone {dz:g}\nrumble-strength {strength}\nabxy-letters {letters}")

    def set_pad_connected(self, connected):
        self.brightness.setEnabled(connected)
        self.screen_btn.setEnabled(connected)
        self.pulse_btn.setEnabled(connected)
        if not connected:
            self._screen_is_off = False
            self.battery_lbl.setText(tr("Batería: —"))
            self.screen_btn.setText(tr("Apagar pantalla"))

    def update_battery(self, info):
        pct = info["battery"]
        if pct < 0:
            self.battery_lbl.setText(tr("Batería: —"))
        elif info["charging"]:
            self.battery_lbl.setText(tr("Batería: {pct} % (cargando)").format(pct=pct))
        elif info["plugged"] and pct >= 95:
            self.battery_lbl.setText(tr("Batería: {pct} % (enchufado)").format(pct=pct))
        else:
            self.battery_lbl.setText(tr("Batería: {pct} %").format(pct=pct))
        self._syncing_live = True
        try:
            if 1 <= info["backlight"] <= 6:
                self.brightness.setValue(info["backlight"])
            self._screen_is_off = info["screen_off"]
            self.screen_btn.setText(tr("Encender pantalla") if self._screen_is_off else tr("Apagar pantalla"))
        finally:
            self._syncing_live = False

    def _refresh_all_devices(self):
        self._refresh_audio_sources()
        self._refresh_outputs()

    def _combo_value(self, combo, default_label):
        text = combo.currentText()
        if not isinstance(text, str):
            return ""
        idx = combo.currentIndex()
        if isinstance(idx, int) and idx >= 0 and combo.itemText(idx) == text:
            data = combo.currentData()
            return data if isinstance(data, str) else ""
        stripped = text.strip()
        return "" if stripped == default_label else stripped

    def _refresh_audio_sources(self):
        if self._audio_refreshing:
            return
        self._audio_refreshing = True
        self.audio_refresh.setEnabled(False)

        def _worker():
            try:
                sources = wupdoctor.list_audio_sources()
            except Exception:
                sources = []
            self._dev_sig.audio_ready.emit(sources)

        threading.Thread(target=_worker, daemon=True).start()

    def _on_audio_sources_ready(self, sources):
        self._audio_refreshing = False
        want = self._combo_value(self.audio_device, tr("(Salida predeterminada)"))
        self.audio_device.blockSignals(True)
        try:
            self.audio_device.clear()
            self.audio_device.addItem(tr("(Salida predeterminada)"), "")
            for name, desc in sources:
                label = f"{desc} ({name})" if desc != name else name
                self.audio_device.addItem(label, name)
            if want:
                idx = self.audio_device.findData(want)
                if isinstance(idx, int) and idx >= 0:
                    self.audio_device.setCurrentIndex(idx)
                else:
                    self.audio_device.addItem(want, want)
                    self.audio_device.setCurrentIndex(self.audio_device.count() - 1)
        finally:
            self.audio_device.blockSignals(False)
        self._update_enabled()

    def _refresh_outputs(self):
        if self._outputs_refreshing:
            return
        self._outputs_refreshing = True
        self.touch_refresh.setEnabled(False)

        def _worker():
            try:
                outputs = wupdoctor.list_outputs()
            except Exception:
                outputs = []
            self._dev_sig.outputs_ready.emit(outputs)

        threading.Thread(target=_worker, daemon=True).start()

    def _on_outputs_ready(self, outputs):
        self._outputs_refreshing = False
        want = self._combo_value(self.touch_output, tr("(Automático)"))
        self.touch_output.blockSignals(True)
        try:
            self.touch_output.clear()
            self.touch_output.addItem(tr("(Automático)"), "")
            for name in outputs:
                self.touch_output.addItem(name, name)
            if want:
                idx = self.touch_output.findData(want)
                if isinstance(idx, int) and idx >= 0:
                    self.touch_output.setCurrentIndex(idx)
                else:
                    self.touch_output.addItem(want, want)
                    self.touch_output.setCurrentIndex(self.touch_output.count() - 1)
        finally:
            self.touch_output.blockSignals(False)
        self._update_enabled()

    def _run_doctor(self):
        if self._doctor_proc is not None and self._doctor_proc.state() != QProcess.ProcessState.NotRunning:
            return
        self.sec_log.set_expanded(True)
        self.doctor_btn.setEnabled(False)
        self.append_log(tr("Comprobando el sistema…"))
        proc = QProcess(self)
        self._doctor_proc = proc

        def _done(*_):
            out = bytes(proc.readAllStandardOutput()).decode(errors="replace").strip()
            err = bytes(proc.readAllStandardError()).decode(errors="replace").strip()
            if out:
                self.append_log(out)
            if err:
                self.append_log(err)
            self.doctor_btn.setEnabled(True)

        def _err(e):
            if e == QProcess.ProcessError.FailedToStart:
                self.append_log(tr("No se pudo ejecutar el diagnóstico ({err}).").format(err=PYTHON))
                self.doctor_btn.setEnabled(True)

        proc.finished.connect(_done)
        proc.errorOccurred.connect(_err)
        proc.start(PYTHON, [LAUNCHER, "--doctor"])

    def _update_enabled(self, *_):
        gp = bool(self.modes["gamepad"].isChecked() is True)
        win_mode = bool(self.modes["window"].isChecked() is True)
        self._gamepad_sub.setVisible(gp)
        self.remember_source.setVisible(not (gp or win_mode))
        self.screen_off.setEnabled(gp)
        for wdg in (self.image, self.browse, self.clear):
            wdg.setEnabled(gp and not (self.screen_off.isChecked() is True))
        audio_on = bool(self.audio.isChecked() is True)
        self.audio.setEnabled(True)
        self._audio_sub.setVisible(audio_on)
        self.audio_sink.setEnabled(audio_on)
        audio_sink_on = audio_on and bool(self.audio_sink.isChecked() is True)
        self.audio_sink_default.setEnabled(audio_sink_on)
        audio_dev_on = audio_on and not audio_sink_on
        self.audio_device.setEnabled(audio_dev_on)
        self.audio_refresh.setEnabled(audio_dev_on and not self._audio_refreshing)
        inp = bool(self.use_input.isChecked() is True)
        self._inputs_sub.setVisible(inp)
        self.desktop.setEnabled(inp)
        self.desktop_key.setEnabled(inp and bool(self.desktop.isChecked() is True))
        self.input_hz.setEnabled(inp)
        self.rumble_strength.setEnabled(inp)
        self.rumble.setEnabled(inp)
        self.abxy.setEnabled(inp)
        self.stick_deadzone.setEnabled(inp)
        if win_mode:
            self.use_touch.setChecked(False)
        self.use_touch.setEnabled(inp and not (gp or win_mode))
        touch_out_on = inp and bool(self.use_touch.isChecked() is True) and not (gp or win_mode)
        self.touch_output.setEnabled(touch_out_on)
        self.touch_refresh.setEnabled(touch_out_on and not self._outputs_refreshing)
        self.remember_source.setEnabled(not (gp or win_mode))
        self.hw_scale.setEnabled(not gp)
        self.video_kbps.setEnabled(not gp)
        self.video_crf.setEnabled(not gp)
        self._update_summaries()

    def _update_summaries(self, *_):
        cfg = self.win.cfg
        mode_key = next((k for k, rb in self.modes.items() if rb.isChecked() is True), cfg.mode)
        mode_short = {
            "monitor": tr("Monitor real"),
            "window": tr("Ventana"),
            "virtual": tr("Monitor virtual"),
            "native": tr("Nativo 854×480"),
            "gamepad": tr("Solo mando"),
        }.get(mode_key, tr("Monitor real"))
        if mode_key == "gamepad" and (self.screen_off.isChecked() is True):
            mode_short += " · " + tr("Pantalla apagada")
        self.sec_mode.set_summary(mode_short)

        if mode_key == "gamepad":
            self.sec_video.set_summary(tr("Sin vídeo"))
        else:
            kbps = self.video_kbps.value()
            crf = self.video_crf.value()
            kbps = kbps if isinstance(kbps, int) else int(cfg.video_kbps)
            crf = crf if isinstance(crf, int) else int(cfg.video_crf)
            scaler = "GPU (VA-API)" if (self.hw_scale.isChecked() is True) else "CPU"
            self.sec_video.set_summary(f"{kbps} kbps · CRF {crf} · {scaler}")

        if not (self.audio.isChecked() is True):
            self.sec_audio.set_summary(tr("Desactivado"))
        elif self.audio_sink.isChecked() is True:
            self.sec_audio.set_summary(
                tr("Salida virtual (predeterminada)") if (self.audio_sink_default.isChecked() is True)
                else tr("Salida virtual")
            )
        else:
            dev = self._combo_value(self.audio_device, tr("(Salida predeterminada)"))
            self.sec_audio.set_summary(dev if dev else tr("Salida predeterminada"))

        if not (self.use_input.isChecked() is True):
            self.sec_inputs.set_summary(tr("Desactivado"))
        else:
            hz_idx = self.input_hz.currentIndex()
            hz = self._input_hz_values[hz_idx] if isinstance(hz_idx, int) and 0 <= hz_idx < len(self._input_hz_values) else cfg.input_hz
            abxy_idx = self.abxy.currentIndex()
            layout = "Nintendo" if abxy_idx == 1 else "Xbox"
            parts = [f"{hz} Hz", layout]
            if (self.use_touch.isChecked() is True) and mode_key not in ("gamepad", "window"):
                parts.append(tr("Táctil"))
            if self.desktop.isChecked() is True:
                parts.append(tr("Atajos"))
            self.sec_inputs.set_summary(" · ".join(parts))

        app_parts = []
        if self.reconnect.isChecked() is True:
            app_parts.append(tr("Reconexión automática"))
        if self.minimize_to_tray.isChecked() is True:
            app_parts.append(tr("Bandeja"))
        self.sec_app.set_summary(" · ".join(app_parts) if app_parts else tr("Manual"))

    def _pick_image(self):
        path, _ = QFileDialog.getOpenFileName(
            self, tr("Imagen para el GamePad"), "",
            tr("Imágenes (*.png *.jpg *.jpeg *.bmp *.webp *.rgba);;Todos los archivos (*)"))
        if path:
            self.image.setText(path)

    def collect(self):
        cfg = self.win.cfg
        cfg.mode = next(k for k, rb in self.modes.items() if rb.isChecked())
        cfg.remember_source = self.remember_source.isChecked()
        cfg.hw_scale = self.hw_scale.isChecked()
        cfg.video_kbps = int(self.video_kbps.value())
        cfg.video_crf = int(self.video_crf.value())
        cfg.input_hz = self._input_hz_values[self.input_hz.currentIndex()]
        cfg.image = self.image.text().strip()
        cfg.input = self.use_input.isChecked()
        cfg.screen_off = self.screen_off.isChecked()
        cfg.reconnect = self.reconnect.isChecked()
        cfg.desktop_controls = self.desktop.isChecked()
        cfg.desktop_key = "home" if self.desktop_key.currentIndex() == 1 else "tv"
        cfg.touch = self.use_touch.isChecked()
        cfg.rumble_test = self.rumble.isChecked()
        cfg.minimize_to_tray = self.minimize_to_tray.isChecked()
        cfg.audio = self.audio.isChecked()
        cfg.audio_sink = self.audio_sink.isChecked()
        cfg.audio_sink_default = self.audio_sink_default.isChecked()
        cfg.audio_device = self._combo_value(self.audio_device, tr("(Salida predeterminada)"))
        cfg.abxy_letters = self.abxy.currentIndex() == 1
        cfg.stick_deadzone = self.stick_deadzone.value() / 100.0
        cfg.rumble_strength = int(self.rumble_strength.value())
        cfg.touch_output = self._combo_value(self.touch_output, tr("(Automático)"))

    def append_log(self, text):
        self.log.appendPlainText(text)
        last = next((ln.strip() for ln in reversed(text.splitlines()) if ln.strip()), "")
        if last:
            if len(last) > 64:
                last = last[:61] + "…"
            self.sec_log.set_summary(last)

    def set_running(self, running):
        self.start_btn.setEnabled(not running)
        self.stop_btn.setEnabled(running)


class _WizardSignals(QObject):
    step = Signal(str, int)
    done = Signal(bool, str, dict)


class MotionWizardDialog(QDialog):
    """Asistente grafico paso a paso sobre el algoritmo de wup-motion-check."""

    def __init__(self, win, gyro_tab):
        super().__init__(win)
        self.win = win
        self.gyro_tab = gyro_tab
        self.setWindowTitle(tr("Asistente de calibración de movimiento"))
        self.resize(540, 320)
        self._cancel = threading.Event()
        self._worker = None
        self._result = None
        self._sig = _WizardSignals(self)
        self._sig.step.connect(self._on_step)
        self._sig.done.connect(self._on_done)

        lay = QVBoxLayout(self)
        self.fix_gyro = QCheckBox(tr("Corregir también los ejes del giroscopio (--fix-gyro)"))
        self.fix_gyro.setToolTip(
            tr("Por defecto solo corrige el acelerómetro y afina la escala; márcalo si el giroscopio "
               "también tiene los ejes cambiados."))
        lay.addWidget(self.fix_gyro)

        self.prompt = QLabel(
            tr("Este asistente mide 3 posturas quietas (~2 s cada una) y 12 s de giros suaves por DSU "
               "para calcular automáticamente el mapa de ejes y la escala.\n\n"
               "Si el GamePad no está conectado todavía, se iniciará automáticamente en modo solo mando."))
        self.prompt.setWordWrap(True)
        lay.addWidget(self.prompt, 1)

        self.progress = QProgressBar()
        self.progress.setRange(0, 100)
        self.progress.setValue(0)
        lay.addWidget(self.progress)

        btns = QHBoxLayout()
        self.start_btn = QPushButton(tr("Iniciar asistente"))
        self.start_btn.clicked.connect(self._start)
        self.apply_btn = QPushButton(tr("Aplicar y guardar"))
        self.apply_btn.setEnabled(False)
        self.apply_btn.clicked.connect(self._apply)
        self.close_btn = QPushButton(tr("Cerrar"))
        self.close_btn.clicked.connect(self.reject)
        btns.addWidget(self.start_btn)
        btns.addWidget(self.apply_btn)
        btns.addStretch(1)
        btns.addWidget(self.close_btn)
        lay.addLayout(btns)

    def _start(self):
        if self._worker is not None and self._worker.is_alive():
            return
        self._cancel.clear()
        self._result = None
        self.apply_btn.setEnabled(False)
        self.start_btn.setEnabled(False)
        self.fix_gyro.setEnabled(False)
        self.progress.setValue(0)
        self.win.ensure_backend()

        cfg = self.win.cfg
        gmap = cfg.axis_map if len(cfg.axis_map) == 3 else "xyz"
        cur = dict(
            gmap=gmap,
            amap=cfg.accel_map if len(cfg.accel_map) == 3 else gmap,
            af=cfg.accel_flip,
            gf=cfg.gyro_flip,
            scale=float(cfg.gyro_scale),
        )
        fix_gyro = self.fix_gyro.isChecked()
        self._worker = threading.Thread(target=self._run, args=(cur, fix_gyro), daemon=True)
        self._worker.start()

    def _run(self, cur, fix_gyro):
        dsu = motion_check.Dsu()
        cancel = self._cancel.is_set
        pose_texts = [
            tr("Postura 1/3: pon el GamePad plano sobre la mesa, boca arriba (pantalla hacia el techo). Quieto ~2 s…"),
            tr("Postura 2/3: pon el GamePad vertical, con el borde SUPERIOR (L/R y ZL/ZR) apuntando al techo. Quieto ~2 s…"),
            tr("Postura 3/3: pon el GamePad vertical, con el borde IZQUIERDO apuntando al techo. Quieto ~2 s…"),
        ]
        try:
            self._sig.step.emit(tr("Esperando datos DSU del GamePad…"), 0)
            if not motion_check.wait_first(dsu, timeout=20.0, cancel_check=cancel):
                if not cancel():
                    self._sig.done.emit(False, tr("No llegan datos DSU. Comprueba que el GamePad esté conectado y con el mando virtual activo."), {})
                return

            means, prev = [], None
            for idx, text in enumerate(pose_texts):
                self._sig.step.emit(text, 0)
                m = motion_check.capture_pose(
                    dsu, prev, timeout=90.0, cancel_check=cancel,
                    on_progress=lambda f, t=text: self._sig.step.emit(t, int(f * 100)),
                )
                if cancel():
                    return
                if m is None:
                    self._sig.done.emit(False, tr("No se detectó una postura estable. Sujeta el GamePad quieto y vuelve a intentarlo."), {})
                    return
                means.append(m)
                prev = m

            move_msg = tr("Ahora gira el GamePad con suavidad en todas direcciones (cabecear, girar, inclinar) durante 12 s…")
            self._sig.step.emit(move_msg, 0)
            time.sleep(0.8)
            if cancel():
                return
            motion = motion_check.capture_motion(
                dsu, 12.0, cancel_check=cancel, quiet=True,
                on_progress=lambda f: self._sig.step.emit(move_msg, int(f * 100)),
            )
            if cancel() or motion is None:
                return

            notes = []
            res = motion_check.analyse(means, motion, cur, fix_gyro=fix_gyro, say=lambda s="": notes.append(s))
            if not res.get("ok"):
                self._sig.done.emit(False, "\n".join(notes).strip(), res)
                return

            summary = tr(
                "Calibración completada.\n"
                "Ejes giro: {gmap} (invertir: {gf}) · Escala: {scale:.1f}\n"
                "Ejes acelerómetro: {amap} (invertir: {af})\n"
                "Error medio de gravedad: {err:.2f} g"
            ).format(
                gmap=res["axis_map"], gf=res["gyro_flip"] or "—", scale=res["gyro_scale"],
                amap=res["accel_map"], af=res["accel_flip"] or "—", err=res.get("accel_err", 0.0),
            )
            self._sig.done.emit(True, summary, res)
        finally:
            dsu.close()

    def _on_step(self, text, pct):
        self.prompt.setText(text)
        self.progress.setValue(max(0, min(100, pct)))

    def _on_done(self, ok, summary, res):
        self.prompt.setText(summary)
        self.progress.setValue(100 if ok else 0)
        self.start_btn.setEnabled(True)
        self.fix_gyro.setEnabled(True)
        self._result = res if ok else None
        self.apply_btn.setEnabled(ok)

    def _apply(self):
        if not self._result:
            return
        res = self._result
        cfg = self.win.cfg
        cfg.axis_map = res["axis_map"]
        cfg.accel_map = "" if res["accel_map"] == res["axis_map"] else res["accel_map"]
        cfg.accel_flip = res["accel_flip"]
        cfg.gyro_flip = res["gyro_flip"]
        cfg.gyro_scale = round(float(res["gyro_scale"]), 1)
        self.gyro_tab.load_from_cfg()
        self.gyro_tab.apply()
        self.accept()

    def reject(self):
        self._cancel.set()
        super().reject()

    def closeEvent(self, event):
        self._cancel.set()
        super().closeEvent(event)


class GyroTab(QWidget):
    def __init__(self, win):
        super().__init__()
        self.win = win
        cfg = win.cfg
        self.meter = wupcore.GyroMeter()
        self.sample = None
        self._last_ui_t = 0.0
        self._last_bias_key = None
        lay = QVBoxLayout(self)
        lay.setContentsMargins(10, 10, 10, 10)
        lay.setSpacing(10)

        top = QHBoxLayout()
        top.setSpacing(8)
        self.connect_btn = QPushButton(tr("Conectar el GamePad solo para calibrar"))
        self.connect_btn.clicked.connect(win.ensure_backend)
        self.wizard_btn = QPushButton(tr("Asistente automático (3 posturas + giros)…"))
        self.wizard_btn.clicked.connect(self._open_wizard)
        self.bias_lbl = QLabel(tr("Sesgo: sin datos"))
        top.addWidget(self.connect_btn)
        top.addWidget(self.wizard_btn)
        top.addWidget(self.bias_lbl, 1)
        lay.addLayout(top)

        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        scroll.setFrameShape(QFrame.Shape.NoFrame)
        scontent = QWidget()
        slay = QVBoxLayout(scontent)
        slay.setContentsMargins(0, 0, 4, 0)
        slay.setSpacing(10)

        sec_help = CollapsibleSection(tr("Cómo calibrar"), expanded=False)
        sec_help.set_summary(tr("Guía paso a paso"))
        intro = QLabel(
            tr("<b>Cómo calibrar</b><br>"
            "1) Deja el mando quieto un momento: el sesgo se mide solo (abajo verás «calibrado»).<br>"
            "2) Pulsa «Poner a cero» y gira el mando <b>una vuelta completa (360°)</b> sobre un solo "
            "eje, con calma. Pulsa «Calcular escala».<br>"
            "3) Comprueba: gira 90° y mira que marque ≈ 90°. Si en el emulador se mueve al revés, "
            "invierte ese eje. Guarda y aplica."))
        intro.setWordWrap(True)
        sec_help.body_layout.addWidget(intro)
        slay.addWidget(sec_help)

        sec_meter = CollapsibleSection(tr("Medidor de giro"), expanded=True)
        g = QGridLayout()
        g.setSpacing(6)
        self.deg_lbl, self.raw_lbl = {}, {}
        for i, ax in enumerate("xyz"):
            g.addWidget(QLabel(tr("Eje {axis}").format(axis=ax.upper())), i, 0)
            self.deg_lbl[ax] = QLabel("0.0 °")
            self.raw_lbl[ax] = QLabel("0")
            g.addWidget(self.deg_lbl[ax], i, 1)
            g.addWidget(self.raw_lbl[ax], i, 2)
        g.addWidget(QLabel(tr("<i>(grados con la escala actual · unidades crudas×s)</i>")), 3, 0, 1, 3)
        self.real_deg = QDoubleSpinBox()
        self.real_deg.setRange(1, 3600)
        self.real_deg.setValue(360)
        self.real_deg.setSuffix(" °")
        zero = QPushButton(tr("Poner a cero"))
        zero.clicked.connect(self.meter.reset)
        calc = QPushButton(tr("Calcular escala"))
        calc.clicked.connect(self._calc)
        g.addWidget(QLabel(tr("Giro real que hiciste:")), 4, 0)
        g.addWidget(self.real_deg, 4, 1)
        g.addWidget(zero, 5, 0)
        g.addWidget(calc, 5, 1, 1, 2)
        self.result = QLabel("")
        self.result.setWordWrap(True)
        g.addWidget(self.result, 6, 0, 1, 3)
        sec_meter.body_layout.addLayout(g)
        slay.addWidget(sec_meter)

        sec_sett = CollapsibleSection(tr("Ajustes"), expanded=True)
        f = QFormLayout()
        f.setSpacing(6)
        self.scale = QDoubleSpinBox()
        self.scale.setRange(10, 2000)
        self.scale.setDecimals(1)
        self.scale.setValue(cfg.gyro_scale)
        self.scale.setSuffix(tr("  unidades por °/s"))
        f.addRow(tr("Escala:"), self.scale)
        self.dead = QDoubleSpinBox()
        self.dead.setRange(0, 10)
        self.dead.setSingleStep(0.1)
        self.dead.setValue(cfg.gyro_deadzone)
        self.dead.setSuffix(" °/s")
        f.addRow(tr("Zona muerta:"), self.dead)

        maprow = QHBoxLayout()
        self.map_boxes = []
        for i, name in enumerate(("pitch", "yaw", "roll")):
            cb = QComboBox()
            cb.addItems(["x", "y", "z"])
            cb.setCurrentText(cfg.axis_map[i] if len(cfg.axis_map) == 3 else "xyz"[i])
            self.map_boxes.append(cb)
            maprow.addWidget(QLabel(f"{name} ←"))
            maprow.addWidget(cb)
        f.addRow(tr("Eje del pad para cada giro:"), maprow)

        self.accel_same = QCheckBox(tr("El acelerómetro usa el mismo mapa que el giroscopio"))
        self.accel_same.setToolTip(tr("Desmárcalo si arreglaste el giro permutando ejes y la gravedad sale torcida "
                                   "(p. ej. CEMU cree que miras al suelo): el acelerómetro del pad puede tener "
                                   "otro orden de ejes. bin/wup-motion-check calcula este mapa."))
        self.accel_same.setChecked(len(cfg.accel_map) != 3)
        f.addRow(self.accel_same)
        amaprow = QHBoxLayout()
        self.accel_boxes = []
        for i, name in enumerate(("x", "y", "z")):
            cb = QComboBox()
            cb.addItems(["x", "y", "z"])
            cb.setCurrentText(cfg.accel_map[i] if len(cfg.accel_map) == 3 else "xyz"[i])
            self.accel_boxes.append(cb)
            amaprow.addWidget(QLabel(tr("acel {axis} ←").format(axis=name)))
            amaprow.addWidget(cb)
        f.addRow(tr("Eje del pad para cada eje del acelerómetro:"), amaprow)
        self.accel_same.toggled.connect(self._accel_map_enabled)
        self._accel_map_enabled()

        self.gflip = {ax: QCheckBox(ax.upper()) for ax in "xyz"}
        self.aflip = {ax: QCheckBox(ax.upper()) for ax in "xyz"}
        for ax in "xyz":
            self.gflip[ax].setChecked(ax in cfg.gyro_flip)
            self.aflip[ax].setChecked(ax in cfg.accel_flip)
        grow, arow = QHBoxLayout(), QHBoxLayout()
        for ax in "xyz":
            grow.addWidget(self.gflip[ax])
            arow.addWidget(self.aflip[ax])
        f.addRow(tr("Invertir giroscopio:"), grow)
        f.addRow(tr("Invertir acelerómetro:"), arow)
        apply_btn = QPushButton(tr("Guardar y aplicar"))
        apply_btn.clicked.connect(self.apply)
        f.addRow(apply_btn)
        sec_sett.body_layout.addLayout(f)
        slay.addWidget(sec_sett)
        slay.addStretch(1)
        scroll.setWidget(scontent)
        lay.addWidget(scroll, 1)

    def on_samples(self, samples):
        for s in samples:
            self.meter.feed(s)
        last = samples[-1]
        self.sample = last
        now = time.monotonic()
        if now - self._last_ui_t >= 0.066:      # ~15 Hz suficientes para lectura humana
            self._last_ui_t = now
            self.refresh_labels(last)

    def refresh_labels(self, s):
        self.sample = s
        degrees = self.meter.degrees(self.scale.value())
        for i, ax in enumerate("xyz"):
            self.deg_lbl[ax].setText(f"{degrees[i]:8.1f} °")
            self.raw_lbl[ax].setText(f"{self.meter.raw_seconds[i]:10.0f}")
        bias_key = (s["calibrated"], s["bias"])
        if bias_key != self._last_bias_key:
            self._last_bias_key = bias_key
            if s["calibrated"]:
                b = s["bias"]
                self.bias_lbl.setText(tr("Sesgo: calibrado ({x}, {y}, {z})").format(x=b[0], y=b[1], z=b[2]))
            else:
                self.bias_lbl.setText(tr("Sesgo: esperando a que el mando esté quieto…"))

    def _calc(self):
        sc = self.meter.scale_for(self.real_deg.value())
        if sc is None:
            self.result.setText(tr("Aún no hay giro medido: pulsa «Poner a cero» y gira el mando."))
            return
        axis = "xyz"[self.meter.dominant_axis()]
        self.scale.setValue(max(10.0, min(2000.0, sc)))
        msg = tr("Escala medida: {scale:.1f} unidades por °/s (eje dominante {axis}).").format(scale=sc, axis=axis.upper())
        if self.meter.leakage() > 0.35:
            msg += tr(" Aviso: hubo mucho giro en otros ejes; repite girando sobre un solo eje.")
        self.result.setText(msg + tr(" Pulsa «Guardar y aplicar»."))

    def _accel_map_enabled(self):
        for cb in self.accel_boxes:
            cb.setEnabled(not self.accel_same.isChecked())

    def _open_wizard(self):
        dlg = MotionWizardDialog(self.win, self)
        dlg.exec()

    def load_from_cfg(self):
        cfg = self.win.cfg
        self.scale.setValue(cfg.gyro_scale)
        self.dead.setValue(cfg.gyro_deadzone)
        for i, cb in enumerate(self.map_boxes):
            cb.setCurrentText(cfg.axis_map[i] if len(cfg.axis_map) == 3 else "xyz"[i])
        self.accel_same.setChecked(len(cfg.accel_map) != 3)
        for i, cb in enumerate(self.accel_boxes):
            cb.setCurrentText(cfg.accel_map[i] if len(cfg.accel_map) == 3 else "xyz"[i])
        self._accel_map_enabled()
        for ax in "xyz":
            self.gflip[ax].setChecked(ax in cfg.gyro_flip)
            self.aflip[ax].setChecked(ax in cfg.accel_flip)

    def apply(self):
        amap = "".join(cb.currentText() for cb in self.map_boxes)
        acmap = "" if self.accel_same.isChecked() else "".join(cb.currentText() for cb in self.accel_boxes)
        if acmap and len(set(acmap)) != 3:
            QMessageBox.warning(self, tr("Ejes repetidos"),
                                tr("Cada eje del acelerómetro debe salir de un eje distinto del pad."))
            return
        if len(set(amap)) != 3:
            QMessageBox.warning(self, tr("Ejes repetidos"),
                                tr("Cada giro (pitch, yaw, roll) debe salir de un eje distinto del pad."))
            return
        cfg = self.win.cfg
        cfg.gyro_scale = self.scale.value()
        cfg.gyro_deadzone = self.dead.value()
        cfg.axis_map = amap
        cfg.accel_map = acmap
        cfg.gyro_flip = "".join(ax for ax in "xyz" if self.gflip[ax].isChecked())
        cfg.accel_flip = "".join(ax for ax in "xyz" if self.aflip[ax].isChecked())
        cfg.save()
        if self.win.backend.running:
            if wupcore.send_live_config(cfg):
                self.result.setText(tr("Guardado y aplicado en vivo."))
                return
            self.result.setText(tr("Guardado."))
            self.win.restart_if_running()
        else:
            self.result.setText(tr("Guardado."))


# ------------------------------------------------------------- ventana

class MainWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("WUP Desktop")
        self.resize(900, 680)
        self.setStyleSheet(APP_STYLESHEET)
        self.cfg = wupcore.Config.load()
        i18n.set_language(self.cfg.language if self.cfg.language in i18n.LANGS else i18n.detect())
        self.backend = Backend(self)
        self._restart_forced = None
        self._last_sample = None
        self.pad_connected = False
        self._low_batt_warned = False
        self._quitting = False
        self.tray = None
        self._tray_status = tr("Detenido")
        self._tray_batt = ""

        self.home = HomeTab(self)
        self.pad_view = PadView()
        self.gyro = GyroTab(self)
        self.tabs = QTabWidget()
        self.tabs.addTab(self.home, tr("Inicio"))
        self.tabs.addTab(self.pad_view, tr("Mando"))
        self.tabs.addTab(self.gyro, tr("Giroscopio"))
        self.lang_box = QComboBox()                       # selector de idioma, arriba a la derecha
        for code, name in i18n.LANGS.items():
            self.lang_box.addItem(name, code)
        self.lang_box.setCurrentIndex(list(i18n.LANGS).index(i18n.current()))
        self.lang_box.setToolTip("Language / Idioma")
        self.lang_box.currentIndexChanged.connect(self._language_changed)
        self.tabs.setCornerWidget(self.lang_box, Qt.Corner.TopRightCorner)
        self.tabs.currentChanged.connect(self._on_tab_changed)
        self.setCentralWidget(self.tabs)

        self.backend.log.connect(self.home.append_log)
        self.backend.telemetry_batch.connect(self._on_samples)
        self.backend.status.connect(self._on_status)
        self.backend.state_changed.connect(self._on_state)
        self._setup_tray()

    def _make_tray_icon(self):
        icon = QIcon.fromTheme("input-gaming")
        if icon.isNull() is True:
            pm = QPixmap(32, 32)
            pm.fill(QColor(34, 118, 210))
            icon = QIcon(pm)
        return icon

    def _setup_tray(self):
        if not QSystemTrayIcon.isSystemTrayAvailable():
            return
        self.tray = QSystemTrayIcon(self._make_tray_icon(), self)
        self.tray_menu = QMenu(self)
        self.act_show = QAction(tr("Mostrar / Ocultar ventana"), self)
        self.act_show.triggered.connect(self._toggle_visible)
        self.tray_menu.addAction(self.act_show)
        self.tray_menu.addSeparator()

        self.act_start = QAction(tr("Iniciar"), self)
        self.act_start.triggered.connect(self.start_clicked)
        self.act_stop = QAction(tr("Detener"), self)
        self.act_stop.triggered.connect(self.backend.stop)
        self.act_stop.setEnabled(False)
        self.tray_menu.addAction(self.act_start)
        self.tray_menu.addAction(self.act_stop)

        self.tray_profiles_menu = self.tray_menu.addMenu(tr("Perfiles"))
        self.rebuild_tray_profiles()
        self.tray_menu.addSeparator()

        self.act_screen = QAction(tr("Apagar pantalla"), self)
        self.act_screen.setEnabled(False)
        self.act_screen.triggered.connect(lambda: wupcore.send_ctrl("screen toggle"))
        self.tray_menu.addAction(self.act_screen)

        self.tray_bright_menu = self.tray_menu.addMenu(tr("Brillo"))
        self.tray_bright_menu.setEnabled(False)
        for lvl in range(1, 7):
            act = QAction(str(lvl), self)
            act.triggered.connect(lambda _checked=False, l=lvl: wupcore.send_ctrl(f"backlight {l}"))
            self.tray_bright_menu.addAction(act)
        self.tray_menu.addSeparator()

        self.act_quit = QAction(tr("Salir"), self)
        self.act_quit.triggered.connect(self._quit_from_tray)
        self.tray_menu.addAction(self.act_quit)

        self.tray.setContextMenu(self.tray_menu)
        self.tray.activated.connect(self._on_tray_activated)
        self._update_tray()
        self.tray.show()

    def rebuild_tray_profiles(self):
        if self.tray is None:
            return
        self.tray_profiles_menu.clear()
        for key, (label, _) in wupcore.BUILTIN_PRESETS.items():
            act = QAction(tr("Preset: {name}").format(name=tr(label)), self)
            act.triggered.connect(lambda _checked=False, k=key: self.apply_profile(k))
            self.tray_profiles_menu.addAction(act)
        user_profs = wupcore.list_profiles()
        if user_profs:
            self.tray_profiles_menu.addSeparator()
            for name in user_profs:
                act = QAction(name, self)
                act.triggered.connect(lambda _checked=False, n=name: self.apply_profile(n))
                self.tray_profiles_menu.addAction(act)

    def apply_profile(self, name):
        self.home.collect()
        try:
            self.cfg = wupcore.load_profile(name, base_cfg=self.cfg)
        except KeyError:
            return
        self.cfg.save()
        self.home.load_from_cfg()
        self.gyro.load_from_cfg()
        self.home.append_log(tr("Perfil «{name}» cargado.").format(name=name))
        if self.pad_connected:
            wupcore.send_live_config(self.cfg)

    def _toggle_visible(self):
        if self.isVisible() and not self.isMinimized():
            self.hide()
            self._sync_telemetry()
        else:
            self.showNormal()
            self.raise_()
            self.activateWindow()
            self._sync_telemetry()

    def _on_tray_activated(self, reason):
        if reason in (QSystemTrayIcon.ActivationReason.Trigger, QSystemTrayIcon.ActivationReason.DoubleClick):
            self._toggle_visible()

    def _quit_from_tray(self):
        self._quitting = True
        self.close()

    def _update_tray(self):
        if self.tray is None:
            return
        tip = f"WUP Desktop — {self._tray_status}"
        if self._tray_batt:
            tip += f" · {self._tray_batt}"
        self.tray.setToolTip(tip)
        self.act_start.setEnabled(not self.backend.running)
        self.act_stop.setEnabled(self.backend.running)
        self.act_screen.setEnabled(self.pad_connected)
        self.tray_bright_menu.setEnabled(self.pad_connected)
        self.act_screen.setText(tr("Encender pantalla") if self.home._screen_is_off else tr("Apagar pantalla"))

    def _language_changed(self):
        code = self.lang_box.currentData()
        if code not in i18n.LANGS:
            return
        self.cfg.language = code
        self.cfg.save()
        if code != i18n.current():          # el mensaje ya sale en el idioma nuevo
            QMessageBox.information(
                self, i18n.tr_in(code, "Idioma"),
                i18n.tr_in(code, "El idioma cambiará la próxima vez que abras la aplicación."))

    def _want_telemetry(self):
        return (self.isVisible() and not self.isMinimized()
                and self.tabs.currentWidget() in (self.pad_view, self.gyro))

    def _sync_telemetry(self):
        if self.pad_connected:
            wupcore.send_ctrl("telemetry 1" if self._want_telemetry() else "telemetry 0")

    # -- control del backend
    def start_clicked(self):
        self.home.collect()
        self.cfg.save()
        self.backend.start(wupcore.build_args(self.cfg, telemetry=self._want_telemetry()), False)

    def ensure_backend(self):
        """Para calibrar hace falta el pad conectado: si no hay nada en marcha, solo mando."""
        if not self.backend.running:
            self.home.collect()
            self.backend.start(wupcore.build_args(self.cfg, telemetry=self._want_telemetry(),
                                                  force_gamepad=True), True)

    def restart_if_running(self):
        if not self.backend.running:
            return
        ask = QMessageBox.question(
            self, tr("Reiniciar"), tr("Para aplicar los cambios hay que reiniciar la conexión. ¿Reiniciar ahora?"))
        if ask == QMessageBox.StandardButton.Yes:
            self._restart_forced = self.backend.forced_gamepad
            self.backend.stop()

    # -- senales del backend
    def changeEvent(self, event):
        super().changeEvent(event)
        if event.type() == QEvent.Type.WindowStateChange:
            self._sync_telemetry()

    def _on_tab_changed(self, _index):
        self._sync_telemetry()
        if self._last_sample is None:
            return
        cur = self.tabs.currentWidget()
        if cur is self.pad_view:
            self.pad_view.set_sample(self._last_sample, self.cfg.gyro_scale, self.cfg.stick_deadzone)
        elif cur is self.gyro:
            self.gyro.refresh_labels(self._last_sample)

    def _on_samples(self, samples):
        last = samples[-1]
        self._last_sample = last
        if not self.isVisible() or self.isMinimized():
            return
        cur = self.tabs.currentWidget()
        if cur is self.pad_view:
            self.pad_view.set_sample(last, self.cfg.gyro_scale, self.cfg.stick_deadzone)
        elif cur is self.gyro:
            self.gyro.on_samples(samples)

    def _on_status(self, words):
        batt = wupcore.parse_battery_status(words)
        if batt is not None:
            self.home.update_battery(batt)
            pct = batt["battery"]
            self._tray_batt = tr("Batería: {pct} %").format(pct=pct) if pct >= 0 else ""
            self._update_tray()
            if 0 <= pct <= 15 and not batt["charging"]:
                if not self._low_batt_warned:
                    self._low_batt_warned = True
                    self.home.append_log(tr("Aviso: batería baja en el GamePad ({pct} %).").format(pct=pct))
            elif pct >= 25 or batt["charging"]:
                self._low_batt_warned = False
            return
        tag = words[0] if words else ""
        if tag == "mouse" and len(words) >= 2:
            on = words[1] == "1"
            self.home.append_log(
                tr("Modo ratón activado (stick izq.: cursor, der.: rueda, A/ZR: izq., B/ZL: der).")
                if on else tr("Modo ratón desactivado.")
            )
            return
        text = {
            "connected": tr("Conectado al GamePad"),
            "calibrated": tr("Conectado · giroscopio calibrado"),
            "searching": tr("Buscando el GamePad… (pulsa - para abrir Stream en el Homebrew Menu)"),
            "lost": tr("Conexión perdida · reconectando…"),
            "nopad": tr("No se encontró ningún GamePad (¿Stream abierto, misma red?)"),
            "closed": tr("Desconectado"),
        }.get(tag, " ".join(words))
        self.home.status.setText(text)
        self._tray_status = text
        if tag in ("connected", "calibrated"):
            self.pad_connected = True
            self.home.set_pad_connected(True)
            self._sync_telemetry()
        elif tag in ("lost", "searching", "nopad", "closed"):
            self.pad_connected = False
            self._low_batt_warned = False
            self._tray_batt = ""
            self.home.set_pad_connected(False)
            self._last_sample = None
            self.pad_view.sample = None
            if self.tabs.currentWidget() is self.pad_view:
                self.pad_view.update()
        self._update_tray()

    def _on_state(self, running):
        self.home.set_running(running)
        if running:
            self._tray_status = tr("Buscando el GamePad…")
            self.home.status.setText(self._tray_status)
        else:
            self.pad_connected = False
            self._low_batt_warned = False
            self._tray_batt = ""
            self.home.set_pad_connected(False)
            self._last_sample = None
            self.pad_view.sample = None
            if self.tabs.currentWidget() is self.pad_view:
                self.pad_view.update()
            if self._restart_forced is not None:
                forced, self._restart_forced = self._restart_forced, None
                self.home.collect()
                QTimer.singleShot(600, lambda: self.backend.start(
                    wupcore.build_args(self.cfg, telemetry=self._want_telemetry(), force_gamepad=forced), forced))
            else:
                self._tray_status = tr("Detenido")
                self.home.status.setText(self._tray_status)
        self._update_tray()

    def closeEvent(self, event):
        self.home.collect()
        self.cfg.save()
        if self.cfg.minimize_to_tray and not self._quitting and self.tray is not None:
            event.ignore()
            self.hide()
            self._sync_telemetry()
            return
        if self.tray is not None:
            self.tray.hide()
        if self.backend.running:
            self.backend.stop()
            self.backend.proc.waitForFinished(5000)
        super().closeEvent(event)


def main():
    app = QApplication(sys.argv)
    app.setDesktopFileName("wup-desktop")
    win = MainWindow()
    win.show()
    sys.exit(app.exec())


if __name__ == "__main__":
    main()
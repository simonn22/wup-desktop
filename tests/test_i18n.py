#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
"""
Pruebas de la traduccion de la interfaz, SIN necesitar PySide6 ni abrir ninguna ventana.

  1. Estatica: todo tr("...") del codigo tiene su traduccion en i18n.EN (y no sobran entradas).
  2. Coherencia: cada traduccion conserva los {campos}, las etiquetas HTML y los espacios de los extremos.
  3. En marcha: se sustituye PySide6 por stubs que anotan cada texto que la GUI pasa a un widget; se
     construye la ventana en espanol y en ingles y se comprueba que en ingles no se cuela espanol.
  4. Deteccion del idioma del sistema.

Static / consistency / runtime (with stubbed Qt) / locale-detection tests for the GUI translation.
"""
import ast
import importlib.util
import json
import os
import re
import string
import sys
import tempfile
import types

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
os.environ["HOME"] = tempfile.mkdtemp()          # nunca tocar la configuracion real
sys.path.insert(0, ROOT)

from wup_desktop import core as wupcore, i18n      # noqa: E402

GUI = os.path.join(ROOT, "wup_desktop", "gui.py")
fails = 0


def check(name, ok, detail=""):
    global fails
    print(("OK   " if ok else "FALLA"), name, ("-> " + detail) if (detail and not ok) else "")
    fails += 0 if ok else 1


# ----------------------------------------------------------------------- 1. estatica
tree = ast.parse(open(GUI, encoding="utf-8").read())
used = set()
for node in ast.walk(tree):
    if isinstance(node, ast.Call):
        f = node.func
        if isinstance(f, ast.Name) and f.id == "tr" and node.args and isinstance(node.args[0], ast.Constant):
            used.add(node.args[0].value)
        if isinstance(f, ast.Attribute) and f.attr == "tr_in" and len(node.args) > 1 \
                and isinstance(node.args[1], ast.Constant):
            used.add(node.args[1].value)
used |= set(wupcore.MODES.values())              # etiquetas que la GUI traduce dinamicamente
used |= {label for label, _ in wupcore.BUILTIN_PRESETS.values()}

missing = sorted(k for k in used if k not in i18n.EN)
check("todos los tr() del codigo tienen traduccion al ingles", not missing, repr(missing[:3]))
unused = sorted(k for k in i18n.EN if k not in used)
check("no sobran traducciones sin usar", not unused, repr(unused[:3]))
check("hay un numero razonable de textos traducidos", len(used) >= 80, str(len(used)))

# ----------------------------------------------------------------------- 2. coherencia
fmt = string.Formatter()
bad = []
for es, en in i18n.EN.items():
    f_es = {x[1] for x in fmt.parse(es) if x[1] is not None}
    f_en = {x[1] for x in fmt.parse(en) if x[1] is not None}
    tags_es = sorted(re.findall(r"</?\w+>", es))
    tags_en = sorted(re.findall(r"</?\w+>", en))
    lead = lambda s: len(s) - len(s.lstrip(" "))
    trail = lambda s: len(s) - len(s.rstrip(" "))
    if f_es != f_en or tags_es != tags_en or lead(es) != lead(en) or trail(es) != trail(en) \
            or es.count("\n") != en.count("\n"):
        bad.append(es[:40])
check("cada traduccion conserva {campos}, etiquetas HTML, espacios y saltos de linea", not bad, repr(bad[:3]))

# ----------------------------------------------------------------------- 3. en marcha (Qt simulado)
REC = []


def _scan(a):
    if isinstance(a, str):
        REC.append(a)
    elif isinstance(a, (list, tuple)):
        for x in a:
            _scan(x)


class _Method:
    def __call__(self, *a, **k):
        for x in list(a) + list(k.values()):
            _scan(x)
        return Stub()

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        return _Method()


class _Meta(type):
    def __getattr__(cls, name):                  # Qt.AlignmentFlag.AlignCenter, QMessageBox.information...
        if name.startswith("__"):
            raise AttributeError(name)
        return _Meta(name, (Stub,), {})


class Stub(metaclass=_Meta):
    def __init__(self, *a, **k):
        for x in list(a) + list(k.values()):
            _scan(x)

    def __getattr__(self, name):
        if name.startswith("__"):
            raise AttributeError(name)
        return _Method()


def load_gui():
    names = {}
    for node in ast.walk(tree):
        if isinstance(node, ast.ImportFrom) and node.module and node.module.startswith("PySide6"):
            names.setdefault(node.module, []).extend(a.name for a in node.names)
    pkg = types.ModuleType("PySide6")
    sys.modules["PySide6"] = pkg
    for mod, attrs in names.items():
        m = types.ModuleType(mod)
        for a in attrs:
            setattr(m, a, _Meta(a, (Stub,), {}))
        sys.modules[mod] = m
        setattr(pkg, mod.split(".")[1], m)
    spec = importlib.util.spec_from_file_location("wup_desktop.gui", GUI)
    gui = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(gui)
    return gui


gui = load_gui()
cfg_dir = os.path.join(os.environ["HOME"], ".config", "wup-desktop")
os.makedirs(cfg_dir, exist_ok=True)


def run_window(lang):
    with open(os.path.join(cfg_dir, "config.json"), "w") as f:
        json.dump({"language": lang}, f)
    REC.clear()
    win = gui.MainWindow()
    for st in (["connected"], ["calibrated", "1"], ["battery", "80", "1", "1", "4", "0"],
               ["battery", "12", "0", "0", "3", "1"], ["mouse", "1"], ["mouse", "0"],
               ["searching"], ["lost"], ["nopad"], ["closed"]):
        win._on_status(st)
    win._on_state(True)
    win._on_state(False)
    return win, list(REC)


# palabras que NO pueden aparecer en la interfaz en ingles (ni acentos / signos tipicos del espanol)
SPANISH = set("""el la los las del para con sin una mando pantalla giroscopio acelerómetro guardar iniciar detener
elegir quitar imagen ajustes escala zona muerta eje ejes salida usar enviar crear probar reconectar controles
escritorio tecla modificadora botones letras posiciones inicio detenido sesgo giro conectar conectado buscando
perdida desconectado reiniciar pulsa gira deja quieto solo cambiará aplicación idioma ventana concreta
recordar elegido anteriormente silueta defecto vibración conexión encontró ningún apagar enciende cierra
alterna fuente predeterminada sesión mezclador aplicaciones mandes sonar reducido fija escalado frecuencia
latencia respuesta clásico respaldo""".split())
NEUTRAL = {"Español", "English", "Language / Idioma", "WUP Desktop"}


def looks_spanish(s):
    if s in NEUTRAL:
        return False
    if re.search(r"[áéíóúñ¿¡«»]", s):
        return True
    return any(w in SPANISH for w in re.findall(r"[A-Za-zÁÉÍÓÚáéíóúñ]+", s.lower()))


win_en, rec_en = run_window("en")
check("la ventana se construye y anota textos (Qt simulado)", len(rec_en) > 60, str(len(rec_en)))
leaks = sorted({s for s in rec_en if looks_spanish(s)})
check("en ingles no se cuela ningun texto en espanol", not leaks, repr(leaks[:4]))
for must in ("Start", "Stop", "Home", "Gyroscope", "Controller", "Save and apply", "Stopped",
             "Connection lost · reconnecting…", "Real monitor", "Gamepad only (still image on the GamePad)"):
    check(f"en ingles aparece «{must}»", must in rec_en)

win_es, rec_es = run_window("es")
for must in ("Iniciar", "Detener", "Inicio", "Giroscopio", "Guardar y aplicar", "Detenido", "Monitor real"):
    check(f"en espanol aparece «{must}»", must in rec_es)
check("en espanol no aparece ninguna traduccion inglesa", not any(s in i18n.EN.values() and s not in i18n.EN
                                                                  for s in rec_es),
      repr([s for s in rec_es if s in i18n.EN.values() and s not in i18n.EN][:3]))

# cambiar de idioma desde el selector: guarda la eleccion y avisa en el idioma NUEVO
win_es.lang_box.currentData = lambda: "en"
REC.clear()
win_es._language_changed()
saved = json.load(open(os.path.join(cfg_dir, "config.json")))
check("el selector guarda el idioma elegido", saved.get("language") == "en", repr(saved.get("language")))
check("el aviso sale en el idioma nuevo", "The language will change the next time you open the application." in REC
      and "Language" in REC, repr(REC))
win_es.lang_box.currentData = lambda: "es"
win_es._language_changed()
check("volver al idioma original tambien se guarda",
      json.load(open(os.path.join(cfg_dir, "config.json"))).get("language") == "es")

# ----------------------------------------------------------------------- 4. deteccion
saved_env = {k: os.environ.pop(k, None) for k in ("LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG")}
try:
    check("sin variables de idioma -> ingles", i18n.detect() == "en")
    os.environ["LANG"] = "es_ES.UTF-8"
    check("LANG=es_ES.UTF-8 -> espanol", i18n.detect() == "es")
    os.environ["LANG"] = "en_US.UTF-8"
    check("LANG=en_US.UTF-8 -> ingles", i18n.detect() == "en")
    os.environ["LANGUAGE"] = "es:en"
    check("LANGUAGE=es:en manda sobre LANG -> espanol", i18n.detect() == "es")
    os.environ["LANGUAGE"] = ""
    os.environ["LANG"] = "C"
    check("LANG=C -> ingles", i18n.detect() == "en")
finally:
    for k, v in saved_env.items():
        os.environ.pop(k, None)
        if v is not None:
            os.environ[k] = v
i18n.set_language("fr")
check("un idioma desconocido cae a espanol", i18n.current() == "es")

print("\ntodo correcto" if not fails else f"\n{fails} FALLOS")
sys.exit(1 if fails else 0)

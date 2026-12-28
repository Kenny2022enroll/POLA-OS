"""Built-in application registry.

Every built-in app is registered here as a lightweight spec: display
name, version, icon builder and the module path that carries the
``APP_CLASS``. The app module itself is only imported when the app is
actually launched (see ``AppManager.create``), so unused apps do not
occupy RAM on the embedded target. Icon builders therefore live here
instead of inside the app modules.
"""


def _timer_icon(canvas):
    canvas.circle(12, 12, 9)
    canvas.vline(12, 3, 2)
    canvas.vline(12, 19, 2)
    canvas.hline(3, 12, 2)
    canvas.hline(19, 12, 2)
    canvas.line(12, 12, 12, 6)
    canvas.line(12, 12, 16, 12)
    canvas.pixel(12, 12)


def _stopwatch_icon(canvas):
    canvas.circle(12, 13, 8)
    canvas.vline(11, 3, 2)
    canvas.vline(12, 3, 2)
    canvas.hline(9, 2, 6)
    canvas.line(18, 6, 20, 4)
    canvas.line(12, 13, 15, 9)
    canvas.pixel(12, 13)


def _files_icon(canvas):
    canvas.rect(3, 5, 9, 5)
    canvas.rect(3, 9, 18, 10)


def _settings_icon(canvas):
    canvas.fill_circle(12, 12, 7)
    canvas.clear_circle(12, 12, 3)
    for dx, dy in ((8, 0), (6, 6), (0, 8), (-6, 6),
                   (-8, 0), (-6, -6), (0, -8), (6, -6)):
        cx = 12 + dx
        cy = 12 + dy
        for ty in range(cy - 1, cy + 2):
            for tx in range(cx - 1, cx + 2):
                canvas.pixel(tx, ty)


def _about_icon(canvas):
    # Rounded info badge with a stylised "i" glyph.
    canvas.rect(4, 3, 16, 18)
    canvas.hline(6, 4, 12)
    canvas.hline(6, 19, 12)
    canvas.vline(11, 9, 8)
    canvas.vline(12, 9, 8)
    canvas.pixel(11, 6)
    canvas.pixel(12, 6)


def _calc_icon(canvas):
    canvas.rect(4, 2, 16, 20)
    canvas.hline(6, 5, 12)
    canvas.hline(6, 6, 12)
    for yy in (10, 14, 18):
        for xx in (7, 12, 17):
            canvas.pixel(xx, yy)
            canvas.pixel(xx + 1, yy)


def _notes_icon(canvas):
    canvas.rect(4, 3, 16, 18)
    canvas.hline(7, 7, 10)
    canvas.hline(7, 11, 10)
    canvas.hline(7, 15, 7)


def _game_icon(canvas):
    # Paddle, ball and its trajectory.
    canvas.hline(6, 19, 12)
    canvas.hline(6, 20, 12)
    canvas.fill_circle(12, 7, 2)
    canvas.pixel(9, 12)
    canvas.pixel(10, 13)
    canvas.pixel(11, 14)


def _weather_icon(canvas):
    canvas.circle(12, 12, 4)
    canvas.fill_circle(12, 12, 2)
    canvas.vline(12, 4, 3)
    canvas.vline(12, 19, 3)
    canvas.hline(4, 12, 3)
    canvas.hline(19, 12, 3)
    canvas.pixel(7, 7)
    canvas.pixel(17, 7)
    canvas.pixel(7, 17)
    canvas.pixel(17, 17)


def _network_icon(canvas):
    # Antenna mast with radiating waves.
    canvas.vline(12, 8, 14)
    canvas.hline(8, 21, 9)
    canvas.line(12, 8, 7, 3)
    canvas.line(12, 8, 17, 3)
    canvas.pixel(4, 6)
    canvas.pixel(20, 6)
    canvas.pixel(3, 9)
    canvas.pixel(21, 9)


def _tasks_icon(canvas):
    # Two overlapping cards (recent-app stack).
    canvas.rect(3, 4, 13, 10)
    canvas.rect(8, 10, 13, 10)



_APPS = (
    ("Timer", "0.3", _timer_icon, "apps.timer"),
    ("Stopwatch", "0.2", _stopwatch_icon, "apps.stopwatch"),
    ("Calc", "0.1", _calc_icon, "apps.calculator"),
    ("Notes", "0.1", _notes_icon, "apps.notepad"),
    ("Game", "0.1", _game_icon, "apps.game"),
    ("Weather", "0.1", _weather_icon, "apps.weather"),
    ("Files", "0.3", _files_icon, "apps.filemanager"),
    ("Network", "0.1", _network_icon, "apps.network"),
    ("Tasks", "0.1", _tasks_icon, "apps.tasks"),
    ("Settings", "0.4", _settings_icon, "apps.settings"),
    ("About", "0.3", _about_icon, "apps.about"),
)

# Safe mode only loads the bare minimum needed to inspect and repair the
# system: Settings (to flip config flags) and About (to read memory and
# version). Everything else stays out of RAM until a normal boot.
_SAFE_APPS = (
    ("Settings", "0.3", _settings_icon, "apps.settings"),
    ("About", "0.3", _about_icon, "apps.about"),
)


def load_apps():
    return [({"name": name, "version": version, "icon": icon}, module)
            for name, version, icon, module in _APPS]


def load_safe_apps():
    return [({"name": name, "version": version, "icon": icon}, module)
            for name, version, icon, module in _SAFE_APPS]

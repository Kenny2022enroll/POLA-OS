"""Host-side smoke tests for the POLA-OS rc3 feature work.

Runs on stock CPython by shimming the MicroPython-only APIs the code
touches (``time.ticks_*``, ``gc.mem_*``). Hardware modules (devlib,
machine, ssd1106) are never imported: the tests only exercise the pure
logic of the registry, file manager, timer session store, config
defaults and event vocabulary.

Usage::

    python3 tests/smoke.py
"""
import os
import sys
import time
import gc

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

# --- MicroPython shims -------------------------------------------------

_TICKS = [0]


def _ticks_ms():
    return _TICKS[0]


def _ticks_diff(a, b):
    return a - b


def _ticks_add(a, b):
    return a + b


if not hasattr(time, "ticks_ms"):
    time.ticks_ms = _ticks_ms
if not hasattr(time, "ticks_diff"):
    time.ticks_diff = _ticks_diff
if not hasattr(time, "ticks_add"):
    time.ticks_add = _ticks_add
if not hasattr(time, "sleep_ms"):
    time.sleep_ms = lambda ms: None

if not hasattr(gc, "mem_free"):
    gc.mem_free = lambda: 32768
if not hasattr(gc, "mem_alloc"):
    gc.mem_alloc = lambda: 16384

_passed = 0
_failed = 0


def check(label, condition):
    global _passed, _failed
    if condition:
        _passed += 1
        print("  ok   %s" % label)
    else:
        _failed += 1
        print("  FAIL %s" % label)


# --- 1. event vocabulary ----------------------------------------------

def test_events():
    print("[events]")
    from core import event
    for name in ("SELECT", "BACK", "NAV_NEXT", "NAV_PREVIOUS",
                 "SLIDE_NEXT", "SLIDE_PREVIOUS", "SELECT_HOLD", "GLOBAL_AB",
                 "PY_HOLD", "PY_RELEASE"):
        check("event.%s defined" % name, hasattr(event, name))
    check("SLIDE_NEXT != NAV_NEXT", event.SLIDE_NEXT != event.NAV_NEXT)
    check("SELECT_HOLD distinct from SELECT",
          event.SELECT_HOLD != event.SELECT)
    check("GLOBAL_AB distinct", event.GLOBAL_AB not in
          (event.SELECT, event.BACK, event.NAV_NEXT, event.NAV_PREVIOUS))
    check("PY_HOLD distinct from BACK",
          event.PY_HOLD not in (event.BACK, event.SELECT_HOLD))
    check("PY_RELEASE distinct from PY_HOLD",
          event.PY_RELEASE != event.PY_HOLD)


# --- 2. registry -------------------------------------------------------

def test_registry():
    print("[registry]")
    from apps import registry
    apps = registry.load_apps()
    names = [info["name"] for info, _ in apps]
    for expected in ("Timer", "Stopwatch", "Files", "Settings", "About",
                     "Calc", "Notes", "Game", "Weather", "Network", "Tasks"):
        check("normal app %s registered" % expected, expected in names)
    safe = registry.load_safe_apps()
    safe_names = [info["name"] for info, _ in safe]
    check("safe mode includes Settings", "Settings" in safe_names)
    check("safe mode includes About", "About" in safe_names)
    check("safe mode excludes Files", "Files" not in safe_names)
    check("safe mode excludes Timer", "Timer" not in safe_names)
    check("safe set smaller than normal", len(safe) < len(apps))
    # Every registered module path must be importable.
    for info, module in apps:
        check("module %s importable" % module,
              __import__(module, None, None, ["APP_CLASS"]) is not None)


# --- 3. config defaults ------------------------------------------------

def test_config():
    print("[config]")
    from services import DEFAULTS
    for key in ("auto_brightness", "brightness", "sleep_timeout",
                "wifi_ssid", "wifi_pass", "onboarded",
                "tz_hours", "night_theme", "battery_pin", "charge_pin"):
        check("default %s present" % key, key in DEFAULTS)
    check("auto_brightness defaults on", DEFAULTS["auto_brightness"] is True)
    check("brightness default 80", DEFAULTS["brightness"] == 80)
    check("sound removed from defaults", "sound_enabled" not in DEFAULTS)
    check("tz_hours defaults to +8", DEFAULTS["tz_hours"] == 8)
    check("night_theme defaults off", DEFAULTS["night_theme"] is False)
    check("charge_pin defaults None", DEFAULTS["charge_pin"] is None)


# --- 4. file manager hidden-path logic ---------------------------------

def test_filemanager_hidden():
    print("[filemanager.hidden]")
    from apps.filemanager import FileManager, HIDDEN_ROOTS, HIDDEN_FILES
    fm = FileManager.__new__(FileManager)
    fm.cwd = "/"
    for root in ("apps", "core", "drivers", "ui", "data", ".trash"):
        check("root %s hidden" % root, root in HIDDEN_ROOTS)
        check("_visible(%s) False" % root, fm._visible(root) is False)
    check("_visible(user) True", fm._visible("user") is True)
    for f in ("main.py", "boot.py", "README.md"):
        check("root file %s hidden" % f, f in HIDDEN_FILES)
    # Inside a subdirectory the same names are NOT hidden.
    fm.cwd = "/user"
    check("nested main.py visible", fm._visible("main.py") is True)


def test_filemanager_wheel():
    print("[filemanager.wheel]")
    from apps.filemanager import _wheel_token, WHEEL_LEN, N_CHARS, CHARS
    check("token count = chars + 2", WHEEL_LEN == N_CHARS + 2)
    check("first token is 'a'", _wheel_token(0) == "a")
    check("last char token", _wheel_token(N_CHARS - 1) == CHARS[-1])
    check("backspace token", _wheel_token(N_CHARS) == "<-")
    check("ok token", _wheel_token(N_CHARS + 1) == "OK")
    check("no index past OK", WHEEL_LEN - 1 == N_CHARS + 1)


def test_filemanager_atomic_write():
    print("[filemanager.atomic_write]")
    from apps.filemanager import FileManager
    tmpdir = os.path.join(ROOT, "tests", "_tmp")
    os.makedirs(tmpdir, exist_ok=True)
    target = os.path.join(tmpdir, "out.txt")
    if os.path.exists(target):
        os.remove(target)
    fm = FileManager.__new__(FileManager)
    ok = fm._atomic_write(target)
    check("atomic_write returns True", ok is True)
    check("file exists", os.path.exists(target))
    check("tmp cleaned up", not os.path.exists(target + ".tmp"))
    with open(target, "rb") as fh:
        check("empty content", fh.read() == b"")
    os.remove(target)
    os.rmdir(tmpdir)


# --- 5. timer session helpers ------------------------------------------

def test_timer_session():
    print("[timer.session]")
    import apps.timer as timer_mod

    class Ctx:
        def __init__(self):
            self.session = {}

    ctx = Ctx()
    s = timer_mod._get_session(ctx)
    check("fresh session inactive", s["active"] is False)
    timer_mod._save_session(ctx, 30000, 1, True)
    s2 = timer_mod._get_session(ctx)
    check("session persisted in ctx", s2["remaining_ms"] == 30000)
    check("session active", s2["active"] is True)
    check("preset persisted", s2["preset_index"] == 1)
    timer_mod._clear_session(ctx)
    s3 = timer_mod._get_session(ctx)
    check("cleared inactive", s3["active"] is False)
    check("cleared remaining 0", s3["remaining_ms"] == 0)
    # None context must not raise.
    s4 = timer_mod._get_session(None)
    check("None ctx returns default", s4["active"] is False)


def test_timer_fmt():
    print("[timer.fmt]")
    import apps.timer as timer_mod
    check("60 -> 1:00", timer_mod._fmt(60) == "1:00")
    check("5 -> 0:05", timer_mod._fmt(5) == "0:05")
    check("600 -> 10:00", timer_mod._fmt(600) == "10:00")


# --- 6. about page data helpers ----------------------------------------

def test_about_helpers():
    print("[about.helpers]")
    from apps.about import About, POLA_VERSION, _fmt_kb
    check("version string", isinstance(POLA_VERSION, str) and POLA_VERSION)
    check("fmt_kb 2048 -> 2K", _fmt_kb(2048) == "2K")
    check("fmt_kb 512 -> 0K", _fmt_kb(512) == "0K")
    a = About.__new__(About)
    ver = a._mp_version()
    check("mp_version returns str", isinstance(ver, str) and len(ver) > 0)
    plat = a._platform()
    check("platform returns str", isinstance(plat, str))


# --- 7. control center notifications -----------------------------------

def test_controlcenter_notify():
    print("[controlcenter.notify]")
    from apps import controlcenter as cc
    # Redirect persistence to a temp file so the test never writes into
    # the repo's data/ directory (which would pollute the patch).
    tmpdir = os.path.join(ROOT, "tests", "_tmp")
    os.makedirs(tmpdir, exist_ok=True)
    cc.NOTIF_PATH = os.path.join(tmpdir, "notifications.json")
    if os.path.exists(cc.NOTIF_PATH):
        os.remove(cc.NOTIF_PATH)
    cc.NOTIFICATIONS.clear()
    cc._loaded = True  # skip loading any stale file for this check
    cc.clear_notifications()
    check("starts empty", len(cc.NOTIFICATIONS) == 0)
    cc.notify("hello")
    check("one notification", len(cc.NOTIFICATIONS) == 1)
    for i in range(cc.MAX_NOTIFICATIONS + 3):
        cc.notify("msg%d" % i)
    check("bounded to max", len(cc.NOTIFICATIONS) == cc.MAX_NOTIFICATIONS)
    # Persistence: reload from flash and confirm the ring round-trips.
    cc.NOTIFICATIONS.clear()
    cc._loaded = False
    cc._ensure_loaded()
    check("history persisted across reload",
          len(cc.NOTIFICATIONS) == cc.MAX_NOTIFICATIONS)
    check("newest survived reload",
          cc.NOTIFICATIONS[-1] == "msg%d" % (cc.MAX_NOTIFICATIONS + 2))
    cc.clear_notifications()
    check("cleared", len(cc.NOTIFICATIONS) == 0)
    cc._loaded = False
    cc._ensure_loaded()
    check("clear persisted", len(cc.NOTIFICATIONS) == 0)
    if os.path.exists(cc.NOTIF_PATH):
        os.remove(cc.NOTIF_PATH)
    os.rmdir(tmpdir)


# --- 8. status bar safe mode -------------------------------------------

def test_statusbar_safe():
    print("[statusbar.safe]")
    from ui.status_bar import StatusBar
    bar = StatusBar(safe_mode=True)
    # Banner is "SAFE" (not "SAFE MODE"): the clock slot is 5 chars
    # wide and the touch-key indicators start at x=41, so a 9-char
    # banner would run underneath them.
    check("safe banner text", bar._time_text() == "SAFE")
    check("safe banner fits clock slot", len(bar._time_text()) * 8 <= 41)
    bar2 = StatusBar(safe_mode=False)
    check("normal falls back to text", bar2._time_text() == "POLA-OS")


# --- 15. desktop hold-to-open -------------------------------------------

def test_home_hold_open():
    print("[home.hold_open]")
    from apps.home import Home
    from core.event import Event, SELECT, SELECT_HOLD

    class Info:
        def __init__(self, name):
            self.name = name
            self.icon = None

    class AM:
        apps = [Info("Timer")]

        def get_apps(self):
            return AM.apps

        def create(self, index, context):
            return "PAGE"

    class Nav:
        def __init__(self):
            self.pushed = []

        def push(self, page):
            self.pushed.append(page)

    class Ctx:
        def __init__(self):
            self.session = {}

    nav = Nav()
    h = Home(AM(), nav, Ctx())
    h.open()
    h.on_event(Event(SELECT))
    check("instant SELECT ignored on desktop", nav.pushed == [])
    h.on_event(Event(SELECT_HOLD))
    check("SELECT_HOLD opens app", nav.pushed == ["PAGE"])
    check("launch recorded in MRU",
          h.context.session.get("tasks") == [0])


# --- 9. onboarding guide ------------------------------------------------

def test_onboarding():
    print("[onboarding]")
    from apps.onboarding import Onboarding, PAGES
    from core.event import Event, SELECT, BACK, NAV_NEXT, NAV_PREVIOUS

    class Cfg:
        def __init__(self):
            self.values = {}

        def set(self, k, v):
            self.values[k] = v

    class Ctx:
        def __init__(self):
            self.config = Cfg()

    check("has multiple pages", len(PAGES) >= 3)
    ctx = Ctx()
    ob = Onboarding(ctx)
    check("starts at page 0", ob.page == 0)
    ob.on_event(Event(NAV_NEXT))
    check("advances forward", ob.page == 1)
    ob.on_event(Event(NAV_PREVIOUS))
    check("advances back", ob.page == 0)
    # Walk to the last page then SELECT finishes.
    for _ in range(len(PAGES) + 2):
        result = ob.on_event(Event(SELECT))
        if result == BACK:
            break
    check("finishes with BACK", result == BACK)
    check("marks onboarded", ctx.config.values.get("onboarded") is True)
    # BACK also finishes and marks onboarded.
    ctx2 = Ctx()
    ob2 = Onboarding(ctx2)
    check("BACK finishes", ob2.on_event(Event(BACK)) == BACK)
    check("BACK marks onboarded", ctx2.config.values.get("onboarded") is True)


# --- 10. wheel input component -----------------------------------------

def test_wheel_input():
    print("[wheel]")
    from ui.wheel import WheelInput
    from core.event import Event, SELECT, BACK, NAV_NEXT, NAV_PREVIOUS
    w = WheelInput("t")
    check("first token 'a'", w.token(0) == "a")
    check("backspace token", w.token(w.n) == "<-")
    check("ok token", w.token(w.n + 1) == "OK")
    check("count = n+2", w.count() == w.n + 2)
    w.event(Event(NAV_NEXT))  # pos 1 = 'b'
    w.event(Event(SELECT))
    check("typed 'b'", w.text == "b")
    w.event(Event(BACK))  # backspace
    check("backspaced", w.text == "")
    check("cancel on empty+BACK", w.event(Event(BACK)) == "cancel")
    w.pos = w.count() - 1  # OK token
    check("commit returns done", w.event(Event(SELECT)) == "done")
    w2 = WheelInput("t", maxlen=2, initial="abc")
    check("initial truncated to maxlen", w2.text == "ab")


# --- 11. calculator logic ----------------------------------------------

def test_calculator():
    print("[calculator]")
    from apps.calculator import Calculator, _num
    check("num int", _num(8.0) == "8")
    check("num float", _num(2.5) == "2.5")
    c = Calculator()
    c.context = None
    c.open()
    for tok in ("5", "+", "3", "="):
        c._press(tok)
    check("5+3=8", c.acc == 8)
    # Chaining: press + then 2 = continues from the accumulator.
    c._press("+")
    c._press("2")
    c._press("=")
    check("chain 8+2=10", c.acc == 10)
    # Digit after = starts a fresh entry.
    c._press("7")
    check("fresh entry resets acc", c.acc == 0.0 and c.cur == "7")
    # Division by zero sets error, C clears it.
    c._press("C")
    for tok in ("5", "/", "0", "="):
        c._press(tok)
    check("div by zero -> error", c.error is True)
    c._press("C")
    check("C clears error", c.error is False and c.acc == 0.0)
    # Backspace token.
    c._press("9")
    c._press("8")
    c._press("<-")
    check("backspace entry", c.cur == "9")


# --- 12. MRU task history + Tasks app -----------------------------------

def test_tasks():
    print("[tasks]")
    from apps.home import Home, TASKS_KEY, TASKS_MAX
    from apps.tasks import Tasks

    class Info:
        def __init__(self, name):
            self.name = name

    class AM:
        apps = [Info("Timer"), Info("Files"), Info("Tasks")]

    class Ctx:
        def __init__(self):
            self.session = {}
            self.app_manager = AM()
            self.navigation = None

    ctx = Ctx()
    h = Home(AM(), None, ctx)
    h._record_task(0)
    h._record_task(1)
    h._record_task(0)  # dedupe, MRU first
    tasks = ctx.session[TASKS_KEY]
    check("MRU order", tasks == [0, 1])
    h._record_task(2)  # "Tasks" itself is excluded
    check("switcher excluded", ctx.session[TASKS_KEY] == [0, 1])
    for i in range(TASKS_MAX + 2):
        h._record_task(1)
        h._record_task(0)
    check("capped at max", len(ctx.session[TASKS_KEY]) <= TASKS_MAX)

    t = Tasks()
    t.context = ctx
    ctx.session[TASKS_KEY] = [1, 0]
    t.open()
    check("tasks loaded", t.items == [1, 0])
    check("name resolved", t._name(0) == "Files")
    t.index = 1
    check("second name", t._name(1) == "Timer")


# --- 13. control centre rows (Sound removed) ----------------------------

def test_controlcenter_rows():
    print("[controlcenter.rows]")
    from apps.controlcenter import ROWS
    check("Sound row removed", "Sound" not in ROWS)
    check("Auto-brt present", "Auto-brt" in ROWS)
    check("Bright present", "Bright" in ROWS)
    check("Night present", "Night" in ROWS)
    check("Clear msgs present", "Clear msgs" in ROWS)


# --- 14. restart page ----------------------------------------------------

def test_restart_page():
    print("[restart page]")
    from core.error_page import RestartPage, ErrorPage
    from core.event import Event, SELECT, BACK
    r = RestartPage()
    # On the host machine.reset() does not exist; the page must swallow
    # the failure and stay put (return None, i.e. do not pop).
    check("SELECT survives w/o machine", r.on_event(Event(SELECT)) is None)
    check("BACK survives w/o machine", r.on_event(Event(BACK)) is None)
    check("distinct from ErrorPage", not isinstance(r, ErrorPage))


def test_clock_tz():
    print("[clock.tz]")
    from services import ClockService
    c = ClockService()
    check("tz starts at 0", c.tz_offset_s == 0)
    c.set_tz_hours(8)
    check("+8 -> 28800s", c.tz_offset_s == 8 * 3600)
    c.set_tz_hours(-5)
    check("-5 -> -18000s", c.tz_offset_s == -5 * 3600)
    txt = c.format_time()
    check("format_time returns HH:MM",
          isinstance(txt, str) and len(txt) == 5 and txt[2] == ":")
    # Bad input must not raise.
    c.set_tz_hours("nope")
    check("bad tz falls back to 0", c.tz_offset_s == 0)


def test_battery_states():
    print("[battery.states]")
    from services import BatteryService
    # No machine.ADC on the host -> hardware init fails -> state "none".
    b = BatteryService()
    check("no hardware -> none", b.state == "none")
    check("none is not available", b.available() is False)
    check("none is not present", b.present() is False)
    check("charging false without charge pin", b.charging() is False)
    check("percent None when absent", b.percent() is None)
    # A detected battery reports a percentage and is present.
    b2 = BatteryService.__new__(BatteryService)
    b2.state = "battery"
    b2.mv_ema = 3950
    b2.charge_hw = None
    check("battery available", b2.available() is True)
    check("battery present", b2.present() is True)
    check("battery percent from curve", b2.percent() == 80)
    check("battery not charging w/o pin", b2.charging() is False)


def test_statusbar_battery():
    print("[statusbar.battery]")
    from ui.status_bar import StatusBar

    class FakeBatt:
        def __init__(self, avail, chg=False, pct=50):
            self._a = avail
            self._c = chg
            self._p = pct

        def available(self):
            return self._a

        def charging(self):
            return self._c

        def percent(self):
            return self._p

    # No battery circuit -> slot hidden entirely (no permanent bolt).
    bar = StatusBar(battery=FakeBatt(False))
    check("no battery -> hidden", bar._battery_state() is None)
    # Battery present, not charging -> percentage.
    bar2 = StatusBar(battery=FakeBatt(True, False, 42))
    check("battery -> percent", bar2._battery_state() == 42)
    # Battery present AND charging -> bolt glyph token.
    bar3 = StatusBar(battery=FakeBatt(True, True, 42))
    check("charging -> chg", bar3._battery_state() == "chg")


def test_appgrid():
    print("[appgrid]")
    from ui.appgrid import AppGrid, PER_PAGE

    class Info:
        def __init__(self, name):
            self.name = name
            self.icon = None

    items = [Info("a%d" % i) for i in range(11)]
    g = AppGrid(items)
    check("count 11", g.count() == 11)
    check("starts at 0", g.selected() == 0)
    check("page 0", g.page() == 0)
    g.next()
    check("next -> 1", g.selected() == 1)
    g.previous()
    g.previous()
    check("wraps to last", g.selected() == 10)
    check("last item on page 1", g.page() == 1)
    g.set_index(0)
    check("set_index 0", g.selected() == 0)
    g.set_index(PER_PAGE)
    check("cell 8 -> page 1", g.page() == 1)
    check("page_count for 11 = 2", g.page_count() == 2)
    # Empty grid must not blow up.
    empty = AppGrid([])
    check("empty count 0", empty.count() == 0)
    empty.next()
    check("empty selected 0", empty.selected() == 0)


def test_home_grid_mode():
    print("[home.grid_mode]")
    from apps.home import Home
    from core.event import (Event, SELECT_HOLD, SLIDE_NEXT, SLIDE_PREVIOUS,
                            PY_HOLD, PY_RELEASE, SELECT)

    class Info:
        def __init__(self, name):
            self.name = name
            self.icon = None

    class AM:
        apps = [Info("a%d" % i) for i in range(11)]

        def get_apps(self):
            return AM.apps

        def create(self, index, context):
            return "PAGE%d" % index

    class Nav:
        def __init__(self):
            self.pushed = []

        def push(self, page):
            self.pushed.append(page)

    class Ctx:
        def __init__(self):
            self.session = {}

    nav = Nav()
    h = Home(AM(), nav, Ctx())
    h.open()
    check("starts in coverflow", h.grid_mode is False)
    # Instant SELECT still ignored on the desktop.
    h.on_event(Event(SELECT))
    check("SELECT ignored", nav.pushed == [])
    # Hold P+Y -> grid mode, index synced from coverflow (0).
    h.on_event(Event(PY_HOLD))
    check("PY_HOLD enters grid", h.grid_mode is True)
    check("grid built", h.grid is not None and h.grid.count() == 11)
    check("grid starts at 0", h.grid.selected() == 0)
    # Slide moves the highlight.
    h.on_event(Event(SLIDE_NEXT))
    check("slide next -> 1", h.grid.selected() == 1)
    h.on_event(Event(SLIDE_NEXT))
    h.on_event(Event(SLIDE_PREVIOUS))
    check("slide prev -> 1", h.grid.selected() == 1)
    # SELECT_HOLD opens the highlighted app and leaves grid mode.
    h.on_event(Event(SELECT_HOLD))
    check("grid open pushes page", nav.pushed == ["PAGE1"])
    check("grid mode cleared on open", h.grid_mode is False)
    check("MRU recorded", h.context.session.get("tasks") == [1])
    # Re-enter and release restores coverflow at the highlighted index.
    h.on_event(Event(PY_HOLD))
    h.on_event(Event(SLIDE_NEXT))
    idx = h.grid.selected()
    h.on_event(Event(PY_RELEASE))
    check("PY_RELEASE exits grid", h.grid_mode is False)
    check("coverflow synced to grid index", h._last_index == idx)


def test_network_nonblocking():
    print("[network.nonblocking]")
    from apps.network import Network
    from core.event import Event, SELECT, NAV_NEXT

    class Cfg:
        def __init__(self):
            self.values = {"wifi_ssid": "", "wifi_pass": ""}

        def get(self, k, d=None):
            return self.values.get(k, d)

        def set(self, k, v, save=True):
            self.values[k] = v
            return True

    class Ctx:
        def __init__(self):
            self.config = Cfg()

    n = Network()
    n.context = Ctx()
    n.open()
    check("idle not busy", n._busy is None)
    check("idle update returns False", n.update(40) is False)
    # No SSID -> refuses without going busy (no freeze).
    n.index = 2  # "Connect"
    n.on_event(Event(SELECT))
    check("connect w/o ssid not busy", n._busy is None)
    check("connect w/o ssid message", n.status == "Scan a network")
    # Sync time defers via a one-frame state machine (no host ntptime).
    n.index = 3  # "Sync time"
    n.on_event(Event(SELECT))
    check("ntp armed (wait)", n._busy == "ntp_wait")
    check("first update paints", n.update(40) is True)
    check("ntp deferred to run", n._busy == "ntp_run")
    n.update(40)  # runs ntptime (fails on host) and clears busy
    check("ntp finished", n._busy is None)
    check("ntp reports failure on host", n.status == "NTP failed")


def main():
    tests = [
        test_events,
        test_registry,
        test_config,
        test_filemanager_hidden,
        test_filemanager_wheel,
        test_filemanager_atomic_write,
        test_timer_session,
        test_timer_fmt,
        test_about_helpers,
        test_controlcenter_notify,
        test_statusbar_safe,
        test_statusbar_battery,
        test_onboarding,
        test_wheel_input,
        test_calculator,
        test_tasks,
        test_controlcenter_rows,
        test_restart_page,
        test_home_hold_open,
        test_clock_tz,
        test_battery_states,
        test_appgrid,
        test_home_grid_mode,
        test_network_nonblocking,    ]
    for t in tests:
        try:
            t()
        except Exception as exc:
            global _failed
            _failed += 1
            import traceback
            print("  ERROR in %s: %r" % (t.__name__, exc))
            traceback.print_exc()
    print("\n%d passed, %d failed" % (_passed, _failed))
    return 1 if _failed else 0


if __name__ == "__main__":
    sys.exit(main())

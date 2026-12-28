"""Functional test for FileManager with a mock display + mock filesystem.

Exercises open/draw/event flows the way the kernel would, to surface any
runtime crash that the import-only smoke test cannot catch.
"""
import os
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

# --- MicroPython shims ---
if not hasattr(time, "ticks_ms"):
    _T = [0]
    time.ticks_ms = lambda: _T[0]
    time.ticks_diff = lambda a, b: a - b
    time.ticks_add = lambda a, b: a + b
    time.sleep_ms = lambda ms: None


class MockDisplay:
    WIDTH = 128
    HEIGHT = 64
    supports_partial = True

    def __init__(self):
        self.calls = []

    def text(self, s, x, y):
        self.calls.append(("text", s, x, y))

    def text_small(self, s, x, y, color=1):
        self.calls.append(("text_small", s, x, y))

    def fill_rect(self, x, y, w, h, c=1):
        self.calls.append(("fill_rect",))

    def rect(self, x, y, w, h, c=1):
        self.calls.append(("rect",))

    def pixel(self, x, y, c=1):
        self.calls.append(("pixel",))

    def hline(self, *a):
        self.calls.append(("hline",))

    def vline(self, *a):
        self.calls.append(("vline",))

    def blit(self, *a, **k):
        self.calls.append(("blit",))

    def begin_frame(self):
        pass

    def clear(self, rect=None):
        pass

    def update(self):
        pass

    def set_offset(self, x=0, y=0):
        pass

    def reset_offset(self):
        pass


# --- mock filesystem ---
FAKE_FS = {
    "/": ["apps", "core", "main.py", "notes.txt", "user"],
    "/user": ["todo.txt", "draft.md"],
}
FAKE_STAT_DIR = (0x4000, 0, 0, 0, 0, 0, 0, 0, 0, 0)
FAKE_STAT_FILE = (0x8000, 0, 0, 0, 0, 0, 123, 0, 0, 0)

_real_listdir = os.listdir
_real_stat = os.stat


def mock_listdir(path):
    if path in FAKE_FS:
        return list(FAKE_FS[path])
    raise OSError(2, "ENOENT", path)


def mock_stat(path):
    base = path.rsplit("/", 1)[-1]
    if path in FAKE_FS or base in ("apps", "core", "user"):
        return FAKE_STAT_DIR
    return FAKE_STAT_FILE


def run():
    passed = 0
    failed = 0

    def check(label, fn):
        nonlocal passed, failed
        try:
            fn()
            passed += 1
            print("  ok   %s" % label)
        except Exception as exc:
            failed += 1
            import traceback
            print("  FAIL %s -> %r" % (label, exc))
            traceback.print_exc()

    def assert_true(cond, msg="assertion failed"):
        if not cond:
            raise AssertionError(msg)

    os.listdir = mock_listdir
    os.stat = mock_stat

    from apps.filemanager import FileManager, WHEEL_LEN
    from core.event import Event, SELECT, BACK, NAV_NEXT, NAV_PREVIOUS

    disp = MockDisplay()

    def make():
        fm = FileManager()
        fm.context = None
        return fm

    print("[filemanager functional]")

    fm = make()
    check("open()", lambda: fm.open())
    check("draw list", lambda: fm.draw(disp))
    visible = [e[0] for e in fm.entries]
    check("hides system dirs",
          lambda: assert_true("apps" not in visible and "core" not in visible
                              and "main.py" not in visible))
    check("shows user files",
          lambda: assert_true("notes.txt" in visible and "user" in visible))

    check("SELECT opens menu", lambda: fm.on_event(Event(SELECT)))
    check("mode is MENU", lambda: assert_true(fm.mode == fm.M_MENU))
    check("draw menu", lambda: fm.draw(disp))

    def goto_new_file():
        for _ in range(len(fm.MENU)):
            if fm.MENU[fm.menu_index] == "New File":
                break
            fm.on_event(Event(NAV_NEXT))
        fm.on_event(Event(SELECT))
    check("menu -> New File", goto_new_file)
    check("mode is INPUT", lambda: assert_true(fm.mode == fm.M_INPUT))
    check("draw input", lambda: fm.draw(disp))

    def type_a_ok():
        fm.wheel = 0  # 'a'
        fm.on_event(Event(SELECT))  # append 'a'
        fm.wheel = WHEEL_LEN - 1  # OK token
        fm.on_event(Event(SELECT))  # commit
    check("type 'a' + OK", type_a_ok)
    check("back to LIST/ERROR after commit",
          lambda: assert_true(fm.mode in (fm.M_LIST, fm.M_ERROR)))
    check("draw after commit", lambda: fm.draw(disp))

    state = {}

    def enter_user():
        fm2 = make()
        fm2.open()
        for i, e in enumerate(fm2.entries):
            if e[0] == "user":
                fm2.index = i
                break
        fm2.on_event(Event(SELECT))  # open menu
        for _ in range(len(fm2.MENU)):
            if fm2.MENU[fm2.menu_index] == "Open":
                break
            fm2.on_event(Event(NAV_NEXT))
        fm2.on_event(Event(SELECT))
        state["fm2"] = fm2
    check("enter user dir", enter_user)
    check("cwd is /user", lambda: assert_true(state["fm2"].cwd == "/user"))
    check("draw user dir", lambda: state["fm2"].draw(disp))

    def open_file():
        fm3 = make()
        fm3.open()
        for i, e in enumerate(fm3.entries):
            if e[0] == "notes.txt":
                fm3.index = i
                break
        fm3.on_event(Event(SELECT))  # menu
        for _ in range(len(fm3.MENU)):
            if fm3.MENU[fm3.menu_index] == "Open":
                break
            fm3.on_event(Event(NAV_NEXT))
        fm3.on_event(Event(SELECT))  # open -> preview or error
        state["fm3"] = fm3
    check("open file no crash", open_file)
    check("draw after open file", lambda: state["fm3"].draw(disp))

    def back_exits():
        fm4 = make()
        fm4.open()
        result = fm4.on_event(Event(BACK))
        assert_true(result == BACK, "expected BACK sentinel, got %r" % (result,))
    check("BACK at root returns BACK", back_exits)

    os.listdir = _real_listdir
    os.stat = _real_stat
    print("\n%d passed, %d failed" % (passed, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(run())

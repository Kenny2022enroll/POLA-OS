import time

from core.app import App
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT
from ui.dialog import Dialog
from ui.label import Label
from ui.theme import Theme
from ui.window import Window

PRESETS = (("10s", 10), ("30s", 30), ("1m", 60), ("2m", 120),
           ("5m", 300), ("10m", 600))
DEFAULT_PRESET = 2

SETUP, RUNNING, PAUSED, DONE, ASK = 0, 1, 2, 3, 4

# Session state lives in ``context.session["timer"]`` rather than a
# module-level dict, because core.app.App.on_leave() unloads this module
# from sys.modules on exit and a module global would be collected with
# it. The SystemContext survives the whole boot, so the countdown can be
# offered back to the user on the next launch. It is intentionally not
# written to flash: a timer should not survive a power cycle.
SESSION_KEY = "timer"


def _fmt(seconds):
    return "%d:%02d" % (seconds // 60, seconds % 60)


def _get_session(context):
    if context is None:
        return {"remaining_ms": 0, "preset_index": DEFAULT_PRESET,
                "active": False}
    store = getattr(context, "session", None)
    if store is None:
        return {"remaining_ms": 0, "preset_index": DEFAULT_PRESET,
                "active": False}
    session = store.get(SESSION_KEY)
    if session is None:
        session = {"remaining_ms": 0, "preset_index": DEFAULT_PRESET,
                   "active": False}
        store[SESSION_KEY] = session
    return session


def _save_session(context, remaining_ms, preset_index, active):
    session = _get_session(context)
    session["remaining_ms"] = remaining_ms
    session["preset_index"] = preset_index
    session["active"] = active


def _clear_session(context):
    session = _get_session(context)
    session["remaining_ms"] = 0
    session["preset_index"] = DEFAULT_PRESET
    session["active"] = False


class Timer(App):
    """Countdown timer with cross-launch session persistence.

    SETUP   O/N pick a preset, T+H starts
    RUNNING T+H pauses
    PAUSED  T+H resumes, N resets to preset picker
    DONE    "Done!" blinks, T+H or N returns to preset picker
    ASK     "Continue?" dialog shown on reopen when a paused session
            exists; T+H on Yes restores it, No discards and shows SETUP

    Leaving the app (P+Y) while RUNNING auto-pauses and stores the
    remaining milliseconds in a module-level session record. Timing is
    anchored to ``time.ticks_ms()`` / ``ticks_add`` / ``ticks_diff`` so
    the countdown does not drift with frame rate, and no high-precision
    update loop runs while the app is in the background.
    """

    name = "Timer"
    BLINK_MS = 500

    def open(self):
        self.window = Window()
        self.title = Label("Timer", 45, Theme.TITLE_Y)
        self.number = Label("1:00", 45, Theme.CONTENT_Y + 8)
        self.hint = Label("", 4, Theme.FOOTER_Y)
        self.window.add(self.title)
        self.window.add(self.number)
        self.window.add(self.hint)
        self.dialog = None
        self.end_at = 0
        self.remaining_ms = 0
        self.last_value = None
        self._blink_ms = 0
        self._blink_on = True
        # Decide the entry state: resume prompt, or fresh setup.
        session = _get_session(self.context)
        if session["active"] and session["remaining_ms"] > 0:
            self.state = ASK
            self.preset_index = session["preset_index"]
            self.remaining_ms = session["remaining_ms"]
            self.dialog = Dialog("Continue?", _fmt(self.remaining_ms // 1000),
                                 ["No", "Yes"])
        else:
            self.state = SETUP
            self.preset_index = session["preset_index"]
            self.remaining_ms = 0
        self._sync()

    def _sync(self):
        if self.state == SETUP:
            self.number.text = _fmt(PRESETS[self.preset_index][1])
            self.hint.text = "O/N pick T+H run"
        elif self.state == RUNNING:
            self.hint.text = "T+H pause"
        elif self.state == PAUSED:
            self.hint.text = "T+H run N reset"
        elif self.state == ASK:
            self.hint.text = "T+H pick"
        else:
            self.number.text = "Done!"
            self.hint.text = "T+H/N reset"
        self.number.visible = True
        self._blink_ms = 0
        self._blink_on = True

    # --- lifecycle: persist on exit ---

    def on_leave(self):
        # Fold RUNNING into PAUSED so the background never ticks, and
        # store the remainder for the next launch.
        if self.state == RUNNING:
            self.remaining_ms = time.ticks_diff(self.end_at, time.ticks_ms())
            if self.remaining_ms < 0:
                self.remaining_ms = 0
            _save_session(self.context, self.remaining_ms,
                          self.preset_index, True)
        elif self.state == PAUSED:
            _save_session(self.context, self.remaining_ms,
                          self.preset_index, True)
        elif self.state == DONE:
            _clear_session(self.context)
        # SETUP / ASK: leave whatever session record already exists alone
        # so a brief peek at the picker does not erase a saved countdown.
        super().on_leave()

    # --- timing ---

    def _start_running(self, remaining_ms):
        self.end_at = time.ticks_add(time.ticks_ms(), remaining_ms)
        self.remaining_ms = remaining_ms
        self.last_value = None
        self.state = RUNNING
        self._sync()

    def update(self, delta_ms=0):
        if self.state == RUNNING:
            ms = time.ticks_diff(self.end_at, time.ticks_ms())
            if ms <= 0:
                self.state = DONE
                _clear_session(self.context)
                self._sync()
                # Let the control centre know even if the user has left
                # this page by the time they check (import is lazy so
                # the notification module stays out of RAM until used).
                try:
                    from apps.controlcenter import notify
                    notify("Timer done")
                except Exception:
                    pass
                return True
            seconds = (ms + 999) // 1000
            value = _fmt(seconds)
            if value != self.last_value:
                self.number.text = value
                self.last_value = value
                self.window.update(delta_ms)
                return (40, Theme.CONTENT_Y + 8, 88, 18)
            return False
        if self.state == DONE:
            self._blink_ms += delta_ms
            if self._blink_ms >= self.BLINK_MS:
                self._blink_ms -= self.BLINK_MS
                self._blink_on = not self._blink_on
                self.number.visible = self._blink_on
                return True
            return False
        # SETUP / PAUSED / ASK: nothing animates, no high-precision work.
        return False

    # --- events ---

    def on_event(self, event):
        if self.state == ASK:
            return self._on_event_ask(event)
        if event.type == BACK:
            return BACK
        if self.state == SETUP:
            if event.type == NAV_NEXT:
                self.preset_index = (self.preset_index + 1) % len(PRESETS)
                self._sync()
                return True
            if event.type == NAV_PREVIOUS:
                self.preset_index = (self.preset_index - 1) % len(PRESETS)
                self._sync()
                return True
            if event.type == SELECT:
                total = PRESETS[self.preset_index][1] * 1000
                _save_session(self.context, total, self.preset_index, True)
                self._start_running(total)
                return True
        elif self.state == RUNNING:
            if event.type == SELECT:
                self.remaining_ms = time.ticks_diff(
                    self.end_at, time.ticks_ms())
                if self.remaining_ms < 0:
                    self.remaining_ms = 0
                self.state = PAUSED
                _save_session(self.context, self.remaining_ms,
                              self.preset_index, True)
                self._sync()
                return True
        elif self.state == PAUSED:
            if event.type == SELECT:
                self._start_running(self.remaining_ms)
                _save_session(self.context, self.remaining_ms,
                              self.preset_index, True)
                return True
            if event.type == NAV_NEXT:
                self.state = SETUP
                _clear_session(self.context)
                self._sync()
                return True
        elif self.state == DONE:
            if event.type in (SELECT, NAV_NEXT, NAV_PREVIOUS):
                self.state = SETUP
                _clear_session(self.context)
                self._sync()
                return True
        return None

    def _on_event_ask(self, event):
        dialog = self.dialog
        if dialog is None:
            self.state = SETUP
            self._sync()
            return True
        if event.type == BACK:
            # Treat BACK as "No" so the user can bail out of the prompt.
            _clear_session(self.context)
            self.dialog = None
            self.state = SETUP
            self.preset_index = DEFAULT_PRESET
            self._sync()
            return True
        if event.type == NAV_NEXT:
            dialog.next()
            return True
        if event.type == NAV_PREVIOUS:
            dialog.previous()
            return True
        if event.type == SELECT:
            if dialog.selected() == "Yes":
                self.dialog = None
                self._start_running(self.remaining_ms)
                _save_session(self.context, self.remaining_ms,
                              self.preset_index, True)
            else:
                _clear_session(self.context)
                self.dialog = None
                self.state = SETUP
                self.preset_index = DEFAULT_PRESET
                self._sync()
            return True
        return None

    # --- drawing ---

    def draw(self, display):
        if self.dialog is not None:
            self.dialog.draw(display)
            return
        self.window.draw(display)

    def draw_dirty(self, display, regions):
        self.number.draw(display)


APP_CLASS = Timer

import os

from core.page import Page
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT, GLOBAL_AB

try:
    import ujson as json
except ImportError:
    import json

# Quick-control rows. Sound was removed system-wide (no speaker driver
# is wired up). Night is the full-screen invert toggle; Clear msgs
# empties the (persisted) notification history.
ROWS = ("Auto-brt", "Bright", "Night", "Clear msgs")
BRIGHT_STEPS = (25, 50, 80, 100)

TITLE_Y = 1
ROW_Y0 = 10
ROW_PITCH = 8
SEP_Y = 43
MSG_Y0 = 45
MSG_PITCH = 9
VISIBLE_MSGS = 2

# Module-level notification history shared with the kernel and apps.
# A plain list avoids a service object on the embedded target; producers
# call notify(), the control centre renders the most recent entries.
# The list is mirrored to flash (NOTIF_PATH) so the history survives a
# reboot — the module is re-imported fresh each boot, so without the
# file the ring would always start empty.
NOTIFICATIONS = []
MAX_NOTIFICATIONS = 8
NOTIF_PATH = "data/notifications.json"
_loaded = False


def _ensure_loaded():
    global _loaded
    if _loaded:
        return
    _loaded = True
    try:
        with open(NOTIF_PATH, "r") as stream:
            data = json.load(stream)
        if isinstance(data, list):
            for msg in data[-MAX_NOTIFICATIONS:]:
                NOTIFICATIONS.append(str(msg)[:32])
    except Exception:
        pass


def _save():
    # Atomic write so a power cut mid-save cannot leave a corrupt file.
    try:
        tmp = NOTIF_PATH + ".tmp"
        with open(tmp, "w") as stream:
            json.dump(NOTIFICATIONS, stream)
        os.rename(tmp, NOTIF_PATH)
    except Exception:
        pass


def notify(message):
    """Append a system/app notification (bounded ring, oldest dropped)."""
    _ensure_loaded()
    try:
        NOTIFICATIONS.append(str(message)[:32])
    except Exception:
        return
    while len(NOTIFICATIONS) > MAX_NOTIFICATIONS:
        del NOTIFICATIONS[0]
    _save()


def clear_notifications():
    _ensure_loaded()
    while NOTIFICATIONS:
        NOTIFICATIONS.pop()
    _save()


def history():
    """Return the persisted notification list (oldest first)."""
    _ensure_loaded()
    return NOTIFICATIONS


class ControlCenter(Page):
    """Notification / control centre overlay.

    Opened globally by the A+B chord from any page; A+B or P+Y closes
    it. O/N move between the quick-control rows, T+H activates:

      Auto-brt   toggle ambient-light driven contrast
      Bright     cycle the manual level (only when Auto-brt is off)
      Night      toggle full-screen invert (night theme)
      Clear msgs empty the notification history (also clears flash)

    The bottom half renders the most recent notifications pushed by the
    kernel (crash reports) and apps (WiFi connect, NTP sync, timer
    done, ...). The history is loaded from flash on first access so it
    survives a reboot.
    """

    name = "ControlCenter"

    def __init__(self, context):
        super().__init__()
        self.context = context
        self.index = 0

    def open(self):
        self.index = 0
        _ensure_loaded()

    # --- config helpers ---

    def _config(self):
        return getattr(self.context, "config", None) if self.context else None

    def _auto_on(self):
        config = self._config()
        return bool(config.get("auto_brightness", True)) if config else True

    def _brightness(self):
        config = self._config()
        return config.get("brightness", 80) if config else 80

    def _night_on(self):
        config = self._config()
        return bool(config.get("night_theme", False)) if config else False

    def _apply_manual_brightness(self):
        level = self._brightness()
        power = getattr(self.context, "power", None)
        display = getattr(self.context, "display", None)
        if power:
            power.set_brightness(level)
        if display:
            display.set_brightness(level)

    def _apply_night(self, on):
        display = getattr(self.context, "display", None)
        if display is not None:
            try:
                return display.set_invert(on)
            except Exception:
                return False
        return False

    # --- rows ---

    def _row_text(self, i):
        label = ROWS[i]
        if i == 0:
            value = "on" if self._auto_on() else "off"
        elif i == 1:
            value = ("%d%%" % self._brightness()) if not self._auto_on() else "auto"
        elif i == 2:
            value = "on" if self._night_on() else "off"
        else:
            value = "(%d)" % len(NOTIFICATIONS)
        prefix = ">" if i == self.index else " "
        return "%s%-9s %s" % (prefix, label, value)

    def _activate(self):
        config = self._config()
        row = ROWS[self.index]
        if row == "Clear msgs":
            clear_notifications()
            return
        if row == "Night":
            new_value = not self._night_on()
            if config is not None:
                config.set("night_theme", new_value)
            self._apply_night(new_value)
            return
        if config is None:
            return
        if row == "Auto-brt":
            new_value = not self._auto_on()
            config.set("auto_brightness", new_value)
            if not new_value:
                self._apply_manual_brightness()
        elif row == "Bright":
            if self._auto_on():
                return
            steps = BRIGHT_STEPS
            try:
                idx = steps.index(self._brightness())
            except ValueError:
                idx = 2
            config.set("brightness", steps[(idx + 1) % len(steps)])
            self._apply_manual_brightness()

    # --- events ---

    def on_event(self, event):
        # A+B again or P+Y dismisses the overlay.
        if event.type in (BACK, GLOBAL_AB):
            return BACK
        if event.type == NAV_NEXT:
            self.index = (self.index + 1) % len(ROWS)
            return True
        if event.type == NAV_PREVIOUS:
            self.index = (self.index - 1) % len(ROWS)
            return True
        if event.type == SELECT:
            self._activate()
            return True
        return None

    def update(self, delta_ms=0):
        return False

    # --- drawing ---

    def draw(self, display):
        _ensure_loaded()
        display.text_small("Control Ctr", 0, TITLE_Y)
        for i in range(len(ROWS)):
            display.text_small(self._row_text(i), 0, ROW_Y0 + i * ROW_PITCH)
        display.hline(0, SEP_Y, 128, 1)
        if not NOTIFICATIONS:
            display.text_small("(no messages)", 0, MSG_Y0)
        else:
            # Most recent first.
            count = len(NOTIFICATIONS)
            for k in range(VISIBLE_MSGS):
                idx = count - 1 - k
                if idx < 0:
                    break
                msg = NOTIFICATIONS[idx]
                if len(msg) > 21:
                    msg = msg[:21]
                display.text_small(msg, 0, MSG_Y0 + k * MSG_PITCH)

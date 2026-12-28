from core.app import App
from core.event import SELECT, BACK, NAV_NEXT, NAV_PREVIOUS
from ui.selector import Selector

SLEEP_OPTIONS = ["off", "30s", "60s"]
AUTO_BRIGHT_OPTIONS = ["on", "off"]
BRIGHT_OPTIONS = ["25", "50", "80", "100"]
BRIGHT_VALUES = [25, 50, 80, 100]
# Timezone offset (hours east of UTC). NTP sets the clock to UTC and
# MicroPython has no tz database, so the offset is applied in software
# by ClockService. Cycling the list is the cheapest UI for a rarely
# changed value; default is +8 (Asia/Shanghai).
TZ_VALUES = list(range(-12, 15))
TZ_OPTIONS = ["UTC%+d" % h for h in TZ_VALUES]

# Rows are rendered with the 8px framebuf font (text_small) so all
# settings fit between the status strip and the footer without
# overlapping. Layout (8px glyphs, 0-63 screen):
#   title  y=2   -> 2-10
#   row0   y=13  -> 13-21   Auto-brt
#   row1   y=22  -> 22-30   Bright
#   row2   y=31  -> 31-39   Sleep
#   row3   y=40  -> 40-48   TZ
#   hint   y=54  -> 54-62
ROW_Y0 = 13
ROW_PITCH = 9
TITLE_Y = 2
HINT_Y = 54


class Settings(App):
    """Configuration page.

    O/N move between rows, T+H cycles the highlighted value and saves
    immediately, P+Y leaves. The Bright row is only editable while
    Auto-bright is off; when the light sensor drives the display the
    manual value is marked with a trailing '*' so the user is not
    confused by a knob that has no effect. The old Sound row was
    removed together with the sound_enabled config key (no speaker
    driver is wired up in this firmware).
    """

    name = "Settings"

    def __init__(self):
        super().__init__()
        self.index = 0
        self.selectors = []

    def open(self):
        config = self.context.config if self.context else None
        timeout = config.get("sleep_timeout", 60) if config else 60
        auto = config.get("auto_brightness", True) if config else True
        bright = config.get("brightness", 80) if config else 80
        tz = config.get("tz_hours", 8) if config else 8
        try:
            bright_idx = BRIGHT_VALUES.index(bright)
        except ValueError:
            bright_idx = 2
        try:
            tz_idx = TZ_VALUES.index(tz)
        except ValueError:
            tz_idx = TZ_VALUES.index(8)
        self.selectors = [
            Selector("Auto-brt", AUTO_BRIGHT_OPTIONS, 0 if auto else 1),
            Selector("Bright", BRIGHT_OPTIONS, bright_idx),
            Selector("Sleep", SLEEP_OPTIONS,
                     {0: 0, 30: 1, 60: 2}.get(timeout, 2)),
            Selector("TZ", TZ_OPTIONS, tz_idx),
        ]
        self.index = 0

    def _auto_on(self):
        return self.selectors and self.selectors[0].value == "on"

    def _change_value(self, direction):
        if not self.selectors:
            return
        # The manual Bright row is read-only while auto-brightness is on.
        if self.index == 1 and self._auto_on():
            return
        selector = self.selectors[self.index]
        if direction > 0:
            selector.next()
        else:
            selector.previous()

    def _save(self):
        if not self.context or not self.selectors:
            return
        auto, bright, sleep, tz = [item.value for item in self.selectors]
        timeout = {"off": 0, "30s": 30, "60s": 60}[sleep]
        try:
            bright_pct = BRIGHT_VALUES[BRIGHT_OPTIONS.index(bright)]
        except ValueError:
            bright_pct = 80
        try:
            tz_hours = TZ_VALUES[TZ_OPTIONS.index(tz)]
        except ValueError:
            tz_hours = 8
        self.context.config.update({
            "auto_brightness": auto == "on",
            "brightness": bright_pct,
            "sleep_timeout": timeout,
            "tz_hours": tz_hours,
        })
        # Apply the timezone immediately so the status-bar clock updates
        # without leaving the page (NTP-synced UTC + this offset).
        clock = getattr(self.context, "clock", None)
        if clock is not None:
            try:
                clock.set_tz_hours(tz_hours)
            except Exception:
                pass
        # Apply the manual level immediately when auto is off so the
        # user sees the effect of their change without leaving the page.
        if auto != "on" and self.context.display:
            self.context.power.set_brightness(bright_pct)
            self.context.display.set_brightness(bright_pct)

    def on_event(self, event):
        if event.type == BACK:
            return BACK
        if not self.selectors:
            return None
        if event.type == NAV_NEXT:
            self.index = (self.index + 1) % len(self.selectors)
        elif event.type == NAV_PREVIOUS:
            self.index = (self.index - 1) % len(self.selectors)
        elif event.type == SELECT:
            self._change_value(1)
            self._save()
        else:
            return None
        return True

    def update(self, delta_ms=0):
        return False

    def draw(self, display):
        display.text_small("Settings", 0, TITLE_Y)
        for i, selector in enumerate(self.selectors):
            y = ROW_Y0 + i * ROW_PITCH
            label = selector.label
            # Mark the manual brightness row as slave to auto-brightness.
            if i == 1 and self._auto_on():
                label = label + "*"
            prefix = ">" if i == self.index else " "
            display.text_small("%s%-9s %s" % (prefix, label, selector.value),
                               0, y)
        display.text_small("O/N sel T+H edit P+Y back", 0, HINT_Y)


APP_CLASS = Settings

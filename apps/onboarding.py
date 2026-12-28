from core.page import Page
from core.event import SELECT, BACK, NAV_NEXT, NAV_PREVIOUS

# Onboarding copy: each page is (title, [body lines]). Rendered with the
# 8px font so several lines fit without the 16px DispChar overlap.
PAGES = (
    ("Welcome", [
        "POLA-OS",
        "mPython desktop",
        "",
        "A quick guide",
    ]),
    ("Browse", [
        "Slide finger",
        "across pads",
        "= switch app",
        "hold T+H open",
    ]),
    ("Navigate", [
        "P+Y = back",
        "O / N = move",
        "T+H = select",
        "(inside apps)",
    ]),
    ("More", [
        "A+B buttons",
        "= control ctr",
        "Hold all six",
        "at boot=safe",
    ]),
    ("Ready", [
        "That's it!",
        "",
        "T+H to start",
        "P+Y to skip",
    ]),
)

TITLE_Y = 2
BODY_Y0 = 14
BODY_PITCH = 10
HINT_Y = 56


class Onboarding(Page):
    """First-boot guide shown once before the desktop.

    O/N or T+H advance, P+Y skips. Reaching the end (or skipping) marks
    the config flag ``onboarded`` so the guide is not shown again, then
    pops back to Home.
    """

    name = "Welcome"

    def __init__(self, context):
        super().__init__()
        self.context = context
        self.page = 0

    def _finish(self):
        config = getattr(self.context, "config", None)
        if config is not None:
            try:
                config.set("onboarded", True)
            except Exception:
                pass
        return BACK

    def on_event(self, event):
        t = event.type
        if t == BACK:
            return self._finish()
        if t in (NAV_NEXT, SELECT):
            if self.page >= len(PAGES) - 1:
                return self._finish()
            self.page += 1
            return True
        if t == NAV_PREVIOUS:
            if self.page > 0:
                self.page -= 1
            return True
        return None

    def update(self, delta_ms=0):
        return False

    def draw(self, display):
        title, body = PAGES[self.page]
        display.text_small(title, 0, TITLE_Y)
        # Underline the title for a bit of structure.
        display.hline(0, TITLE_Y + 9, 128, 1)
        for i, line in enumerate(body):
            if line:
                display.text_small(line, 4, BODY_Y0 + i * BODY_PITCH)
        display.text_small("%d/%d O/N next P+Y skip"
                           % (self.page + 1, len(PAGES)), 0, HINT_Y)

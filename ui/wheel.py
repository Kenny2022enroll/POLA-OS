from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT

# Layout for the 128x64 screen (8px font except the buffer line).
TITLE_Y = 2
BUF_Y = 12
WHEEL_Y = 30
HINT_Y = 46

DEFAULT_CHARS = "abcdefghijklmnopqrstuvwxyz0123456789._-"


class WheelInput:
    """Reusable one-thumb character-wheel text input.

    O/N rotate the wheel, T+H picks the highlighted token, P+Y
    backspaces (and cancels when the buffer is already empty). The
    wheel always ends with two control tokens: ``<-`` (backspace) and
    ``OK`` (commit). Shared by the Network, Notes and other text-entry
    screens so each app pays only a small import instead of
    duplicating the picker.

    ``event(ev)`` returns ``"done"`` when OK was picked (committed text
    is in ``.text``), ``"cancel"`` when the user backed out of an empty
    buffer, else ``None``.
    """

    def __init__(self, title, charset=DEFAULT_CHARS, maxlen=12, initial=""):
        self.title = title
        self.charset = charset
        self.n = len(charset)
        self.maxlen = maxlen
        self.text = initial[:maxlen]
        self.pos = 0

    def token(self, i):
        if i < self.n:
            return self.charset[i]
        return "<-" if i == self.n else "OK"

    def count(self):
        return self.n + 2

    def event(self, ev):
        t = ev.type
        if t == BACK:
            return self._back()
        if t == NAV_NEXT:
            self.pos = (self.pos + 1) % self.count()
            return None
        if t == NAV_PREVIOUS:
            self.pos = (self.pos - 1) % self.count()
            return None
        if t == SELECT:
            tok = self.token(self.pos)
            if tok == "OK":
                return "done"
            if tok == "<-":
                return self._back()
            if len(self.text) < self.maxlen:
                self.text += tok
        return None

    def _back(self):
        if self.text:
            self.text = self.text[:-1]
            return None
        return "cancel"

    def draw(self, display):
        display.text_small(self.title, 0, TITLE_Y)
        buf = self.text
        if len(buf) > 14:
            buf = buf[-14:]
        display.text("[" + buf + "_]", 0, BUF_Y)
        total = self.count()
        slots = []
        for k in range(-2, 3):
            idx = (self.pos + k) % total
            tok = self.token(idx)
            slots.append(tok if idx == self.pos else tok[:1])
        display.text_small(" ".join(slots), 8, WHEEL_Y)
        display.text_small("O/N move T+H pick P+Y del", 0, HINT_Y)

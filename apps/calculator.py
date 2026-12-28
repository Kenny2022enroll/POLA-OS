from core.app import App
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT

# Keypad-ordered wheel: digits, dot, four operators, equals, clear and
# backspace. One wheel + T+H keeps the whole calculator reachable with
# the four semantic keys.
TOKENS = ("7", "8", "9", "/", "4", "5", "6", "*", "1", "2", "3", "-",
          "0", ".", "=", "+", "C", "<-")
N_TOKENS = len(TOKENS)

TITLE_Y = 2
EXPR_Y = 12
VALUE_Y = 22
WHEEL_Y = 44
MAX_ENTRY = 10


def _num(v):
    """Compact number formatting: integers stay integers, floats use %g."""
    try:
        if v == int(v) and -1e12 < v < 1e12:
            return str(int(v))
    except (ValueError, OverflowError):
        pass
    return ("%g" % v)[:12]


class Calculator(App):
    """Chain calculator.

    O/N rotate the token wheel, T+H presses the highlighted key, P+Y
    leaves. Typing a digit after "=" starts a fresh entry; pressing an
    operator chains against the displayed accumulator, matching the
    behaviour of a simple pocket calculator.
    """

    name = "Calc"

    def open(self):
        self._reset()
        self.pos = 0

    def _reset(self):
        self.acc = 0.0
        self.cur = ""
        self.op = None
        self.error = False
        self.just_eq = False

    def _apply(self):
        try:
            b = float(self.cur) if self.cur else None
        except ValueError:
            b = None
        if self.op is None:
            # No pending operator: the typed entry simply becomes the
            # accumulator (first operand of a new expression).
            if b is not None:
                self.acc = b
                self.cur = ""
            return
        a = self.acc
        if b is None:
            b = 0.0
        op = self.op
        if op == "+":
            self.acc = a + b
        elif op == "-":
            self.acc = a - b
        elif op == "*":
            self.acc = a * b
        else:
            if b == 0:
                self.error = True
                return
            self.acc = a / b
        self.op = None
        self.cur = ""

    def _press(self, tok):
        if tok == "C":
            self._reset()
            return
        if self.error:
            return
        if tok == "<-":
            self.cur = self.cur[:-1]
            return
        if tok == "=":
            self._apply()
            if not self.error:
                self.just_eq = True
            return
        if tok in ("+", "-", "*", "/"):
            if self.cur:
                self._apply()
                if self.error:
                    return
            elif self.op is not None and not self.just_eq:
                # Swap the pending operator instead of applying nothing.
                self.op = tok
                return
            self.op = tok
            self.just_eq = False
            return
        # Digit or decimal point.
        if self.just_eq and not self.cur:
            self.acc = 0.0
            self.just_eq = False
        if tok == "." and "." in self.cur:
            return
        if len(self.cur) < MAX_ENTRY:
            self.cur += tok

    def on_event(self, event):
        t = event.type
        if t == BACK:
            return BACK
        if t == NAV_NEXT:
            self.pos = (self.pos + 1) % N_TOKENS
            return True
        if t == NAV_PREVIOUS:
            self.pos = (self.pos - 1) % N_TOKENS
            return True
        if t == SELECT:
            self._press(TOKENS[self.pos])
            return True
        return None

    def update(self, delta_ms=0):
        return False

    def draw(self, display):
        display.text_small("Calc", 0, TITLE_Y)
        if self.error:
            display.text_small("Div by zero  C=clr", 0, EXPR_Y)
            display.text("Error", 0, VALUE_Y)
        else:
            expr = _num(self.acc)
            if self.op:
                expr += " " + self.op
            display.text_small(expr[:15], 0, EXPR_Y)
            value = self.cur if self.cur else _num(self.acc)
            display.text(value[:8], 0, VALUE_Y)
        slots = []
        for k in range(-2, 3):
            idx = (self.pos + k) % N_TOKENS
            tok = TOKENS[idx]
            slots.append(tok if idx == self.pos else tok[:1])
        display.text_small(" ".join(slots), 8, WHEEL_Y)


APP_CLASS = Calculator

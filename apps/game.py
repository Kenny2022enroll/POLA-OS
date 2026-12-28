import os

from core.app import App
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT

PLAYER_Y = 54
PLAYER_W = 10
PLAYER_H = 3
PLAY_TOP = 12
STEP = 8
BLOCK = 4
MAX_BLOCKS = 3
SPAWN_MS = 900
SPEED_BASE = 24
SPEED_STEP = 2
SPEED_MAX = 60
READY, RUN, PAUSED, OVER = 0, 1, 2, 3


def _rand(n):
    """randrange when available, urandom fallback for slim builds."""
    try:
        import random
        return random.randrange(n)
    except Exception:
        try:
            return int.from_bytes(os.urandom(2), "little") % n
        except Exception:
            return 0


class Game(App):
    """Dodge-the-blocks mini game.

    T+H starts / pauses / restarts, O moves the paddle left, N moves it
    right, P+Y leaves. Blocks fall from the top at a speed that grows
    with the score; each block that reaches the bottom scores a point,
    a block that hits the paddle ends the run. All state is a handful
    of pre-allocated lists and integers — no per-frame allocation in
    the hot loop.
    """

    name = "Game"

    def open(self):
        self.state = READY
        self.score = 0
        self.px = 60
        self.speed = SPEED_BASE
        self._acc = 0
        self._spawn_ms = 0
        # [x, y, active]
        self.blocks = [[0, 0, False] for _ in range(MAX_BLOCKS)]
        self._score_text = "0"

    def _reset(self):
        self.score = 0
        self.px = 60
        self.speed = SPEED_BASE
        self._acc = 0
        self._spawn_ms = 0
        for b in self.blocks:
            b[2] = False
        self._score_text = "0"

    def _spawn(self):
        for b in self.blocks:
            if not b[2]:
                b[0] = _rand((128 - BLOCK) // STEP) * STEP
                b[1] = PLAY_TOP
                b[2] = True
                return

    def update(self, delta_ms=0):
        if self.state != RUN:
            return False
        self._spawn_ms += delta_ms
        if self._spawn_ms >= SPAWN_MS:
            self._spawn_ms -= SPAWN_MS
            self._spawn()
        self._acc += self.speed * delta_ms
        dy = self._acc // 1000
        if dy <= 0:
            return True
        self._acc %= 1000
        px0 = self.px
        px1 = px0 + PLAYER_W
        moved = False
        for b in self.blocks:
            if not b[2]:
                continue
            b[1] += dy
            bx0 = b[0]
            bx1 = bx0 + BLOCK
            if b[1] + BLOCK >= PLAYER_Y and bx1 > px0 and bx0 < px1:
                self.state = OVER
                self._score_text = str(self.score)
                return True
            if b[1] > 64:
                b[2] = False
                self.score += 1
                self.speed = min(SPEED_MAX,
                                 SPEED_BASE + self.score * SPEED_STEP)
                self._score_text = str(self.score)
            moved = True
        return True if moved or dy else False

    def on_event(self, event):
        t = event.type
        if t == BACK:
            return BACK
        if t == SELECT:
            if self.state in (READY, OVER):
                self._reset()
                self.state = RUN
            elif self.state == RUN:
                self.state = PAUSED
            else:
                self.state = RUN
            return True
        if t == NAV_PREVIOUS:
            if self.px > 0:
                self.px -= STEP
            return True
        if t == NAV_NEXT:
            if self.px < 128 - PLAYER_W - STEP + 1:
                self.px += STEP
            if self.px > 128 - PLAYER_W:
                self.px = 128 - PLAYER_W
            return True
        return None

    def draw(self, display):
        display.text_small("Score " + self._score_text, 0, 2)
        if self.state == READY:
            display.text_small("Dodge blocks", 0, 24)
            display.text_small("T+H start", 0, 36)
            display.text_small("O/N move P+Y quit", 0, 46)
        elif self.state == OVER:
            display.text_small("Game over", 0, 24)
            display.text_small("T+H retry", 0, 36)
        elif self.state == PAUSED:
            display.text_small("Paused T+H run", 0, 24)
        if self.state in (RUN, PAUSED, OVER):
            display.fill_rect(self.px, PLAYER_Y, PLAYER_W, PLAYER_H, 1)
            for b in self.blocks:
                if b[2]:
                    display.fill_rect(b[0], b[1], BLOCK, BLOCK, 1)


APP_CLASS = Game

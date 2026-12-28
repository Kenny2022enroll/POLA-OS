class Event:
    def __init__(self, event_type, value=None):
        self.type = event_type
        self.value = value

SELECT = "select"
BACK = "back"
NAV_NEXT = "nav_next"
NAV_PREVIOUS = "nav_previous"
# Slide gestures across adjacent golden fingers. Emitted by the Input
# driver when the user sweeps from one pad to a neighbour; the desktop
# listens to these instead of the O/N click events.
SLIDE_NEXT = "slide_next"
SLIDE_PREVIOUS = "slide_previous"
# Emitted when the T+H chord has been held continuously for
# SELECT_HOLD_MS. The desktop opens apps on this event instead of the
# instant SELECT, so a quick slide pass over T/H cannot accidentally
# launch anything. In-app confirms keep using the instant SELECT.
SELECT_HOLD = "select_hold"
# Global A+B chord: opens the notification / control centre overlay.
GLOBAL_AB = "global_ab"
# P+Y held continuously for GRID_HOLD_MS. On the desktop this switches
# the Cover Flow carousel to a tiled 2x4 icon grid (a fast picker for
# when many apps are installed). The matching PY_RELEASE is emitted once
# when the chord is let go, which restores the carousel.
PY_HOLD = "py_hold"
PY_RELEASE = "py_release"


class EventManager:
    """Small fixed-size FIFO without list shifting on every event.

    Input produces at most a couple of one-shot events per frame, so a
    shallow queue is enough; the oldest event is dropped on overflow.
    """

    def __init__(self, max_size=8):
        self.max_size = max_size
        self.buffer = [None] * max_size
        self.head = 0
        self.tail = 0
        self.size = 0

    def emit(self, event):
        # Drop the oldest event when input temporarily outpaces the kernel.
        if self.size == self.max_size:
            self.head = (self.head + 1) % self.max_size
            self.size -= 1
        self.buffer[self.tail] = event
        self.tail = (self.tail + 1) % self.max_size
        self.size += 1

    def poll(self):
        if self.size == 0:
            return None
        event = self.buffer[self.head]
        self.buffer[self.head] = None
        self.head = (self.head + 1) % self.max_size
        self.size -= 1
        return event

    def clear(self):
        buf = self.buffer
        for i in range(self.max_size):
            buf[i] = None
        self.head = 0
        self.tail = 0
        self.size = 0

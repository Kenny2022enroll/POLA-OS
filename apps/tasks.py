from core.app import App
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT

TITLE_Y = 2
ROW_Y0 = 12
ROW_PITCH = 9
HINT_Y = 55
MAX_ROWS = 4


class Tasks(App):
    """Most-recently-used app switcher.

    Home records every launch into ``context.session["tasks"]``
    (registry indices, MRU first, capped at 4). This page lists those
    names; T+H re-launches the highlighted app on top of the switcher
    (P+Y then returns here), P+Y goes back to the desktop. Launch
    failures are swallowed silently — a task whose module can no
    longer be imported simply does not open.
    """

    name = "Tasks"

    def open(self):
        self.items = []
        self.index = 0
        store = getattr(self.context, "session", None) if self.context else None
        if store:
            tasks = store.get("tasks")
            if tasks:
                self.items = list(tasks)[:MAX_ROWS]

    def _name(self, i):
        try:
            info = self.context.app_manager.apps[self.items[i]]
            return info.name or "?"
        except Exception:
            return "?"

    def _launch(self):
        ctx = self.context
        am = getattr(ctx, "app_manager", None)
        nav = getattr(ctx, "navigation", None)
        if am is None or nav is None or not self.items:
            return
        idx = self.items[self.index]
        try:
            page = am.create(idx, ctx)
        except Exception:
            return
        nav.push(page)

    def on_event(self, event):
        t = event.type
        if t == BACK:
            return BACK
        if not self.items:
            return None
        if t == NAV_NEXT:
            self.index = (self.index + 1) % len(self.items)
            return True
        if t == NAV_PREVIOUS:
            self.index = (self.index - 1) % len(self.items)
            return True
        if t == SELECT:
            self._launch()
            return True
        return None

    def update(self, delta_ms=0):
        return False

    def draw(self, display):
        display.text_small("Tasks", 0, TITLE_Y)
        if not self.items:
            display.text_small("(no recent apps)", 0, ROW_Y0)
            display.text_small("open one first", 0, ROW_Y0 + ROW_PITCH)
        else:
            for i in range(len(self.items)):
                prefix = ">" if i == self.index else " "
                display.text_small("%s%d %s" % (prefix, i + 1,
                                                self._name(i)[:16]),
                                   0, ROW_Y0 + i * ROW_PITCH)
        display.text_small("T+H open P+Y back", 0, HINT_Y)


APP_CLASS = Tasks

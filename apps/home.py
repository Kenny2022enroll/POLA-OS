from core.page import Page
from core.event import (SELECT_HOLD, SLIDE_NEXT, SLIDE_PREVIOUS,
                        PY_HOLD, PY_RELEASE)
from ui.theme import Theme
from ui.coverflow import CoverFlow
from ui.appgrid import AppGrid

# Most-recently-used launch history kept for the Tasks switcher. Lives
# in context.session (survives app module unload, not a power cycle).
TASKS_KEY = "tasks"
TASKS_MAX = 4


class Home(Page):
    """System desktop: a Cover Flow carousel of registered apps, plus a
    held-P+Y tiled 2x4 grid for fast picking when many apps exist.

    Normal mode
    -----------
    Slide gestures across the golden fingers (SLIDE_NEXT / SLIDE_PREVIOUS)
    move the carousel; the legacy O/N click events are ignored so a tap
    cannot move it. T+H held ~500 ms (SELECT_HOLD) launches the selected
    app; the instant SELECT is ignored so a slide sweeping over T/H
    cannot launch anything by accident.

    Grid mode
    ---------
    Holding P+Y for ~400 ms (PY_HOLD) tiles up to 8 icons in a 2x4 grid.
    While P+Y stays held, sliding the other four fingers (T/H/O/N) moves
    the highlight cell-by-cell (wrapping and paging through every app),
    and T+H held launches it. Letting go of P+Y (PY_RELEASE) restores
    Cover Flow, jumped to the highlighted app so the two views stay in
    sync. Grid mode is purely a faster picker — nothing is persisted.
    """

    name = "Home"

    def __init__(self, app_manager, navigation, context):
        super().__init__()
        self.app_manager = app_manager
        self.navigation = navigation
        self.context = context
        self.coverflow = None
        self._last_index = 0
        self.grid = None
        self.grid_mode = False

    def open(self):
        flow = CoverFlow(self.app_manager.get_apps())
        index = self._last_index
        if index >= flow.count():
            index = max(0, flow.count() - 1)
        flow.target = index * 1024
        flow.pos = flow.target
        self.coverflow = flow

    def _record_task(self, index):
        """Remember the launch in the MRU list (registry indices)."""
        try:
            info = self.app_manager.apps[index]
            if (getattr(info, "name", "") or "") == "Tasks":
                return  # the switcher itself is not a task
        except Exception:
            return
        store = getattr(self.context, "session", None)
        if store is None:
            return
        tasks = store.get(TASKS_KEY)
        if tasks is None:
            tasks = []
            store[TASKS_KEY] = tasks
        for i in range(len(tasks)):
            if tasks[i] == index:
                del tasks[i]
                break
        tasks.insert(0, index)
        while len(tasks) > TASKS_MAX:
            tasks.pop()

    def _launch(self, index):
        """Create and push the app page, surfacing launch failures."""
        try:
            page = self.app_manager.create(index, self.context)
        except Exception as exc:
            # Surface launch failures (e.g. a module that cannot be
            # imported because the heap is too small) instead of silently
            # doing nothing — otherwise the user just sees the desktop
            # ignore their T+H press. The error page names the app and
            # the exception so it is diagnosable on-device.
            from core.error_page import ErrorPage
            info = self.app_manager.apps[index]
            self.navigation.push(
                ErrorPage(getattr(info, "name", "App") or "App", exc))
            return
        self._record_task(index)
        self.navigation.push(page)

    # --- grid mode transitions ---

    def _enter_grid(self):
        apps = self.app_manager.get_apps()
        if not apps:
            return
        grid = AppGrid(apps)
        start = self._last_index
        if self.coverflow is not None:
            start = self.coverflow.selected()
        grid.set_index(start)
        self.grid = grid
        self.grid_mode = True
        self.invalidate()

    def _exit_grid(self):
        if not self.grid_mode:
            return
        index = self.grid.selected() if self.grid is not None else self._last_index
        self.grid_mode = False
        self.grid = None
        self._last_index = index
        # Keep Cover Flow in sync so releasing P+Y lands on the same app.
        if self.coverflow is not None:
            self.coverflow.target = index * 1024
            self.coverflow.pos = self.coverflow.target
        self.invalidate()

    def on_event(self, event):
        t = event.type
        # Grid mode: P+Y is held, the other four fingers pick and open.
        if self.grid_mode:
            if t == PY_RELEASE:
                self._exit_grid()
                return
            if t in (SLIDE_NEXT,):
                self.grid.next()
                self.invalidate()
                return
            if t in (SLIDE_PREVIOUS,):
                self.grid.previous()
                self.invalidate()
                return
            if t == SELECT_HOLD:
                index = self.grid.selected()
                self._last_index = index
                # Leaving grid mode before launch so returning to the
                # desktop shows Cover Flow (restored to this index).
                self.grid_mode = False
                self.grid = None
                self._launch(index)
                return
            # Instant SELECT / BACK are ignored while the grid is up:
            # SELECT fires spuriously mid-slide and P+Y is the mode key.
            return

        # Normal Cover Flow mode.
        if t == PY_HOLD:
            self._enter_grid()
            return
        flow = self.coverflow
        if flow is None or flow.count() == 0:
            return
        if t == SLIDE_NEXT:
            flow.next()
        elif t == SLIDE_PREVIOUS:
            flow.previous()
        elif t == SELECT_HOLD:
            index = flow.selected()
            self._last_index = index
            self._launch(index)

    def on_resume(self):
        # Never resume into grid mode: P+Y is not held on return, so the
        # carousel is the correct view.
        self.grid_mode = False
        self.grid = None
        if self.coverflow is None:
            self.open()
        self.invalidate()

    def update(self, delta_ms=0):
        if self.grid_mode:
            # The grid is static; nothing to animate.
            return False
        if self.coverflow is not None:
            if self.coverflow.update(delta_ms):
                return (0, Theme.STRIP_HEIGHT, Theme.SCREEN_WIDTH,
                        Theme.SCREEN_HEIGHT - Theme.STRIP_HEIGHT)
        return False

    def draw(self, display):
        if self.grid_mode and self.grid is not None:
            self.grid.draw(display)
        elif self.coverflow is not None:
            self.coverflow.draw(display)

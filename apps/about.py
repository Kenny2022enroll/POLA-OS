import gc
import time

from core.app import App
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT

# Bump this whenever the release is tagged. Exposed to the About page
# and to the notification / control centre overlay.
POLA_VERSION = "0.3.0"
POLA_BUILD = "Takla_rc3_beta"

PAGE_ROWS = 4
# 8px framebuf font layout so four content lines fit without the
# overlap a 16px DispChar would cause at this pitch.
TITLE_Y = 2
ROW_Y0 = 13
ROW_PITCH = 10
HINT_Y = 55
REFRESH_MS = 1000


def _fmt_kb(value_bytes):
    return "%dK" % (value_bytes // 1024)


class About(App):
    """System information page.

    Paginated read-out of the firmware identity, runtime memory and
    uptime, rendered with the 8px font so all four lines of a page are
    legible at once. O/N flip pages, T+H also advances, P+Y leaves. The
    heap and uptime figures refresh once per second while the page is
    open.
    """

    name = "About"

    def open(self):
        self.page = 0
        self._boot_ms = time.ticks_ms()
        self._tick = 0
        self._pages = []
        self._refresh_pages()

    # --- data collection ---

    @staticmethod
    def _mp_version():
        try:
            import sys
            impl = sys.implementation
            name = getattr(impl, "name", "micropython")
            ver = getattr(impl, "version", (0, 0, 0))
            return "%s %d.%d.%d" % (name, ver[0], ver[1], ver[2])
        except Exception:
            return "unknown"

    @staticmethod
    def _platform():
        try:
            import sys
            return sys.platform or "unknown"
        except Exception:
            return "unknown"

    @staticmethod
    def _freq_mhz():
        try:
            from machine import freq
            return freq() // 1000000
        except Exception:
            return None

    @staticmethod
    def _heap():
        try:
            gc.collect()
            free = gc.mem_free()
            alloc = gc.mem_alloc()
            return free, alloc
        except Exception:
            return None, None

    def _uptime(self):
        seconds = time.ticks_diff(time.ticks_ms(), self._boot_ms) // 1000
        if seconds < 0:
            seconds = 0
        hours = seconds // 3600
        minutes = (seconds % 3600) // 60
        secs = seconds % 60
        if hours:
            return "%dh%02dm" % (hours, minutes)
        return "%dm%02ds" % (minutes, secs)

    def _refresh_pages(self):
        free, alloc = self._heap()
        freq = self._freq_mhz()
        pages = []
        pages.append([
            "POLA-OS",
            "Ver " + POLA_VERSION,
            "Build " + POLA_BUILD[:10],
            "",
        ])
        pages.append([
            "Runtime",
            self._mp_version()[:16],
            "Plat " + self._platform()[:11],
            ("CPU %dMHz" % freq) if freq else "CPU n/a",
        ])
        pages.append([
            "Memory",
            ("Free " + _fmt_kb(free)) if free is not None else "Free n/a",
            ("Used " + _fmt_kb(alloc)) if alloc is not None else "Used n/a",
            ("Total " + _fmt_kb(free + alloc)
             if free is not None and alloc is not None else "Total n/a"),
        ])
        pages.append([
            "Session",
            "Up " + self._uptime(),
            "Mode " + ("safe" if self._safe() else "normal"),
            "",
        ])
        self._pages = pages

    def _safe(self):
        ctx = self.context
        return bool(getattr(ctx, "safe_mode", False)) if ctx else False

    # --- events ---

    def on_event(self, event):
        if event.type == BACK:
            return BACK
        if event.type == NAV_NEXT or event.type == SELECT:
            self._refresh_pages()
            self.page = (self.page + 1) % len(self._pages)
            return True
        if event.type == NAV_PREVIOUS:
            self._refresh_pages()
            self.page = (self.page - 1) % len(self._pages)
            return True
        return None

    def update(self, delta_ms=0):
        # Refresh the uptime / heap figures once a second so the page
        # feels alive without re-reading the heap every frame.
        self._tick += delta_ms
        if self._tick >= REFRESH_MS:
            self._tick = 0
            self._refresh_pages()
            return True
        return False

    # --- drawing ---

    def draw(self, display):
        display.text_small("About", 0, TITLE_Y)
        if self.page < len(self._pages):
            rows = self._pages[self.page]
            for i in range(PAGE_ROWS):
                text = rows[i] if i < len(rows) else ""
                if text:
                    display.text_small(text, 4, ROW_Y0 + i * ROW_PITCH)
        display.text_small("O/N page %d/%d" % (self.page + 1, len(self._pages)),
                           0, HINT_Y)


APP_CLASS = About

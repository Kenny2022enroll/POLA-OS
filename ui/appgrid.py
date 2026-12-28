from ui.icons import get_icon, ICON_SIZE

# 2x4 tiled icon grid shown on the desktop while P+Y is held. It is a
# fast picker for when many apps are installed and Cover Flow scrolling
# one-by-one gets tedious. Only 8 cells fit on the 128x64 panel below
# the 10px status strip, so more than 8 apps page horizontally; the
# selection wraps across the whole app list and the page follows it.
COLS = 4
ROWS = 2
PER_PAGE = COLS * ROWS          # 8
CELL_W = 32                     # 4 * 32 = 128
CELL_H = 27                     # 2 * 27 = 54 (strip 10 + 54 = 64)
GRID_TOP = 10                   # just below the status strip
GRID_LEFT = 0
ICON_PAD = 1                    # vertical pad inside a cell


class AppGrid:
    """Tiled app picker. ``items`` is the list of AppInfo entries."""

    def __init__(self, items):
        self.items = list(items)
        self.index = 0

    def count(self):
        return len(self.items)

    def selected(self):
        n = len(self.items)
        if n == 0:
            return 0
        if self.index < 0:
            self.index = 0
        elif self.index >= n:
            self.index = n - 1
        return self.index

    def set_index(self, i):
        n = len(self.items)
        if n == 0:
            self.index = 0
            return
        self.index = i % n

    def next(self):
        n = len(self.items)
        if n:
            self.index = (self.index + 1) % n

    def previous(self):
        n = len(self.items)
        if n:
            self.index = (self.index - 1) % n

    def page(self):
        return self.selected() // PER_PAGE

    def page_count(self):
        n = len(self.items)
        return (n + PER_PAGE - 1) // PER_PAGE if n else 1

    def draw(self, display):
        n = len(self.items)
        if n == 0:
            return
        page = self.page()
        base = page * PER_PAGE
        sel = self.index
        for cell in range(PER_PAGE):
            idx = base + cell
            if idx >= n:
                break
            col = cell % COLS
            row = cell // COLS
            x = GRID_LEFT + col * CELL_W
            y = GRID_TOP + row * CELL_H
            info = self.items[idx]
            data, w, h = get_icon(info.name, info.icon)
            ix = x + (CELL_W - w) // 2
            iy = y + ICON_PAD
            display.blit(data, ix, iy, w, h)
            if idx == sel:
                # Highlight box around the selected cell.
                display.rect(x + 1, y, CELL_W - 2, CELL_H - 1)
        self._draw_pager(display, page)

    def _draw_pager(self, display, page):
        pages = self.page_count()
        if pages <= 1:
            return
        # Small dot indicator along the bottom-right corner.
        for p in range(pages):
            px = 128 - 5 * (pages - p)
            if p == page:
                display.fill_rect(px, 62, 3, 2, 1)
            else:
                display.pixel(px + 1, 62)

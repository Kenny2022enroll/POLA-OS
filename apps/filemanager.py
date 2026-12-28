import os
import time

from core.app import App
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT
from ui.dialog import Dialog
from ui.theme import Theme

LIST_Y = Theme.CONTENT_Y
ROW_H = 12
VIS_ROWS = 3
NAME_CHARS = 10
TAG_CHARS = 5
DIR_MODE = 0x4000

# Paths hidden at the visible root: POLA-OS runtime + firmware files.
HIDDEN_ROOTS = ("apps", "core", "drivers", "plugins", "services",
                "third_party", "ui", "data", "assets", "tests",
                ".trash", ".git", "flash", "lib")
HIDDEN_FILES = ("main.py", "boot.py", "LICENSE", "README.md",
                ".gitignore", ".DS_Store")

TRASH_DIR = "/.trash"
TRASH_KEEP_S = 7 * 24 * 3600

# Character wheel: one position per char, then <- (backspace), then OK.
CHARS = "abcdefghijklmnopqrstuvwxyz0123456789._-"
N_CHARS = len(CHARS)
WHEEL_LEN = N_CHARS + 2
WHEEL_WIN = 5
MAX_NAME = 12

PREV_ROWS = 4
PREV_COLS = 16
PREV_CHUNK = 512

# Text-input screen layout (8px font).
IN_TITLE_Y = 2
IN_BUF_Y = 12
IN_WHEEL_Y = 30
IN_HINT_Y = 46


def _wheel_token(i):
    if i < N_CHARS:
        return CHARS[i]
    return "<-" if i == N_CHARS else "OK"


class FileManager(App):
    """File browser: browse / new / rename / preview / trash.

    O/N move, T+H opens the action menu (Open/Rename/Delete/New File/
    Back), P+Y goes up (exits at the visible root). System and firmware
    paths are hidden; create/rename check for collisions first; writes
    go through a .tmp sibling then os.rename; deletes move the file to
    /.trash with a unix-ts prefix and are purged after one week.
    """

    name = "Files"
    M_LIST, M_MENU, M_INPUT, M_PREVIEW, M_CONFIRM, M_ERROR = range(6)
    MENU = ("Open", "Rename", "Delete", "New File", "Back")

    def open(self):
        self.cwd = "/"
        self.entries = []
        self.index = 0
        self.offset = 0
        self.mode = self.M_LIST
        self.dialog = None
        self.menu_index = 0
        self.buf = ""
        self.wheel = 0
        self.input_action = None
        self.pv_name = None
        self.pv_data = b""
        self.pv_page = 0
        self.pv_pages = 1
        self._load()
        try:
            self._purge_trash()
        except Exception:
            pass

    # --- paths / model ---

    def _path(self, name=None):
        if name is None:
            return self.cwd
        return ("/" + name) if self.cwd == "/" else (self.cwd + "/" + name)

    def _visible(self, name):
        if self.cwd != "/":
            return True
        if name in HIDDEN_ROOTS:
            return False
        return name not in HIDDEN_FILES

    def _load(self):
        try:
            names = os.listdir(self.cwd)
        except OSError:
            names = []
        entries = []
        for entry in names:
            if not self._visible(entry):
                continue
            try:
                st = os.stat(self._path(entry))
            except OSError:
                continue
            is_dir = bool(st[0] & DIR_MODE)
            entries.append((entry, is_dir, 0 if is_dir else st[6]))
        entries.sort(key=lambda it: (0 if it[1] else 1, it[0]))
        self.entries = entries
        if self.index >= len(entries):
            self.index = max(0, len(entries) - 1)
        self._sync()

    def _sync(self):
        if self.index < self.offset:
            self.offset = self.index
        if self.index >= self.offset + VIS_ROWS:
            self.offset = self.index - VIS_ROWS + 1
        if self.offset < 0:
            self.offset = 0

    def _go_up(self):
        if self.cwd == "/":
            return False
        parent = self.cwd.rsplit("/", 1)[0]
        self.cwd = parent if parent else "/"
        self.index = 0
        self.offset = 0
        self._load()
        return True

    @staticmethod
    def _exists(path):
        try:
            os.stat(path)
            return True
        except OSError:
            return False

    # --- trash ---

    def _purge_trash(self):
        try:
            names = os.listdir(TRASH_DIR)
        except OSError:
            return
        now = int(time.time())
        for name in names:
            idx = name.find("_")
            if idx <= 0:
                continue
            try:
                ts = int(name[:idx])
            except ValueError:
                continue
            if now - ts >= TRASH_KEEP_S:
                try:
                    os.remove(TRASH_DIR + "/" + name)
                except OSError:
                    pass

    def _delete_selected(self):
        name, is_dir, _ = self.entries[self.index]
        if is_dir:
            return self._fail("Dirs not allowed")
        try:
            os.stat(TRASH_DIR)
        except OSError:
            try:
                os.mkdir(TRASH_DIR)
            except OSError:
                return self._fail("No trash dir")
        dst = "%s/%d_%s" % (TRASH_DIR, int(time.time()), name)
        try:
            os.rename(self._path(name), dst)
        except OSError:
            return self._fail("Delete failed")
        self._close_dialog()
        self._load()

    # --- safe write / create / rename ---

    def _atomic_write(self, path):
        tmp = path + ".tmp"
        try:
            f = open(tmp, "wb")
            try:
                f.flush()
            finally:
                f.close()
            os.rename(tmp, path)
            return True
        except OSError:
            try:
                os.remove(tmp)
            except OSError:
                pass
            return False

    def _create_file(self, name):
        if not name or name in HIDDEN_ROOTS or name in HIDDEN_FILES:
            return self._fail("Bad name")
        path = self._path(name)
        if self._exists(path):
            return self._fail("Already exists")
        if not self._atomic_write(path):
            return self._fail("Write failed")
        self._load()
        self._select_name(name)

    def _rename_selected(self, new_name):
        if not new_name:
            return self._fail("Empty name")
        if new_name in HIDDEN_ROOTS or new_name in HIDDEN_FILES:
            return self._fail("Reserved name")
        old_name = self.entries[self.index][0]
        if old_name == new_name:
            return self._close_dialog()
        dst = self._path(new_name)
        if self._exists(dst):
            return self._fail("Already exists")
        try:
            os.rename(self._path(old_name), dst)
        except OSError:
            return self._fail("Rename failed")
        self._load()
        self._select_name(new_name)

    def _select_name(self, name):
        for i, entry in enumerate(self.entries):
            if entry[0] == name:
                self.index = i
                self._sync()
                break

    # --- preview ---

    def _open_preview(self, name):
        try:
            f = open(self._path(name), "rb")
            try:
                data = f.read(PREV_CHUNK * 4)
            finally:
                f.close()
        except OSError:
            return self._fail("Cannot open")
        self.pv_name = name
        self.pv_data = data
        self.pv_page = 0
        self.pv_pages = max(1, (len(data) + PREV_CHUNK - 1) // PREV_CHUNK)
        self.mode = self.M_PREVIEW

    # --- dialogs / input ---

    def _fail(self, msg):
        self.mode = self.M_ERROR
        self.dialog = Dialog("Error", msg[:16], ["OK"])

    def _close_dialog(self):
        self.mode = self.M_LIST
        self.dialog = None

    def _confirm_delete(self):
        name, is_dir, _ = self.entries[self.index]
        if is_dir:
            return self._fail("Dirs not allowed")
        self.mode = self.M_CONFIRM
        self.dialog = Dialog("Delete?", name[:16], ["No", "Yes"])

    def _start_input(self, action, initial=""):
        self.input_action = action
        self.buf = initial
        self.wheel = 0
        self.mode = self.M_INPUT

    def _commit_input(self):
        name, action = self.buf, self.input_action
        self.mode = self.M_LIST
        self.input_action = None
        self.buf = ""
        if action == "new":
            self._create_file(name)
        elif action == "rename":
            self._rename_selected(name)

    def _backspace(self):
        if self.buf:
            self.buf = self.buf[:-1]
        else:
            self.mode = self.M_LIST
            self.input_action = None

    # --- formatting ---

    @staticmethod
    def _fmt_size(size):
        if size >= 1048576:
            return "%dM" % (size // 1048576)
        if size >= 1024:
            return "%dK" % (size // 1024)
        return "%dB" % size

    def _header(self):
        path = self.cwd
        return ("~" + path[-15:]) if len(path) > 16 else path

    def _row_text(self, i):
        name, is_dir, size = self.entries[i]
        tag = "<dir>" if is_dir else self._fmt_size(size)
        shown = name[:NAME_CHARS]
        text = shown + " " * (NAME_CHARS - len(shown))
        text += ((" " * (TAG_CHARS - len(tag)) + tag) if len(tag) < TAG_CHARS
                 else tag[:TAG_CHARS])
        return (">" if i == self.index else " ") + text

    def _footer(self):
        if not self.entries:
            return "T+H new  P+Y up"
        name, is_dir, size = self.entries[self.index]
        if is_dir:
            return "Dir  T+H menu"
        if size >= 1048576:
            return "Size %dK T+H menu" % (size // 1024)
        return "Size %dB T+H menu" % size

    # --- events ---

    def on_event(self, event):
        m = self.mode
        if m == self.M_MENU:
            return self._ev_menu(event)
        if m == self.M_INPUT:
            return self._ev_input(event)
        if m == self.M_PREVIEW:
            return self._ev_preview(event)
        if m == self.M_CONFIRM:
            return self._ev_confirm(event)
        if m == self.M_ERROR:
            if event.type in (SELECT, BACK):
                self._close_dialog()
                return True
            return None
        return self._ev_list(event)

    def _ev_list(self, event):
        t = event.type
        if t == BACK:
            return True if self._go_up() else BACK
        if t == NAV_NEXT and self.entries:
            self.index = (self.index + 1) % len(self.entries)
            self._sync()
            return True
        if t == NAV_PREVIOUS and self.entries:
            self.index = (self.index - 1) % len(self.entries)
            self._sync()
            return True
        if t == SELECT:
            self.menu_index = 0
            self.mode = self.M_MENU
            return True
        return None

    def _ev_menu(self, event):
        t = event.type
        if t == BACK:
            self._close_dialog()
            return True
        if t == NAV_NEXT:
            self.menu_index = (self.menu_index + 1) % len(self.MENU)
            return True
        if t == NAV_PREVIOUS:
            self.menu_index = (self.menu_index - 1) % len(self.MENU)
            return True
        if t == SELECT:
            return self._menu_activate(self.MENU[self.menu_index])
        return None

    def _menu_activate(self, choice):
        if choice == "Back":
            self._close_dialog()
            return True
        if choice == "New File":
            self._start_input("new", "")
            return True
        if not self.entries:
            self._fail("Empty dir")
            return True
        name, is_dir, _ = self.entries[self.index]
        if choice == "Open":
            self._close_dialog()
            if is_dir:
                self.cwd = self._path(name)
                self.index = 0
                self.offset = 0
                self._load()
            else:
                self._open_preview(name)
        elif choice == "Rename":
            if is_dir:
                self._fail("Dirs not allowed")
            else:
                self._start_input("rename", name[:MAX_NAME])
        elif choice == "Delete":
            self._confirm_delete()
        else:
            self._close_dialog()
        return True

    def _ev_confirm(self, event):
        dialog = self.dialog
        if dialog is None:
            self._close_dialog()
            return True
        t = event.type
        if t == BACK:
            self._close_dialog()
            return True
        if t == NAV_NEXT:
            dialog.next()
            return True
        if t == NAV_PREVIOUS:
            dialog.previous()
            return True
        if t == SELECT:
            if dialog.selected() == "Yes":
                self._delete_selected()
            else:
                self._close_dialog()
            return True
        return None

    def _ev_input(self, event):
        t = event.type
        if t == BACK:
            self._backspace()
            return True
        if t == NAV_NEXT:
            self.wheel = (self.wheel + 1) % WHEEL_LEN
            return True
        if t == NAV_PREVIOUS:
            self.wheel = (self.wheel - 1) % WHEEL_LEN
            return True
        if t == SELECT:
            token = _wheel_token(self.wheel)
            if token == "OK":
                self._commit_input()
            elif token == "<-":
                self._backspace()
            elif len(self.buf) < MAX_NAME:
                self.buf += token
            return True
        return None

    def _ev_preview(self, event):
        t = event.type
        if t == BACK:
            self.mode = self.M_LIST
            self.pv_data = b""
            self.pv_name = None
            return True
        if t in (NAV_NEXT, SELECT):
            self.pv_page = (self.pv_page + 1) % self.pv_pages
            return True
        if t == NAV_PREVIOUS:
            self.pv_page = (self.pv_page - 1) % self.pv_pages
            return True
        return None

    def update(self, delta_ms=0):
        return False

    # --- drawing ---

    def draw(self, display):
        m = self.mode
        if m == self.M_MENU:
            self._draw_menu(display)
        elif m == self.M_INPUT:
            self._draw_input(display)
        elif m == self.M_PREVIEW:
            self._draw_preview(display)
        elif self.dialog is not None:
            self.dialog.draw(display)
        else:
            self._draw_list(display)

    def _draw_list(self, display):
        display.text(self._header(), 0, Theme.TITLE_Y)
        bottom = min(self.offset + VIS_ROWS, len(self.entries))
        for i in range(self.offset, bottom):
            display.text(self._row_text(i), 0, LIST_Y + (i - self.offset) * ROW_H)
        display.text_small(self._footer(), 0, Theme.FOOTER_Y + 2)

    def _draw_menu(self, display):
        name = self.entries[self.index][0] if self.entries else "(empty)"
        display.text(name[:15], 0, Theme.TITLE_Y)
        top = max(0, min(self.menu_index - 1, len(self.MENU) - VIS_ROWS))
        for i in range(top, min(top + VIS_ROWS, len(self.MENU))):
            prefix = ">" if i == self.menu_index else " "
            display.text(prefix + self.MENU[i], 0, LIST_Y + (i - top) * ROW_H)
        display.text_small("T+H pick  P+Y close", 0, Theme.FOOTER_Y + 2)

    def _draw_input(self, display):
        display.text_small("New file" if self.input_action == "new"
                           else "Rename", 0, IN_TITLE_Y)
        buf = self.buf[-14:]
        display.text("[" + buf + "_]", 0, IN_BUF_Y)
        half = WHEEL_WIN // 2
        slots = []
        for k in range(-half, half + 1):
            idx = (self.wheel + k) % WHEEL_LEN
            tok = _wheel_token(idx)
            slots.append(tok if idx == self.wheel else tok[:1])
        display.text_small(" ".join(slots), 8, IN_WHEEL_Y)
        display.text_small("O/N move T+H pick P+Y del", 0, IN_HINT_Y)

    def _draw_preview(self, display):
        name = self.pv_name or ""
        display.text(name[:13], 0, Theme.TITLE_Y)
        start = self.pv_page * PREV_CHUNK
        chunk = self.pv_data[start:start + PREV_CHUNK]
        lines = []
        row = []
        for b in chunk:
            if b == 0x0A or len(row) >= PREV_COLS:
                lines.append("".join(row))
                row = []
                if len(lines) >= PREV_ROWS:
                    break
                if b == 0x0A:
                    continue
            row.append(" " if b == 0x09 else
                       (chr(b) if 32 <= b < 127 else "."))
        if row and len(lines) < PREV_ROWS:
            lines.append("".join(row))
        for i, line in enumerate(lines):
            display.text_small(line, 0, LIST_Y + i * 10)
        display.text_small("%d/%d O/N page P+Y exit"
                           % (self.pv_page + 1, self.pv_pages),
                           0, Theme.FOOTER_Y + 2)


APP_CLASS = FileManager

import os
import time

from core.app import App
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT
from ui.dialog import Dialog
from ui.wheel import WheelInput

NOTES_DIR = "/notes"
TRASH_DIR = "/.trash"
BODY_CHARS = ("abcdefghijklmnopqrstuvwxyz"
              "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
              "0123456789 .,!?'-_")
NAME_CHARS = "abcdefghijklmnopqrstuvwxyz0123456789_-"
MAX_BODY = 48
VIEW_COLS = 20
VIEW_ROWS = 4
TITLE_Y = 2
ROW_Y0 = 12
ROW_PITCH = 9
VISIBLE = 4
HINT_Y = 55


class Notepad(App):
    """Tiny note keeper.

    Notes live as plain text files under ``/notes``. T+H opens the
    action menu (New / Open / Delete / Back); New asks for a short file
    name and then a body of up to 48 characters, both typed on the
    shared character wheel, and saves through a .tmp sibling + rename.
    Delete moves the note to ``/.trash`` (same one-week retention as
    the file manager). Open shows the body wrapped over four lines.
    """

    name = "Notes"
    M_LIST, M_MENU, M_NAME, M_BODY, M_VIEW, M_CONFIRM, M_ERROR = range(7)
    MENU = ("New", "Open", "Delete", "Back")

    def open(self):
        self.mode = self.M_LIST
        self.items = []
        self.index = 0
        self.offset = 0
        self.menu_index = 0
        self.wheel = None
        self.pending = None
        self.view_name = None
        self.view_text = ""
        self.dialog = None
        self._load()

    # --- model ---

    def _path(self, name):
        return NOTES_DIR + "/" + name

    def _load(self):
        try:
            os.stat(NOTES_DIR)
        except OSError:
            try:
                os.mkdir(NOTES_DIR)
            except OSError:
                pass
        try:
            names = os.listdir(NOTES_DIR)
        except OSError:
            names = []
        names.sort()
        self.items = names
        if self.index >= len(names):
            self.index = max(0, len(names) - 1)
        if self.index < self.offset:
            self.offset = self.index
        if self.index >= self.offset + VISIBLE:
            self.offset = self.index - VISIBLE + 1

    def _atomic_write(self, path, data):
        tmp = path + ".tmp"
        try:
            f = open(tmp, "wb")
            try:
                f.write(data)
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

    def _fail(self, msg):
        self.mode = self.M_ERROR
        self.dialog = Dialog("Error", msg[:16], ["OK"])

    def _close_dialog(self):
        self.mode = self.M_LIST
        self.dialog = None

    # --- actions ---

    def _create_note(self, name, body):
        if not name:
            return self._fail("Empty name")
        fname = name if name.endswith(".txt") else name + ".txt"
        path = self._path(fname)
        try:
            os.stat(path)
            return self._fail("Already exists")
        except OSError:
            pass
        if not self._atomic_write(path, body.encode()):
            return self._fail("Write failed")
        self._load()
        for i, item in enumerate(self.items):
            if item == fname:
                self.index = i
                break

    def _open_note(self, name):
        try:
            f = open(self._path(name), "rb")
            try:
                data = f.read(MAX_BODY * 2)
            finally:
                f.close()
        except OSError:
            return self._fail("Cannot open")
        self.view_name = name
        try:
            self.view_text = data.decode()
        except Exception:
            self.view_text = ""
        self.mode = self.M_VIEW

    def _delete_note(self, name):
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

    # --- events ---

    def on_event(self, event):
        m = self.mode
        if m in (self.M_NAME, self.M_BODY):
            return self._ev_wheel(event)
        if m == self.M_MENU:
            return self._ev_menu(event)
        if m == self.M_VIEW:
            return self._ev_view(event)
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
            return BACK
        if t == NAV_NEXT and self.items:
            self.index = (self.index + 1) % len(self.items)
            self._load_offset()
            return True
        if t == NAV_PREVIOUS and self.items:
            self.index = (self.index - 1) % len(self.items)
            self._load_offset()
            return True
        if t == SELECT:
            self.menu_index = 0
            self.mode = self.M_MENU
            return True
        return None

    def _load_offset(self):
        if self.index < self.offset:
            self.offset = self.index
        if self.index >= self.offset + VISIBLE:
            self.offset = self.index - VISIBLE + 1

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
            choice = self.MENU[self.menu_index]
            if choice == "Back":
                self._close_dialog()
            elif choice == "New":
                self.pending = None
                self.wheel = WheelInput("Note name", NAME_CHARS, 10, "")
                self.mode = self.M_NAME
            elif not self.items:
                self._fail("No notes")
            elif choice == "Open":
                self.mode = self.M_LIST
                self._open_note(self.items[self.index])
            elif choice == "Delete":
                self.mode = self.M_CONFIRM
                self.dialog = Dialog("Delete?", self.items[self.index][:16],
                                     ["No", "Yes"])
            return True
        return None

    def _ev_wheel(self, event):
        result = self.wheel.event(event)
        if result is None:
            return True
        if self.mode == self.M_NAME:
            if result == "done":
                self.pending = self.wheel.text
                self.wheel = WheelInput("Note body", BODY_CHARS, MAX_BODY, "")
                self.mode = self.M_BODY
            else:  # cancel
                self.wheel = None
                self.pending = None
                self.mode = self.M_LIST
            return True
        # BODY stage: both done and cancel keep whatever was typed so
        # an accidental P+Y on an empty body does not lose the name.
        body = self.wheel.text if result == "done" else self.wheel.text
        name, self.pending = self.pending, None
        self.wheel = None
        self.mode = self.M_LIST
        if result == "done":
            self._create_note(name, body)
        return True

    def _ev_view(self, event):
        if event.type in (BACK, SELECT, NAV_NEXT, NAV_PREVIOUS):
            self.mode = self.M_LIST
            self.view_text = ""
            self.view_name = None
            return True
        return None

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
                self._delete_note(self.items[self.index])
            else:
                self._close_dialog()
            return True
        return None

    def update(self, delta_ms=0):
        return False

    # --- drawing ---

    def draw(self, display):
        m = self.mode
        if m in (self.M_NAME, self.M_BODY):
            self.wheel.draw(display)
        elif m == self.M_MENU:
            self._draw_menu(display)
        elif m == self.M_VIEW:
            self._draw_view(display)
        elif self.dialog is not None:
            self.dialog.draw(display)
        else:
            self._draw_list(display)

    def _draw_list(self, display):
        display.text_small("Notes", 0, TITLE_Y)
        if not self.items:
            display.text_small("(empty, T+H New)", 0, ROW_Y0)
        else:
            bottom = min(self.offset + VISIBLE, len(self.items))
            for i in range(self.offset, bottom):
                prefix = ">" if i == self.index else " "
                display.text_small("%s%s" % (prefix, self.items[i][:19]),
                                   0, ROW_Y0 + (i - self.offset) * ROW_PITCH)
        display.text_small("T+H menu P+Y back", 0, HINT_Y)

    def _draw_menu(self, display):
        display.text_small("Note menu", 0, TITLE_Y)
        for i, item in enumerate(self.MENU):
            prefix = ">" if i == self.menu_index else " "
            display.text_small(prefix + item, 0, ROW_Y0 + i * ROW_PITCH)

    def _draw_view(self, display):
        name = self.view_name or ""
        display.text_small(name[:20], 0, TITLE_Y)
        text = self.view_text
        lines = []
        while text and len(lines) < VIEW_ROWS:
            cut = text.find("\n")
            if cut < 0 or cut >= VIEW_COLS:
                cut = VIEW_COLS
            lines.append(text[:cut])
            text = text[cut:].lstrip("\n")
        for i, line in enumerate(lines):
            display.text_small(line, 0, ROW_Y0 + i * ROW_PITCH)
        display.text_small("any key back", 0, HINT_Y)


APP_CLASS = Notepad

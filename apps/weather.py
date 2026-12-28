from core.app import App
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT

URL_HOST = "wttr.in"
# One-line custom format: location | condition text | temp | wind |
# humidity. Plain HTTP keeps the request inside the ESP32 RAM budget
# (no TLS handshake buffers); body is ~40 bytes.
URL_PATH = "/?format=%l|%C|%t|%w|%h"
TITLE_Y = 2
ROW_Y0 = 12
ROW_PITCH = 10
HINT_Y = 55
MAX_BODY = 2048


class Weather(App):
    """Minimal weather readout via wttr.in.

    Requires WiFi: connect first in the Network app (this page only
    reuses the association, it never blocks on connecting itself).
    T+H refetches, O/N also refetch, P+Y leaves. Every network call is
    lazy and wrapped: no WiFi hardware, no association or a failed
    request all degrade to a status line instead of a crash.
    """

    name = "Weather"

    def open(self):
        self.lines = []
        self.status = "Loading..."
        self._fetch()

    # --- network ---

    @staticmethod
    def _connected():
        try:
            import network
            wlan = network.WLAN(network.STA_IF)
            return wlan.active() and wlan.isconnected()
        except Exception:
            return None  # None = no WiFi hardware at all

    def _fetch(self):
        linked = self._connected()
        if linked is None:
            self.status = "No WiFi HW"
            self.lines = []
            return
        if not linked:
            self.status = "No WiFi"
            self.lines = ["Connect in the", "Network app first"]
            return
        try:
            import socket
            addr = socket.getaddrinfo(URL_HOST, 80)[0][-1]
            s = socket.socket()
            try:
                s.settimeout(10)
                s.connect(addr)
                req = ("GET %s HTTP/1.0\r\nHost: %s\r\n"
                       "User-Agent: pola\r\n\r\n" % (URL_PATH, URL_HOST))
                s.send(req.encode())
                data = b""
                while len(data) < MAX_BODY:
                    chunk = s.recv(256)
                    if not chunk:
                        break
                    data += chunk
            finally:
                s.close()
        except Exception:
            self.status = "Fetch failed"
            self.lines = []
            return
        idx = data.find(b"\r\n\r\n")
        body = data[idx + 4:] if idx >= 0 else data
        try:
            text = body.decode().strip()
        except Exception:
            text = ""
        parts = text.split("|")
        if len(parts) < 5 or not parts[0]:
            self.status = "Bad response"
            self.lines = []
            return
        self.status = "OK T+H refresh"
        labels = ("", "Cond", "Temp", "Wind", "Hum")
        lines = []
        for i in range(5):
            value = parts[i].strip()[:18]
            lines.append((labels[i] + ": " + value) if labels[i] else value)
        self.lines = lines

    # --- events ---

    def on_event(self, event):
        if event.type == BACK:
            return BACK
        if event.type in (SELECT, NAV_NEXT, NAV_PREVIOUS):
            self.status = "Loading..."
            self._fetch()
            return True
        return None

    def update(self, delta_ms=0):
        return False

    # --- drawing ---

    def draw(self, display):
        display.text_small("Weather", 0, TITLE_Y)
        for i, line in enumerate(self.lines[:4]):
            display.text_small(line, 0, ROW_Y0 + i * ROW_PITCH)
        display.text_small(self.status[:21], 0, HINT_Y)


APP_CLASS = Weather

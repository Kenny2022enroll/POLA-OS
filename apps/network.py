import time

from core.app import App
from core.event import BACK, NAV_NEXT, NAV_PREVIOUS, SELECT
from ui.wheel import WheelInput

# SSID/key charset: letters, digits and the common WPA symbol set. Only
# used for the "Manual..." fallback (hidden networks that never show up
# in a scan) and for the password.
NET_CHARS = ("abcdefghijklmnopqrstuvwxyz"
             "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
             "0123456789"
             "_-.@!#$%&*+=?~ ")

# Menu rows. "Scan" replaces the old manual SSID wheel: selecting it
# runs a WiFi survey and opens a pick-list of the networks found. The
# row's value shows the SSID that is currently stored in config.
ROWS = ("Scan", "Pass", "Connect", "Sync time", "Back")
TITLE_Y = 2
ROW_Y0 = 12
ROW_PITCH = 9
STATUS_Y = 55
CONNECT_TIMEOUT_MS = 15000
# The busy animation advances its dots every this many ms so the user can
# see the page is alive while the board scans / associates in the
# background.
ANIM_MS = 400

# Scan-results pick-list layout (8px font).
RESULTS_TITLE_Y = 1
RESULTS_Y0 = 11
RESULTS_PITCH = 9
RESULTS_VISIBLE = 5
RESULTS_HINT_Y = 57
# Cap the stored survey so a crowded 2.4 GHz band cannot exhaust RAM.
MAX_RESULTS = 12
MANUAL_LABEL = "Manual..."


class Network(App):
    """WiFi scan-and-select + credentials + NTP time sync (non-blocking).

    Instead of typing an SSID, ``Scan`` surveys the air: ``wlan.scan()``
    is deferred one frame (so "Scanning..." paints first) and the results
    are de-duplicated, sorted by signal and shown as a pick-list. O/N
    move, T+H stores the chosen SSID in config, and a trailing
    ``Manual...`` entry still opens the character wheel for hidden
    networks. The password is entered with the same wheel.

    Connecting no longer freezes the UI either: ``wlan.connect()``
    returns immediately on ESP32 and association is polled from
    ``update()``, so the kernel keeps rendering, the clock keeps ticking
    and P+Y still leaves the page (which cancels the pending op). Sync
    time defers the blocking ``ntptime.settime()`` call by one frame.

    All network imports are lazy and defensive: boards without WiFi
    simply report "No WiFi HW" instead of crashing.
    """

    name = "Network"

    def open(self):
        self.index = 0
        self.status = ""
        self.wheel = None
        self.wheel_key = None
        # Background op state:
        #   None | "connect" | "ntp_wait" | "ntp_run" | "scan_wait" | "scan_run"
        self._busy = None
        self._wlan = None
        self._deadline = 0
        self._anim_mark = 0
        self._dots = 0
        # Scan-results pick-list state.
        self.results = []
        self.results_index = 0
        self.show_results = False
        self._probe()

    def close(self):
        # Leaving the page abandons a pending op. The radio keeps doing
        # whatever it was doing on its own; we just stop polling it here.
        self._busy = None
        self._wlan = None

    # --- helpers ---

    def _config(self):
        return getattr(self.context, "config", None) if self.context else None

    def _ssid(self):
        config = self._config()
        return config.get("wifi_ssid", "") if config else ""

    def _pass(self):
        config = self._config()
        return config.get("wifi_pass", "") if config else ""

    def _probe(self):
        try:
            import network
            wlan = network.WLAN(network.STA_IF)
            if wlan.active() and wlan.isconnected():
                self.status = "IP " + wlan.ifconfig()[0]
            else:
                self.status = "Not connected"
        except Exception:
            self.status = "No WiFi HW"

    @staticmethod
    def _notify(msg):
        try:
            from apps.controlcenter import notify
            notify(msg)
        except Exception:
            pass

    @staticmethod
    def _bars(rssi):
        # Map signal strength (dBm) to a 0-4 bar count.
        if rssi >= -50:
            return 4
        if rssi >= -60:
            return 3
        if rssi >= -70:
            return 2
        if rssi >= -80:
            return 1
        return 0

    # --- actions (kick off; completion is polled in update) ---

    def _start_scan(self):
        if self._busy is not None:
            return
        # One-frame deferral so "Scanning..." is rendered before the
        # blocking wlan.scan() call runs on the following tick.
        self._busy = "scan_wait"
        self.status = "Scanning"
        self._dots = 0
        self._anim_mark = time.ticks_ms()

    def _start_connect(self):
        if self._busy is not None:
            return
        ssid = self._ssid()
        if not ssid:
            self.status = "Scan a network"
            return
        try:
            import network
            wlan = network.WLAN(network.STA_IF)
            wlan.active(True)
            try:
                wlan.disconnect()
            except Exception:
                pass
            wlan.connect(ssid, self._pass())
        except Exception:
            self.status = "No WiFi HW"
            return
        # connect() returns immediately; poll from update().
        self._wlan = wlan
        self._busy = "connect"
        self._deadline = time.ticks_add(time.ticks_ms(), CONNECT_TIMEOUT_MS)
        self._anim_mark = time.ticks_ms()
        self._dots = 0
        self.status = "Connecting"

    def _start_ntp(self):
        if self._busy is not None:
            return
        # One-frame deferral so "Syncing..." is rendered before the
        # blocking socket call runs on the following tick.
        self._busy = "ntp_wait"
        self.status = "Syncing"

    # --- scan execution ---

    def _run_scan(self):
        self._busy = None
        self.results = []
        self.results_index = 0
        self.show_results = False
        try:
            import network
            wlan = network.WLAN(network.STA_IF)
            wlan.active(True)
            raw = wlan.scan()
        except Exception:
            self.status = "No WiFi HW"
            return
        # De-dupe by SSID keeping the strongest BSSID; drop hidden nets.
        best = {}
        for ap in raw:
            try:
                ssid = ap[0]
                rssi = ap[3]
                sec = ap[4]
            except Exception:
                continue
            if isinstance(ssid, (bytes, bytearray)):
                try:
                    ssid = ssid.decode("utf-8")
                except Exception:
                    try:
                        ssid = ssid.decode("latin-1")
                    except Exception:
                        continue
            ssid = ssid.strip()
            if not ssid:
                continue
            prev = best.get(ssid)
            if prev is None or rssi > prev[0]:
                best[ssid] = (rssi, sec)
        items = []
        for ssid in best:
            rssi, sec = best[ssid]
            items.append((ssid, rssi, sec != 0))
        # Selection sort by RSSI descending (small N; avoids relying on
        # list.sort(key=..., reverse=...) which slim builds may lack).
        n = len(items)
        for i in range(n):
            top = i
            for j in range(i + 1, n):
                if items[j][1] > items[top][1]:
                    top = j
            if top != i:
                items[i], items[top] = items[top], items[i]
        self.results = items[:MAX_RESULTS]
        if not self.results:
            self.status = "No networks"
            return
        self.show_results = True
        self.status = "%d found" % len(self.results)

    def _pick_result(self):
        if self.results_index < len(self.results):
            ssid = self.results[self.results_index][0]
            config = self._config()
            if config is not None:
                config.set("wifi_ssid", ssid)
            self.status = ssid[:16]
            self.show_results = False
        else:
            # "Manual..." fallback for hidden networks: open the wheel.
            self.show_results = False
            self.wheel_key = "wifi_ssid"
            self.wheel = WheelInput("WiFi SSID", NET_CHARS, 24, self._ssid())

    # --- presentation ---

    def _row_text(self, i):
        label = ROWS[i]
        if i == 0:
            value = self._ssid() or "(none)"
            value = value[:12]
        elif i == 1:
            n = len(self._pass())
            value = ("*" * (n if n < 8 else 8)) if n else "(none)"
        else:
            value = ""
        prefix = ">" if i == self.index else " "
        return "%s%-9s %s" % (prefix, label, value)

    def _status_text(self):
        if self._busy in ("connect", "ntp_wait", "ntp_run",
                          "scan_wait", "scan_run"):
            return self.status + "." * self._dots
        return self.status

    # --- events ---

    def on_event(self, event):
        if self.wheel is not None:
            result = self.wheel.event(event)
            if result == "done":
                key = self.wheel_key
                value = self.wheel.text
                self.wheel = None
                self.wheel_key = None
                config = self._config()
                if config is not None and key:
                    config.set(key, value)
            elif result == "cancel":
                self.wheel = None
                self.wheel_key = None
            return True
        if self.show_results:
            return self._results_event(event)
        t = event.type
        if t == BACK:
            # Pops the page; close() drops any pending op.
            return BACK
        if t == NAV_NEXT:
            self.index = (self.index + 1) % len(ROWS)
            return True
        if t == NAV_PREVIOUS:
            self.index = (self.index - 1) % len(ROWS)
            return True
        if t == SELECT:
            row = ROWS[self.index]
            if row == "Scan":
                self._start_scan()
            elif row == "Pass":
                self.wheel_key = "wifi_pass"
                self.wheel = WheelInput("WiFi key", NET_CHARS, 24,
                                        self._pass())
            elif row == "Connect":
                self._start_connect()
            elif row == "Sync time":
                self._start_ntp()
            else:
                return BACK
            return True
        return None

    def _results_event(self, event):
        t = event.type
        total = len(self.results) + 1  # networks + "Manual..."
        if t == BACK:
            # P+Y returns to the menu without leaving the page.
            self.show_results = False
            return True
        if t == NAV_NEXT:
            self.results_index = (self.results_index + 1) % total
            return True
        if t == NAV_PREVIOUS:
            self.results_index = (self.results_index - 1) % total
            return True
        if t == SELECT:
            self._pick_result()
            return True
        return None

    def update(self, delta_ms=0):
        # Drive the background op. Returns True only when something the
        # user can see changed, so the page repaints without pinning the
        # scheduler at the fast rate the whole time.
        if self._busy is None:
            return False
        if self._busy == "connect":
            return self._poll_connect()
        if self._busy == "scan_wait":
            # Let this frame render "Scanning..." first.
            self._busy = "scan_run"
            self._dots = (self._dots + 1) % 4
            return True
        if self._busy == "scan_run":
            self._run_scan()
            return True
        if self._busy == "ntp_wait":
            # Let this frame render "Syncing..." first.
            self._busy = "ntp_run"
            self._dots = (self._dots + 1) % 4
            return True
        if self._busy == "ntp_run":
            self._run_ntp()
            return True
        return False

    def _poll_connect(self):
        changed = False
        now = time.ticks_ms()
        # Advance the dot animation on a time basis, not per frame, so
        # the cadence is stable regardless of the scheduler rate.
        if self._last_anim(now):
            self._dots = (self._dots + 1) % 4
            changed = True
        wlan = self._wlan
        if wlan is None:
            self._busy = None
            self.status = "Connect failed"
            return True
        try:
            if wlan.isconnected():
                self._busy = None
                self._wlan = None
                self.status = "IP " + wlan.ifconfig()[0]
                self._notify("WiFi connected")
                return True
        except Exception:
            self._busy = None
            self._wlan = None
            self.status = "No WiFi HW"
            return True
        if time.ticks_diff(self._deadline, now) <= 0:
            self._busy = None
            self._wlan = None
            self.status = "Connect failed"
            return True
        return changed

    def _last_anim(self, now):
        # Shared cadence gate for the dot animation.
        if time.ticks_diff(now, self._anim_mark) >= ANIM_MS:
            self._anim_mark = now
            return True
        return False

    def _run_ntp(self):
        self._busy = None
        try:
            import ntptime
            ntptime.settime()
            self.status = "Time synced"
            self._notify("NTP time synced")
        except Exception:
            self.status = "NTP failed"

    def draw(self, display):
        if self.wheel is not None:
            self.wheel.draw(display)
            return
        if self.show_results:
            self._draw_results(display)
            return
        display.text_small("Network", 0, TITLE_Y)
        for i in range(len(ROWS)):
            display.text_small(self._row_text(i), 0, ROW_Y0 + i * ROW_PITCH)
        display.text_small(self._status_text()[:21], 0, STATUS_Y)

    def _draw_results(self, display):
        display.text_small("Select WiFi", 0, RESULTS_TITLE_Y)
        total = len(self.results) + 1  # networks + "Manual..."
        # Scroll the window so the highlighted entry stays visible.
        start = 0
        if self.results_index >= RESULTS_VISIBLE:
            start = self.results_index - RESULTS_VISIBLE + 1
        for slot in range(RESULTS_VISIBLE):
            idx = start + slot
            if idx >= total:
                break
            y = RESULTS_Y0 + slot * RESULTS_PITCH
            prefix = ">" if idx == self.results_index else " "
            if idx < len(self.results):
                ssid, rssi, secured = self.results[idx]
                line = "%s%-13s%s%s" % (prefix, ssid[:13],
                                        "*" if secured else " ",
                                        "#" * self._bars(rssi))
            else:
                line = "%s%s" % (prefix, MANUAL_LABEL)
            display.text_small(line[:21], 0, y)
        display.text_small("T+H pick  P+Y back", 0, RESULTS_HINT_Y)


APP_CLASS = Network

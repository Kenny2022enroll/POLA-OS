"""System services: clock, config, power, memory, battery, ambient light.

Consolidated into a single module so the embedded target pays the
per-module overhead (module object, dict, qstrs) only once.
"""
import gc
import os
import time

try:
    import ujson as json
except ImportError:
    import json

class ClockService:
    def __init__(self):
        # Rebuild the rendered string only when the minute actually changes.
        self._key = None
        self._text = ""
        # Offset (seconds) added to the RTC before formatting. NTP sets
        # the clock to UTC and MicroPython's localtime() has no timezone
        # database, so without this the status bar would show UTC. The
        # offset is loaded from config (tz_hours, default +8 = Asia/
        # Shanghai) and never corrupts the RTC itself.
        self.tz_offset_s = 0

    def set_tz_hours(self, hours):
        try:
            self.tz_offset_s = int(hours) * 3600
        except Exception:
            self.tz_offset_s = 0
        # Invalidate the cache so the next tick re-renders immediately.
        self._key = None
        return self.tz_offset_s

    def format_time(self):
        try:
            current = time.localtime(time.time() + self.tz_offset_s)
        except Exception:
            current = time.localtime()
        key = (current[3], current[4])
        if key != self._key:
            self._key = key
            self._text = "%02d:%02d" % key
        return self._text


DEFAULTS = {
    # When auto_brightness is True the ambient light sensor drives the
    # OLED contrast; when False the manual ``brightness`` percent is used.
    "auto_brightness": True,
    "brightness": 80,
    "sleep_timeout": 60,
    # WiFi credentials used by the Network app (connect + NTP sync).
    # Stored in plain text; this is a classroom-grade device, not a
    # secrets vault — document the limitation rather than fake security.
    "wifi_ssid": "",
    "wifi_pass": "",
    # Set True once the first-boot guide has been dismissed so it is
    # only shown on a genuinely fresh system.
    "onboarded": False,
    # Hours east of UTC added to the RTC for the status-bar clock. NTP
    # syncs to UTC; MicroPython has no tz database, so the offset is
    # applied in software. Default +8 = Asia/Shanghai.
    "tz_hours": 8,
    # Full-screen invert ("night theme"). Applied to the panel at boot
    # and toggled from the control centre.
    "night_theme": False,
    # ADC pin carrying the battery divider. Boards that route it
    # elsewhere can be fixed here without editing code; leave at 35 for
    # the common mPython layout. Boards with NO battery sensing report
    # "none" and simply hide the battery glyph (see BatteryService).
    "battery_pin": 35,
    # Optional GPIO that reads high/low when USB charge is present.
    # None (default) means "no charge-detect line", so the lightning
    # bolt is never shown — fixing the old always-on bolt. Set to a pin
    # number on boards that expose a charge status output.
    "charge_pin": None,
}

class ConfigService:
    def __init__(self, path="data/config.json"):
        self.path = path
        self.values = dict(DEFAULTS)
        self.load()

    def _ensure_parent(self):
        parent = self.path.rsplit("/", 1)[0] if "/" in self.path else ""
        if parent:
            try:
                os.stat(parent)
            except OSError:
                try:
                    os.mkdir(parent)
                except OSError:
                    pass

    def load(self):
        try:
            with open(self.path, "r") as stream:
                loaded = json.load(stream)
            for key in DEFAULTS:
                if key in loaded:
                    self.values[key] = loaded[key]
        except Exception:
            self.save()

    def get(self, key, default=None):
        return self.values[key] if key in self.values else default

    def set(self, key, value, save=True):
        self.values[key] = value
        if save:
            return self.save()
        return True

    def update(self, values):
        for key, value in values.items():
            self.values[key] = value
        return self.save()

    def save(self):
        try:
            self._ensure_parent()
            with open(self.path, "w") as stream:
                json.dump(self.values, stream)
            return True
        except Exception:
            return False


class PowerService:
    ACTIVE = "active"
    DIMMED = "dimmed"
    SLEEP = "sleep"
    # One fast-rate frame (~40ms) of touch/button activity is enough to
    # wake. The touch threshold hysteresis already rejects noise, so a
    # short confirm keeps wake responsive to a quick tap instead of
    # requiring a sustained hold.
    WAKE_CONFIRM_MS = 30
    def __init__(self):
        self.state = self.ACTIVE
        self.idle_ms = 0
        self.wake_ms = 0
        # Current brightness level in percent. Applied to the hardware by
        # Display.set_brightness(); kept here so power transitions (wake,
        # dim) can restore it.
        self.brightness = 80

    def set_brightness(self, percent):
        if percent < 0:
            percent = 0
        elif percent > 100:
            percent = 100
        self.brightness = percent
        return percent

    def activity(self):
        self.idle_ms = 0
        was_sleeping = self.is_sleeping()
        self.wake()
        return was_sleeping

    def update(self, delta_ms, timeout_seconds):
        if self.state == self.SLEEP or timeout_seconds <= 0:
            return
        self.idle_ms += delta_ms
        if self.idle_ms >= timeout_seconds * 1000:
            self.sleep()

    def observe_wake(self, active, delta_ms):
        if not self.is_sleeping():
            self.wake_ms = 0
            return False
        if active:
            self.wake_ms += delta_ms
        else:
            self.wake_ms = 0
        return self.wake_ms >= self.WAKE_CONFIRM_MS

    def sleep(self):
        self.state = self.SLEEP
        self.wake_ms = 0

    def wake(self):
        self.state = self.ACTIVE
        self.wake_ms = 0

    def is_sleeping(self):
        return self.state == self.SLEEP


class MemoryService:
    """Heap watchdog that reclaims large objects before they exhaust RAM.

    Embedded ESP32 heaps fragment easily when big pages (frame buffers,
    item lists) are created and destroyed. This service performs an
    explicit full collection when free memory falls below a low-water
    mark.
    """
    # Collect when free heap drops below this many bytes.
    LOW_WATER = 6144
    MIN_INTERVAL_MS = 1000
    def __init__(self, low_water=None):
        if low_water is not None:
            self.LOW_WATER = low_water
        self.last_collect_ms = time.ticks_ms()
        # No gc.threshold() here: it triggers a collection after N bytes
        # *allocated* since the last one (not a free-memory water mark)
        # and bypasses MIN_INTERVAL_MS, so the render loop would collect
        # every few frames. Low-water collection lives in
        # pressure()/collect_if_needed() below.

    def free(self):
        try:
            return gc.mem_free()
        except Exception:
            return 0

    def pressure(self):
        return self.free() < self.LOW_WATER

    def collect(self, force=False):
        """Run a full GC. Returns free bytes afterwards, or None if skipped."""
        now = time.ticks_ms()
        if not force and time.ticks_diff(
                now, self.last_collect_ms) < self.MIN_INTERVAL_MS:
            return None
        self.last_collect_ms = now
        try:
            gc.collect()
        except Exception:
            pass
        return self.free()

    def collect_if_needed(self, force=False):
        if force or self.pressure():
            return self.collect(force=True)
        return None


class BatteryService:
    """Battery voltage sampling and percentage estimation.

    Honest-by-design: a percentage is only reported when a real, stable
    voltage source is detected. Boards without a battery divider report
    ``available() == False`` **and** ``present() == False``; the UI then
    hides the battery slot entirely instead of painting a permanent
    "on external power" bolt that was really just "we could not find a
    battery".

    Probe: ADC on ``battery_pin`` (GPIO35 default) with a 2:1 divider.

    A floating ADC pin on ESP32 can drift into a plausible-looking range,
    so a battery is only accepted after a burst of samples is both
    plausible (voltage window) and stable (small spread). Otherwise the
    service latches into the ``none`` state (no usable battery circuit).

    Charging: only claimed when an explicit charge-detect GPIO is
    configured (``charge_pin``) and reads active. devlib exposes no
    charge line, so by default the bolt is never shown — which is the
    fix for the "battery always shows the lightning icon" report.
    """
    SAMPLE_INTERVAL_MS = 1000
    PROBE_SAMPLES = 8
    PROBE_MAX_SPREAD_MV = 120
    MIN_MV = 3000
    MAX_MV = 4500
    DIVIDER = 2
    ADC_VREF_MV = 3300
    ADC_MAX = 4095
    BATTERY_ADC_PIN = 35
    CHARGE_PIN = None
    CHARGE_ACTIVE_LOW = True
    EMA_DIV = 4
    LOW_PERCENT = 10
    CURVE = (
        (4200, 100), (4050, 90), (3950, 80), (3850, 70), (3750, 60),
        (3680, 50), (3600, 35), (3500, 20), (3400, 10), (3300, 0),
    )

    def __init__(self, pin=None, charge_pin=None):
        self.pin = self.BATTERY_ADC_PIN if pin is None else pin
        self.charge_pin = self.CHARGE_PIN if charge_pin is None else charge_pin
        self.hardware = None
        self.charge_hw = None
        # probing -> battery | none  (charging is derived from charge_hw)
        self.state = "probing"
        self.mv_ema = None
        self.last_sample_ms = 0
        self._probe_samples = []
        self._probe_last_ms = 0
        self._init_hardware()

    def _init_hardware(self):
        try:
            from machine import ADC, Pin
            adc = ADC(Pin(self.pin))
            try:
                adc.atten(ADC.ATTN_11DB)
            except Exception:
                pass
            self.hardware = adc.read
        except Exception:
            self.hardware = None
            self.state = "none"
            return
        if self.charge_pin is not None:
            try:
                from machine import Pin
                cp = Pin(self.charge_pin, Pin.IN)
                self.charge_hw = cp.value
            except Exception:
                self.charge_hw = None

    def update(self, delta_ms=0, sleeping=False):
        if self.state == "none" or sleeping:
            return
        now = time.ticks_ms()
        if self.state == "probing":
            self._probe_step(now)
            return
        if time.ticks_diff(now, self.last_sample_ms) < self.SAMPLE_INTERVAL_MS:
            return
        self.last_sample_ms = now
        mv = self._read_mv()
        if mv is None:
            return
        if self.mv_ema is None:
            self.mv_ema = mv
        else:
            self.mv_ema += (mv - self.mv_ema) // self.EMA_DIV

    def _probe_step(self, now):
        if self._probe_samples and time.ticks_diff(now, self._probe_last_ms) < 120:
            return
        mv = self._read_mv()
        if mv is None:
            self.state = "none"
            return
        self._probe_last_ms = now
        self._probe_samples.append(mv)
        if len(self._probe_samples) < self.PROBE_SAMPLES:
            return
        lowest = min(self._probe_samples)
        highest = max(self._probe_samples)
        plausible = self.MIN_MV <= lowest and highest <= self.MAX_MV
        stable = (highest - lowest) <= self.PROBE_MAX_SPREAD_MV
        if plausible and stable:
            self.state = "battery"
            self.mv_ema = sum(self._probe_samples) // len(self._probe_samples)
        else:
            self.state = "none"
        self._probe_samples = []

    def _read_mv(self):
        try:
            raw = self.hardware()
        except Exception:
            return None
        mv = (raw * self.ADC_VREF_MV) // self.ADC_MAX
        if mv < 20:
            return None
        return mv * self.DIVIDER

    def charging(self):
        """True only with a configured charge-detect GPIO reading active."""
        if self.charge_hw is None or self.state != "battery":
            return False
        try:
            level = bool(self.charge_hw())
        except Exception:
            return False
        return (not level) if self.CHARGE_ACTIVE_LOW else level

    def present(self):
        """A real battery voltage was detected (regardless of charging)."""
        return self.state == "battery"

    def available(self):
        return self.state == "battery"

    def percent(self):
        if self.state != "battery" or self.mv_ema is None:
            return None
        return self._curve_percent(self.mv_ema)

    @classmethod
    def _curve_percent(cls, mv):
        curve = cls.CURVE
        if mv >= curve[0][0]:
            return curve[0][1]
        if mv <= curve[-1][0]:
            return curve[-1][1]
        for i in range(len(curve) - 1):
            mv_hi, pct_hi = curve[i]
            mv_lo, pct_lo = curve[i + 1]
            if mv <= mv_hi and mv >= mv_lo:
                span_mv = mv_hi - mv_lo
                span_pct = pct_hi - pct_lo
                return pct_lo + ((mv - mv_lo) * span_pct) // span_mv
        return 0


class AmbientLightService:
    """Automatic screen brightness driven by the onboard light sensor.

    The sensor (``devlib.light``, an ADC on GPIO39) is sampled at a low
    rate and smoothed with an EMA so brief shadows (a hand passing over
    the board) do not flicker the display. Brightness only changes when
    the new target differs from the current level by more than a
    hysteresis band, which keeps OLED contrast writes rare.
    """
    SAMPLE_INTERVAL_MS = 500
    EMA_DIV = 4
    RAW_MAX = 4095
    MIN_BRIGHTNESS = 25
    MAX_BRIGHTNESS = 100
    HYSTERESIS = 5

    def __init__(self):
        self.hardware = None
        self.raw_ema = None
        self.last_sample_ms = 0
        self.brightness = None
        try:
            import devlib
            source = getattr(devlib, "light", None)
            if source is not None and hasattr(source, "read"):
                self.hardware = source.read
        except Exception:
            pass

    def available(self):
        return self.hardware is not None

    def _read_raw(self):
        try:
            value = self.hardware()
        except Exception:
            return None
        if value is None or value < 0:
            return None
        if value > self.RAW_MAX:
            value = self.RAW_MAX
        return value

    def update(self, delta_ms=0, sleeping=False):
        """Sample the sensor if due. Returns a new target brightness
        (percent) when the display should change, otherwise None."""
        if self.hardware is None or sleeping:
            return None
        now = time.ticks_ms()
        if self.last_sample_ms and time.ticks_diff(
                now, self.last_sample_ms) < self.SAMPLE_INTERVAL_MS:
            return None
        self.last_sample_ms = now
        raw = self._read_raw()
        if raw is None:
            return None
        if self.raw_ema is None:
            self.raw_ema = raw
        else:
            self.raw_ema += (raw - self.raw_ema) // self.EMA_DIV
        span = self.MAX_BRIGHTNESS - self.MIN_BRIGHTNESS
        target = self.MIN_BRIGHTNESS + (self.raw_ema * span) // self.RAW_MAX
        if target > self.MAX_BRIGHTNESS:
            target = self.MAX_BRIGHTNESS
        if self.brightness is None:
            self.brightness = target
            return target
        gap = target - self.brightness
        if -self.HYSTERESIS < gap < self.HYSTERESIS:
            return None
        self.brightness = target
        return target


class SystemContext:
    def __init__(self, safe_mode=False):
        self.safe_mode = safe_mode
        self.clock = ClockService()
        self.config = ConfigService()
        # Apply the configured timezone to the clock immediately so the
        # status bar shows local time (NTP only ever sets UTC).
        self.clock.set_tz_hours(self.config.get("tz_hours", 8))
        self.power = PowerService()
        self.memory = MemoryService()
        self.battery = BatteryService(
            pin=self.config.get("battery_pin", 35),
            charge_pin=self.config.get("charge_pin", None))
        self.ambient = AmbientLightService()
        self.display = None
        # Filled in by Boot once the manager and navigation stack exist;
        # system pages (Tasks switcher) launch apps through them.
        self.app_manager = None
        self.navigation = None
        # Ephemeral cross-launch state for apps whose module gets unloaded
        # on exit (see core.app.App.on_leave). A module-level dict inside
        # an app would be collected together with the module, so apps that
        # need to remember anything between launches park it here. The
        # context lives for the whole boot, so this survives app teardown
        # but is intentionally NOT persisted to flash.
        self.session = {}

"""Hardware drivers for the mPython board.

Display and input are consolidated in this single module so the
embedded target pays the per-module overhead only once.
"""
import time

import devlib

try:
    import framebuf
except ImportError:
    framebuf = None

try:
    from machine import Pin
except ImportError:
    Pin = None

from devlib import touchPad_P, touchPad_Y, touchPad_T, touchPad_H
from devlib import touchPad_O, touchPad_N

from core.event import (Event, SELECT, BACK, NAV_NEXT, NAV_PREVIOUS,
                        SLIDE_NEXT, SLIDE_PREVIOUS, SELECT_HOLD, GLOBAL_AB,
                        PY_HOLD, PY_RELEASE)

try:
    oled = devlib.oled
except AttributeError:
    raise RuntimeError("OLED not found on I2C bus (devlib)")


class Display:
    """OLED adapter with dirty-frame, dirty-region and brightness support."""
    WIDTH = 128
    HEIGHT = 64
    def __init__(self):
        self.dirty = True
        self.offset_x = 0
        self.offset_y = 0
        self.supports_partial = hasattr(oled, "fill_rect")
        self.brightness = 100
        self.supports_brightness = None
        # Night theme / full-screen invert state. ``supports_invert`` is
        # probed on the first set_invert() call; boards whose panel driver
        # lacks invert() simply report False and the toggle is a no-op.
        self.invert_on = False
        self.supports_invert = None
        self._powered_off = False

    def begin_frame(self):
        self.dirty = False

    def clear(self, rect=None):
        if rect and self.supports_partial:
            x, y, width, height = rect
            oled.fill_rect(x, y, width, height, 0)
        else:
            oled.fill(0)
        self.dirty = True

    def set_offset(self, x=0, y=0):
        self.offset_x = x
        self.offset_y = y

    def reset_offset(self):
        self.offset_x = 0
        self.offset_y = 0

    def text(self, text, x, y):
        oled.DispChar(text, x + self.offset_x, y + self.offset_y)
        self.dirty = True

    def text_small(self, text, x, y, color=1):
        """8px built-in framebuf font; used by the chrome strip and
        dense UI where the 16px DispChar font is too large."""
        oled.text(text, x + self.offset_x, y + self.offset_y, color)
        self.dirty = True

    # --- drawing primitives (respect the transition offset) ---

    def pixel(self, x, y, color=1):
        oled.pixel(x + self.offset_x, y + self.offset_y, color)
        self.dirty = True

    def hline(self, x, y, width, color=1):
        oled.hline(x + self.offset_x, y + self.offset_y, width, color)
        self.dirty = True

    def vline(self, x, y, height, color=1):
        oled.vline(x + self.offset_x, y + self.offset_y, height, color)
        self.dirty = True

    def rect(self, x, y, width, height, color=1):
        oled.rect(x + self.offset_x, y + self.offset_y, width, height, color)
        self.dirty = True

    def fill_rect(self, x, y, width, height, color=1):
        oled.fill_rect(x + self.offset_x, y + self.offset_y, width, height, color)
        self.dirty = True

    def blit(self, buf, x, y, width, height, key=-1):
        """Blit a MONO_HLSB buffer. key=-1 keeps the background."""
        sprite = framebuf.FrameBuffer(buf, width, height, framebuf.MONO_HLSB)
        if key < 0:
            oled.blit(sprite, x + self.offset_x, y + self.offset_y)
        else:
            oled.blit(sprite, x + self.offset_x, y + self.offset_y, key)
        self.dirty = True

    def update(self):
        if not self.dirty:
            return False
        oled.show()
        self.dirty = False
        return True

    def set_brightness(self, percent):
        if percent < 0:
            percent = 0
        elif percent > 100:
            percent = 100
        level = (percent * 255) // 100
        if self._apply_contrast(level):
            self.brightness = percent
            return True
        return False

    def _apply_contrast(self, level):
        if self.supports_brightness is False:
            return False
        try:
            oled.contrast(level)
            self.supports_brightness = True
            return True
        except Exception:
            self.supports_brightness = False
            return False

    def set_invert(self, on):
        """Full-screen invert (night theme). Returns True on success."""
        on = bool(on)
        if self.supports_invert is False:
            return False
        try:
            oled.invert(1 if on else 0)
            self.invert_on = on
            self.supports_invert = True
            return True
        except Exception:
            self.supports_invert = False
            return False

    def poweroff(self):
        """Blank and power down the panel for deep sleep.

        Tries the driver's native poweroff first (kills the panel scan,
        the largest sleep power draw); falls back to contrast 0 so even
        boards without poweroff() still stop lighting the pixels.
        """
        if self._powered_off:
            return
        try:
            oled.poweroff()
        except Exception:
            try:
                self._apply_contrast(0)
            except Exception:
                pass
        self._powered_off = True

    def poweron(self):
        """Restore the panel after poweroff(). Contrast/invert are
        re-applied by the caller because poweron() resets panel state."""
        if not self._powered_off:
            return
        try:
            oled.poweron()
        except Exception:
            pass
        self._powered_off = False


TOUCH_PRESS_THRESHOLD = 260
TOUCH_RELEASE_THRESHOLD = 330
CHORD_WINDOW_MS = 260
# T+H must be held this long before SELECT_HOLD fires. The desktop
# opens apps on SELECT_HOLD instead of the instant SELECT, so a quick
# slide pass over the T/H pads cannot accidentally launch an app.
SELECT_HOLD_MS = 500
# P+Y must be held this long before PY_HOLD fires (desktop grid mode).
# Kept a little shorter than SELECT_HOLD so the grid "peek" feels snappy
# while still not triggering on a quick P+Y tap-to-go-back.
GRID_HOLD_MS = 400
# Maximum time between two adjacent pad presses for the transition to
# count as a deliberate slide rather than two independent taps.
SLIDE_WINDOW_MS = 220
# Minimum pads that must be visited in one continuous slide before the
# gesture is accepted. Prevents a shaky finger from firing navigation.
SLIDE_MIN_STEPS = 1
# A+B physical button chord window.
AB_CHORD_WINDOW_MS = 300

PAD_P = 0
PAD_Y = 1
PAD_T = 2
PAD_H = 3
PAD_O = 4
PAD_N = 5
PAD_COUNT = 6

# Physical A/B buttons on the mPython board (active-low with pull-up).
BUTTON_A_PIN = 0
BUTTON_B_PIN = 2

# Safe-mode boot gesture: all six golden fingers held together.
SAFE_MODE_HOLD_MS = 2000
SAFE_MODE_POLL_MS = 50


def detect_safe_mode():
    """Block for up to ``SAFE_MODE_HOLD_MS`` while all six pads are held.

    Called once during boot before the kernel starts. Returns True when
    the user kept P+Y+T+H+O+N pressed for the full window, signalling
    that the system should come up in safe mode (core apps only, status
    bar banner). The check uses the same release threshold as the runtime
    Input driver so a firm grip is required.
    """
    pads = (touchPad_P, touchPad_Y, touchPad_T,
            touchPad_H, touchPad_O, touchPad_N)
    start = time.ticks_ms()
    while time.ticks_diff(time.ticks_ms(), start) < SAFE_MODE_HOLD_MS:
        all_held = True
        for pad in pads:
            try:
                if pad.read() >= TOUCH_RELEASE_THRESHOLD:
                    all_held = False
                    break
            except Exception:
                all_held = False
                break
        if not all_held:
            return False
        time.sleep_ms(SAFE_MODE_POLL_MS)
    return True


class Input:
    """Convert touch pads and physical buttons into semantic events.

    Touch pads
    ----------
    P+Y chord      -> BACK
    T+H chord      -> SELECT
    O tap          -> NAV_PREVIOUS  (suppressed while a slide is active)
    N tap          -> NAV_NEXT      (suppressed while a slide is active)
    Adjacent slide -> SLIDE_NEXT / SLIDE_PREVIOUS

    A slide is detected when the user sweeps from one pad to a
    neighbour within ``SLIDE_WINDOW_MS``. The desktop listens to
    SLIDE_* events; other pages keep using the O/N click events.
    While a slide chain is active the O/N edge detector is muted so
    the same gesture cannot fire both a slide and a click.

    Physical buttons
    ----------------
    A+B held together within ``AB_CHORD_WINDOW_MS`` -> GLOBAL_AB
    (opens the notification / control centre overlay).
    """

    def __init__(self, event_manager):
        self.events = event_manager
        self.pads = (touchPad_P, touchPad_Y, touchPad_T,
                     touchPad_H, touchPad_O, touchPad_N)
        self.states = 0
        self.started = [0] * PAD_COUNT
        self.back_active = False
        self.back_rejected = False
        self.select_active = False
        self.select_rejected = False
        self.previous_edge = False
        self.next_edge = False
        self.wake_lock = False
        # T+H hold tracking for the desktop long-press open event.
        self._select_tracking = False
        self._select_since = 0
        self._select_hold_fired = False
        # P+Y hold tracking for the desktop grid-mode event.
        self._back_tracking = False
        self._back_since = 0
        self._back_hold_fired = False
        # Slide state
        self._slide_last_pad = -1
        self._slide_last_ms = 0
        self._slide_steps = 0
        self._slide_active = False
        # A/B button state
        self._btn_a = None
        self._btn_b = None
        self._btn_a_ms = 0
        self._btn_b_ms = 0
        self._btn_a_prev = False
        self._btn_b_prev = False
        self._ab_fired = False
        self.buttons_down = False
        self._init_buttons()

    def _init_buttons(self):
        if Pin is None:
            return
        try:
            self._btn_a = Pin(BUTTON_A_PIN, Pin.IN, Pin.PULL_UP)
            self._btn_b = Pin(BUTTON_B_PIN, Pin.IN, Pin.PULL_UP)
        except Exception:
            self._btn_a = None
            self._btn_b = None

    # --- touch pad sampling ---

    def _pressed(self, index, now):
        mask = 1 << index
        value = self.pads[index].read()
        was_pressed = bool(self.states & mask)
        threshold = (TOUCH_RELEASE_THRESHOLD if was_pressed
                     else TOUCH_PRESS_THRESHOLD)
        pressed = value < threshold
        if pressed:
            if not was_pressed:
                self.started[index] = now
            self.states |= mask
        else:
            self.states &= ~mask
            self.started[index] = 0
        return pressed

    def _chord(self, first, second, event_type, now, active, rejected):
        mask = (1 << first) | (1 << second)
        both = (self.states & mask) == mask
        either = bool(self.states & mask)

        if not either:
            return False, False
        if active or rejected:
            return active, rejected

        first_at = self.started[first]
        second_at = self.started[second]
        if both and first_at is not None and second_at is not None:
            if abs(time.ticks_diff(first_at, second_at)) <= CHORD_WINDOW_MS:
                if not self.wake_lock:
                    self.events.emit(Event(event_type))
                return True, False
            return False, True
        return False, False

    # --- slide detection ---

    def _detect_slide(self, index, now, chord_mask):
        """Called on the press edge of *index*. Returns True when the
        press is part of a slide chain (so the click edge is muted).

        *chord_mask* is a bitmask of pads currently claimed by a
        **successfully fired** P+Y or T+H chord. When either end of the
        slide transition belongs to that mask the event is suppressed so
        the chord always wins over an accidental adjacent-pad slide.
        A merely *rejected* chord (pads too far apart in time) does NOT
        claim the pads — the slide is allowed to fire as a fallback so
        the user still gets navigation feedback.
        """
        if self._slide_last_pad < 0:
            # First contact: arm the slide tracker.
            self._slide_last_pad = index
            self._slide_last_ms = now
            self._slide_steps = 0
            self._slide_active = False
            return False
        adjacent = abs(index - self._slide_last_pad) == 1
        within_window = (time.ticks_diff(now, self._slide_last_ms)
                         <= SLIDE_WINDOW_MS)
        if adjacent and within_window:
            self._slide_steps += 1
            prev_pad = self._slide_last_pad
            self._slide_last_pad = index
            self._slide_last_ms = now
            self._slide_active = True
            # Suppress the slide event only when a chord actually FIRED
            # (active), not when it was merely rejected. Bitmask test:
            pad_bit = (1 << index) | (1 << prev_pad)
            chord_conflict = bool(chord_mask & pad_bit)
            if (self._slide_steps >= SLIDE_MIN_STEPS
                    and not self.wake_lock and not chord_conflict):
                # Finger sweeps LEFT (index decreasing, N→O→H…) means
                # the user wants to advance the carousel FORWARD;
                # finger sweeps RIGHT means go BACK. This matches the
                # natural "push the icons" CoverFlow metaphor.
                if index < prev_pad:
                    event_type = SLIDE_NEXT
                else:
                    event_type = SLIDE_PREVIOUS
                self.events.emit(Event(event_type))
            return True
        # Non-adjacent or too slow: restart the chain from this pad.
        self._slide_last_pad = index
        self._slide_last_ms = now
        self._slide_steps = 0
        self._slide_active = False
        return False

    def _slide_reset(self):
        """Clear the slide chain once every pad is released."""
        self._slide_last_pad = -1
        self._slide_last_ms = 0
        self._slide_steps = 0
        self._slide_active = False

    # --- A/B buttons ---

    def _read_buttons(self, now):
        if self._btn_a is None or self._btn_b is None:
            self.buttons_down = False
            return
        a_pressed = not self._btn_a.value()
        b_pressed = not self._btn_b.value()
        # Expose the combined button state so the kernel can treat a
        # button press as wake activity, not just touch pads.
        self.buttons_down = a_pressed or b_pressed
        if a_pressed and not self._btn_a_prev:
            self._btn_a_ms = now
        if b_pressed and not self._btn_b_prev:
            self._btn_b_ms = now
        self._btn_a_prev = a_pressed
        self._btn_b_prev = b_pressed
        if a_pressed and b_pressed and not self._ab_fired:
            gap = abs(time.ticks_diff(self._btn_a_ms, self._btn_b_ms))
            if gap <= AB_CHORD_WINDOW_MS and not self.wake_lock:
                self.events.emit(Event(GLOBAL_AB))
                self._ab_fired = True
        if not a_pressed and not b_pressed:
            self._ab_fired = False

    # --- public API ---

    def reset(self):
        """Forget held contacts so wake-up cannot replay the old gesture."""
        self.states = 0
        for i in range(PAD_COUNT):
            self.started[i] = 0
        self.back_active = False
        self.back_rejected = False
        self.select_active = False
        self.select_rejected = False
        self.previous_edge = False
        self.next_edge = False
        self.wake_lock = True
        self._select_tracking = False
        self._select_hold_fired = False
        self._back_tracking = False
        self._back_hold_fired = False
        self._slide_reset()
        self._btn_a_prev = False
        self._btn_b_prev = False
        self._ab_fired = False
        self.buttons_down = False

    def release_wake_lock(self):
        # Hold the lock until both pads and buttons are released so the
        # press that woke the device cannot immediately re-trigger an
        # event (e.g. a button wake firing GLOBAL_AB on release).
        if self.states == 0 and not self.buttons_down:
            self.wake_lock = False

    def _edge(self, pressed, previous, event_type, allowed):
        if allowed and pressed and not previous and not self.wake_lock:
            self.events.emit(Event(event_type))
        return pressed

    def update(self):
        now = time.ticks_ms()
        # 1. Sample all pads and detect press edges.
        edges = [False] * PAD_COUNT
        for i in range(PAD_COUNT):
            was = bool(self.states & (1 << i))
            pressed = self._pressed(i, now)
            edges[i] = pressed and not was

        # 2. Chord detection runs FIRST so its state is authoritative
        #    when the slide detector checks for conflicts.
        self.back_active, self.back_rejected = self._chord(
            PAD_P, PAD_Y, BACK, now, self.back_active, self.back_rejected)
        self.select_active, self.select_rejected = self._chord(
            PAD_T, PAD_H, SELECT, now,
            self.select_active, self.select_rejected)

        # 2b. Track how long the T+H chord has been held and fire
        #     SELECT_HOLD once, after SELECT_HOLD_MS of continuous hold.
        #     The desktop listens to this instead of the instant SELECT
        #     so a slide sweeping over T/H cannot open an app by
        #     accident. One-shot per chord: releasing both pads re-arms.
        if self.select_active:
            if not self._select_tracking:
                self._select_tracking = True
                self._select_since = now
                self._select_hold_fired = False
            elif (not self._select_hold_fired and not self.wake_lock
                  and time.ticks_diff(now, self._select_since)
                  >= SELECT_HOLD_MS):
                self.events.emit(Event(SELECT_HOLD))
                self._select_hold_fired = True
        else:
            self._select_tracking = False

        # 2c. Track the P+Y chord hold and fire PY_HOLD once after
        #     GRID_HOLD_MS, then PY_RELEASE once when the chord is let go.
        #     The desktop toggles its tiled 2x4 icon grid on these; other
        #     pages ignore them. BACK (the immediate P+Y chord) still
        #     fires separately and is what apps use to pop a page.
        if self.back_active:
            if not self._back_tracking:
                self._back_tracking = True
                self._back_since = now
                self._back_hold_fired = False
            elif (not self._back_hold_fired and not self.wake_lock
                  and time.ticks_diff(now, self._back_since)
                  >= GRID_HOLD_MS):
                self.events.emit(Event(PY_HOLD))
                self._back_hold_fired = True
        else:
            if self._back_hold_fired and not self.wake_lock:
                self.events.emit(Event(PY_RELEASE))
            self._back_tracking = False
            self._back_hold_fired = False

        # Build a bitmask of pads claimed by a SUCCESSFULLY FIRED chord.
        # Only active chords claim pads; rejected ones do NOT, so the
        # slide detector can still fire as a navigation fallback when
        # the user's two-finger press was too slow for the chord window.
        # Integer bitmask: zero heap allocation, safe on minimal
        # MicroPython builds that lack the set type.
        chord_mask = 0
        if self.back_active:
            chord_mask |= (1 << PAD_P) | (1 << PAD_Y)
        if self.select_active:
            chord_mask |= (1 << PAD_T) | (1 << PAD_H)
        # Same-frame double edge: chord state machine hasn't latched yet
        # but both pads just arrived — treat as active for suppression.
        if edges[PAD_P] and edges[PAD_Y]:
            chord_mask |= (1 << PAD_P) | (1 << PAD_Y)
        if edges[PAD_T] and edges[PAD_H]:
            chord_mask |= (1 << PAD_T) | (1 << PAD_H)

        # 3. Slide detection, suppressed only for actively-fired chords.
        slide_muted = False
        for i in range(PAD_COUNT):
            if edges[i]:
                if self._detect_slide(i, now, chord_mask):
                    slide_muted = True

        # 4. O/N click edges: muted while a chord is active or a slide
        #    chain is in progress.
        chord_active = (self.back_active or self.select_active
                        or bool(chord_mask))
        nav_allowed = (not chord_active and not slide_muted
                       and not self._slide_active)
        self.previous_edge = self._edge(
            edges[PAD_O], self.previous_edge, NAV_PREVIOUS, nav_allowed)
        self.next_edge = self._edge(
            edges[PAD_N], self.next_edge, NAV_NEXT, nav_allowed)

        # 5. Physical A/B buttons.
        self._read_buttons(now)

        if self.states == 0:
            self._slide_reset()
        if self.wake_lock and self.states == 0 and not self.buttons_down:
            self.wake_lock = False
        # Activity signal includes buttons so a button press can wake the
        # display from sleep, not just a touch pad.
        return self.states != 0 or self.buttons_down

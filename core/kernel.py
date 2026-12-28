import time
from core.event import BACK, GLOBAL_AB
from ui.theme import Theme


class Scheduler:
    """Adaptive frame scheduler.

    The kernel keeps two rates: a fast one for animations, transitions
    and active touch, and a slow idle one when nothing on screen is
    changing. Switching is done with ``set_idle()``; ``wait()`` always
    paces against whichever interval is currently selected, so idle
    frames cost the CPU far less than a fixed 25 FPS loop.
    """
    def __init__(self, fps=25, idle_fps=10):
        self.fast_interval = 1000 // fps
        self.idle_interval = 1000 // idle_fps
        self.interval = self.fast_interval
        self.last = time.ticks_ms()

    def set_idle(self, idle):
        self.interval = self.idle_interval if idle else self.fast_interval

    def wait(self):
        now = time.ticks_ms()
        delta = time.ticks_diff(now, self.last)
        if delta < self.interval:
            time.sleep_ms(self.interval - delta)
        now = time.ticks_ms()
        elapsed = time.ticks_diff(now, self.last)
        self.last = now
        return elapsed


class Kernel:
    RECLAIM_INTERVAL_MS = 500
    BUSY_HOLD_MS = 500
    # CPU clock while asleep. Dropping from the usual 160/240 MHz to
    # 40 MHz is the single biggest sleep saving after turning the panel
    # off; touch/button polling still runs at the fast rate so a quick
    # tap wakes the board.
    SLEEP_CPU_FREQ = 40000000

    def __init__(self, display, scheduler, input, events, navigation,
                 context=None, status_bar=None):
        self.display = display
        self.scheduler = scheduler
        self.input = input
        self.events = events
        self.navigation = navigation
        self.context = context
        self.status_bar = status_bar
        self.last_page = None
        self.sleep_drawn = False
        self.wake_armed = False
        self.last_reclaim = time.ticks_ms()
        self.busy_until = time.ticks_add(time.ticks_ms(), 2000)
        self._transition_was_active = False
        # Deep-sleep bookkeeping: whether we already dropped power, and
        # the CPU frequency to restore on wake (captured once, lazily).
        self._sleep_lowpower = False
        self._run_freq = None

    def _reclaim(self, force=False):
        if self.context and hasattr(self.context, "memory"):
            self.context.memory.collect_if_needed(force=force)

    def _reclaim_tick(self):
        now = time.ticks_ms()
        if time.ticks_diff(now, self.last_reclaim) >= self.RECLAIM_INTERVAL_MS:
            self.last_reclaim = now
            self._reclaim()

    def _apply_brightness(self):
        if self.context and self.context.display:
            self.context.display.set_brightness(self.context.power.brightness)

    def _auto_brightness_enabled(self):
        if not self.context:
            return True
        try:
            return bool(self.context.config.get("auto_brightness", True))
        except Exception:
            return True

    def _apply_invert(self):
        """Re-assert the night theme. poweron() resets panel state, so
        this must run after every wake."""
        if not self.context:
            return
        try:
            on = bool(self.context.config.get("night_theme", False))
        except Exception:
            on = False
        try:
            self.display.set_invert(on)
        except Exception:
            pass

    def _set_cpu_freq(self, freq):
        if freq is None:
            return
        try:
            import machine
            machine.freq(freq)
        except Exception:
            pass

    def _capture_run_freq(self):
        if self._run_freq is not None:
            return self._run_freq
        try:
            import machine
            self._run_freq = machine.freq()
        except Exception:
            self._run_freq = None
        return self._run_freq

    def _enter_sleep(self):
        """Drop to a genuinely low-power state: panel off + CPU downclock.

        The old sleep path only cleared the framebuffer once and kept the
        panel lit and the CPU at full speed, so "sleep" saved nothing.
        Touch/button polling continues at the fast rate (the scheduler is
        kept non-idle by the caller) so a tap still wakes the board.
        """
        if self._sleep_lowpower:
            return
        run = self._capture_run_freq()
        self._set_cpu_freq(self.SLEEP_CPU_FREQ)
        try:
            self.display.poweroff()
        except Exception:
            try:
                self.display.set_brightness(0)
            except Exception:
                pass
        self._sleep_lowpower = True
        self._run_freq = run

    def _exit_sleep(self):
        if not self._sleep_lowpower:
            return
        self._sleep_lowpower = False
        self._set_cpu_freq(self._run_freq)
        try:
            self.display.poweron()
        except Exception:
            pass
        # poweron() clears contrast/invert, so restore both.
        self._apply_brightness()
        self._apply_invert()

    def _handle_crash(self, page, exc):
        from core.error_page import ErrorPage, RestartPage
        if isinstance(page, ErrorPage):
            self.navigation.remove(page)
            current = self.navigation.current()
            if current:
                current.invalidate()
            return
        try:
            name = getattr(page, "name", None) or page.__class__.__name__
        except Exception:
            name = "App"
        self.events.clear()
        try:
            self.input.reset()
        except Exception:
            pass
        self.navigation.remove(page)
        if self.navigation.current() is None:
            # The crashed page was the stack root (e.g. Home itself):
            # park a RestartPage underneath so dismissing the error
            # dialog never leaves the kernel with nothing to render.
            self.navigation.push(RestartPage())
        self.navigation.push(ErrorPage(name, exc))
        # Push a notification so the control centre keeps a record of
        # the crash even after the error dialog is dismissed.
        try:
            from apps.controlcenter import notify
            notify((name + " crashed")[:32])
        except Exception:
            pass
        self.last_page = None
        self.sleep_drawn = False
        self._reclaim(force=True)

    def _dispatch(self, event):
        if self.context and self.context.power.activity():
            return False
        page = self.navigation.current()
        if not page:
            return False
        # Global A+B chord toggles the control centre overlay. When the
        # overlay is already on top its own on_event returns BACK and the
        # generic path below pops it; otherwise we push a fresh instance.
        if event.type == GLOBAL_AB:
            from apps.controlcenter import ControlCenter
            if not isinstance(page, ControlCenter):
                self.navigation.push(ControlCenter(self.context))
                return False
        try:
            result = page.on_event(event)
        except Exception as exc:
            self._handle_crash(page, exc)
            return True
        if result == BACK:
            self.navigation.pop()
            current = self.navigation.current()
            if current:
                current.invalidate()
            # Swallow the rest of this gesture: a P+Y that popped a page
            # must not also fire PY_HOLD on the page underneath (which
            # would drop the desktop into grid mode just because the user
            # kept holding to go back). wake_lock clears once every pad
            # and button is released.
            try:
                self.input.wake_lock = True
            except Exception:
                pass
            self._reclaim()
            return False
        current = self.navigation.current()
        if not current:
            return False
        if isinstance(result, tuple):
            current.invalidate(result)
        else:
            current.invalidate()
        return False

    def _draw_full(self, page):
        self.display.begin_frame()
        self.display.clear()
        page.draw(self.display)
        if self.status_bar is not None:
            self.status_bar.draw(self.display)
        page.validate()
        self.display.update()

    def _draw_dirty(self, page, status_changed):
        strip_h = Theme.STRIP_HEIGHT
        full, rect = page.take_dirty()
        if full or self.last_page is not page:
            self._draw_full(page)
            return
        if rect is None and not status_changed:
            return
        if not self.display.supports_partial:
            self._draw_full(page)
            return
        # Redraw the page rect and the chrome strip as two separate
        # regions. The old code merged them into one clear rect, but
        # page.draw_dirty() only guarantees to repaint its own dirty
        # part (e.g. the Timer's number label) — everything else
        # inside the merged region (the title line) was cleared
        # without being redrawn, corrupting the display whenever a
        # touch-key highlight change coincided with a page update.
        self.display.begin_frame()
        if rect is not None:
            self.display.clear(rect)
            page.draw_dirty(self.display, rect)
        if status_changed:
            self.display.clear((0, 0, self.display.WIDTH, strip_h))
            if self.status_bar is not None:
                self.status_bar.draw(self.display)
        page.validate()
        self.display.update()

    @staticmethod
    def _ease(progress):
        if progress < 0:
            progress = 0
        elif progress > 1024:
            progress = 1024
        return (progress * progress * (3072 - 2 * progress)) // 1048576

    def _draw_transition(self):
        old_page = self.navigation.transition_old
        new_page = self.navigation.transition_new
        progress = self._ease(self.navigation.transition_progress())
        direction = self.navigation.transition_direction
        shift = (self.display.WIDTH * progress) // 1024
        self.display.begin_frame()
        self.display.clear()
        self.display.set_offset(-shift if direction > 0 else shift, 0)
        old_page.draw(self.display)
        self.display.set_offset(
            self.display.WIDTH - shift if direction > 0 else shift - self.display.WIDTH, 0)
        new_page.draw(self.display)
        self.display.reset_offset()
        if self.status_bar is not None:
            self.status_bar.draw(self.display)
        self.display.update()

    def _render(self, page, transition_active, status_changed=False):
        if transition_active:
            self._draw_transition()
            self._transition_was_active = True
            return
        if self._transition_was_active:
            self._transition_was_active = False
            self._reclaim(force=True)
        self._draw_dirty(page, status_changed)
        self.last_page = page

    def run(self):
        while True:
            self.step()

    def _update_ambient(self, delta_ms, sleeping):
        if not self._auto_brightness_enabled():
            return
        ambient = self.context.ambient
        target = ambient.update(delta_ms, sleeping)
        if target is None:
            return
        self.context.power.set_brightness(target)
        self._apply_brightness()

    def _update_rate(self, busy):
        now = time.ticks_ms()
        if busy:
            self.busy_until = time.ticks_add(now, self.BUSY_HOLD_MS)
        self.scheduler.set_idle(time.ticks_diff(self.busy_until, now) <= 0)

    def step(self):
        delta_ms = self.scheduler.wait()
        active = self.input.update()
        event = self.events.poll()
        if self.context:
            power = self.context.power
            timeout = self.context.config.get("sleep_timeout", 60)
            power.update(delta_ms, timeout)
            self.context.battery.update(delta_ms, power.is_sleeping())
            self._update_ambient(delta_ms, power.is_sleeping())
            if power.is_sleeping():
                if power.observe_wake(active, delta_ms):
                    power.wake()
                    self._exit_sleep()
                    self.input.reset()
                    self.events.clear()
                    event = None
                    self.sleep_drawn = False
                    self._apply_brightness()
                    page = self.navigation.current()
                    if page:
                        page.invalidate()
                else:
                    if not self.sleep_drawn:
                        self.display.begin_frame()
                        self.display.clear()
                        self.display.update()
                        self._enter_sleep()
                        self.sleep_drawn = True
                    # Keep polling input at the FAST rate while asleep so a
                    # quick tap still wakes the board. The heavy saving now
                    # comes from _enter_sleep() (panel off + CPU at 40 MHz),
                    # not from throttling the poll — throttling is what made
                    # taps get missed before.
                    self.scheduler.set_idle(False)
                    return
            self._reclaim_tick()

        status_changed = (self.status_bar.update(delta_ms)
                          if self.status_bar is not None else False)

        events_seen = 0
        while event:
            events_seen += 1
            if self._dispatch(event):
                break
            event = self.events.poll()

        page = self.navigation.current()
        if not page:
            return
        try:
            changed = page.update(delta_ms)
        except Exception as exc:
            self._handle_crash(page, exc)
            return
        if changed:
            page.invalidate(changed if isinstance(changed, tuple) else None)
        transition_active = self.navigation.update(delta_ms)
        self._update_rate(bool(events_seen) or bool(changed)
                          or status_changed or transition_active
                          or self.input.states != 0)
        try:
            self._render(page, transition_active, status_changed)
        except Exception as exc:
            self._handle_crash(page, exc)
            return
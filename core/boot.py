from drivers import Display
from drivers import Input
from drivers import detect_safe_mode
from core.kernel import Scheduler
from core.event import EventManager
from core.app_manager import AppManager
from core.navigation import Navigation
from core.kernel import Kernel
from apps.registry import load_apps, load_safe_apps
from apps.home import Home
from plugins import load_plugins
from services import SystemContext
from ui.status_bar import StatusBar

class Boot:
    def __init__(self):
        # Safe-mode gesture is sampled before any service or display work
        # so a broken config or plugin cannot block the recovery path.
        self.safe_mode = detect_safe_mode()
        self.context = SystemContext(safe_mode=self.safe_mode)
        self.display = Display()
        self.context.display = self.display
        self.scheduler = Scheduler(fps=25, idle_fps=10)
        self.events = EventManager()
        self.input = Input(self.events)
        self.status_bar = StatusBar(self.context.clock,
                                    self.context.battery, self.input,
                                    safe_mode=self.safe_mode)
        self.app_manager = AppManager()
        if self.safe_mode:
            # Core apps only; plugins are skipped entirely so a faulty
            # third-party module cannot prevent the system from coming up.
            self.app_manager.load(load_safe_apps())
        else:
            self.app_manager.load(load_apps() + load_plugins())
        self.navigation = Navigation(transition_ms=120)
        # Expose the manager and the stack on the context so system
        # pages (e.g. the Tasks switcher) can launch apps without
        # holding their own references.
        self.context.app_manager = self.app_manager
        self.context.navigation = self.navigation
        self.navigation.push(Home(self.app_manager, self.navigation, self.context))
        # First-boot guide: shown once on a fresh system, skipped in safe
        # mode (which is a recovery path, not a first-run experience).
        if not self.safe_mode and not self.context.config.get("onboarded", False):
            from apps.onboarding import Onboarding
            self.navigation.push(Onboarding(self.context))
        if self.safe_mode:
            # Also log it to the notification ring so the reason is
            # visible in the control centre after the banner is read.
            try:
                from apps.controlcenter import notify
                notify("Booted in SAFE MODE")
            except Exception:
                pass
        self.kernel = Kernel(
            self.display,
            self.scheduler,
            self.input,
            self.events,
            self.navigation,
            self.context,
            self.status_bar,
        )
        self._apply_boot_brightness()
        self._apply_boot_theme()

    def _apply_boot_theme(self):
        # Full-screen invert ("night theme") is a panel command; apply the
        # persisted preference before the first frame is shown.
        try:
            on = bool(self.context.config.get("night_theme", False))
        except Exception:
            on = False
        if on:
            self.display.set_invert(True)

    def _apply_boot_brightness(self):
        config = self.context.config
        auto = config.get("auto_brightness", True)
        if auto and self.context.ambient.available():
            # Let the ambient light service drive the first sample; the
            # kernel will apply it on the next _update_ambient tick.
            return
        level = config.get("brightness", 80)
        self.context.power.set_brightness(level)
        self.display.set_brightness(level)

    def start(self):
        self.kernel.run()

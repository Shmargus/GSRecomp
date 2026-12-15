#!/usr/bin/env python3
"""Build Studio for Linux: one window for every developer build, regeneration
and release script. Opened by "Build Studio.sh" (Windows: "Build Studio.bat",
build_studio.ps1). It only starts the existing scripts; they keep their own checks."""
from datetime import datetime
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import threading
import time
import zlib

try:
    import gi
    gi.require_version("Gtk", "4.0")
    from gi.repository import Gio, GLib, Gtk
except (ImportError, ValueError) as error:
    sys.exit(f"Build Studio needs GTK 4 and its Python bindings (CachyOS: gtk4 python-gobject): {error}")

ROOT = Path(__file__).resolve().parents[1]
LOGS = ROOT / "local/build-studio"
RELEASES = ROOT / "Releases"
SETTINGS = ROOT / "local/build_studio_linux.json"
GAMES = {"BrokenSeal": "The Broken Seal", "LostAge": "The Lost Age"}
CHOICES = {"Both": "Both games", **GAMES}
PLATFORMS = {"windows": "Windows x64", "linux": "Linux x64", "linux-arm64": "Linux ARM64", "android": "Android"}
OUTPUTS = {
    "The Broken Seal": ROOT / "The Broken Seal/build/gs011_opt/GoldenSunRecomp",
    "The Lost Age": ROOT / "The Lost Age/build/tla-linux/TLARecomp",
    "Launcher": ROOT / "GoldenSunLauncher",
}
# One window per collection folder; another checkout has its own.
APP_ID = f"io.github.shmargus.gsrecomp.BuildStudio.c{zlib.crc32(str(ROOT).encode()):08x}"
STEP = re.compile(r"\[(\d+)/(\d+)\]")


def running_builds():
    """Build programs running now, from the one list in build_guard.ps1."""
    guard = (ROOT / "scripts/build_guard.ps1").read_text(encoding="utf-8-sig")
    watched = set(re.findall(r"'([^']+)'", guard.split("@(", 1)[1].split(")", 1)[0])) | {"gba_recompile"}
    return sorted(watched & set(subprocess.check_output(["ps", "-eo", "comm="], text=True).split()))


def built(path):
    if not path.is_file():
        return "Not built yet"
    info = path.stat()
    return f"Built {datetime.fromtimestamp(info.st_mtime):%d %b, %H:%M}" if info.st_size else "Broken (empty file)"


class Studio(Gtk.Application):
    def __init__(self):
        super().__init__(application_id=APP_ID)
        self.job = None
        self.picker = None
        self.saved = {"page": "games", "game": "Both", "regen": "Both", "light": False, "roms": {},
                      "platforms": ["linux"], "test": True, "version": ""}
        try:
            saved = json.loads(SETTINGS.read_text(encoding="utf-8"))
            self.saved.update({key: value for key, value in saved.items()
                               if isinstance(value, type(self.saved.get(key)))})
        except (OSError, ValueError, AttributeError):
            pass
        self.roms = {}
        for game in GAMES.values():
            rom = Path(self.saved["roms"].get(game) or ROOT / "ROMs" / f"{game}.gba")
            self.roms[game] = rom if rom.is_file() else None

    # ------------------------------------------------------------- the window
    def do_activate(self):
        if self.get_active_window():
            self.get_active_window().present()
            return
        self.window = Gtk.ApplicationWindow(application=self, title="Build Studio - Golden Sun Recompiled",
                                            default_width=1080, default_height=740)
        self.window.connect("close-request", self.close_requested)
        self.stack = Gtk.Stack(vhomogeneous=False)
        side = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=6)
        side.append(Gtk.StackSidebar(stack=self.stack, vexpand=True))
        for title, folder in (("Releases folder", RELEASES), ("Build logs", LOGS)):
            self.button(side, title, lambda folder=folder: self.open_folder(folder), margin_start=8, margin_end=8)
        side.get_last_child().set_margin_bottom(8)

        main = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10, hexpand=True)
        self.margins(main, 20)
        main.append(self.stack)
        self.games_page()
        self.regenerate_page()
        self.releases_page()
        self.extras_page()
        self.stack.set_visible_child_name(self.saved["page"])

        row = Gtk.Box(spacing=12, margin_top=10)
        self.status = Gtk.Label(label="Idle", xalign=0, hexpand=True, wrap=True, selectable=True)
        self.elapsed = Gtk.Label()
        row.append(self.status)
        row.append(self.elapsed)
        self.stop = self.button(row, "Stop", self.ask_stop)
        main.append(row)
        self.progress = Gtk.ProgressBar()
        main.append(self.progress)
        scroll = Gtk.ScrolledWindow(vexpand=True, has_frame=True)
        self.log_view = Gtk.TextView(editable=False, monospace=True, cursor_visible=False,
                                     wrap_mode=Gtk.WrapMode.WORD_CHAR, left_margin=10, top_margin=8)
        scroll.set_child(self.log_view)
        main.append(scroll)
        self.log = self.log_view.get_buffer()
        self.log_end = self.log.create_mark(None, self.log.get_end_iter(), False)

        layout = Gtk.Box()
        layout.append(side)
        layout.append(Gtk.Separator(orientation=Gtk.Orientation.VERTICAL))
        layout.append(main)
        self.window.set_child(layout)
        self.update()
        self.window.present()

    @staticmethod
    def margins(widget, size):
        for edge in ("top", "bottom", "start", "end"):
            getattr(widget, f"set_margin_{edge}")(size)

    def page(self, name, title, lead):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        box.append(Gtk.Label(label=title, xalign=0, css_classes=["title-2"]))
        self.hint(box, lead)
        self.stack.add_titled(box, name, title)
        return box

    @staticmethod
    def hint(box, text=""):
        label = Gtk.Label(label=text, xalign=0, wrap=True, css_classes=["dim-label"])
        box.append(label)
        return label

    @staticmethod
    def button(box, title, action, **properties):
        button = Gtk.Button(label=title, halign=Gtk.Align.START, **properties)
        button.connect("clicked", lambda *_: action())
        box.append(button)
        return button

    def check(self, box, title, active=False):
        check = Gtk.CheckButton(label=title, active=active)
        check.connect("toggled", lambda *_: self.update())
        box.append(check)
        return check

    @staticmethod
    def choice(box, selected):
        """Both games or one, as a row of joined buttons."""
        row = Gtk.Box(css_classes=["linked"])
        buttons = {}
        for code, title in CHOICES.items():
            buttons[code] = Gtk.ToggleButton(label=title, group=buttons.get("Both"))
            row.append(buttons[code])
        buttons.get(selected, buttons["Both"]).set_active(True)
        box.append(row)
        return lambda: next((code for code, button in buttons.items() if button.get_active()), "Both")

    def games_page(self):
        page = self.page("games", "Developer Launcher", "Builds the developer games and the launcher that runs them. "
                         "Close the launcher and any running game first.")
        self.game = self.choice(page, self.saved["game"])
        grid = Gtk.Grid(column_spacing=24, row_spacing=6)
        self.built, self.rom_names = {}, {}
        for row, name in enumerate(OUTPUTS):
            grid.attach(Gtk.Label(label=name, xalign=0), 0, row, 1, 1)
            self.built[name] = Gtk.Label(xalign=0)
            grid.attach(self.built[name], 1, row, 1, 1)
            if name in self.roms:
                choose = Gtk.Button(label="Choose ROM…")
                choose.connect("clicked", lambda *_, game=name: self.choose_rom(game))
                grid.attach(choose, 2, row, 1, 1)
                self.rom_names[name] = Gtk.Label(xalign=0)
                grid.attach(self.rom_names[name], 3, row, 1, 1)
        page.append(grid)
        self.light = self.check(page, "Use fewer system resources", self.saved["light"])
        self.hint(page, "Caps the build at half your processor and memory. Slower, and a build that needs more "
                        "memory will fail.")
        self.games_check = self.check(page, "Only check the tools (builds and changes nothing)")
        self.run_games = self.button(page, "Build", self.build_games, css_classes=["suggested-action"])

    def regenerate_page(self):
        page = self.page("regenerate", "Regenerate code", "Translates the ROM into game code again. Needed after a "
                         "ROM-configuration or translator change; build the game afterwards. Uses the ROMs chosen on "
                         "Developer Launcher.")
        self.regen = self.choice(page, self.saved["regen"])
        self.run_regen = self.button(page, "Regenerate", self.regenerate, css_classes=["suggested-action"])

    def releases_page(self):
        page = self.page("releases", "Releases", "Player packages for both games, written to the Releases folder. "
                         "Uses the ROMs chosen on Developer Launcher.")
        row = Gtk.Box(spacing=20)
        self.platforms = {code: self.check(row, title, code in self.saved["platforms"])
                          for code, title in PLATFORMS.items()}
        page.append(row)
        self.version = Gtk.Entry(placeholder_text="Version", text=self.saved["version"], halign=Gtk.Align.START)
        page.append(self.version)
        self.test = self.check(page, "Test both packaged game builders (desktop)", self.saved["test"])
        row = Gtk.Box(spacing=20)
        self.launcher_only = self.check(row, "Launcher only")
        self.ashley = self.check(row, "Ashley Edition (desktop)")
        page.append(row)
        self.run_release = self.button(page, "Make release", self.release, css_classes=["suggested-action"])

    def extras_page(self):
        page = self.page("extras", "Launcher & Android", "Builds that leave the games alone.")
        self.run_launcher = self.button(
            page, "Rebuild launcher",
            lambda: self.start("Launcher build", [["bash", "scripts/build_linux.sh", "launcher"]]))
        self.hint(page, "Rebuilds GoldenSunLauncher after launcher changes. Close the launcher first.")
        page.append(Gtk.Separator())
        self.profiling = self.check(page, "Profiling app (cost probe and frame timing in every game)")
        self.mali = self.check(page, "Mali test app (graphics switches in Settings; installs side-by-side)")
        self.profiling.connect("toggled", lambda box: box.get_active() and self.mali.set_active(False))
        self.mali.connect("toggled", lambda box: box.get_active() and self.profiling.set_active(False))
        self.android_check = self.check(page, "Only check the Android tools")
        self.run_android = self.button(page, "Build app", self.android)
        self.hint(page, "Android sideload test copy in Releases/android. Use Releases for one to share.")
        page.append(Gtk.Separator())
        self.run_windows = self.button(page, "Build Windows developer version", self.windows_developer)
        self.hint(page, "Both games and the launcher for a Windows PC, in local/build-studio/windows-dev.")

    def update(self):
        """Enable what applies to the current choices; nothing while a build runs."""
        if not hasattr(self, "log"):
            return
        idle = self.job is None
        self.stack.set_sensitive(idle)
        self.stop.set_visible(not idle)
        self.light.set_sensitive(not self.games_check.get_active())
        self.run_games.set_label("Check tools" if self.games_check.get_active() else "Build")
        self.run_android.set_label("Check tools" if self.android_check.get_active() else "Build app")
        for box in (self.profiling, self.mali):
            box.set_sensitive(not self.android_check.get_active())
        launcher_only = self.launcher_only.get_active()
        self.platforms["android"].set_sensitive(not launcher_only)
        desktop = any(code != "android" for code in self.selected_platforms())
        self.test.set_sensitive(desktop and not launcher_only)
        self.ashley.set_sensitive(desktop and not launcher_only)
        self.run_release.set_sensitive(bool(self.selected_platforms()))
        for name, path in OUTPUTS.items():
            self.built[name].set_text(built(path))
        for game, rom in self.roms.items():
            self.rom_names[game].set_text(rom.name if rom else "No ROM chosen")
            self.rom_names[game].set_tooltip_text(str(rom) if rom else None)

    def selected_platforms(self):
        return [code for code, box in self.platforms.items() if box.get_active() and box.get_sensitive()]

    def open_folder(self, folder):
        folder.mkdir(parents=True, exist_ok=True)
        Gio.AppInfo.launch_default_for_uri(folder.as_uri(), None)

    def ask(self, question, yes, action):
        dialog = Gtk.AlertDialog(message=question, buttons=["Cancel", yes], cancel_button=0, default_button=0)

        def answered(dialog, result):
            try:
                if dialog.choose_finish(result) == 1:
                    action()
            except GLib.Error:  # dismissed
                pass
        dialog.choose(self.window, None, answered)

    def choose_rom(self, game):
        if self.picker is not None:
            return
        rom_filter = Gtk.FileFilter(name="GBA ROMs", patterns=["*.gba", "*.GBA"])
        folder = self.roms[game].parent if self.roms[game] else ROOT / "ROMs"
        self.picker = Gtk.FileDialog(title=f"Choose a {game} ROM", default_filter=rom_filter)
        if folder.is_dir():
            self.picker.set_initial_folder(Gio.File.new_for_path(str(folder)))

        def picked(dialog, result):
            self.picker = None
            try:
                path = dialog.open_finish(result).get_path()
            except GLib.Error:  # cancelled
                return
            if path:
                self.roms[game] = Path(path)
                self.save_settings()
                self.update()
        self.picker.open(self.window, None, picked)

    def save_settings(self):
        self.saved.update(
            page=self.stack.get_visible_child_name(), game=self.game(), regen=self.regen(),
            light=self.light.get_active(), test=self.test.get_active(), version=self.version.get_text().strip(),
            platforms=[code for code, box in self.platforms.items() if box.get_active()],
            roms={game: str(rom) for game, rom in self.roms.items() if rom})
        try:
            SETTINGS.parent.mkdir(parents=True, exist_ok=True)
            SETTINGS.write_text(json.dumps(self.saved, indent=2), encoding="utf-8")
        except OSError as error:
            self.status.set_text(f"Choices could not be saved: {error}")

    # ------------------------------------------------------------------- jobs
    def rom(self, game):
        rom = self.roms[game]
        if rom is None or not rom.is_file():
            raise ValueError(f"Choose a {game} ROM on the Developer Launcher page first.")
        return str(rom)

    def game_commands(self, choice, generate):
        commands = []
        if choice != "LostAge":
            action = "generate-broken-seal" if generate else "broken-seal"
            commands.append(["bash", "scripts/build_linux.sh", action, self.rom("The Broken Seal")])
        if choice != "BrokenSeal":
            commands.append(["bash", "The Lost Age/scripts/tla_build.sh", "--rom", self.rom("The Lost Age"),
                             *(["--generate-only"] if generate else [])])
        return commands

    def build_games(self):
        if self.games_check.get_active():
            self.start("Tool check", [["bash", "scripts/build_linux.sh", "check"]])
            return
        choice = self.game()
        self.start(f"{CHOICES[choice]} build", lambda: [
            *self.game_commands(choice, False), ["bash", "scripts/build_linux.sh", "launcher"]],
            percent=50 if self.light.get_active() else 90)

    def regenerate(self):
        choice = self.regen()
        self.start(f"{CHOICES[choice]} code", lambda: self.game_commands(choice, True))

    def targets(self, platforms, *options):
        command = [sys.executable, "-u", "scripts/build_studio_targets.py",
                   "--rom", self.rom("The Broken Seal"), "--tla-rom", self.rom("The Lost Age")]
        for code in platforms:
            command += ["--platform", code]
        return [[*command, *options]]

    def release(self):
        version = self.version.get_text().strip()
        if version and not re.fullmatch(r"[A-Za-z0-9._-]+", version):
            self.status.set_text("Use letters, digits, periods, hyphens and underscores in the version.")
            return
        platforms = self.selected_platforms()
        options = ["--version", version] if version else []
        if self.launcher_only.get_active():
            options.append("--launcher-only")
        if not (self.test.get_sensitive() and self.test.get_active()):
            options.append("--skip-builder-tests")
        if self.ashley.get_sensitive() and self.ashley.get_active():
            options.append("--ashley-edition")

        def go():
            self.start("Release", lambda: self.targets(platforms, *options))
        if version:
            go()
        else:
            self.ask("Build without a version? The launcher will skip update checks.", "Build", go)

    def windows_developer(self):
        self.start("Windows developer build", lambda: self.targets(["windows"], "--developer"))

    def android(self):
        command = [sys.executable, "-u", "scripts/android/build_apk.py"]
        if self.android_check.get_active():
            self.start("Android tool check", [[*command, "--check-tools"]])
        elif self.mali.get_active():
            self.start("Android Mali test app", [[*command, "--mali-test"]])
        elif self.profiling.get_active():
            self.start("Android profiling app", [[*command, "--profiling"]])
        else:
            self.start("Android app", [command])

    def start(self, name, commands, percent=90):
        """Run the commands in order inside one systemd scope, which holds the
        processor and memory cap and lets Stop end everything they started."""
        if self.job:
            return
        try:
            commands = commands() if callable(commands) else commands
            busy = running_builds()
            if busy:
                raise ValueError(f"Another build is running ({', '.join(busy)}). Wait for it to finish first.")
            self.save_settings()
            LOGS.mkdir(parents=True, exist_ok=True)
            slug = re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")
            path = LOGS / f"{datetime.now():%Y%m%d-%H%M%S}-{slug}.log"
            log = path.open("w", encoding="utf-8")
        except (OSError, ValueError, subprocess.SubprocessError) as error:
            self.status.set_text(str(error))
            return
        cores = os.cpu_count() or 1
        memory = os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES") * percent // 100
        env = {**os.environ, "CMAKE_BUILD_PARALLEL_LEVEL": str(max(1, cores * percent // 100)),
               "GSR_BUILD_MEMORY_MIB": str(memory >> 20), "PYTHON": sys.executable, "PYTHONUNBUFFERED": "1"}
        env.setdefault("CC", "gcc")
        env.setdefault("CXX", "g++")
        env.setdefault("GSR_LINUX_WORK", str(LOGS / "release-work"))
        unit = f"gsr-build-studio-{os.getpid()}-{time.monotonic_ns()}.scope"
        script = " && ".join(shlex.join(command) for command in commands)
        try:
            process = subprocess.Popen(
                ["systemd-run", "--user", "--scope", "--quiet", "--collect", f"--unit={unit}",
                 f"--property=CPUQuota={cores * percent}%", f"--property=MemoryMax={memory}",
                 "bash", "-c", script],
                cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                text=True, errors="replace")
        except OSError as error:
            log.close()
            self.status.set_text(f"Could not start {name}: {error}")
            return
        self.job = {"name": name, "unit": unit, "started": time.monotonic(), "stopped": False, "last": "",
                    "process": process, "log": path, "measured": False}
        self.log.set_text("")
        self.progress.set_fraction(0)
        self.status.set_text(name)
        self.update()
        GLib.timeout_add(500, self.tick, self.job)
        threading.Thread(target=self.read, args=(process, log), daemon=True).start()

    def read(self, process, log):
        """Off the window's thread: log file first, then the window, in batches."""
        pending, shown = [], time.monotonic()
        with log:
            for line in process.stdout:
                log.write(line)
                log.flush()
                pending.append(line)
                if time.monotonic() - shown > 0.1:
                    GLib.idle_add(self.append, pending)
                    pending, shown = [], time.monotonic()
        GLib.idle_add(self.append, pending)
        GLib.idle_add(self.finished, process.wait())

    def append(self, lines):
        visible = []
        for line in lines:
            if line.startswith("@release-stage "):
                self.status.set_text(line.removeprefix("@release-stage ").strip())
                self.job["measured"] = False
                continue
            step = STEP.match(line)
            if step and int(step[2]):
                self.job["measured"] = True
                self.progress.set_fraction(int(step[1]) / int(step[2]))
            if line.strip():
                self.job["last"] = line.strip()
            visible.append(line)
        self.log.insert(self.log.get_end_iter(), "".join(visible))
        if self.log.get_char_count() > 400000:  # the log file has everything
            self.log.delete(self.log.get_start_iter(), self.log.get_iter_at_offset(200000))
        self.log_view.scroll_mark_onscreen(self.log_end)

    def clock(self, job):
        seconds = int(time.monotonic() - job["started"])
        return f"{seconds // 3600:02}:{seconds // 60 % 60:02}:{seconds % 60:02}"

    def tick(self, job):
        if self.job is not job:
            return False
        self.elapsed.set_text(self.clock(job))
        if not job["measured"]:
            self.progress.pulse()
        return True

    def finished(self, code):
        job, self.job = self.job, None
        self.elapsed.set_text(self.clock(job))
        self.progress.set_fraction(1 if code == 0 else 0)
        if job["stopped"]:
            self.status.set_text(f"{job['name']} stopped")
        elif code == 0:
            self.status.set_text(f"{job['name']} finished")
        else:
            self.status.set_text(f"{job['name']} failed: {job['last'] or f'exit code {code}'}\nLog: {job['log']}")
        self.update()

    def stop_build(self):
        if self.job:
            self.job["stopped"] = True
            self.status.set_text(f"Stopping {self.job['name']}")
            subprocess.Popen(["systemctl", "--user", "stop", self.job["unit"]])

    def ask_stop(self):
        if self.job:
            self.ask(f"Stop {self.job['name']}? If it stops while linking, that game may need building again.",
                     "Stop", self.stop_build)

    def close_requested(self, *_):
        if self.job is None:
            self.save_settings()
            return False

        def stop_and_close():
            self.stop_build()
            self.save_settings()
            self.quit()
        self.ask(f"Stop {self.job['name']} and close?", "Stop and close", stop_and_close)
        return True


if __name__ == "__main__":
    sys.exit(Studio().run([sys.argv[0]]))

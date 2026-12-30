#!/usr/bin/python3
"""Bazzite PS4 Test: check a console from the sofa and share the result.

  bazzite-ps4-test               the app, for a controller or keyboard
  bazzite-ps4-test --report      run the checks that need no screen, print the report
  bazzite-ps4-test --self-test   used by the image build
"""
import argparse
import array
import math
import os
import sys
import tempfile
import threading
import time

os.environ.setdefault("PYGAME_HIDE_SUPPORT_PROMPT", "1")

import checks
import report
from checks import FAIL, PASS, SKIP, WARN

WIDTH, HEIGHT = 1920, 1080
BACK, PANEL, EDGE = (14, 17, 28), (27, 32, 50), (58, 68, 104)
TEXT, DIM, ACCENT = (238, 240, 248), (158, 166, 190), (92, 150, 255)
COLORS = {PASS: (74, 200, 120), WARN: (245, 185, 66), FAIL: (240, 84, 84), SKIP: (130, 138, 160)}
WORDS = {PASS: "OK", WARN: "Look at this", FAIL: "Problem", SKIP: "Skipped"}


class Quit(Exception):
    pass


class App:
    def __init__(self, windowed=False):
        global pygame, controller
        import pygame
        from pygame._sdl2 import controller

        self.windowed = windowed
        self.pads = {}
        self.results = {}
        self.held = None
        self.address_ok = None
        self.fonts = {}
        pygame.display.init()
        pygame.font.init()
        controller.init()
        self.open_window()
        self.clock = pygame.time.Clock()

    # ---- window, input and drawing helpers ----

    def open_window(self):
        flags = pygame.SCALED | (pygame.RESIZABLE if self.windowed else pygame.FULLSCREEN)
        self.screen = pygame.display.set_mode((WIDTH, HEIGHT), flags)
        pygame.display.set_caption("Bazzite PS4 Test")
        pygame.mouse.set_visible(False)

    def font(self, size, bold=False, mono=False):
        key = (size, bold, mono)
        if key not in self.fonts:
            names = "notosansmono,dejavusansmono,liberationmono" if mono else "notosans,dejavusans,liberationsans"
            path = pygame.font.match_font(names, bold=bold)
            self.fonts[key] = pygame.font.Font(path, size)
        return self.fonts[key]

    def events(self):
        """Yield "up", "down", "left", "right", "ok", "back" and raw events."""
        for e in pygame.event.get():
            name = None
            if e.type == pygame.QUIT:
                raise Quit
            if e.type == pygame.CONTROLLERDEVICEADDED:
                try:
                    pad = controller.Controller(e.device_index)
                    self.pads[pad.as_joystick().get_instance_id()] = pad
                except (pygame.error, AttributeError):
                    pass
            elif e.type == pygame.CONTROLLERDEVICEREMOVED:
                self.pads.pop(e.instance_id, None)
            elif e.type == pygame.KEYDOWN:
                name = {pygame.K_UP: "up", pygame.K_DOWN: "down", pygame.K_LEFT: "left", pygame.K_RIGHT: "right",
                        pygame.K_RETURN: "ok", pygame.K_KP_ENTER: "ok", pygame.K_SPACE: "ok",
                        pygame.K_ESCAPE: "back", pygame.K_BACKSPACE: "back"}.get(e.key)
            elif e.type == pygame.CONTROLLERBUTTONDOWN:
                name = {pygame.CONTROLLER_BUTTON_DPAD_UP: "up", pygame.CONTROLLER_BUTTON_DPAD_DOWN: "down",
                        pygame.CONTROLLER_BUTTON_DPAD_LEFT: "left", pygame.CONTROLLER_BUTTON_DPAD_RIGHT: "right",
                        pygame.CONTROLLER_BUTTON_A: "ok", pygame.CONTROLLER_BUTTON_B: "back"}.get(e.button)
            elif e.type == pygame.CONTROLLERAXISMOTION and e.axis in (0, 1):
                # Left stick as arrows, once per push
                if abs(e.value) > 20000:
                    way = (("left", "right"), ("up", "down"))[e.axis][e.value > 0]
                    if self.held != way:
                        self.held = name = way
                elif abs(e.value) < 10000 and self.held in (("left", "right"), ("up", "down"))[e.axis]:
                    self.held = None
            yield name, e

    def write(self, text, pos, size=34, color=TEXT, bold=False, mono=False, right=False, center=False, width=None):
        font = self.font(size, bold, mono)
        if width and font.size(text)[0] > width:
            while text and font.size(text + "…")[0] > width:
                text = text[:-1]
            text = text.rstrip() + "…"
        image = font.render(text, True, color)
        x = pos[0] - (image.get_width() if right else image.get_width() // 2 if center else 0)
        self.screen.blit(image, (x, pos[1]))
        return image.get_width()

    def wrap(self, text, size, width):
        font, lines, line = self.font(size), [], ""
        for word in text.split():
            if line and font.size(f"{line} {word}")[0] > width:
                lines.append(line)
                line = word
            else:
                line = f"{line} {word}".strip()
        return lines + [line]

    def frame(self, title, hints):
        self.screen.fill(BACK)
        self.write(title, (100, 60), 60, bold=True)
        pygame.draw.line(self.screen, EDGE, (100, 980), (WIDTH - 100, 980), 2)
        x = 100
        for button, action in hints:
            image = self.font(28, True).render(button, True, BACK)
            box = pygame.Rect(x, 1003, image.get_width() + 32, 46)
            pygame.draw.rect(self.screen, TEXT, box, border_radius=23)
            self.screen.blit(image, (x + 16, 1003 + (46 - image.get_height()) // 2))
            x = box.right + 14
            x += self.write(action, (x, 1005), 28, DIM) + 48

    def flip(self, fps=60):
        pygame.display.flip()
        self.clock.tick(fps)

    def mark(self, status, center):
        """A coloured disc with a shape, so that colour is never the only sign."""
        x, y = center
        pygame.draw.circle(self.screen, COLORS[status], center, 18)
        lines = {PASS: [((-8, 0), (-2, 7)), ((-2, 7), (9, -7))],
                 FAIL: [((-7, -7), (7, 7)), ((-7, 7), (7, -7))],
                 WARN: [((0, -9), (0, 3)), ((0, 8), (0, 9))],
                 SKIP: [((-8, 0), (8, 0))]}[status]
        for a, b in lines:
            pygame.draw.line(self.screen, BACK, (x + a[0], y + a[1]), (x + b[0], y + b[1]), 5)

    OK, GO_BACK = "A / Cross", "B / Circle"

    # ---- screens ----

    def home(self):
        items = [
            ("Check everything", "Tests the whole console, then shows a report", self.check_everything),
            ("Shader scenes", "Moving 3D pictures with FPS, CPU and GPU use", self.shader_scenes),
            ("CPU and GPU use", "Load, speed, memory and temperature right now", self.monitor),
            ("Controllers", "Try every button and stick", self.controllers),
            ("Sound", "Play a tone on the left, then the right", self.sound),
            ("Report", "Read or share the last result", self.show_report),
            ("Close", "Back to Steam", None),
        ]
        note = report.unfinished()
        if note:
            title, restarted = note
            report.clear_running()
            how = "the console restarted" if restarted else "the app closed"
            self.message("The last check did not finish",
                         f"The last thing it tested was “{title}”, and then {how}. If you did not do that yourself, "
                         "this test probably froze the console. Please mention it when you share your report.")
        chosen = 0
        while True:
            for name, _ in self.events():
                if name in ("up", "down"):
                    chosen = (chosen + (1 if name == "down" else -1)) % len(items)
                elif name == "back":
                    return
                elif name == "ok":
                    if not items[chosen][2]:
                        return
                    items[chosen][2]()
            self.frame("Bazzite PS4 Test", [(self.OK, "Choose"), (self.GO_BACK, "Close")])
            for i, (title, about, _) in enumerate(items):
                box = pygame.Rect(100, 180 + i * 110, WIDTH - 200, 96)
                pygame.draw.rect(self.screen, PANEL, box, border_radius=14)
                if i == chosen:
                    pygame.draw.rect(self.screen, ACCENT, box, 5, border_radius=14)
                self.write(title, (box.x + 36, box.y + 24), 36, bold=True)
                self.write(about, (box.x + 620, box.y + 28), 30, DIM)
            self.flip()

    def message(self, title, text, yes="Continue", no=None):
        """Show a text and return True for OK, False for back."""
        while True:
            for name, _ in self.events():
                if name == "ok":
                    return True
                if name == "back":
                    return False
            self.frame(title, [(self.OK, yes)] + ([(self.GO_BACK, no)] if no else []))
            for i, line in enumerate(self.wrap(text, 40, WIDTH - 200)):
                self.write(line, (100, 220 + i * 62), 40)
            self.flip()

    def check_everything(self):
        self.results = results = {}
        self.address_ok = None
        try:
            for check in checks.CHECKS:
                result = checks.blocked(check, results)
                if not result:
                    report.mark_running(check)
                    if check.id == "live":
                        result = self.live_check()
                    elif check.id == "sound":
                        result = self.sound_check()
                    else:
                        result = self.run_in_background(check)
                if result is None:  # stopped by the user
                    report.clear_running()
                    return
                results[check.id] = result
                if check.id == "address":
                    self.address_ok = result.status == PASS
                # Saved every time, so a freeze later on loses nothing
                report.save(report.build(results))
        finally:
            pygame.event.clear()
        report.clear_running()
        self.show_report()

    def run_in_background(self, check):
        box = []
        worker = threading.Thread(target=lambda: box.append(checks.safe_run(check)), daemon=True)
        worker.start()
        stop = False
        while worker.is_alive():
            for name, _ in self.events():
                stop |= name == "back"
            self.draw_results(self.results, check, stop)
            self.flip(30)
        return None if stop else box[0]

    def draw_results(self, results, current, stopping=False):
        done = len(results)
        hint = "Stopping after this check" if stopping else "Stop"
        self.frame(f"Checking {done + 1} of {len(checks.CHECKS)}", [(self.GO_BACK, hint)])
        shown = [c for c in checks.CHECKS if c.id in results][-11:]
        for i, check in enumerate(shown):
            self.result_row(check, results[check.id], 170 + i * 64)
        y = 170 + len(shown) * 64
        angle = time.monotonic() * 5
        pygame.draw.arc(self.screen, ACCENT, (102, y + 6, 36, 36), angle, angle + 4.2, 6)
        self.write(current.title, (170, y), 32, bold=True)

    def result_row(self, check, result, y):
        self.mark(result.status, (120, y + 24))
        self.write(check.title, (170, y), 32, bold=True, width=600)
        self.write(result.summary, (800, y + 2), 28, DIM, width=WIDTH - 900)

    # ---- shader scenes ----

    def glyph_file(self):
        """Glyphs for the text in the GPU program: ASCII, then eight bars."""
        font = self.font(30, mono=True)
        w, h = font.size("M")
        count = 95 + 8
        sheet = pygame.Surface((w * count, h))
        for i in range(95):
            glyph = font.render(chr(32 + i), True, (255, 255, 255))
            sheet.blit(glyph, (i * w + (w - glyph.get_width()) // 2, 0), (0, 0, w, h))
        for i in range(8):
            height = (i + 1) * (h - 8) // 8
            sheet.fill((255, 255, 255), ((95 + i) * w + 1, h - 4 - height, w - 2, height))
        pixels = pygame.image.tobytes(sheet, "RGB")[::3]
        f = tempfile.NamedTemporaryFile(prefix="bazzite-ps4-test-", suffix=".glyphs")
        f.write(f"{w} {h} {count}\n".encode() + pixels)
        f.flush()
        return f

    def run_scenes(self, address, seconds=None):
        with self.glyph_file() as glyphs:
            args = ["live", "--atlas", glyphs.name, *checks.live_args(address, seconds)]
            if self.windowed:
                args.append("--windowed")
            # Close our window, so that Game Mode shows the other one
            pygame.display.quit()
            try:
                # Without a time limit the user decides when it ends
                limit = seconds * 3 + 45 if seconds else None
                status, lines = checks.gpu_program(*args, timeout=limit)
            finally:
                pygame.display.init()
                self.open_window()
                pygame.event.clear()
        return checks.live_result(status, lines, address)

    def live_check(self):
        address = self.address_ok is True
        go = self.message("Moving shader scenes",
                          f"You will see {'three' if address else 'two'} moving scenes, {checks.SCENE_SECONDS} seconds each. "
                          "Watch for wrong colours, flicker or missing parts.", "Start", "Skip")
        if not go:
            return checks.Result(SKIP, "Skipped by the user")
        result = self.run_scenes(address, checks.SCENE_SECONDS)
        if result.status in (PASS, WARN):
            if self.message("Did the scenes look right?", "Smooth, moving and without glitches.", "Yes", "No"):
                result.summary += ", looked right"
            else:
                result = checks.Result(FAIL, f"Looked wrong to the user; {result.summary}", result.data)
        return result

    def shader_scenes(self):
        self.wait_screen("Checking the GPU first")
        check = next(c for c in checks.CHECKS if c.id == "address")
        if self.address_ok is None:
            gpu = checks.safe_run(next(c for c in checks.CHECKS if c.id == "gpu"))
            if not gpu.data.get("usable"):
                self.message("The scenes can't run", gpu.summary, "Back")
                return
            report.mark_running(check)
            self.address_ok = checks.safe_run(check).status == PASS
        if not self.address_ok:
            self.message("Compute shaders don't work here",
                         "The scene with particles is left out, because it could freeze the console.")
        live = next(c for c in checks.CHECKS if c.id == "live")
        report.mark_running(live)
        result = self.run_scenes(self.address_ok)
        report.clear_running()
        if result.status == FAIL:
            self.message("The scenes stopped", result.summary, "Back")

    def wait_screen(self, text):
        self.frame("One moment", [])
        self.write(text, (100, 220), 40)
        self.flip()

    # ---- CPU and GPU use ----

    def monitor(self):
        usage, history, next_sample = checks.Usage(), [], 0.0
        gpu = used = total = mhz = None
        heat, memory = {}, (0, 1)
        while True:
            for name, _ in self.events():
                if name == "back":
                    return
            now = time.monotonic()
            if now >= next_sample:
                next_sample = now + 0.5
                usage.sample()
                gpu, used, total = checks.gpu_numbers()
                mhz, heat, memory = checks.cpu_mhz(), checks.temperatures(), checks.memory_mb()
                history = (history + [(usage.total, gpu)])[-120:]
            self.frame("CPU and GPU use", [(self.GO_BACK, "Back")])

            self.write(f"CPU  {usage.total:.0f}%", (100, 170), 44, ACCENT, bold=True)
            cores = usage.cores[:16]
            step = 780 // max(len(cores), 1)
            for i, use in enumerate(cores):
                box = pygame.Rect(100 + i * step, 250, step - 14, 250)
                pygame.draw.rect(self.screen, PANEL, box, border_radius=8)
                fill = int(box.height * use / 100)
                pygame.draw.rect(self.screen, ACCENT, (box.x, box.bottom - fill, box.width, fill), border_radius=8)
                self.write(str(i + 1), (box.centerx, 508), 26, DIM, center=True)

            green = COLORS[PASS]
            self.write(f"GPU  {gpu}%" if gpu is not None else "GPU  load not available", (980, 170), 44, green, bold=True)
            facts = [("CPU speed", f"{mhz:.0f} MHz" if mhz else "unknown"),
                     ("Memory", f"{memory[0] / 1024:.1f} of {memory[1] / 1024:.1f} GB"),
                     ("Video memory", f"{used} of {total} MB" if total else "unknown")]
            facts += [(f"{name} temperature", f"{value:.0f} °C") for name, value in heat.items()]
            for i, (label, value) in enumerate(facts):
                self.write(label, (980, 256 + i * 54), 34, DIM)
                self.write(value, (WIDTH - 100, 256 + i * 54), 34, right=True)

            graph = pygame.Rect(100, 590, WIDTH - 200, 340)
            pygame.draw.rect(self.screen, PANEL, graph, border_radius=8)
            self.write("Last minute", (graph.x + 20, graph.y + 10), 26, DIM)
            for part in (0.25, 0.5, 0.75):
                y = graph.bottom - part * graph.height
                pygame.draw.line(self.screen, EDGE, (graph.x, y), (graph.right, y))
            for which, color, label in ((0, ACCENT, "CPU"), (1, green, "GPU")):
                points = [(graph.right - (len(history) - 1 - i) * graph.width / 119,
                           graph.bottom - 4 - h[which] / 100 * (graph.height - 8))
                          for i, h in enumerate(history) if h[which] is not None]
                if len(points) > 1:
                    pygame.draw.lines(self.screen, color, False, points, 4)
                    self.write(label, (graph.x + 200 + which * 90, graph.y + 10), 26, color, bold=True)
            self.flip(20)

    # ---- controllers ----

    def controllers(self):
        buttons = [("A / Cross", "A"), ("B / Circle", "B"), ("X / Square", "X"), ("Y / Triangle", "Y"),
                   ("Left shoulder", "LEFTSHOULDER"), ("Right shoulder", "RIGHTSHOULDER"),
                   ("Left stick press", "LEFTSTICK"), ("Right stick press", "RIGHTSTICK"),
                   ("Up", "DPAD_UP"), ("Down", "DPAD_DOWN"), ("Left", "DPAD_LEFT"), ("Right", "DPAD_RIGHT"),
                   ("Share / View", "BACK"), ("Options / Menu", "START")]
        ids = [getattr(pygame, f"CONTROLLER_BUTTON_{name}") for _, name in buttons]
        seen, back_since, found, next_look = set(), None, [], 0.0
        while True:
            for name, e in self.events():
                if e.type == pygame.KEYDOWN and name == "back":
                    return
            now = time.monotonic()
            if now >= next_look:
                found, next_look = checks.controllers(), now + 2
            pads = [p for p in self.pads.values() if p.attached()]
            down = {i for i in ids for p in pads if p.get_button(i)}
            seen |= down
            # B is one of the buttons to try, so leaving takes a long press
            if pygame.CONTROLLER_BUTTON_B in down:
                back_since = back_since or now
                if now - back_since > 1.0:
                    return
            else:
                back_since = None

            self.frame("Controllers", [(self.GO_BACK, "Hold for a second to go back")])
            names = ", ".join(f"{name} ({kind})" for name, kind in found) or "No controller connected"
            self.write(names, (100, 150), 32, DIM, width=WIDTH - 200)
            for i, (label, _) in enumerate(buttons):
                box = pygame.Rect(100 + i % 2 * 420, 230 + i // 2 * 100, 400, 84)
                on = ids[i] in down
                pygame.draw.rect(self.screen, ACCENT if on else PANEL, box, border_radius=12)
                self.write(label, (box.x + 24, box.y + 20), 32, BACK if on else TEXT)
                if ids[i] in seen:
                    self.mark(PASS, (box.right - 36, box.centery))

            def axis(number):
                return max((p.get_axis(number) / 32767 for p in pads), key=abs, default=0.0)
            for i, label in enumerate(("Left stick", "Right stick")):
                cx, cy = 1170 + i * 380, 410
                pygame.draw.circle(self.screen, PANEL, (cx, cy), 150)
                pygame.draw.circle(self.screen, EDGE, (cx, cy), 150, 3)
                pygame.draw.circle(self.screen, ACCENT, (cx + axis(i * 2) * 120, cy + axis(i * 2 + 1) * 120), 30)
                self.write(label, (cx, 575), 30, DIM, center=True)
            for i, label in enumerate(("Left trigger", "Right trigger")):
                box = pygame.Rect(1020 + i * 380, 690, 300, 50)
                pygame.draw.rect(self.screen, PANEL, box, border_radius=10)
                pull = max(axis(4 + i), 0.0)
                pygame.draw.rect(self.screen, ACCENT, (box.x, box.y, int(box.width * pull), box.height), border_radius=10)
                self.write(label, (box.centerx, 755), 30, DIM, center=True)
            self.flip()

    # ---- sound ----

    def play_tones(self):
        """Left, then right. Returns an error text, or None."""
        try:
            pygame.mixer.init(48000, -16, 2, 1024, allowedchanges=0)
        except pygame.error as error:
            return str(error)
        try:
            for title, left, right, pitch in (("Left", 1, 0, 440), ("Right", 0, 1, 660)):
                samples, length = array.array("h"), 48000
                for i in range(length):
                    fade = min(1, i / 1000, (length - i) / 1000)  # no click at either end
                    value = int(9000 * fade * math.sin(2 * math.pi * pitch * i / 48000))
                    samples.extend((value * left, value * right))
                tone = pygame.mixer.Sound(buffer=samples.tobytes()).play()
                start = time.monotonic()
                while tone.get_busy() and time.monotonic() - start < 4:
                    for _ in self.events():
                        pass
                    self.frame("Sound", [])
                    self.write(f"{title} speaker", (WIDTH // 2, 480), 80, bold=True, center=True)
                    x = 420 if left else WIDTH - 420
                    for ring in range(3):
                        pygame.draw.circle(self.screen, ACCENT, (x, 530), 40 + ring * 40, 8)
                    self.flip()
                if tone.get_busy():
                    return "The sound never finished playing"
        finally:
            pygame.mixer.quit()
        return None

    def sound_check(self):
        while True:
            error = self.play_tones()
            if error:
                return checks.Result(FAIL, "Sound can't play")
            choice = self.choose("Did you hear both tones?", ["Yes, left then right", "Only one, or swapped", "No sound", "Play again"])
            if choice == 0:
                return checks.Result(PASS, "Heard left and right")
            if choice == 1:
                return checks.Result(WARN, "Only one side was heard, or they were swapped")
            if choice == 2:
                return checks.Result(FAIL, "Nothing was heard")
            if choice is None:
                return checks.Result(SKIP, "Skipped by the user")

    def choose(self, title, options):
        """Index of the chosen option, or None for back."""
        chosen = 0
        while True:
            for name, _ in self.events():
                if name in ("up", "down"):
                    chosen = (chosen + (1 if name == "down" else -1)) % len(options)
                elif name == "ok":
                    return chosen
                elif name == "back":
                    return None
            self.frame(title, [(self.OK, "Choose"), (self.GO_BACK, "Skip")])
            for i, option in enumerate(options):
                box = pygame.Rect(100, 220 + i * 110, 1000, 92)
                pygame.draw.rect(self.screen, PANEL, box, border_radius=14)
                if i == chosen:
                    pygame.draw.rect(self.screen, ACCENT, box, 5, border_radius=14)
                self.write(option, (box.x + 36, box.y + 22), 36)
            self.flip()

    def sound(self):
        result = self.sound_check()
        if result.status != SKIP:
            self.message("Sound", result.summary, "Back")

    # ---- report ----

    def show_report(self):
        try:
            text = report.REPORT.read_text()
        except OSError:
            self.message("No report yet", "Choose “Check everything” first.", "Back")
            return
        lines = []
        for line in text.splitlines():
            status = next((s for s, label in report.LABEL.items() if line.startswith(f"[{label}] ")), None)
            body = line.split("] ", 1)[1] if status else line
            for i, part in enumerate(self.wrap(body, 26, 1130) if body else [""]):
                lines.append((status if i == 0 else None, part))
        counts = [line.split("]")[0][1:] for line in text.splitlines() if line.startswith("[")]
        problems = counts.count(report.LABEL[FAIL])
        look = counts.count(report.LABEL[WARN])
        title = (f"{problems} problem{'s' * (problems != 1)} found" if problems
                 else f"Works, {look} thing{'s' * (look != 1)} to look at" if look else "Everything works")
        code, rows, top = qr_code(text), 20, 0
        while True:
            for name, _ in self.events():
                if name in ("back", "ok"):
                    return
                if name in ("up", "down"):
                    top = max(0, min(top + (5 if name == "down" else -5), len(lines) - rows))
            hints = [(self.GO_BACK, "Back")]
            if len(lines) > rows:
                hints.append(("Up / Down", "Scroll"))
            self.frame(title, hints)
            for i, (status, part) in enumerate(lines[top:top + rows]):
                y = 170 + i * 39
                if status:
                    self.mark(status, (120, y + 18))
                self.write(part, (155, y), 26)
            if code:
                side = 500 // len(code) * len(code)
                self.screen.blit(pygame.transform.scale(code_surface(code), (side, side)), (1330, 180))
                self.write("Scan this with your phone to", (1330, 700), 28, DIM)
                self.write("copy the report and share it.", (1330, 738), 28, DIM)
            self.write("It holds no network names,", (1330, 800), 28, DIM)
            self.write("passwords, keys or addresses.", (1330, 838), 28, DIM)
            self.flip(30)


def qr_code(text):
    """Rows of True and False, or None. The code is made here, nothing is sent."""
    try:
        import qrcode
    except ImportError:
        return None
    # 1.7 KB still gives dots a phone can read from a TV
    data = text.encode()
    if len(data) > 1700:
        data = data[:1700].decode(errors="ignore").rsplit("\n", 1)[0].encode() + b"\n(shortened)"
    code = qrcode.QRCode(error_correction=qrcode.constants.ERROR_CORRECT_L, border=4)
    code.add_data(data)
    code.make()
    return code.get_matrix()


def code_surface(code):
    surface = pygame.Surface((len(code), len(code)))
    surface.fill((255, 255, 255))
    for y, row in enumerate(code):
        for x, dark in enumerate(row):
            if dark:
                surface.set_at((x, y), (0, 0, 0))
    return surface


def print_report():
    """For SSH or a terminal: everything that needs neither eyes nor ears."""
    results = {}
    for check in checks.CHECKS:
        result = checks.blocked(check, results)
        if not result and not check.run:
            result = checks.Result(SKIP, "Needs the app on the TV")
        if not result:
            print(f"{check.title}...", file=sys.stderr, flush=True)
            report.mark_running(check)
            result = checks.safe_run(check)
        results[check.id] = result
        report.save(report.build(results))
    report.clear_running()
    print(report.build(results), end="")
    return int(any(r.status == FAIL for r in results.values()))


def self_test():
    """Fail the image build if a library or the GPU program is missing."""
    os.environ["SDL_VIDEODRIVER"] = "dummy"
    status, _ = checks.gpu_program("nothing")
    if status != 64:
        sys.exit(f"{checks.GPU_TEST} does not start ({status})")
    app = App()
    sample = {c.id: checks.Result(PASS, "Sample") for c in checks.CHECKS}
    app.draw_results(sample, checks.CHECKS[0])
    app.glyph_file().close()
    if not qr_code(report.build(sample, {"Bazzite": "test"})):
        sys.exit("The QR code library is missing")
    print("The test app starts")


def main():
    parser = argparse.ArgumentParser(prog="bazzite-ps4-test", description="Check how well this PS4 runs Bazzite.")
    parser.add_argument("--report", action="store_true", help="run the checks that need no screen and print the report")
    parser.add_argument("--windowed", action="store_true", help="run in a window instead of full screen")
    parser.add_argument("--self-test", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if args.report:
        return print_report()
    try:
        App(args.windowed).home()
    except Quit:
        report.clear_running()
    return 0


if __name__ == "__main__":
    sys.exit(main())

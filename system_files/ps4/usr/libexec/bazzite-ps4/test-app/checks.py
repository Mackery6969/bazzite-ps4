"""The checks of the Bazzite PS4 test app.

Every check returns a Result. Its summary ends up in the report that people
share, so it must never hold network names, addresses, keys, the user name or
the host name. Say "connected", not to what.
"""
import hashlib
import json
import os
import re
import shutil
import socket
import ssl
import subprocess
import threading
import time
from dataclasses import dataclass, field
from pathlib import Path

GPU_TEST = os.environ.get("BAZZITE_PS4_GPU_TEST", str(Path(__file__).with_name("gpu-test")))
IMAGE_INFO = Path("/usr/share/ublue-os/image-info.json")
IMAGE_NAME = "bazzite-ps4"
SCENE_SECONDS = 8

PASS, WARN, FAIL, SKIP = "pass", "warn", "fail", "skip"

PS4_GPUS = {
    "1002:9920": "PS4 (Liverpool)",
    "1002:9922": "PS4 (Liverpool)",
    "1002:9923": "PS4 (Liverpool)",
    "1002:9924": "PS4 Pro (Gladius)",
}


@dataclass
class Result:
    status: str
    summary: str
    data: dict = field(default_factory=dict)


def run(*cmd, timeout=15):
    """Output of a command, or None if it is missing, fails or hangs."""
    try:
        done = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout,
                              stdin=subprocess.DEVNULL, errors="replace")
    except (OSError, subprocess.TimeoutExpired):
        return None
    return done.stdout if done.returncode == 0 else None


def read(path):
    try:
        return Path(path).read_text(errors="replace").strip()
    except OSError:
        return ""


def read_int(path):
    try:
        return int(read(path))
    except ValueError:
        return None


# ---- system ----------------------------------------------------------------

def system_facts():
    """What the report says about the console itself."""
    try:
        info = json.loads(IMAGE_INFO.read_text())
    except (OSError, ValueError):
        info = {}
    os_release = dict(re.findall(r'^(\w+)="?([^"\n]*)"?$', read("/etc/os-release"), re.M))
    memory = re.search(r"MemTotal:\s+(\d+)", read("/proc/meminfo"))
    return {
        "Bazzite": os_release.get("OSTREE_VERSION") or os_release.get("VERSION", "unknown"),
        "Image": f"{info.get('image-name', 'not a Bazzite image')} {info.get('image-tag', '')}".strip(),
        "Kernel": os.uname().release,
        "Memory for Linux": f"{int(memory[1]) / 1048576:.1f} GB" if memory else "unknown",
    }


def check_display():
    for connector in sorted(Path("/sys/class/drm").glob("card*-*")):
        if read(connector / "status") == "connected":
            modes = read(connector / "modes").split()
            mode = modes[0] if modes else "unknown size"
            where = "Game Mode" if os.environ.get("GAMESCOPE_WAYLAND_DISPLAY") else "desktop or other session"
            return Result(PASS, f"TV connected, {mode}, {where}")
    return Result(FAIL, "Linux does not see a TV")


def check_services():
    names, answered = set(), False
    for scope in ([], ["--user"]):
        out = run("systemctl", *scope, "list-units", "--state=failed", "--plain", "--no-legend", "--no-pager")
        if out is None:
            continue
        answered = True
        for line in out.splitlines():
            unit = line.split()[0] if line.split() else ""
            # Mounts and instances can carry the names of drives or people
            if unit.endswith(".service"):
                names.add(re.sub(r"@.*\.service$", "@.service", unit))
    if names:
        return Result(WARN, "Failed services: " + ", ".join(sorted(names)))
    if not answered:
        return Result(SKIP, "The service manager does not answer")
    return Result(PASS, "No failed services")


def check_storage():
    free = shutil.disk_usage("/var").free / 1e9
    return Result(PASS if free >= 10 else WARN, f"{free:.0f} GB free")


# ---- graphics --------------------------------------------------------------

def gpu_program(*args, timeout=60):
    """Run gpu-test. Returns (exit status or None if it hung, JSON objects)."""
    try:
        proc = subprocess.Popen([GPU_TEST, *args], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                stdin=subprocess.DEVNULL, text=True)
    except OSError:
        return 127, []
    try:
        out, _ = proc.communicate(timeout=timeout)
        status = proc.returncode
    except subprocess.TimeoutExpired:
        proc.kill()
        try:  # a process stuck in the kernel cannot be killed; don't wait for it
            out, _ = proc.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            out = ""
        status = None
    lines = []
    for line in out.splitlines():
        try:
            lines.append(json.loads(line))
        except ValueError:
            pass
    return status, lines


def check_gpu():
    status, lines = gpu_program("info")
    if status != 0 or not lines:
        return Result(FAIL, "Vulkan does not start, so games can't run", {"usable": False})
    info = lines[0]
    if info["software"]:
        return Result(FAIL, "No GPU driver: graphics run on the CPU", {"usable": False, **info})
    model = PS4_GPUS.get(info["device"])
    text = f"{info['gpu']}, Vulkan {info['vulkan']}, {info['driver']}, {info['memory_mb']} MB"
    if not model:
        return Result(WARN, f"Not a PS4 GPU: {text}", {"usable": True, **info})
    return Result(PASS, f"{model}: {text}", {"usable": True, **info})


def gpu_check(test):
    def check():
        status, lines = gpu_program(test)
        last = lines[-1] if lines else {}
        detail = last.get("detail", "")
        if status == 0:
            return Result(PASS, detail)
        if status in (2, None):
            return Result(FAIL, f"GPU froze: {last.get('stage', test)}", {"stuck": True})
        if status == 1:
            return Result(FAIL, f"{last.get('stage', test)}: {detail}")
        return Result(FAIL, detail or f"The test program stopped ({status})")
    return check


def live_args(address, seconds=None):
    args = [] if address else ["--no-address"]
    return args + (["--seconds", str(seconds)] if seconds else [])


def live_result(status, lines, address):
    scenes = [line for line in lines if "scene" in line]
    last = next((line for line in reversed(lines) if "result" in line), {})
    text = "; ".join(f"{s['scene']} {s['fps']:.0f} FPS ({s['gpu_ms']:.1f} ms GPU)" for s in scenes)
    data = {"scenes": scenes}
    if status in (2, None):
        return Result(FAIL, f"GPU froze: {last.get('stage', 'live scenes')}", data)
    if status == 4:
        return Result(SKIP, "Stopped early" + (f": {text}" if text else ""), data)
    if status != 0:
        return Result(FAIL, last.get("detail") or f"The scenes stopped ({status})", data)
    slow = any(s["fps"] < 25 for s in scenes)
    if not address:
        return Result(WARN, f"{text}; particles left out", data)
    return Result(WARN if slow else PASS, text, data)


def check_gpu_log():
    out = run("journalctl", "-k", "-b", "-q", "-o", "cat", "--no-pager")
    if not out:
        return Result(SKIP, "The kernel log can't be read")
    freezes = len(re.findall(r"amdgpu.*ring \S+ timeout", out))
    if freezes:
        return Result(WARN, f"The GPU froze {freezes} time{'s' * (freezes > 1)} since Linux started")
    return Result(PASS, "No GPU freezes since Linux started")


# ---- CPU -------------------------------------------------------------------

class Usage:
    """CPU use since the previous call to sample(), plus other live numbers."""

    def __init__(self):
        self.last = {}
        self.total = 0.0
        self.cores = []
        self.sample()

    def sample(self):
        cores = []
        for line in read("/proc/stat").splitlines():
            if not line.startswith("cpu"):
                break
            name, *values = line.split()
            values = [int(v) for v in values[:8]]
            busy, total = sum(values) - values[3] - values[4], sum(values)
            old_busy, old_total = self.last.get(name, (0, 0))
            use = 100 * (busy - old_busy) / (total - old_total) if total > old_total else 0.0
            self.last[name] = (busy, total)
            if name == "cpu":
                self.total = use
            else:
                cores.append(use)
        self.cores = cores


def cpu_mhz():
    speeds = [read_int(p) for p in Path("/sys/devices/system/cpu").glob("cpu[0-9]*/cpufreq/scaling_cur_freq")]
    speeds = [s / 1000 for s in speeds if s]
    if not speeds:
        speeds = [float(s) for s in re.findall(r"^cpu MHz\s*:\s*([\d.]+)", read("/proc/cpuinfo"), re.M)]
    return max(speeds) if speeds else None


def temperatures():
    """Sensor name to degrees Celsius."""
    found = {}
    for sensor in sorted(Path("/sys/class/hwmon").glob("hwmon*/temp1_input")):
        value = read_int(sensor)
        name = {"amdgpu": "GPU", "k10temp": "CPU"}.get(read(sensor.with_name("name")))
        if name and value and 0 < value < 150000:
            found[name] = value / 1000
    return found


def gpu_numbers():
    """GPU load in percent and video memory used and total in MB, None if unknown."""
    for card in sorted(Path("/sys/class/drm").glob("card[0-9]/device")):
        used, total = read_int(card / "mem_info_vram_used"), read_int(card / "mem_info_vram_total")
        if total:
            return read_int(card / "gpu_busy_percent"), (used or 0) >> 20, total >> 20
    return None, None, None


def memory_mb():
    values = {k: int(v) >> 10 for k, v in re.findall(r"^(\w+):\s+(\d+) kB", read("/proc/meminfo"), re.M)}
    total = values.get("MemTotal", 0)
    return total - values.get("MemAvailable", 0), total


def check_cpu(seconds=5.0):
    """Hash the same block on one core, then on all; every answer must match."""
    block = bytes(range(256)) * 4096  # 1 MB; hashlib lets other threads run
    right = hashlib.sha256(block).digest()
    wrong = []

    def work(until, counts, slot):
        while time.monotonic() < until:
            if hashlib.sha256(block).digest() != right:
                wrong.append(slot)
            counts[slot] += 1

    def rate(threads, duration):
        counts = [0] * threads
        start = time.monotonic()
        workers = [threading.Thread(target=work, args=(start + duration, counts, i)) for i in range(threads)]
        for w in workers:
            w.start()
        for w in workers:
            w.join()
        return sum(counts) / (time.monotonic() - start)

    cores = len(os.sched_getaffinity(0))
    single = rate(1, seconds * 0.3)
    usage = Usage()
    every = rate(cores, seconds * 0.7)
    usage.sample()
    mhz = cpu_mhz()
    text = f"{cores} cores, {usage.total:.0f}% busy under load, {every / single:.1f}x one core"
    if mhz:
        text += f", {mhz:.0f} MHz"
    heat = temperatures()
    if heat:
        text += ", " + ", ".join(f"{k} {v:.0f} C" for k, v in heat.items())
    if wrong:
        return Result(FAIL, f"The CPU made calculation errors ({text})")
    slow = every < single * cores * 0.6
    return Result(WARN if slow else PASS, text + (", slower than expected" if slow else ""))


# ---- devices ---------------------------------------------------------------

def controllers(text=None):
    """[(name, "Bluetooth" or "USB")] of the real controllers.

    Steam hides them from games behind a virtual one, so ask the kernel.
    """
    found = []
    for block in (read("/proc/bus/input/devices") if text is None else text).split("\n\n"):
        bus = re.search(r"^I: Bus=(\w+)", block, re.M)
        name = re.search(r'^N: Name="(.*)"', block, re.M)
        if not bus or not name or not re.search(r"^H: Handlers=.*\bjs\d+", block, re.M):
            continue
        if re.search(r"^S: Sysfs=/devices/virtual/input/", block, re.M):
            continue
        kind = {"0005": "Bluetooth", "0003": "USB"}.get(bus[1])
        if kind:
            found.append((name[1], kind))
    return found


def check_controllers():
    pads = controllers()
    if not pads:
        return Result(WARN, "No controller connected")
    return Result(PASS, ", ".join(f"{name} ({kind})" for name, kind in pads))


def check_bluetooth():
    if not list(Path("/sys/class/bluetooth").glob("hci*")):
        return Result(FAIL, "Linux does not see the Bluetooth chip")
    out = run("bluetoothctl", "show", timeout=8)
    if out is None or "Powered:" not in out:
        return Result(FAIL, "The Bluetooth service does not answer")
    if "Powered: yes" not in out:
        return Result(WARN, "Bluetooth is switched off; turn it on in Steam's Bluetooth settings")
    count = sum(kind == "Bluetooth" for _, kind in controllers())
    return Result(PASS, f"On, {count} controller{'s' * (count != 1)} connected")


def check_usb():
    root = Path("/sys/bus/usb/devices")
    if not list(root.glob("usb*")):
        return Result(FAIL, "Linux does not see the USB ports")
    devices = [d for d in root.glob("[0-9]*-*") if ":" not in d.name and read(d / "bDeviceClass") != "09"]
    if not devices:
        return Result(WARN, "Ports found, nothing plugged in")
    return Result(PASS, f"{len(devices)} device{'s' * (len(devices) != 1)} connected")


def check_sound_device():
    cards = re.findall(r"^\s*\d+ \[.*?\]: (.*)$", read("/proc/asound/cards"), re.M)
    if not cards:
        return Result(FAIL, "Linux does not see a sound device")
    return Result(PASS, f"{len(cards)} sound device{'s' * (len(cards) != 1)}")


# ---- network and updates ---------------------------------------------------

def check_wifi():
    cards = [d.parent.name for d in Path("/sys/class/net").glob("*/wireless")]
    if not cards:
        return Result(FAIL, "Linux does not see the Wi-Fi chip")
    if not any(read(f"/sys/class/net/{c}/operstate") == "up" for c in cards):
        wired = any(read(d / "operstate") == "up" for d in Path("/sys/class/net").glob("e*"))
        return Result(SKIP if wired else WARN, "Not connected" + (", using a network cable" if wired else ""))
    out = run("nmcli", "-t", "-f", "IN-USE,FREQ,SIGNAL", "device", "wifi", "list", "--rescan", "no") or ""
    now = re.search(r"^\*:(\d+) MHz:(\d+)", out, re.M)
    if not now:
        return Result(PASS, "Connected")
    band = "2.4" if int(now[1]) < 3000 else "5" if int(now[1]) < 5925 else "6"
    return Result(WARN if int(now[2]) < 35 else PASS, f"Connected, {band} GHz, signal {now[2]}%")


def registry_reachable():
    context = ssl.create_default_context()
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    try:
        with socket.create_connection(("ghcr.io", 443), timeout=8) as raw:
            with context.wrap_socket(raw, server_hostname="ghcr.io"):
                return True
    except OSError:
        return False


def check_updates():
    status = run("rpm-ostree", "status", "--json", timeout=30)
    try:
        deployments = json.loads(status or "")["deployments"]
        booted = next(d for d in deployments if d.get("booted"))
    except (ValueError, KeyError, StopIteration):
        return Result(FAIL, "The update system does not answer")
    source = booted.get("container-image-reference", "")
    image = source.split("://")[-1].removeprefix("ostree-unverified-registry:").removeprefix("docker://")
    if f"/{IMAGE_NAME}" not in image:
        return Result(WARN, "This installation does not follow the PS4 image")
    if any(d.get("staged") for d in deployments):
        return Result(PASS, "An update is ready; it starts after a restart")
    if not registry_reachable():
        return Result(FAIL, "The update server can't be reached")
    timer = (run("systemctl", "is-enabled", "uupd.timer") or "").strip() == "enabled"
    newest = run("skopeo", "inspect", "--no-tags", "--format", "{{.Digest}}", f"docker://{image}", timeout=45)
    if not newest:
        return Result(FAIL, "The update server has no image for this console")
    current = newest.strip() == booted.get("container-image-reference-digest")
    text = "Up to date" if current else "A new version is available"
    if not timer:
        return Result(WARN, text + ", but automatic updates are off")
    return Result(PASS, text + ", automatic updates are on")


# ---- the list --------------------------------------------------------------

@dataclass(frozen=True)
class Check:
    id: str
    title: str
    run: object = None      # None: the app runs it on the screen
    gpu: bool = False       # pointless without a working GPU driver


CHECKS = [
    Check("display", "TV", check_display),
    Check("services", "System services", check_services),
    Check("storage", "Free space", check_storage),
    Check("wifi", "Wi-Fi", check_wifi),
    Check("updates", "Updates", check_updates),
    Check("bluetooth", "Bluetooth", check_bluetooth),
    Check("controllers", "Controllers", check_controllers),
    Check("usb", "USB", check_usb),
    Check("cpu", "CPU under full load", check_cpu),
    Check("sound_device", "Sound device", check_sound_device),
    Check("sound", "Sound you can hear"),
    Check("gpu", "GPU and driver", check_gpu),
    # The riskier a GPU test is, the later it runs: a freeze can end the session
    Check("draw", "GPU: drawing and depth", gpu_check("draw"), gpu=True),
    Check("image", "GPU: textures", gpu_check("image"), gpu=True),
    Check("compute", "GPU: compute shaders", gpu_check("compute"), gpu=True),
    Check("address", "GPU: compute shaders as games use them", gpu_check("address"), gpu=True),
    Check("live", "Moving shader scenes", gpu=True),
    Check("gpu_log", "GPU freezes", check_gpu_log),
]


def safe_run(check):
    try:
        return check.run()
    except Exception as error:  # one broken check must not end the run
        return Result(SKIP, f"This check broke ({type(error).__name__})")


def blocked(check, results):
    """A Result if an earlier one makes this check pointless or unsafe."""
    if check.gpu and "gpu" in results and not results["gpu"].data.get("usable"):
        return Result(SKIP, "Needs a working GPU driver")
    if check.gpu and check.id != "live" and any(r.data.get("stuck") for r in results.values()):
        return Result(SKIP, "Skipped after the GPU froze")
    return None

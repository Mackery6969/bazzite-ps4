"""The report people share, and the note of an unfinished run."""
import getpass
import json
import os
import re
import socket
from pathlib import Path

import checks

STATE = Path(os.environ.get("XDG_STATE_HOME") or Path.home() / ".local/state") / "bazzite-ps4-test"
REPORT = STATE / "report.txt"
RUNNING = STATE / "running.json"
LABEL = {checks.PASS: "OK", checks.WARN: "LOOK", checks.FAIL: "FAIL", checks.SKIP: "--"}


def scrub(text):
    """Second line of defence: the checks already leave private details out."""
    text = re.sub(r"\b(?:[0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}\b", "[address]", text)
    text = re.sub(r"\b\d{1,3}(?:\.\d{1,3}){3}\b", "[address]", text)
    # IPv6: has "::" or at least four colons, unlike a time or a GPU id
    text = re.sub(r"(?<![\w:])(?=[0-9A-Fa-f:]*::|(?:[0-9A-Fa-f]*:){4})[0-9A-Fa-f]{0,4}(?::[0-9A-Fa-f]{0,4}){2,7}(?![\w:])",
                  "[address]", text)
    text = re.sub(r"/(?:var/)?home/[^/\s]+", "/home/[user]", text)
    for name, stand_in in ((getpass.getuser(), "[user]"), (socket.gethostname(), "[console]")):
        # "bazzite" is the default for both and says nothing about anyone
        if len(name) > 2 and name.lower() not in ("bazzite", "root", "localhost"):
            text = re.sub(rf"(?<!\w){re.escape(name)}(?!\w)", stand_in, text, flags=re.I)
    return text


def build(results, facts=None):
    lines = ["Bazzite PS4 test report"]
    lines += [f"{key}: {value}" for key, value in (facts or checks.system_facts()).items()]
    lines.append("")
    for check in checks.CHECKS:
        if check.id in results:
            result = results[check.id]
            lines.append(f"[{LABEL[result.status]}] {check.title}: {result.summary}")
    return scrub("\n".join(lines)) + "\n"


def save(text):
    STATE.mkdir(parents=True, exist_ok=True)
    REPORT.write_text(text)
    return REPORT


def boot_id():
    return checks.read("/proc/sys/kernel/random/boot_id")


def mark_running(check):
    """Leave a note on disk first, in case the check takes the console down."""
    STATE.mkdir(parents=True, exist_ok=True)
    with open(RUNNING, "w") as f:
        json.dump({"check": check.id, "title": check.title, "boot": boot_id()}, f)
        f.flush()
        os.fsync(f.fileno())


def clear_running():
    RUNNING.unlink(missing_ok=True)


def unfinished():
    """(title, whether the console restarted) of a run that never ended, or None."""
    try:
        note = json.loads(RUNNING.read_text())
        return note["title"], note["boot"] != boot_id()
    except (OSError, ValueError, KeyError, TypeError):
        return None

"""Drive the global shortcut on a private Xvfb display with an empty desktop."""
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

def wait_for_window(title):
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        match = subprocess.run(["xdotool", "search", "--onlyvisible", "--name", title],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if match.returncode == 0:
            return
        time.sleep(0.1)
    raise RuntimeError(f"Missing window: {title}")

with TemporaryDirectory() as temp:
    output = Path(temp) / "reviewed.png"
    env = dict(os.environ, QT_QPA_PLATFORM="xcb")
    with subprocess.Popen([sys.argv[1], "watch", "--timeout", "25", "-o", str(output)],
                          env=env, stdout=subprocess.PIPE, text=True) as watcher:
        try:
            if "Ctrl+Alt+Shift+S" not in watcher.stdout.readline():
                raise RuntimeError("Shortcut registration failed")
            subprocess.run(["xdotool", "key", "ctrl+alt+shift+s"], check=True)
            wait_for_window("Select a region")
            subprocess.run(["xdotool", "mousemove", "80", "80", "mousedown", "1",
                            "mousemove", "380", "250", "mouseup", "1"], check=True)
            wait_for_window("Review protected image")
            if output.exists():
                raise RuntimeError("Capture was exported without user approval")
            subprocess.run(["xdotool", "key", "Escape"], check=True)
        finally:
            watcher.terminate()
            watcher.wait(timeout=5)

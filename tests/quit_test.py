#!/usr/bin/env python3
"""Ending the session, or Ctrl+C, keeps what quitting from the menu keeps.

usage: quit_test.py path/to/player
"""
import os, pathlib, signal, subprocess, sys, tempfile, time

failed = False
for kind in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
    with tempfile.TemporaryDirectory() as folder:
        for n in range(2):  # the first time, Quick setup is open
            environment = os.environ | {"HOME": folder, "QT_QPA_PLATFORM": "offscreen", "DBUS_SESSION_BUS_ADDRESS": "unix:path=/nowhere"} | {
                f"XDG_{name}_HOME": os.path.join(folder, name.lower()) for name in ("CONFIG", "DATA", "CACHE", "STATE")} | {"XDG_RUNTIME_DIR": folder}
            p = subprocess.Popen([sys.argv[1]], env=environment, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            time.sleep(3)
            running = p.poll() is None
            for f in pathlib.Path(folder, "config").rglob("*.conf"):
                f.unlink()
            p.send_signal(kind)
            try:
                p.wait(15)
            except subprocess.TimeoutExpired:
                p.kill()
            said = p.communicate()[0]
            saved = "".join(f.read_text() for f in pathlib.Path(folder, "config").rglob("*") if f.is_file())
            good = running and p.returncode == 0 and "layout=" in saved
            print("ok  " if good else "FAIL", kind.name, "with Quick setup" if n == 0 else "again", "" if good else f"{running} {p.returncode}\n{said}\n{saved[:500]}")
            failed |= not good
sys.exit(failed)

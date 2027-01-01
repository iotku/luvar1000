#!/usr/bin/env python3
"""The native foo_navidrome in the player itself, with the made-up server: navidrome() in tests/ui_test.cpp is what the user does.
Usage: navidrome_player_test.py PATH/ui-test MENUS.yaml"""
import os, subprocess, sys, tempfile, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from navidrome_server import PASSWORD, USER, Server
from navidrome_test import write_settings

failed = 0
for before in True, False: # used with Wine before, or never
    server = Server(1, 150)
    lib = server.library
    last = next(lib.song_id(i) for i in range(lib.total) if lib.song(i)["duration"] >= 12 and lib.song(i)["suffix"] == "flac") # a short one would be at hand, and named, before the one that plays was heard
    with tempfile.TemporaryDirectory() as folder:
        if before:
            write_settings(os.path.join(folder, "luvar1000/component-settings"), url=server.address, user=USER, password=PASSWORD, scrobble=1, language="en")
            os.remove(os.path.join(folder, "luvar1000/component-settings/native.config"))
        env = dict(os.environ, XDG_DATA_HOME=folder, WINEPREFIX=os.path.join(folder, "none"), LUVAR_WINEPREFIX=os.path.join(folder, "none"),
                   LUVAR_NAVIDROME="\n".join([server.address, USER, PASSWORD, str(lib.total), "1" if before else "0", last]))
        env.pop("LUVAR_WORKER", None)
        r = subprocess.run([sys.argv[1], "navidrome", sys.argv[2]], env=env, timeout=100)
        time.sleep(0.2)
        print(f"used before: {before}, exit {r.returncode}, {len(server.state.scrobbles)} scrobbles, {len(server.requests)} requests", flush=True)
        if r.returncode != 0 or len(server.state.scrobbles) != 2: # each of the two that were heard, once
            failed = 1
            start = server.requests[0]["time"] if server.requests else 0
            for q in server.requests: print(f'  {q["time"] - start:6.2f} {q["path"]} {q["query"].get("id") or q["query"].get("mediaId", "")} {q["query"].get("state", "")} {q.get("status", "")}')
    server.close()
sys.exit(1 if failed else 0)

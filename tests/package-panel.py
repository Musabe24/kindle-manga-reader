"""Run the actual panel against a stand-in installer; verify explicit confirmation."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    log = root / "actions"
    tool = root / "installer"
    tool.write_text(
        '#!/bin/sh\n'
        'printf "%s\\n" "$*" >>"$PANEL_LOG"\n'
        'case "$1" in\n'
        'status) printf "VERSION\\t2.3.0-beta.16\\t2.3.0-beta.15\\n";;\n'
        'prepare) printf "READY\\t%064d\\t2.3.0-beta.16\\t2.3.0-beta.17\\t12345678\\n" 0;;\n'
        'apply) printf "OK\\tVersion 2.3.0-beta.17 installiert\\n";;\n'
        'rollback) printf "OK\\tVorherige Version wiederhergestellt\\n";;\n'
        'esac\n',
        encoding="utf-8",
    )
    tool.chmod(0o700)
    env = dict(os.environ, KINDLE_STUB_REAL_TIMEOUT="1", PANEL_LOG=str(log))
    with subprocess.Popen([*sys.argv[1:], str(tool)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True, env=env) as panel:
        def wait_for(contains):
            # Each frame ends with a flushed REFRESH line.
            frame = []
            while True:
                line = panel.stdout.readline()
                assert line, (contains, frame)
                frame.append(line)
                if line.startswith("REFRESH") and contains in "".join(frame):
                    return

        def tap(x, y):
            panel.stdin.write(f"{x} {y} 0 0\n")
            panel.stdin.flush()

        wait_for("Nach Beta-Version suchen")
        tap(100, 640)
        wait_for("Bestaetigen")
        assert log.read_text().splitlines() == ["status", "prepare beta"]
        tap(100, 1380)  # cancel, no download
        wait_for("Nach Beta-Version suchen")
        assert log.read_text().splitlines() == ["status", "prepare beta"]
        tap(100, 640)
        wait_for("Bestaetigen")
        tap(830, 1380)
        wait_for("Version 2.3.0-beta.17 installiert")
        tap(100, 790)  # select rollback
        wait_for("Bestaetigen")
        assert not any(line.startswith("rollback") for line in log.read_text().splitlines())
        tap(830, 1380)
        wait_for("Vorherige Version wiederhergestellt")
        tap(990, 50)
        assert panel.wait(timeout=5) == 0
    assert log.read_text().splitlines() == [
        "status", "prepare beta", "prepare beta", "apply " + "0"*64,
        "status", "rollback 2.3.0-beta.16 2.3.0-beta.15", "status",
    ]
print("KUAL-Paketpanel: Versionsvorschau, Abbruch, Update und Rollback bestaetigt.")

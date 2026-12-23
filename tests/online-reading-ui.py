"""Open an online chapter, traverse tall image slices, and return without saving."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
import subprocess
import tempfile
import sys
import threading
from urllib.parse import parse_qs, urlsplit

calls = []
ahead_mode = "ready"


class Service(BaseHTTPRequestHandler):
    def answer(self):
        path = urlsplit(self.path)
        args = parse_qs(path.query)
        identifier = args.get("id", [""])[0]
        offset = int(args["offset"][0])
        calls.append((path.path, self.command, identifier, offset))
        table = {
            "/sources": "OK\t1\nfixture\tQuelle\n",
            "/titles": "OK\t1\nseries\tSerie\n",
            "/cover": "EMPTY\tOhne Bild\n",
            "/chapters": "OK\t1\n1.0\tKapitel 1\n",
            "/read-open": "WAIT\tfirst\t0\t0\tErste Seite\n",
            "/status": (("ERR\tBildquelle nicht erreichbar\n" if ahead_mode == "failure" else
                         "FRAME\tahead\ttoken\t200\t480\t1\t2\n") if identifier == "ahead"
                        else "FRAME\tfirst\ttoken\t200\t480\t0\t2\n"),
            "/read-ahead": "WAIT\tahead\t0\t0\tHintergrund\n",
            "/read-page": ("WAIT\tahead\t0\t0\tNoch unterwegs\n" if ahead_mode == "pending"
                           else f"FRAME\tsecond\ttoken\t200\t480\t{offset}\t2\n"),
            "/read-image": bytes((x * 3 + y * 5 + (50 if identifier != "first" else 0)) % 256
                                 for y in range(480) for x in range(200)),
            "/read-close": "OK\t0\n",
        }
        result = table.get(path.path, "ERR\tTest: Unbekannte Aktion\n")
        data = result.encode() if isinstance(result, str) else result
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    do_GET = answer
    do_POST = answer

    def log_message(self, *_):
        pass


with ThreadingHTTPServer(("127.0.0.1", 8765), Service) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        taps = [
            (60, 300), (60, 300), (530, 1380), (60, 300),  # To chapter menu
            (60, 300), (-1, 0), (-1, 0),                 # Open and complete background load
            (210, 900, 0, 0, 1), (380, 660, 170, -240), (990, 60), # Zoom + pan + finish
            (550, 690), (100, 420), (180, 640), (990, 60), # Discoverable Lupe
            (60, 700), (60, 700), (60, 700),              # Through strips to second image
            (950, 700),                                  # Back to final strip of first image
            (60, 60),                                    # Back to chapter list
        ]
        run = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=30,
                             input="".join((" ".join(map(str, tap)) if len(tap) > 2 else f"{tap[0]} {tap[1]} 0 0") + "\n" for tap in taps))
        assert run.returncode == 0, (run.returncode, run.stdout, run.stderr)
        assert calls[4:] == [
            ("/read-open", "POST", "1.0", 0), ("/status", "GET", "first", 0),
            ("/read-image", "GET", "first", 0), ("/read-ahead", "POST", "token", 1),
            ("/status", "GET", "ahead", 0), ("/read-image", "GET", "ahead", 0),
            ("/read-close", "POST", "token", 0),
        ], calls
        frames = [line for line in run.stdout.splitlines() if line.startswith("PDF ")]
        assert frames[0] == frames[3] and frames[1] != frames[2], frames
        assert "vor 1/1 aus RAM, zurueck 1/1 aus RAM" in run.stderr, run.stderr
        assert any(line.startswith("REFRESH 124 0 ") and line.endswith(" 0")
                   for line in run.stdout.splitlines()), run.stdout
        for expected in ["Online lesen", "Herunterladen", "1/2 (1/3)", "1/2 (3/3)", "2/2 (1/3)", "Stelle antippen", "Lupe 2x", "PDF "]:
            assert expected in run.stdout, (expected, run.stdout)
        # Page/width choice is persisted for this source and title, independent
        # of the Lua/KUAL launcher and without writing a PDF.
        prefix = [(60, 300), (60, 300), (530, 1380), (60, 300), (60, 300), (-1, 0)]
        # Early turns join a pending prefetch; a speculative error is silent
        # and a deliberate page turn can still fetch normally.
        for ahead_mode in ["pending", "failure"]:
            calls.clear()
            turns = ([(-1, 0)] if ahead_mode == "failure" else []) + [(60, 700)] * 3
            if ahead_mode == "pending": turns += [(-1, 0)]
            turns += [(950, 700), (60, 60)]
            fallback = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=30,
                                      input="".join(f"{x} {y} 0 0\n" for x, y in prefix + turns))
            assert fallback.returncode == 0 and "2/2 (1/3)" in fallback.stdout, fallback.stdout
            assert "Bildquelle nicht erreichbar" not in fallback.stdout, fallback.stdout
            if ahead_mode == "pending":
                waiting = fallback.stdout.split("Seite 2 wird geladen ...")[1].split("2/2 (1/3)")[0]
                assert "REFRESH 0 0 0 0" not in waiting and "PDF " not in waiting, waiting
            assert [offset for action, _, _, offset in calls if action == "/read-page"] == [1], calls
        calls.clear()
        closing = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=30,
                                 input="".join(f"{x} {y} 0 0\n" for x, y in prefix + [(60, 60)]))
        assert closing.returncode == 0 and calls[-1] == ("/read-close", "POST", "token", 0), calls
        assert not any(action == "/status" and identifier == "ahead" for action, _, identifier, _ in calls), calls
        ahead_mode = "ready"
        with tempfile.TemporaryDirectory() as state:
            env = dict(os.environ, KINDLE_READER_STATE=state)
            selected = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=30,
                                      env=env, input="".join(f"{x} {y} 0 0\n" for x, y in
                                                             prefix + [(950, 60), (200, 540)]))
            assert selected.returncode == 0 and "Seite 1/2" in selected.stdout, selected.stdout
            reopened = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=30,
                                      env=env, input="".join(f"{x} {y} 0 0\n" for x, y in prefix))
            assert reopened.returncode == 0 and "Seite 1/2" in reopened.stdout, reopened.stdout
            assert "1/2 (1/3)" not in reopened.stdout, reopened.stdout
    finally:
        server.shutdown()
print("Kindle-UI: Online-Ansicht, Bildstreifen, Seitenwechsel und Rueckkehr ohne Download geprueft.")

"""Enter the global search from the native UI and open a streamed result."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import subprocess
import sys
import threading
from urllib.parse import parse_qs, urlsplit

calls = []
polls = 0


class Service(BaseHTTPRequestHandler):
    def answer(self):
        global polls
        url = urlsplit(self.path)
        args = parse_qs(url.query)
        calls.append((url.path, self.command, args))
        if url.path == "/global-start":
            body = "GLOBAL\t0\t0\t0\t0\t0\t10\t0\t0\n"
        elif url.path == "/global-page":
            polls += 1
            body = f"GLOBAL\t1\t{int(polls >= 2)}\t1\t0\t2\t10\t0\t0\n44\tOne Piece\tMangaDex\n"
        elif url.path == "/chapters":
            assert args["id"] == ["44"]
            body = "OK\t1\n44.0\tKapitel 1\n"
        else:
            body = "ERR\tTest: Unbekannte Aktion\n"
        data = body.encode()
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
        taps = [(45, 420), (140, 420), (980, 65), (-1, 0), (80, 410), (55, 60), (55, 60)]
        run = subprocess.run([*sys.argv[1:], "--global"], text=True, capture_output=True, timeout=30,
                             input="".join(f"{x} {y} 0 0\n" for x, y in taps))
        assert run.returncode == 43, (run.returncode, run.stdout, run.stderr)
        assert [call[:2] for call in calls] == [
            ("/global-start", "POST"), ("/global-page", "GET"), ("/chapters", "GET"), ("/global-page", "GET"),
        ], calls
        assert calls[0][2]["q"] == ["QW"], calls
        # Asynchronous status updates repaint regions rather than the whole panel.
        assert any(line.startswith("REFRESH ") and not line.startswith("REFRESH 0 0 0 0")
                   for line in run.stdout.splitlines()), run.stdout
        for expected in ["Titel eingeben", "Suche laeuft", "MangaDex", "One Piece", "Kapitel 1", "Fertig", "uebersprungen"]:
            assert expected in run.stdout, (expected, run.stdout)
    finally:
        server.shutdown()
print("Kindle-UI: Titelsuche, Teilergebnis, Direktsprung und Rueckkehr geprueft.")

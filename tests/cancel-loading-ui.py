"""A connector that never finishes must not trap the UI."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import subprocess
import sys
import threading
from urllib.parse import parse_qs, urlsplit

calls = []
allow_cancel = True


class Service(BaseHTTPRequestHandler):
    def answer(self):
        target = urlsplit(self.path)
        path = target.path
        args = parse_qs(target.query)
        offset = int(args["offset"][0])
        calls.append((path, offset, args.get("id", [""])[0], self.command))
        data = {
            "/sources": f"OK\t16\nblocked{offset}\tQuellen-Fixture {offset}\n".encode(),
            "/titles": b"WAIT\tnever\t0\t0\tTitelliste wird geladen\n",
            "/status": b"WAIT\tnever\t0\t0\tTitelliste wird geladen\n",
            "/cancel-titles": b"OK\t0\n" if allow_cancel else b"ERR\talter Dienst\n",
        }[path]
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
        for x, y, expected, supported in [(60, 1390, 0, True), (60, 1390, 42, False),
                                          (850, 1390, 45, True), (-2, 0, 45, True)]:
            calls.clear()
            allow_cancel = supported
            run = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=10,
                                 input=f"950 1380 0 0\n80 300 0 0\n-1 0 0 0\n{x} {y} 0 0\n")
            assert run.returncode == expected, (run.returncode, run.stdout, run.stderr)
            assert calls[:4] == [("/sources", 0, "", "GET"), ("/sources", 8, "", "GET"),
                                 ("/titles", 0, "blocked8", "GET"), ("/status", 0, "never", "GET")], calls
            if x == 60:
                assert calls[4:] == [("/cancel-titles", 0, "never", "POST")], calls
            else:
                assert len(calls) == 4, calls
            if expected == 0:
                tail = run.stdout.rsplit("Beenden", 1)[1]
                for label in ["Quellen-Fixture 8", "[2/2]", "Laden abgebrochen"]:
                    assert label in tail, (label, run.stdout)
            for label in ["Titelliste wird geladen", "Abbrechen", "Beenden"]:
                assert label in run.stdout, (label, run.stdout)
    finally:
        server.shutdown()
print("Kindle-UI: Haengende Titelliste abbrechbar; Beenden per Bildschirm- und Einschalttaste.")

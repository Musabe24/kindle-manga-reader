"""Exercise the native Kindle controls against a local test service."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import subprocess
import sys
import threading
from urllib.parse import parse_qs, urlsplit

calls = []


class Service(BaseHTTPRequestHandler):
    def answer(self):
        path = urlsplit(self.path)
        args = parse_qs(path.query)
        calls.append((path.path, self.command, args))
        if path.path == "/sources":
            checked = args.get("id") == ["checked"]
            good = "good\tGuter Katalog\t0\tcatalog\n"
            answer = "OK\t1\n" + good if checked else (
                "OK\t4\n" + good + "reachable\tErreichbar\t0\treachable\n"
                "temporary\tWarten\t0\ttemporary\nfailed\tDefekt\t0\tunavailable\n")
        elif path.path == "/source-filters":
            answer = "OK\t2\nall\tAlle\ngerman\tDeutsch\n"
        elif path.path == "/scan-start":
            answer = "WAIT\tscan-id\t0\t2\tPruefe: Defekt\n"
        elif path.path == "/status":
            answer = "CHECKED\t1/2 OK\n"
        elif path.path == "/scan-cancel":
            answer = "CANCELLED\tAbgebrochen\n"
        else:
            answer = "ERR\tTest: Unbekannte Aktion\n"
        data = answer.encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    do_GET = answer
    do_POST = answer

    def log_message(self, *_):
        pass


def run(*taps):
    out = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=30,
                         input="".join(f"{x} {y} 0 0\n" for x, y in taps))
    assert out.returncode == 0, (out.returncode, out.stdout, out.stderr)
    return out.stdout


with ThreadingHTTPServer(("127.0.0.1", 8765), Service) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        # Filter > Sprache > Deutsch > Fertig > Prüfen > status poll > Alle zeigen.
        out = run((60, 55), (60, 300), (60, 420), (950, 55),
                  (500, 170), (-1, 0), (950, 170))
        start = next(call for call in calls if call[0] == "/scan-start")
        assert start[1] == "POST" and start[2]["language"] == ["german"], calls
        assert any(p == "/sources" and a.get("id") == ["checked"] and
                   a.get("language") == ["german"] for p, _, a in calls), calls
        assert not calls[-1][2].get("id"), calls
        for expected in ["Pruefen", "Quellencheck", "Geprueft: 0 von 2", "1/2 OK", "Alle zeigen", "Quelle: Deutsch | Typ: Alle",
                         "Quellensprache, nicht Kapitelsprache", "Titelliste OK",
                         "Erreichbar, Titelliste unklar", "Voruebergehender Fehler", "Nicht erreichbar"]:
            assert expected in out, out

        calls.clear()
        out = run((500, 170), (950, 55))
        assert any(p == "/scan-cancel" and m == "POST" and a.get("id") == ["scan-id"]
                   for p, m, a in calls), calls
        assert not any(a.get("id") == ["checked"] for _, _, a in calls), calls
        assert "Abgebrochen" in out, out
    finally:
        server.shutdown()
print("Kindle-UI: Filter, Scanstart, Fortschritt, Nur OK, Alle und Abbruch geprüft.")

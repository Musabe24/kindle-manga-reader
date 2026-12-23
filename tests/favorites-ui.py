"""Exercise the native source and manga favorite controls against a local test service."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import subprocess
import sys
import threading
from urllib.parse import parse_qs, urlsplit

calls = []
stars = {"sources": False, "manga": False}


class Service(BaseHTTPRequestHandler):
    def answer(self):
        path = urlsplit(self.path)
        args = parse_qs(path.query)
        identifier = args.get("id", [""])[0]
        calls.append((path.path, self.command, identifier))
        if path.path in ("/star-source", "/star-manga"):
            assert self.command == "POST"
            assert self.headers["X-Kindle-Client"] == "hakuneko"
            kind = "sources" if path.path == "/star-source" else "manga"
            assert identifier == ("fixture" if kind == "sources" else "123")
            stars[kind] = not stars[kind]
            answer = f"STAR\t{int(stars[kind])}\n"
            if kind == "manga":
                type(self).result = answer
                answer = "WAIT\tsave\t0\t0\tFavorit wird gespeichert\n"
        elif path.path == "/status":
            answer = self.result
        elif path.path == "/sources":
            if identifier == "favorites" and not stars["sources"]:
                answer = "OK\t0\n"
            else:
                answer = "OK\t1\nfixture\tFixture" + ("\t1" if stars["sources"] else "") + "\n"
        elif path.path == "/titles":
            answer = "OK\t1\n123\tSeries" + ("\t1" if stars["manga"] else "") + "\n"
        elif path.path == "/favorite-manga":
            answer = "OK\t1\n123\tFixture: Series\t1\n" if stars["manga"] else "OK\t0\n"
        elif path.path == "/cover":
            answer = "EMPTY\tOhne Bild\n"
        elif path.path == "/chapters":
            answer = "OK\t1\n123.0\tKapitel 1\n"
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


with ThreadingHTTPServer(("127.0.0.1", 8765), Service) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        taps = [
            (965, 300),                       # Remember source without opening it
            (60, 300), (60, 300),             # Open source, open cover preview
            (530, 60), (-1, 0), (60, 60),    # Remember title from preview, then back
            (60, 60), (60, 180),             # All sources -> favorite sources
            (970, 180),                      # Favorite manga
            (60, 300), (530, 1380), (60, 60), # Open chapters and return to favorite manga
            (965, 300), (-1, 0),             # Remove only the manga; list reloads
            (60, 60), (965, 300),            # Return to favorite sources; remove source
        ]
        run = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=30,
                             input="".join(f"{x} {y} 0 0\n" for x, y in taps))
        assert run.returncode == 0, (run.returncode, run.stdout, run.stderr)
        assert calls[1:3] == [("/star-source", "POST", "fixture"), ("/titles", "GET", "fixture")], calls
        assert calls.count(("/star-manga", "POST", "123")) == 2, calls
        assert ("/chapters", "GET", "123") in calls, calls
        assert calls[-1] == ("/sources", "GET", "favorites"), calls
        assert stars == {"sources": False, "manga": False}
        for expected in ["[+]", "[*]", "Gemerkt", "Gemerkte Quellen", "Manga-Favoriten",
                         "Fixture: Series", "Entmerken", "Kapitel 1", "Keine Favoriten gefunden."]:
            assert expected in run.stdout, (expected, run.stdout)
    finally:
        server.shutdown()
print("Kindle-UI: Quellen und Manga gemerkt, aufgerufen und wieder entfernt.")

"""Exercise the native HakuNeko multi-selection against a local test service."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import subprocess
import sys
import threading
from urllib.parse import parse_qs, urlsplit

jobs = []
downloads = []


class Service(BaseHTTPRequestHandler):
    def answer(self):
        path = urlsplit(self.path)
        args = parse_qs(path.query)
        if path.path == "/sources":
            answer = "OK\t1\nfixture\tFixture\n"
        elif path.path == "/titles":
            answer = "OK\t1\nseries\tSeries\n"
        elif path.path == "/cover":
            answer = "EMPTY\tOhne Bild\n"
        elif path.path == "/chapters":
            offset = int(args["offset"][0])
            answer = "OK\t10\n" + "".join(f"1.{i}\tKapitel {i}\n" for i in range(offset, min(offset + 8, 10)))
        elif path.path == "/batch-download":
            jobs.append((self.command, args["id"][0]))
            answer = "WAIT\tbatch-id\t0\t2\t1/2: Kapitel 0 wird vorbereitet\n"
        elif path.path == "/status":
            answer = "BATCH\t1 neu, 0 vorhanden, 1 fehlgeschlagen.\nFAILED\tKapitel 9\tProbeanfrage fehlgeschlagen\nSAVED\tKapitel 0\n"
        elif path.path == "/download":
            downloads.append((self.command, args["id"][0]))
            answer = "DONE\tFixture/Series/Kapitel 8.pdf\n"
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
            (60, 300), (60, 300), (510, 1380),  # Source, title, chapters
            (510, 60), (60, 300),              # Auswahl, mark chapter 0
            (950, 1380), (60, 420),            # Mark chapter 9 on page 2
            (60, 1380),                        # Page 1: see first still checked
            (950, 60), (-1, 0), (950, 60),      # Load batch, get summary, close
            (950, 1380), (60, 300), (60, 540), # Choose single download for chapter 8
        ]
        run = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=30,
                             input="".join(f"{x} {y} 0 0\n" for x, y in taps))
        assert run.returncode == 0, (run.returncode, run.stdout, run.stderr)
        assert jobs == [("POST", "1.0,1.9")], jobs
        assert downloads == [("POST", "1.8")], downloads
        for expected in ["Auswahl", "2 gewaehlt", "[x] Kapitel 0", "1/2: Kapitel 0 wird vorbereitet",
                         "1 neu, 0 vorhanden, 1 fehlgeschlagen.", "Neu gespeichert", "Fehlgeschlagen",
                         "Probeanfrage fehlgeschlagen"]:
            assert expected in run.stdout, run.stdout
    finally:
        server.shutdown()
print("Kindle-UI: Kapitelauswahl seitenuebergreifend, Start, Ergebnis und Einzeldownload geprueft.")

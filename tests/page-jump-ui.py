"""Tap the native pager and confirm it jumps directly without dropping chapter marks."""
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
        offset = int(args["offset"][0])
        calls.append((path.path, self.command, offset, args.get("id", [""])[0]))

        def rows(total, root):
            return f"OK\t{total}\n" + "".join(
                f"{root}{i}\tEintrag {i + 1}\n" for i in range(offset, min(offset + 8, total))
            )

        if path.path == "/sources":
            answer = rows(1000, "source")
        elif path.path == "/titles":
            answer = rows(96, "title")
        elif path.path == "/cover":
            answer = "EMPTY\tOhne Bild\n"
        elif path.path == "/chapters":
            answer = rows(120, "1.")
        elif path.path == "/batch-download":
            answer = "BATCH\t2 neu, 0 vorhanden, 0 fehlgeschlagen.\n"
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
        jump, confirm, cancel = (530, 1380), (950, 60), (60, 60)
        one, nine, zero, delete = (60, 525), (950, 780), (530, 900), (950, 900)
        taps = [
            jump, nine, nine, nine, confirm, cancel,   # Invalid page: no requests
            jump, one, zero, nine, delete, zero, confirm,  # Page 100, correct typo with delete
            (60, 300),                                 # Open the first source on that page
            jump, one, zero, confirm, (60, 300),        # Jump to title page 10 and open first
            (530, 1380),                                # Open chapters from the preview
            (530, 60), (60, 300),                       # Mark chapter 0
            jump, one, zero, confirm, (60, 300),        # Mark chapter 72 on page 10
            (60, 1380),                                 # Ordinary previous page still works
            (950, 60),                                  # Submit both marked chapters
            (950, 60), (60, 60), (60, 60),                # Close report, return to title then source
        ]
        run = subprocess.run(sys.argv[1:], text=True, capture_output=True, timeout=30,
                             input="".join(f"{x} {y} 0 0\n" for x, y in taps))
        assert run.returncode == 0, (run.returncode, run.stdout, run.stderr)
        assert calls == [
            ("/sources", "GET", 0, ""), ("/sources", "GET", 792, ""),
            ("/titles", "GET", 0, "source792"), ("/titles", "GET", 72, "source792"),
            ("/cover", "GET", 72, "title72"), ("/chapters", "GET", 0, "title72"),
            ("/chapters", "GET", 72, "title72"), ("/chapters", "GET", 64, "title72"),
            ("/batch-download", "POST", 64, "1.0,1.72"),
            ("/titles", "GET", 72, "source792"), ("/sources", "GET", 792, ""),
        ], calls
        for expected in ["[1/125]", "Nur Seiten 1 bis 125", "[100/125]", "[10/12]", "[10/15]", "2 gewaehlt", "Gehe zu Seite: 1", "Seiten 1 bis 125"]:
            assert expected in run.stdout, (expected, run.stdout)
    finally:
        server.shutdown()
print("Kindle-UI: Sprung auf Seite 100, Fehlergrenzen, Abbrechen und Kapitelauswahl geprueft.")

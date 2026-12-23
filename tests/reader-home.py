"""Exercise the real reader, substituting only the framebuffer and touch device."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def fixture_pdf(target):
    objects = [b"<< /Type /Catalog /Pages 2 0 R >>",
               b"<< /Type /Pages /Count 10 /Kids [" +
               b" ".join(f"{3 + 2*i} 0 R".encode() for i in range(10)) + b"] >>"]
    for i in range(10):
        objects.append(f"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] "
                       f"/Resources << >> /Contents {4 + 2*i} 0 R >>".encode())
        stream = f"0 g 0 0 {(i+1)*15} 120 re f\n".encode()
        objects.append(f"<< /Length {len(stream)} >>\nstream\n".encode() + stream + b"endstream")
    pdf = bytearray(b"%PDF-1.4\n")
    offsets = []
    for i, obj in enumerate(objects, 1):
        offsets.append(len(pdf))
        pdf += f"{i} 0 obj\n".encode() + obj + b"\nendobj\n"
    xref = len(pdf)
    pdf += f"xref\n0 {len(objects)+1}\n0000000000 65535 f \n".encode()
    for offset in offsets:
        pdf += f"{offset:010d} 00000 n \n".encode()
    pdf += f"trailer\n<< /Size {len(objects)+1} /Root 1 0 R >>\nstartxref\n{xref}\n%%EOF\n".encode()
    target.write_bytes(pdf)


with tempfile.TemporaryDirectory() as work:
    root = Path(work) / "kindle"
    state = root / "kindlemanga"
    state.mkdir(parents=True)
    series = root / "documents/Manga/HakuNeko/One Piece Tube/One Piece"
    last = state / "last-read"

    def run(*taps, status=0):
        proc = subprocess.run([*sys.argv[1:], str(root), str(state)],
                              input="".join((" ".join(map(str, tap)) if len(tap) > 2 else f"{tap[0]} {tap[1]} 0 0") + "\n" for tap in taps),
                              text=True, capture_output=True, timeout=30)
        assert proc.returncode == status, (proc.returncode, proc.stderr, proc.stdout)
        return proc.stdout

    home = run()
    for label in ["WEITERLESEN", "Noch keine Leseposition gespeichert.", "Bibliothek", "Suche", "Dateien"]:
        assert label in home, home
    assert "Noch keine Downloads vorhanden." in run((100, 790))
    run((100, 925), status=42)
    assert "Manga suchen" in home
    run((100, 1370), status=44)

    series.mkdir(parents=True)
    book = series / "Kapitel 7.pdf"
    fixture_pdf(book)
    # Library -> series -> PDF -> advance six pages -> open menu -> exit.
    output = run((100, 790), *((100, 360),)*2, *((100, 700),)*6, (530, 700), (980, 72))
    rendered = [line for line in output.splitlines() if line.startswith("PDF ")]
    assert len(set(rendered)) == len(rendered) == 7, output
    assert "Seite 7 von 10" in output, output
    assert last.read_bytes() == b"6 0 0\n" + os.fsencode(book) + b"\0"

    output = run((300, 410), (530, 700))
    assert "One Piece" in output and "Kapitel 7" in output and "Seite 7 von 10" in output, output
    assert rendered[-1] in output, output

    # Long press magnifies the PDF itself; dragging pans but never advances
    # or saves a reading position. Closing returns to the identical rendering.
    output = run((300, 410), (170, 950, 0, 0, 1), (250, 880, 80, -70),
                 (950, 65), (530, 700))
    zoomed = [line for line in output.splitlines() if line.startswith("PDF ")]
    assert len(zoomed) == 4 and zoomed[0] == zoomed[-1] and zoomed[1] != zoomed[2], output
    assert "Lupe 2x" in output and "Seite 7 von 10" in output
    assert last.read_bytes().startswith(b"6 0 0\n")
    # Menu entry is a discoverable alternative to the long press.
    output = run((300, 410), (530, 700), (130, 500), (160, 900),
                 (950, 65), (530, 700))
    assert "Stelle antippen" in output and "Lupe 2x" in output and "Seite 7 von 10" in output

    last.unlink()  # Existing installations have only the per-book .pos records.
    assert "Seite 7 von 10" in run((300, 410), (530, 700))
    last.write_bytes(b"999999999999999999999999 0 0\n/invalid.pdf\0")
    assert "Seite 7 von 10" in run((300, 410), (530, 700))
    # Width mode moves within the page, remembers the offset across a
    # restart, while the temporary magnifier leaves the saved offset alone.
    output = run((300, 410), (530, 700), (170, 930), (100, 710), (530, 700))
    assert "Seite 7 von 10" in output and "Auf Breite" in output
    remembered = last.read_bytes()
    assert remembered.startswith(b"6 160 2\n"), remembered
    output = run((300, 410), (115, 900, 0, 0, 1), (950, 65), (530, 700))
    assert last.read_bytes() == remembered and "Seite 7 von 10" in output
    series_mode = next(state.glob("*.mode"))
    series_mode.unlink()
    last.write_bytes(b"6 0 0\n" + os.fsencode(book) + b"\0")

    book.unlink()
    assert "Noch keine Leseposition gespeichert." in run()

    fixture_pdf(book)
    eighth = series / "Kapitel 8.pdf"
    fixture_pdf(eighth)
    fixture_pdf(series / "Kapitel 10.pdf")
    tagged = series.parent / "Mehrsprachige Serie"
    tagged.mkdir()
    german_seven = tagged / "Kapitel 7 [de].pdf"
    fixture_pdf(german_seven)
    fixture_pdf(tagged / "Kapitel 7 [en].pdf")
    fixture_pdf(tagged / "Kapitel 8 [en].pdf")
    german_nine = tagged / "Kapitel 9 [de].pdf"
    fixture_pdf(german_nine)
    same = series.parent.parent / "Zweite Quelle/One Piece"
    same.mkdir(parents=True)
    fixture_pdf(same / "Andere Ausgabe.pdf")
    own = root / "Meine PDF.pdf"
    fixture_pdf(own)
    (series.parent.parent / "Verlinkt").symlink_to(series.parent, target_is_directory=True)
    catalog = run((100, 790))
    assert "One Piece Tube" in catalog and "Zweite Quelle" in catalog and "Verlinkt" not in catalog, catalog
    chapters = run((100, 790), (100, 490))
    assert chapters.index("Kapitel 8") < chapters.index("Kapitel 10"), chapters
    assert chapters.count("Ungelesen") == 2 and "Angefangen" in chapters, chapters
    # Go through chapter 7, tap once on its last-page action, and inspect chapter 8.
    end = run((100, 790), (100, 490), (100, 360), *((100, 700),)*9, (400, 1380), (530, 700))
    assert "Naechstes Kapitel" in end and "Seite 1 von 10" in end, end
    assert last.read_bytes() == b"0 0 0\n" + os.fsencode(eighth) + b"\0"
    chapters = run((100, 790), (100, 490))
    assert "Gelesen" in chapters and "Angefangen" in chapters and "Ungelesen" in chapters, chapters
    # 7 DE -> 9 DE ignores both an alternate translation and a nonmatching next number.
    run((100, 790), *((100, 360),)*2, *((100, 700),)*9, (400, 1380))
    assert last.read_bytes().endswith(os.fsencode(german_nine) + b"\0")
    folders = run((100, 1080))
    assert "Meine PDF.pdf" in folders, folders

    # Downloads are grouped by source and sorted by allocated space.
    big = same.parent / "Zebra"
    big.mkdir()
    (big / "Gross.pdf").write_bytes(b"X" * (3 * 1024 * 1024))
    tmp = big / ".unfertig.tmp"
    tmp.write_bytes(b"Unfertig")
    (big / "Verlinkt.pdf").symlink_to(own)
    kept = state / "favorites.json"
    kept.write_text("test favorites")
    downloads = (100, 1220)
    first_series = (90, 352)
    second_series = (90, 493)
    manage = (850, 213)
    cancel = (100, 1075)
    confirm = (850, 1075)
    first_chapter = (1000, 352)
    back = (64, 69)
    overview = run(downloads).split("CLEAR")[-1]
    assert "frei" in overview and "Downloads: 3," in overview, overview
    assert overview.index("Zebra") < overview.index("Mehrsprachige Serie"), overview
    sparse_series = big.parent / "Aardvark"
    sparse_series.mkdir()
    sparse_pdf = sparse_series / "Sparse.pdf"
    with sparse_pdf.open("wb") as stream:
        stream.truncate(128 * 1024 * 1024)
    assert sparse_pdf.stat().st_size > (big / "Gross.pdf").stat().st_size
    with_sparse = run(downloads).split("CLEAR")[-1]
    assert with_sparse.index("Zebra") < with_sparse.index("Aardvark"), with_sparse
    assert "Downloads: 3," in with_sparse, with_sparse
    sparse_pdf.unlink()
    sparse_series.rmdir()
    alphabetical = run(downloads, (510, 65)).split("CLEAR")[-1]
    assert alphabetical.index("Mehrsprachige Serie") < alphabetical.index("Zebra"), alphabetical
    preview = run(downloads, first_series, first_chapter, manage).split("CLEAR")[-1]
    assert "1 Kapitel loeschen?" in preview and "Ca. 3,0 MiB werden frei" in preview, preview
    assert "Gross.pdf" in preview and "Verlinkt.pdf" not in preview, preview
    aborted = run(downloads, first_series, first_chapter, manage, cancel)
    assert "1 Kapitel loeschen?" in aborted, aborted
    assert (big / "Gross.pdf").exists() and tmp.exists() and own.exists()
    output = run(downloads, first_series, first_chapter, manage, confirm, back)
    assert "1 Kapitel geloescht." in output and "Zebra" not in output.split("CLEAR")[-1], output
    assert not (big / "Gross.pdf").exists()
    assert tmp.exists() and (big / "Verlinkt.pdf").is_symlink() and own.exists()
    # Read-only selection keeps unread and merely started chapters.
    read_only = (320, 70)
    output = run(downloads, (500, 60), second_series, read_only, manage, confirm)
    assert "1 Kapitel geloescht." in output and not book.exists(), output
    assert eighth.exists() and (series / "Kapitel 10.pdf").exists()
    assert any(state.glob("*.done")) and kept.read_text() == "test favorites"
    assert (same / "Andere Ausgabe.pdf").exists() and own.exists()
    # Selected entries survive pagination; the confirmation never deletes
    # another series, temporary files, or a PDF linked into the folder.
    for index in range(1, 10):
        fixture_pdf(big / f"Kapitel {index}.pdf")
    marked = (downloads, first_series, first_chapter, (940, 1376), first_chapter, manage)
    preview = run(*marked).split("CLEAR")[-1]
    assert "Kapitel 1.pdf" in preview and "Kapitel 8.pdf" in preview and "Kapitel 9.pdf" not in preview, preview
    output = run(*marked, confirm)
    assert "2 Kapitel loeschen?" in output and "2 Kapitel geloescht." in output, output
    assert not (big / "Kapitel 1.pdf").exists() and not (big / "Kapitel 8.pdf").exists()
    assert len(list(big.glob("Kapitel *.pdf"))) == 7
    output = run(downloads, first_series, (600, 70), manage, confirm)
    assert "7 Kapitel geloescht." in output and not list(big.glob("Kapitel *.pdf")), output
    assert own.exists() and tmp.exists() and (big / "Verlinkt.pdf").is_symlink()

    # Every name can be inspected before approving a bulk deletion.
    for index in range(1, 21):
        fixture_pdf(big / f"Kapitel {index:02}.pdf")
    long_title = "Langes Kapitel " + "ü" * 75 + " Schluss.pdf"
    fixture_pdf(big / long_title)
    bulk = (downloads, first_series, (600, 70), manage)
    first_preview = run(*bulk).split("CLEAR")[-1]
    assert "Kapitel 01.pdf" in first_preview and "1 / 2" in first_preview, first_preview
    assert "Kapitel 20.pdf" not in first_preview, first_preview
    later = run(*bulk, (940, 1376)).split("CLEAR")[-1]
    assert "2 / 2" in later and "Kapitel 20.pdf" in later and "Schluss.pdf" in later, later
    assert "Kapitel 01.pdf" not in later, later
    assert run(*bulk, (940, 1376), (64, 1376)).split("CLEAR")[-1] == first_preview
    run(*bulk, (940, 1376), cancel)
    assert len(list(big.glob("Kapitel *.pdf"))) == 20 and (big / long_title).exists()

print("Offline-Serien, Lesestand, Kapitelwechsel, eigene Dateien, Weiterlesen, Suche und Downloads: OK")

# Kindle Manga Reader

Manga lesen und herunterladen auf dem Kindle Paperwhite der 10. Generation.
Getestet wurde mit Firmware 5.18.1 und KUAL. Für Builds und Installation
wurde ein Linux-Rechner verwendet.

| Werkzeug | Verwendung |
| --- | --- |
| **Kindle Manga Reader** | Startseite mit Weiterlesen, Bibliothek, Suche, Dateien und Downloads. Lokale Manga-Kapitel und eigene PDFs lassen sich ohne WLAN öffnen und lesen. |
| **HakuNeko Suche** | Direkter Einstieg in die Suche: Quellen und Titel durchsuchen, Cover ansehen und Kapitel über Kindle-WLAN als PDFs speichern. [Anleitung für HakuNeko](hakuneko/README.md) |
| **Kindle USB Development** | Mit `kindlectl` über das USB-Kabel installieren, PDFs übertragen und Logs lesen. [Anleitung für kindlectl](docs/kindlectl/README.md) |

## PDF-Reader installieren

Vorausgesetzt sind ein Kindle mit funktionsfähigem KUAL, ein eingehängtes
Kindle-Laufwerk und auf dem Rechner ein ARM-Hard-Float-GNU-Cross-Compiler,
Make, curl, tar, rsync und die GNU-Coreutils. Der geprüfte Compiler für die
E-Ink-Komponenten ist Arm GNU 8.3-2019.03.

Vom Projektverzeichnis aus ausführen. Ersetze den Einhängepunkt, wenn
dein System das Kindle an einem anderen Ort einhängt.

```sh
./build.sh
./install.sh "/run/media/$USER/Kindle"
```

Der Compiler-Präfix ist standardmäßig `arm-linux-gnueabihf`. Ein
abweichender Präfix kann auch einen absoluten Pfad enthalten.

```sh
CROSS_TC=/pfad/zur/toolchain/bin/arm-linux-gnueabihf ./build.sh
```

Der Build erzeugt die ARM-Dateien unter `build/dist/`. Er lädt und prüft
die festgelegten Versionen von FBInk und PDFium. Der Installer kopiert die
Dateien und vergleicht sie anschließend mit dem Build. Für die zusätzliche
HakuNeko-Laufzeit führe vor der Installation die Schritte im
[HakuNeko-Build](hakuneko/README.md#bauen-und-installieren) aus.

## PDFs auf dem Kindle lesen

1. Kopiere deine PDFs in einen Ordner im Kindle-Benutzerspeicher. Eigene
   Ordnerstrukturen unter `documents/` lassen sich direkt durchsuchen.
2. Wirf das Laufwerk sicher aus und öffne in KUAL **Kindle Manga Reader**.
   Unter **Bibliothek** findest du die mit HakuNeko gespeicherten Serien
   nach Titel und Quelle. Die Kapitel sind natürlich sortiert und zeigen
   ihren Lesestatus. **Dateien** behält die Ordneransicht für eigene PDFs.
   **Weiterlesen** zeigt den letzten Titel, das Kapitel und die gespeicherte
   Seite an. Alle drei Bereiche funktionieren ohne WLAN.
   **Suche** öffnet HakuNeko; über **Startseite** kommst du zurück.
   Tippe in der Quellen- oder Trefferliste rechts auf **[+]**, um eine Quelle
   oder einen Manga zu merken. Mit **[*]** entfernst du den Favoriten wieder.
   Unter **Suche → Favoriten** findest du die gemerkten Quellen; **Manga >**
   öffnet die gemerkten Titel mit ihrer jeweiligen Quelle. Die Favoriten
   bleiben lokal auch nach einem Neustart oder App-Update erhalten.
   Tippe in einer Liste unten auf die Seitenanzeige (z. B. **[1/125]**),
   gib die gewünschte Seite ein und tippe **Springen**. Bereits markierte
   Kapitel bleiben dabei ausgewählt.
3. In der voreingestellten Manga-Leserichtung führt ein Tipp links zur
   nächsten Seite und ein Tipp rechts zur vorherigen. Horizontale
   Wischgesten wechseln ebenfalls die Seite.
4. Ein Tipp in die Mitte öffnet das Lesemenü. Dort findest du die
   Leserichtung sowie **Ganze Seite**, **Randbeschnitt** und **Auf Breite**.
   „Auf Breite“ zeigt hohe Seiten in leicht überlappenden Abschnitten.
   Du blätterst wie gewohnt; vertikales Wischen geht ebenfalls. Der Modus
   wird pro Serienordner gespeichert.
5. Drücke auf eine kleine Sprechblase und lass wieder los, um die **2×-Lupe**
   zu öffnen. Alternativ: **Lesemenü → Lupe → Stelle antippen**.
   Ziehen verschiebt den Ausschnitt beim Loslassen und blättert nicht.
   **Fertig** bringt dich unverändert zur ursprünglichen Stelle.

**Dateien** schließt den Band. **Ordner** geht eine Ebene nach oben.
**Start** führt zurück zur App-Startseite. Auf der letzten Seite eines
Manga-Kapitels erscheint **Nächstes Kapitel**, wenn ein weiteres Kapitel
derselben Serie bereits auf dem Kindle liegt.
**Beenden** findest du oben rechts in der Dateiansicht und im Lesemenü.
Passwortgeschützte PDFs werden mit einer Meldung abgewiesen.

## Hängende Vorgänge beenden

Beim Laden unten **Abbrechen** antippen. Eine hängende Titelliste bringt dich
zurück zur vorherigen Liste samt Filtern und Seitenzahl. **Beenden** wechselt
direkt zur Kindle-Oberfläche. Die kurze Betätigung
der Einschalttaste schließt den Reader ebenfalls. Fertig gespeicherte Kapitel
und der Lesestand bleiben erhalten.

## Manga über mehrere Quellen suchen

Öffne **Manga suchen** auf der Startseite und gib einen Titel ein.
Exakte Treffer erscheinen während der Suche. Ähnliche Titel werden danach
angehängt, ohne bereits sichtbare Treffer umzusortieren. Unter jedem Titel steht die Quelle; Antippen öffnet direkt
die Kapitelliste. Dieselbe Serie kann aus mehreren Quellen angezeigt werden.
**Stopp** bricht die Suche ab und behält bisherige Treffer.

Die Suche nutzt öffentliche Titelsuchen sowie bereits lokal gespeicherte
Kataloge. Favoriten und zuletzt erfolgreich geprüfte Quellen haben Vorrang.
Quellen ohne nutzbare Titelsuche oder lokalen Katalog werden nicht im
Hintergrund abgegrast. Die Anzeige trennt geprüfte Quellen, Fehler und
ausgelassene Quellen. Die tatsächliche Kapitelsprache ist erst in der
Kapitelansicht zu erkennen, sofern der Connector sie meldet.

## Downloads verwalten

**Startseite → Downloads** zeigt freien Platz im Kindle-Benutzerspeicher
und den tatsächlich belegten Speicher der Kapitel-PDFs. Die Liste ist anfangs nach belegtem Platz
sortiert; oben kannst du auf Namenssortierung wechseln. Öffne eine Serie,
um Größe und Lesestatus pro Kapitel zu sehen.

Tippe Kapitel an oder markiere **Gelesene** bzw. **Alle**. Die Auswahl
bleibt beim Blättern bestehen. **Loeschen >** zeigt die ausgewählten
Dateinamen und den voraussichtlich frei werdenden Platz. Erst **Loeschen** auf dem folgenden Bildschirm
entfernt die PDFs. Lesefortschritt und Favoriten bleiben erhalten.
Die Ansicht verwaltet nur Kapitel-PDFs im Download-Ordner
`documents/Manga/HakuNeko/<Quelle>/<Serie>/`; lege eigene Dateien
außerhalb dieses Ordners ab.

## Daten und Fehlerdiagnose

Bei sichtbaren Bildresten gibt es im Lesemenü **Bildschirm auffrischen**.
Das Startprotokoll nennt pro Online-Kapitel die Puffer-Treffer beim Vor-
und Zurückblättern sowie die Wartezeit erfolgreicher nachgeladener Seiten.
Die Statistik enthält weder Mangatitel noch URLs.


| Ort auf dem Kindle | Inhalt |
| --- | --- |
| `documents/` | Deine PDFs und Ordner. HakuNeko legt neue PDFs unter `documents/Manga/HakuNeko/` ab. |
| `kindlemanga/` | Leseposition pro PDF (`*.pos`), gelesene Kapitel (`*.done`), Ansichtsmodus je Serie (`*.mode`), zuletzt gelesenes Kapitel (`last-read`), Leseeinstellungen und `start.log`. |
| `kindlemanga/hakuneko-cache/` | Gespeicherte Listen, Cover und Teile abgebrochener Downloads. |
| `extensions/kindlemanga/` | KUAL-Einträge, ARM-Programme und Laufzeitdateien. |

Sichere für einen Umzug die PDFs und den Ordner `kindlemanga/`. Bei einem
App-Update bleiben diese Ordner erhalten. Beende die laufende App vor
einer Installation über `kindlectl deploy`.

Wenn ein KUAL-Eintrag direkt zurückspringt, prüfe `kindlemanga/start.log`.
Im USB-Netzwerkmodus kannst du das Protokoll mit `./kindlectl logs`
lesen. Meldungen zu Touchscreen oder Framebuffer stehen dort vor einem
möglichen Rücksprung zur Kindle-Oberfläche. Bei einem eingefrorenen Kindle
halte die Einschalttaste etwa 40 Sekunden gedrückt und lasse sie los,
sobald der Neustart beginnt.

## Beta prüfen

Der PDF-Reader lässt sich unter Linux mit echtem PDFium und simulierten
Touch- und Bildschirm-Ein-/Ausgaben testen. Dazu den Pfad zur nativen
PDFium-Installation angeben:

```sh
p=/pfad/zu/pdfium-fuer-den-testrechner
cc -std=c11 -O2 -Wall -Wextra -Werror -Isrc -Ibuild/FBInk-v1.25.0 -I"$p/include" \
  src/main.c src/reading-state.c src/pdf.c tests/reader-device-stub.c \
  -L"$p/lib" -Wl,-rpath,"$p/lib" -lpdfium -lm -o /tmp/kindle-reader-test
python3 tests/reader-home.py /tmp/kindle-reader-test
sh tests/launcher.sh
node --test hakuneko/*.test.mjs
```

Auf dem Kindle: Ein Kapitel lokal öffnen, zu Seite 7 blättern und den
Reader beenden. Im Flugmodus erneut starten und auf **Weiterlesen**
tippen. Der Reader soll dasselbe Kapitel auf Seite 7 anzeigen.

## Versionen und Quellcode

Der erste öffentliche Quellstand ist **2.3.0-beta.17**. Die Versionsnummer
steht in `extensions/kindlemanga/config.xml` und im Startprotokoll.
Dieses Repository enthält zunächst den Quellcode, keine installierbaren
GitHub-Releases.

Updates ohne USB sind im separaten Projekt
[Kindle Package Installer](https://github.com/Musabe24/kindle-package-installer)
vorgesehen. Dort liegen der Installer, das Paketformat und die
Entwicklungsanleitung. Signierte Reader-Releases sind noch nicht verfügbar.

Die C-Oberflächen liegen unter `src/`, der lokale HakuNeko-Dienst
unter `hakuneko/`. Die KUAL-Launcher liegen unter `extensions/`.

Der Projektcode steht unter [GPL-3.0](LICENSE). Der Reader verwendet
[PDFium chromium/8218](https://github.com/bblanchon/pdfium-binaries/releases/tag/chromium/8218)
und [FBInk v1.25.0](https://github.com/NiLuJe/FBInk/releases/tag/v1.25.0).
Der GUI-Wechsel orientiert sich am
[Kindle-Launcher von KOReader](https://github.com/koreader/koreader/blob/v2026.07.1/platform/kindle/koreader.sh).
Die Lizenztexte der gebündelten Abhängigkeiten liegen im installierten
Laufzeitverzeichnis.

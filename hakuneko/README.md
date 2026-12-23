# HakuNeko für den Kindle

Mit der E-Ink-App durchsuchst du Manga-Quellen, siehst Titelbilder und
speicherst ausgewählte Kapitel als PDF. Der lokale Dienst läuft auf dem
Kindle und lädt über dessen WLAN. Zum Bauen und Installieren brauchst du
einen Rechner. Nach der Installation funktioniert die App ohne Rechner
und ohne USB-Kabel.

## Auf dem Kindle verwenden

1. Verbinde den Kindle mit WLAN. Öffne in KUAL **HakuNeko Suche** oder auf der Startseite des Readers **Suche**.
2. In **Quellen** kannst du mit **Filter** eine Sprache und einen Medientyp
   wählen, z. B. **Deutsch** und **Webtoon**. Tippe auf **Fertig**, um die
   passenden Quellen anzuzeigen. **Suchen** grenzt dieselbe Liste nach
   Namen ein. Ein Stern an **Filter** zeigt an, dass ein Filter aktiv ist.
   **Filter zurücksetzen** stellt beide Filter auf **Alle**; der Suchtext
   bleibt erhalten. Die Tags beschreiben die Quelle, nicht einzelne Titel,
   und sagen nichts darüber aus, ob der Download auf dem Kindle funktioniert.
   Tippe auf **Pruefen**, um alle Quellen dieser Auswahl zu prüfen, bis zu 100
   gleichzeitig. Das gilt für alle Ergebnisse, nicht nur die sichtbare Seite.
   Du siehst den Fortschritt und kannst den Lauf mit **Abbrechen** stoppen.
   Danach zeigt **Nur OK** die Quellen mit bestätigtem Katalog. **Alle zeigen**
   schaltet die Filterung nach Prüfergebnis aus, ohne Sprach- und Medientags
   zu ändern. Wähle anschließend eine Quelle. Dort filtert **Suchen** die Titelliste.
   **Abbrechen** bei einer hängenden Titelliste bringt dich auf die vorige
   Listenposition zurück. Die angezeigte Sprache beschreibt die Quelle,
   nicht die Sprache einzelner Kapitel.
3. Tippe auf einen Titel. Die Vorschau zeigt das Cover in Graustufen,
   sofern die Quelle eines liefert. Mit **< Titel** und **Titel >**
   wechselst du innerhalb der aktuellen Listenseite. **Kapitel** öffnet
   die Kapitelliste.
4. Tippe auf ein Kapitel und wähle **Online lesen** oder **Herunterladen**.
   Beim Online-Lesen lädt die nächste Seite desselben Kapitels im Hintergrund.
   Die zuvor gelesene Nachbarseite bleibt im RAM; es werden keine Seiten auf dem Gerät gespeichert.
   Beim Warten bleibt die aktuelle Seite auf dem Display. Die App speichert
   keine Seitenbilder in deiner Bibliothek. Mit links/rechts blätterst du in Manga-Leserichtung.
   Antippen in der Seitenmitte öffnet das Lesemenü: **Ganze Seite**,
   **Auf Breite** oder **Automatisch** (teilt besonders hohe Bilder auf).
   Der Modus bleibt pro Titel und Quelle erhalten. Ein langer Druck auf ein
   Detail öffnet beim Loslassen die **2×-Lupe**; alternativ **Menü → Lupe**.
   Ziehen verschiebt den Ausschnitt, und **Fertig** lässt die bisherige
   Seite samt Abschnitt unverändert. Die Lupe fordert kein weiteres Bild an.
   Bei Bildresten im E-Ink-Display erzwingt **Menü → Bildschirm auffrischen**
   eine vollständige Aktualisierung. **Kapitel** führt zurück zur Liste. Du brauchst WLAN und eine erreichbare Quelle.
5. **Herunterladen** speichert ein PDF zum Offline-Lesen. Für mehrere Kapitel
   öffne **Auswahl**, markiere bis zu 20 Kapitel auch über mehrere Listenseiten
   hinweg und tippe **Laden**. Bereits gespeicherte PDFs werden übersprungen;
   bei einem Fehler geht es mit dem nächsten Kapitel weiter. Der Fortschritt
   nennt das aktuelle Kapitel; der Abschlussbericht trennt neue, vorhandene
   und fehlgeschlagene Dateien mit Kapitelnamen.

Für eine erste Suche eignet sich **MangaDex**. Der Katalog stammt aus dem
festgelegten [HakuNeko-Quellstand](https://github.com/manga-download/hakuneko/tree/128f3c771c7d50bf4eec19638d480f133469eca8).
Der gebündelte Index enthält 1.314 Connectoren. Welche Titel, Kapitel und
Cover sich abrufen lassen, hängt von der jeweiligen Webseite ab. Der
Kindle-Port unterstützt öffentliche HTTP- und HTTPS-Quellen. Webseiten
mit Login oder interaktiver Browsersteuerung können eine Meldung anzeigen.

## Was der Quellencheck prüft

Der Test ruft den öffentlichen Katalog mit dem unveränderten Connector ab.
Ein zwischengespeicherter Katalog zählt nicht. Bei statischen Titellisten
prüft der Dienst stattdessen, ob der erste Eintrag online eine Kapitelliste
liefert. **Titelliste OK** heißt, dass die Liste geladen werden konnte.
**Erreichbar, Titelliste unklar** heißt nur, dass die Website geantwortet hat.
Vorübergehende Fehler werden einmal einzeln nachgeprüft, sofern eine
angegebene Wartezeit das kurze Prüfbudget nicht übersteigt. Große Kataloge
haben einen eigenen, begrenzten Nachprüfpfad. Es werden keine Kapitelbilder
heruntergeladen. Ein OK bestätigt daher keinen PDF-Download.

Abgeschlossene Ergebnisse bleiben 24 Stunden auf dem Kindle verfügbar.
Fehlschläge sind Momentaufnahmen. Ein erneuter Lauf kann eine Quelle
wieder anzeigen, und **Alle zeigen** stellt die normale Liste jederzeit
wieder her. Ein Abbruch lässt vorherige Ergebnisse unverändert.

## Deutschsprachige Tube-Quellen

Unter **Deutsch + Manga** findest du **DragonBall-Tube** und **Naruto-Tube**.
Naruto-Tube nutzt den aktuellen Host `boruto.tube` und bündelt dort veröffentlichte
Manga wie Naruto Shippuden, Boruto und Two Blue Vortex. Die früheren Naruto-Domains
werden nicht als zusätzliche Quelle eingetragen. Anime-Folgen, Light Novels,
Artbooks und Databooks gehören nicht zur Manga-Auswahl. FairyTail-Tube liefert
derzeit keinen erreichbaren Manga-Katalog und wird deshalb nicht vorgetäuscht.

## Weitere geprüfte Manga-Quellen

**Atsumaru**, **XComic**, **MangaKatana** und **Weeb Central** zeigen beim Öffnen eine begrenzte
Startliste. **Suchen** fragt direkt die jeweilige Website ab und ist nicht auf
diese Startliste beschränkt. XComic öffnet die erste öffentlich angezeigte
Ausgabe eines Titels. Das Online-Lesen und der PDF-Export unterstützen
JPEG, PNG, WebP und statische AVIF-Bilder.

## Cache und Offline-Nutzung

- Titelbilder werden erst in der Vorschau geladen. Gespeicherte Cover
  sind später auch offline verfügbar. Die E-Ink-Oberfläche zeigt Titel
  bei Bedarf in lateinischer Umschrift. Für PDF-Dateinamen und Ordner
  verwendet die App die Namen aus der Quelle.
- Titellisten und Kapitellisten werden dauerhaft unter
  `kindlemanga/hakuneko-cache/` gespeichert. Beim Öffnen lädt HakuNeko über
  24 Stunden alte Titellisten und über eine Stunde alte Kapitellisten im
  Hintergrund nach. Bei einem Fehler bleibt die letzte Liste verfügbar.
  Passende HTTP-Validatoren können unveränderte Listen ohne erneute
  Übertragung bestätigen.
- Tippe ein abgebrochenes Kapitel erneut an und wähle **Herunterladen**, um den Download fortzusetzen.
  Solange die Quelle dieselbe Seitenliste liefert, verwendet HakuNeko die
  bereits geladenen Bilder. Nach der PDF-Erstellung werden die
  temporären Bilder des Kapitels gelöscht. Eine fertige PDF bleibt erhalten.

## Bauen und installieren

Beginne mit den [Voraussetzungen des PDF-Readers](../README.md#pdf-reader-installieren).
Für den HakuNeko-Build brauchst du zusätzlich Git, Node.js 22 mit npm,
`patchelf` sowie eine zweite ARM-Toolchain mit glibc ab 2.28 und
libstdc++ mit `GLIBCXX_3.4.26`. Geprüft wurde **Arm GNU 13.3.rel1** für
diese Laufzeit und **Arm GNU 8.3-2019.03** für die C-Oberflächen.

Führe die Befehle im Projektverzeichnis aus und passe den Compilerpfad an.

```sh
./build.sh
./hakuneko/setup.sh
HAKUNEKO_CC=/pfad/zu/arm-none-linux-gnueabihf-gcc ./hakuneko/package.sh
```

`setup.sh` holt den festgelegten HakuNeko-Quellstand und installiert die
npm-Abhängigkeiten aus der Lockdatei. Zum Anwenden der kleinen Patches
auf die gebündelten Connectoren wird außerdem `patch` benötigt. `package.sh` prüft das ARM-Archiv
von Node.js 22.22.2 und packt den lokalen Dienst, den Quellenindex und
die Connectoren nach `build/dist/hakuneko-service/`.

Wähle anschließend einen Installationsweg.

| Verbindung | Befehl |
| --- | --- |
| Kindle als USB-Laufwerk eingehängt | `./install.sh "/run/media/$USER/Kindle"` |
| [kindlectl bereits eingerichtet](../docs/kindlectl/README.md) | `./kindlectl connect`, laufende App beenden, dann `./kindlectl deploy` |

## Connectoren testen

Führe nach dem Bündeln im Projektverzeichnis
`node --test hakuneko/*.test.mjs` aus. Der Test verwendet
lokale Beispieldaten, keine externen Webseiten. Er prüft die Suche,
das Öffnen einer Kapitelliste und den PDF-Export über einen mitgelieferten
Madara-Connector. Auch relative Links nach einer Weiterleitung werden
getestet. Für die Bedienelemente des Quellenchecks kann die C-Oberfläche
gegen den simulierten Touchscreen und Framebuffer getestet werden:

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror -Isrc -Ibuild/FBInk-v1.25.0 \
  src/hakuneko.c tests/reader-device-stub.c -lm -o /tmp/hakuneko-ui-test
python3 tests/source-check-ui.py /tmp/hakuneko-ui-test
```

Der UI-Test verwendet lokal Port 8765, wie die Kindle-Oberfläche.

## Öffentliches Angebot von WEBTOON (Deutsch)

Der deutsche Connector liest den öffentlich angezeigten Genre-Katalog
und die Kapitellisten der Titel. Der Katalog enthält die dort angezeigten
Titel, nicht zwingend das gesamte Verlagsangebot. Die Kindle-Laufzeit
führt keine interaktiven Viewer-Skripte aus; deshalb bedeutet eine
geladene Kapitelliste hier nicht, dass die Kapitel als PDF heruntergeladen
werden können.

## Fehler finden

| Meldung oder Verhalten | Prüfung |
| --- | --- |
| **Lokaler HakuNeko-Dienst unterbrochen** oder der KUAL-Eintrag springt sofort zurück | Öffne `kindlemanga/start.log` oder verwende `./kindlectl logs`. Prüfe, ob `runtime/hakuneko-service` vollständig installiert wurde. Bei einem erfolgreichen Start meldet das Protokoll den lokalen Dienst auf Port 8765. |
| WLAN-, DNS- oder Zeitlimitmeldung | Prüfe am Kindle die WLAN-Verbindung und versuche die Suche mit einer anderen Quelle erneut. Gespeicherte Listen sind weiterhin verfügbar. |
| HTTP 401, 403, 410 oder TLS-Fehler bei einer einzelnen Quelle | Prüfe die Webseite der Quelle. Die Meldung benennt Anmeldung, Zugriffssperre, entfernte Inhalte oder einen Zertifikatsfehler. |
| Eine Quelle bleibt leer, andere Quellen funktionieren | Manche Seiten stellen keinen öffentlichen Katalog bereit oder haben ihren Aufbau verändert. Ein funktionierender Quellenindex bedeutet nicht, dass die Webseite noch erreichbar oder unterstützt ist. |
| **Kein Titelbild vorhanden** | Einige Connectoren liefern kein erkennbares Cover. Öffne **Kapitel**, um den Titel trotzdem zu durchsuchen. |
| **PDF da** | Das Kapitel liegt bereits im Zielordner. Öffne es im Kindle Manga Reader. |

Der Dienst lauscht auf `127.0.0.1:8765` auf dem Kindle. Für Websites mit
der neuen Let’s-Encrypt-Zertifikatskette verwendet er zusätzlich das
[von ISRG Root X2 signierte Zertifikat für Root YE](https://letsencrypt.org/certificates/).
Die Dateien des Dienstes liegen unter
`extensions/kindlemanga/runtime/hakuneko-service/`.

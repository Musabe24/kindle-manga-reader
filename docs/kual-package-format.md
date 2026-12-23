# KUAL Package Installer: Format 1 (Entwurf)

**Status:** Die erste Installer-Version ist im Quellcode umgesetzt; noch
keine Gerätefreigabe und keine veröffentlichten Update-Pakete. Voraussetzung
ist ein bereits funktionierendes KUAL.

## Entscheidung

Ein eigenständiges KUAL-Add-on **Paket installieren** lädt gezielt manuell
freigegebene GitHub-Releases. Es ist kein allgemeiner GitHub-Skriptstarter.
V1 unterstützt ausschließlich den Manga Reader, kein beliebiges Repository,
keine Firmware und keine Installation in Systemverzeichnissen.

Pro GitHub-Release veröffentlichen wir drei Dateien:

| Datei | Zweck |
| --- | --- |
| `kindle-manga-reader-v2.3.0-beta.17-kpw4-armv7hf.tar.gz` | Installierbare Dateien einschließlich Laufzeit und Lizenzhinweisen |
| `kindle-manga-reader-v2.3.0-beta.17-kpw4-armv7hf.json` | Manifest mit Zielgerät, Version, Größen und SHA-256 des Archivs |
| `kindle-manga-reader-v2.3.0-beta.17-kpw4-armv7hf.json.minisig` | Signatur der unveränderten Manifest-Datei |

Der Name ist ein Formatbeispiel, keine Ankündigung eines Beta-17-Releases.
GitHubs automatisch erzeugte ZIP- und TAR-Quellarchive sind **keine**
Installationspakete. Releases werden als Draft vorbereitet, alle Assets und
Lizenzunterlagen werden geprüft, dann gezielt veröffentlicht. Wenn aktiviert,
verhindern unveränderliche Releases ein nachträgliches Austauschen der Assets.

## Manifest

JSON in UTF-8. Die Signatur gilt für die exakten Bytes; keine selbst
implementierte Kanonisierung. Beispiel (Größen und Prüfsumme sind Platzhalter):

```json
{
  "schema": 1,
  "package": "kindle-manga-reader",
  "version": "2.3.0-beta.17",
  "channel": "beta",
  "release_tag": "v2.3.0-beta.17",
  "target": "kpw4-armv7hf",
  "firmware_allowlist": ["5.18.1"],
  "asset": {
    "name": "kindle-manga-reader-v2.3.0-beta.17-kpw4-armv7hf.tar.gz",
    "bytes": 57000000,
    "unpacked_bytes": 175000000,
    "sha256": "<64 lowercase hex characters>"
  }
}
```

Der Installer prüft Schema, exakten Paketnamen, erlaubten Kanal,
Gerätekennung, freigegebene Firmware, Dateinamen, Größen und Version.
Felder sind typisiert; doppelte Schlüssel und unbekannte Schema-Versionen
werden abgelehnt. Stabil und Beta bleiben getrennt, Beta ist ausdrücklich
auszuwählen. Eine ältere Version aus dem Netz wird nicht ungefragt
installiert. Ein manueller Rückwechsel verwendet die lokal erhaltene,
zuletzt bestätigte Version.

## Ablauf

1. **Nach Version suchen:** Die Release-Quelle ist im Add-on festgelegt.
   HTTPS-Zertifikatsprüfung ist zwingend. Download-Weiterleitungen dürfen
   nur zu festgelegten HTTPS-GitHub-Asset-Hosts führen. Kein GitHub-Token
   auf dem Gerät. Manifest und Signatur haben kleine feste Größenlimits.
2. **Authentizität prüfen:** Eine etablierte Minisign-Implementierung
   prüft die Signatur mit dem bei der Ersteinrichtung hinterlegten öffentlichen
   Schlüssel. Schlüssel nicht aus dem Download übernehmen. Der private
   Schlüssel bleibt außerhalb des Repositorys und des Kindle. Der SHA-256
   bindet anschließend das Archiv an das signierte Manifest. Eine Prüfsumme
   neben dem Archiv ohne Signatur reicht nicht.
3. **Anzeigen und bestätigen:** Installierte und verfügbare Version, Kanal,
   Downloadgröße und Kompatibilität anzeigen. Erst nach Bestätigung das
   Archiv laden. Speicherbudget berücksichtigt Datei, ausgepackte Version
   und erhaltene Rückfallversion. Abbruch löscht nur temporäre Dateien.
4. **Sicher vorbereiten:** Das Archiv enthält ausschließlich `config.xml`,
   `menu.json`, `start.sh` und `runtime/` mit bekannten Pflichtdateien.
   Nur reguläre Dateien und Verzeichnisse; keine absoluten Pfade, `..`,
   Links, Gerätedateien oder doppelten Pfade. Vor dem Auspacken Dateizahl
   und entpackte Größe begrenzen. Keine mitgelieferten Installationsskripte
   ausführen; `start.sh` ist erst nach der Freigabe der normale App-Start.
5. **Aktivieren und wiederherstellen:** Den geschlossenen Reader unter
   bestehender Sperre in einer Transaktion umschalten. Staging und
   vorheriger Stand liegen auf demselben Dateisystem. Ein dauerhaftes
   Zustandsprotokoll erlaubt der nächsten Ausführung, einen während der
   Umschaltung unterbrochenen Vorgang zuverlässig zu erkennen. Die alte
   App bleibt verfügbar, bis die neue lokal erfolgreich startet. Ein
   einfaches Umbenennen allein ist keine Garantie gegen Stromausfall.
   PDFs und Lesestand werden weder ersetzt noch migriert.

V1 wird erst freigegeben, wenn Unterbrechungen beim Download, vor und während
der Umschaltung, ein fehlerhafter App-Start, falsche Signaturen, unpassende
Geräte und ungültige Archive getestet sind. Am echten Kindle sind insbesondere
ARM-Kompatibilität des Verifizierers, TLS, freier Platz und Neustart/Rollback
zu prüfen. Für öffentliche Binärpakete müssen die Lizenzhinweise und die
jeweils erforderlichen zugehörigen Quellen der ausgelieferten Komponenten
vollständig mit bereitgestellt werden.

Referenzen: [GitHub Releases](https://docs.github.com/en/repositories/releasing-projects-on-github/managing-releases-in-a-repository),
[Minisign](https://github.com/jedisct1/minisign).

## Implementierter Stand (0.1.0, noch kein Release)

Der separate KUAL-Eintrag **Manga Reader Updates** zeigt die installierte
Version, bietet getrennte Stable-/Beta-Suchen und verlangt nach geprüfter
Versionsvorschau eine zweite, ausdrückliche Bestätigung. Solange ein
Download läuft, kann er abgebrochen werden. Die kurze abschließende
Umschaltung wird nicht mitten im Dateitausch unterbrochen. Der lokale
Starttest initialisiert PDFium und startet den gebündelten HakuNeko-Dienst
mit einem temporären, leeren Datenordner. Scheitert er, stellt der Installer
den vorherigen Stand wieder her. Ein Bild- oder Touch-Test auf dem
physischen Kindle gehört nicht zu diesem Starttest.

### Add-on zum Test bauen

Voraussetzungen: der bestehende ARM-Build des Readers (kompatible
Laufzeitbibliotheken und FBInk), Go und der ARM-Hard-Float-Compiler.

```sh
(cd installer && go test ./... && go vet ./...)
PUBLISHER_KEY=/pfad/zum/oeffentlichen/minisign.pub ./build-package-installer.sh
```

Der Befehl erzeugt `build/kindle-package-installer-0.1.0.tar.gz`.
Der Ordner `kindlepackages/` aus diesem Archiv wird bei der Ersteinrichtung
in `extensions/` des Kindle kopiert. Ein Build ohne `PUBLISHER_KEY` kann
keine Downloads installieren. Der Key ist der vorab vertrauenswürdig
übergebene öffentliche Ed25519-Minisign-Schlüssel. Wenn die Zertifikate auf
dem Kindle nicht ausreichen, kann beim Erstellen ein gepflegtes CA-Bundle
über `CA_BUNDLE` beigelegt werden; die TLS-Prüfung bleibt immer an.

### Release-Dateien vorbereiten

Nach dem Reader- und HakuNeko-Build (kein Upload durch diese Befehle):

```sh
python3 installer/pack-release.py build/kual-release --firmware 5.18.1
manifest=$(find build/kual-release -name '*.json' -print)
minisign -S -s /pfad/zum/privaten/minisign.key -m "$manifest"
```

Der private Schlüssel bleibt außerhalb des Repositorys und des Kindle. Ein
neuerer Minisign-CLI-Schlüssel muss vom Typ Ed25519 sein, damit die
eingesetzte Verifizierungsbibliothek ihn versteht. Erst nach bestandener
Geräteprüfung und Prüfung der Auslieferungslizenzen wird ein GitHub-Release
mit den drei Dateien veröffentlicht. Ein Beta-Tag muss in GitHub ausdrücklich
als Pre-Release markiert werden. Weitere Pakettypen benötigen eigene
freigegebene Kompatibilitäts- und Installationsregeln; ein fremdes
Repository kann nicht per URL hinzugefügt werden.

Bei einem Stromausfall während der Umschaltung erneut **Manga Reader
Updates** aus KUAL öffnen, bevor ein anderer Installer benutzt wird.
Der vorherige Stand und temporäre Daten liegen außerhalb des
KUAL-Erweiterungsordners in `kindlemanga-updater/`. Weder `documents/` noch
`kindlemanga/` werden vom Installer ersetzt.

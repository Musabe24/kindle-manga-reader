# Wartung: Reader, HakuNeko und Entwicklung

Diese Anleitung gilt für den aus GitHub ausgecheckten Quellstand. Ein lokal getesteter Build ist nicht automatisch ein veröffentlichter GitHub-Stand. Bei einem Fehlerbericht zuerst Commit/Tag, App-Version aus `extensions/kindlemanga/config.xml` beziehungsweise Startlog und Kindle-Firmware notieren. Keine persönlichen Pfade, Adressen, Schlüssel oder privaten Leselisten veröffentlichen.

## Architektur

| Bereich | Verantwortung |
|---|---|
| [src/](../src/) | Native C-Oberflächen, Touch/E-Ink, PDFium-Reader und Lesestand. |
| [hakuneko/](../hakuneko/) | Lokaler Node-Dienst mit Connectoren, Titelsuche, Cache, Bildverarbeitung und Kapitel-PDF-Export. |
| [extensions/](../extensions/) | KUAL-Einstiege und getrennte Entwicklungs-/App-Launcher. |
| [tests/](../tests/) | Reader-/Launcher-Regressionen; Node-Tests stehen neben dem HakuNeko-Code. |

Die Online-Ansicht und der Offline-Export sind unterschiedliche Datenwege. Beim Online-Lesen puffert dieser Stand Nachbarseiten im RAM. Beim Speichern lädt der Dienst einzelne Kapitelbilder; aus diesen entsteht auf dem Gerät ein PDF. Eigene PDFs und bereits gespeicherte Kapitel werden durch die Online-Ansicht nicht ersetzt.

## Bauen und prüfen

- Host- und ARM-Voraussetzungen, gepinnte Bibliotheken und Installationsreihenfolge stehen im [Reader-README](../README.md#pdf-reader-installieren) und im [HakuNeko-README](../hakuneko/README.md#bauen-und-installieren). PDF-Reader und HakuNeko-Laufzeit beide prüfen.
- Native Reader-Regression und Launcher-Tests wie [unter Beta prüfen](../README.md#beta-prufen) ausführen; für Änderungen am Dienst die Node-Tests `node --test hakuneko/*.test.mjs` mit installierten Abhängigkeiten ausführen.
- Wenn ein Connector geändert wird, Katalog, Suche, Kapitelliste und Bildladen getrennt prüfen. Ein erreichbarer Katalog beweist keine lesbaren Bilder. Eine begrenzte Startliste ist auch kein vollständiger Katalog. Tests mit lokalen Fixtures ergänzen; HTTP-403 oder Browser-Prüfungen nicht als erfolgreichen Zugriff protokollieren.
- Gerätetest: Offline-PDF öffnen, eine Seite weiterblättern, App beenden und im Flugmodus den Lesestand erneut öffnen. Online zusätzlich vor/zurück, Abbruch, Zoom und Offline-Export mit erlaubtem Testmaterial prüfen. Emulator-Ergebnisse ersetzen keine Abnahme von E-Ink, Touch und Standby.

## Betrieb und Wiederaufnahme

[Gerätedaten und Fehlerdiagnose](../README.md#daten-und-fehlerdiagnose) unterscheiden Bibliothek und Lesezustand von installierter KUAL-Erweiterung. Vor Installation laufenden Reader/HakuNeko beenden; nicht zur Fehlersuche Bibliothek oder Lesestand löschen. Diagnose und vorhandene Übertragungswege siehe [kindlectl](kindlectl/README.md); keinen SSH-Port ins öffentliche Netz freigeben. Signierte Release-Pakete und Quellarchives sind nicht austauschbar; Paketverteilung wird im [separaten Installer-Projekt](https://github.com/Musabe24/kindle-package-installer) beschrieben.

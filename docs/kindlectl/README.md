# Kindle Development und kindlectl

`kindlectl` ist das Linux-Kommandozeilenwerkzeug für Installation,
Dateitransfer und Diagnose über ein direktes USB-Netzwerk. Der zugehörige
KUAL-Eintrag heißt **Kindle Development**. Er zeigt den aktuellen Status
von USB und WLAN mit getrennten Aktionen zum Ein- und Ausschalten.

## Einmalig einrichten

Vorausgesetzt sind KUAL mit Root-Rechten auf dem unterstützten Kindle
sowie auf dem Rechner Bash, OpenSSH, NetworkManager mit `nmcli`,
`udevadm`, `patchelf` und rsync. Baue zuerst die ARM-Komponenten nach
der [Anleitung des Readers](../../README.md#pdf-reader-installieren).

Beim Einrichten muss der Kindle als USB-Laufwerk eingehängt sein. Als
ARM-Laufzeitquelle eignet sich das entpackte KOReader-`kindlehf`-Paket.
Das angegebene Verzeichnis muss `dropbear` und `libs/libz.so.1`
enthalten. `setup-usb.sh` kopiert beide Dateien in seine eigene
Laufzeit. Das dritte Argument ist der ARM-Sysroot des Compilers, mit
dem du `./build.sh` ausgeführt hast.

```sh
compiler=/pfad/zur/toolchain/bin/arm-linux-gnueabihf-gcc
CROSS_TC="${compiler%-gcc}" ./build-development.sh
./setup-usb.sh "/run/media/$USER/Kindle" "/pfad/zum/entpackten/koreader" \
  "$("$compiler" -print-sysroot)"
```

1. Wirf das USB-Laufwerk sicher aus und ziehe das Kabel kurz ab.
2. Öffne auf dem Kindle in KUAL **Kindle Development**, wähle **USB einschalten** und verbinde das
   Kabel wieder. Der Rechner sollte jetzt einen Kindle-Netzwerkadapter
   erkennen.
3. Führe im Projektverzeichnis `./kindlectl connect` aus. Bei Erfolg
   antwortet der Agent mit `kindlectl 1`.

`connect` richtet das NetworkManager-Profil `kindlectl-usb` ein.
Der Rechner verwendet `192.168.15.201`, der Kindle `192.168.15.244`.
Das Profil setzt keine Standardroute. Dropbear bindet an die
USB-Schnittstelle des Kindle und akzeptiert den bei der Einrichtung
hinterlegten Schlüssel. Der Client merkt sich beim ersten erfolgreichen
Kontakt den Hostschlüssel.

Der private Schlüssel des Rechners liegt unter
`${XDG_STATE_HOME:-$HOME/.local/state}/kindlectl/kindle_ed25519`.
Auf den Kindle wird ausschließlich die öffentliche Hälfte kopiert.
Bewahre den privaten Schlüssel auf, wenn du den Rechner wechselst.

## Vorhandene Einrichtung aktualisieren

Mit eingehängtem Kindle-USB-Laufwerk und gebautem Panel:

```sh
./update-development.sh "/run/media/$USER/Kindle"
```

Der Update-Schritt ersetzt nur die Oberfläche und die Steuerskripte.
Er verändert weder den hinterlegten öffentlichen Schlüssel noch die
WLAN-Freigabe oder laufende Dienste. Nach dem Auswerfen des Laufwerks
kannst du den neuen Eintrag in KUAL öffnen. **Status aktualisieren**
liest den Gerätezustand erneut, z. B. nachdem das Kabel eingesteckt wurde.
Nach einem Neustart startet keiner der Modi automatisch.

## Befehle

Alle Befehle werden aus dem Projektverzeichnis auf dem Rechner ausgeführt.

| Befehl | Wirkung |
| --- | --- |
| `./kindlectl connect` | USB-Netzwerkprofil aktivieren und SSH-Verbindung prüfen. |
| `./kindlectl deploy` | Den Inhalt von `build/dist/` und den KUAL-Launcher installieren. Die App muss vorher beendet sein. |
| `./kindlectl start` | **Kindle Manga Reader** starten. HakuNeko startest du über seinen eigenen Eintrag in KUAL. |
| `./kindlectl stop` | Die aktuell über den gemeinsamen Launcher laufende App geordnet beenden. |
| `./kindlectl logs` | Die letzten 100 Zeilen des Reader- und HakuNeko-Protokolls anzeigen. |
| `./kindlectl push "Band 1.pdf" "Manga/Serie/Band 1.pdf"` | Eine PDF nach `documents/Manga/Serie/Band 1.pdf` kopieren. Der Zielpfad ist optional und relativ zu `documents/`. Bei einem vorhandenen Ziel bricht der Transfer ab. |

Du kannst im USB-Netzwerkmodus zwischen Installieren, Testen und
Dateitransfer wechseln. Zum USB-Laufwerk kehrst du zurück, indem du in
**Kindle Development** auf **USB ausschalten** tippst. Stecke das Kabel
danach neu an, falls der Rechner den Moduswechsel noch nicht erkannt hat.

## Fehler finden

| Meldung oder Verhalten | Prüfung |
| --- | --- |
| **Kein Kindle-USB-Netzwerkadapter** | Ist der Kindle als Laufwerk sichtbar, wähle **USB einschalten** in **Kindle Development** bei abgezogenem Kabel. Stecke es danach wieder an. |
| **Connection reset by peer** oder Zeitlimit beim Anmelden | Prüfe die USB-Verbindung und führe `./kindlectl connect` aus. Wenn der Fehler bleibt, lies nach dem Rückwechsel zum Laufwerk `extensions/kindlectl/setup.log` auf dem Kindle. |
| **Host key verification failed** | Prüfe, ob der Kindle neu eingerichtet oder ausgetauscht wurde. Ein unerwarteter Schlüsselwechsel sollte geprüft werden, bevor der gespeicherte Hostschlüssel ersetzt wird. |
| **Reader vor dem Deployment beenden** | Rufe `./kindlectl stop` auf und starte die Installation danach erneut. |
| Die App kehrt nach dem Start zu KUAL zurück | Lies `./kindlectl logs`. Hinweise zur HakuNeko-Laufzeit stehen auch in der [HakuNeko-Anleitung](../../hakuneko/README.md#fehler-finden). |

Die USB-Erweiterung liegt unter `extensions/kindlectl/` auf dem Kindle.
Die private Geräteidentität des SSH-Servers liegt unter
`/var/local/kindlectl/`. App-Updates über `deploy` betreffen die
separate Reader-Erweiterung und lassen diese USB-Einrichtung bestehen.

## WLAN-Zugriff (optional)

Nach abgeschlossener USB-Kopplung kannst du die gleiche eingeschränkte
Entwicklungsverbindung im privaten WLAN verwenden. Python 3 wird auf dem
Rechner für die Prüfung der IPv4-Adressen benötigt.

1. Schalte am Kindle den USB-Entwicklungsmodus aus und verbinde das Kabel
   erneut, damit das Gerät als USB-Laufwerk erscheint.
2. Ermittle die private WLAN-IP des Rechners. Installiere die Erweiterung
   mit `./setup-wifi.sh "/run/media/$USER/Kindle" HP-WLAN-IP`.
3. Wirf den USB-Speicher sicher aus. Stelle am Kindle eine WLAN-Verbindung
   her und aktiviere einmal **Kindle WLAN Development** in KUAL.
4. Verbinde den Rechner mit `./kindlectl wifi-connect KINDLE-WLAN-IP`.
   Die bestehende USB-Hostidentität wird streng geprüft. Danach arbeiten
   die normalen Befehle (Deploy, Logs, Start, Stop, Push) über WLAN.
   Mit `./kindlectl --usb logs` kannst du ausdrücklich USB verwenden;
   `./kindlectl connect` wählt wieder USB als Standard.

Der separate Dropbear-Dienst bindet ausschließlich an die WLAN-Adresse und
Port 22222. Die Firewall lässt auf wlan0 nur die bei der Installation
angegebene HP-IP zu, der SSH-Schlüssel und die eingeschränkten Befehle
bleiben zwingend erforderlich. Passwortanmeldung und Weiterleitungen sind
ausgeschaltet. Kein Autostart und keine Router-Portfreigabe. Ein zweiter
Aufruf des KUAL-Eintrags beendet den Dienst. Wenn sich die HP-IP ändert,
muss die Konfiguration erneut eingerichtet werden. Bei neuer Kindle-IP
den Client erneut mit der neuen IP verbinden. Nach einem Neustart bzw.
bei Schlafmodus oder deaktiviertem WLAN ist der Dienst nicht unbedingt
erreichbar. Diagnose: `extensions/kindlectl/setup.log`.

package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/signal"
	"path/filepath"
	"regexp"
	"strings"
	"syscall"
	"time"

	"aead.dev/minisign"
)

const root = "/mnt/us"
const lock = "/tmp/kindlemanga.lock"
const tool = root + "/extensions/kindlepackages"

var firmwareVersion = regexp.MustCompile(`\bKindle[[:space:]]+([0-9]+(?:\.[0-9]+){2,4})\b`)

type pending struct {
	Created              int64
	Manifest, Signature  []byte
	Tag, Channel, Before string
}

func readLimited(p string, n int64) ([]byte, error) {
	f, err := os.Open(p)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	b, err := io.ReadAll(io.LimitReader(f, n+1))
	if int64(len(b)) > n {
		return nil, errors.New("Datei zu gross")
	}
	return b, err
}

func targetDevice(serial string) bool {
	serial = strings.TrimSpace(serial)
	if len(serial) != 16 || serial[0] == 'B' || serial[0] == '9' {
		return false
	}
	// Device codes, not a stored serial. Mapping verified against KOReader's
	// Paperwhite 4 identification table.
	switch serial[3:6] {
	case "0PP", "0T1", "0T2", "0T3", "0T4", "0T5", "0T6", "0T7", "0TJ", "0TK", "0TL", "0TM", "0TN", "102", "103", "16Q", "16R", "16S", "16T", "16U", "16V":
		return true
	}
	return false
}

func environment() (string, error) {
	serial, err := readLimited("/proc/usid", 64)
	if err != nil || !targetDevice(string(serial)) {
		return "", errors.New("Nur Kindle Paperwhite 4 wird unterstuetzt")
	}
	fw, err := readLimited("/etc/prettyversion.txt", 1024)
	if err != nil {
		return "", errors.New("Kindle-Firmware nicht ermittelbar")
	}
	parts := firmwareVersion.FindSubmatch(fw)
	if len(parts) != 2 {
		return "", errors.New("Kindle-Firmware nicht ermittelbar")
	}
	return string(parts[1]), nil
}

func channelOK(ch string) bool { return ch == "stable" || ch == "beta" }

func run(ctx context.Context, args []string) error {
	if len(args) == 1 && args[0] == "--version" {
		fmt.Println("Kindle Package Installer 0.1.0")
		return nil
	}
	// Shared display/reader lock belongs to the KUAL wrapper for this process.
	own, err := os.ReadFile(filepath.Join(lock, "package-panel.pid"))
	if err != nil || len(own) < 2 || strings.TrimSpace(string(own)) != os.Getenv("KINDLE_PACKAGE_LOCK_OWNER") {
		return errors.New("Bitte Paket-Installer aus KUAL starten")
	}
	if len(args) < 1 {
		return errors.New("Aktion fehlt")
	}
	s := store{app: root + "/extensions/kindlemanga", state: root + "/kindlemanga-updater"}
	if err = os.MkdirAll(s.state, 0700); err != nil {
		return err
	}
	if err = s.recover(); err != nil {
		return err
	}
	current, err := installedVersion(s.app)
	if err != nil {
		return err
	}
	pendingPath := filepath.Join(s.state, "pending.json")
	switch args[0] {
	case "status":
		prev, err := installedVersion(s.previous())
		if err != nil {
			return err
		}
		fmt.Printf("VERSION\t%s\t%s\n", current, prev)
		return nil
	case "rollback":
		if len(args) != 3 {
			return errors.New("Bestaetigte Versionen fehlen")
		}
		if _, err := environment(); err != nil {
			return err
		}
		prev, err := installedVersion(s.previous())
		if err != nil {
			return err
		}
		if prev == "" || current == "" || current != args[1] || prev != args[2] {
			return errors.New("Rueckfallversion nicht verfuegbar")
		}
		if err := os.Mkdir(s.txn(), 0700); err != nil {
			return err
		}
		if err := s.activate(true, func() error { return probe(s.app) }); err != nil {
			return err
		}
		fmt.Println("OK\tVorherige Version wiederhergestellt")
		return nil
	}
	fw, err := environment()
	if err != nil {
		return err
	}
	rawKey, err := readLimited(tool+"/publisher.pub", maxMeta)
	if err != nil {
		return errors.New("Herausgeberschluessel fehlt. Add-on per USB einrichten")
	}
	var key minisign.PublicKey
	if err := key.UnmarshalText(rawKey); err != nil {
		return errors.New("Herausgeberschluessel ungueltig")
	}
	c := client()
	switch args[0] {
	case "prepare":
		if len(args) != 2 || !channelOK(args[1]) {
			return errors.New("Unbekannter Kanal")
		}
		_ = os.Remove(pendingPath)
		var list bytes.Buffer
		if _, err := fetch(ctx, c, "https://api.github.com/repos/"+repository+"/releases?per_page=30", 2<<20, &list); err != nil {
			return err
		}
		v, err := choose(list.Bytes(), args[1])
		if err != nil {
			return err
		}
		if !newer(v, current) {
			return errors.New("Keine neuere Version in diesem Kanal")
		}
		var manifestBytes, sig bytes.Buffer
		if _, err := fetch(ctx, c, assetURL(v, stem(v)+".json"), maxMeta, &manifestBytes); err != nil {
			return err
		}
		if _, err := fetch(ctx, c, assetURL(v, stem(v)+".json.minisig"), maxMeta, &sig); err != nil {
			return err
		}
		p := pending{Created: time.Now().Unix(), Manifest: manifestBytes.Bytes(), Signature: sig.Bytes(), Tag: "v" + v, Channel: args[1], Before: current}
		m, err := verify(p.Manifest, p.Signature, key, p.Tag, p.Channel, fw)
		if err != nil {
			return err
		}
		if err := available(s.state, m); err != nil {
			return err
		}
		data, err := json.Marshal(p)
		if err != nil {
			return err
		}
		if err := writeAtomic(pendingPath, data); err != nil {
			return err
		}
		fmt.Printf("READY\t%s\t%s\t%s\t%d\n", hexDigest(data), current, v, m.Asset.Bytes)
		return nil
	case "apply":
		if len(args) != 2 || !digestRE.MatchString(args[1]) {
			return errors.New("Bestaetigung fehlt")
		}
		data, err := readLimited(pendingPath, 4*maxMeta)
		if err != nil || hexDigest(data) != args[1] {
			return errors.New("Bestaetigung abgelaufen. Erneut suchen")
		}
		var p pending
		if err := strictJSON(data, &p); err != nil {
			return err
		}
		age := time.Now().Unix() - p.Created
		if age < 0 || age > 15*60 || current != p.Before {
			return errors.New("Bestaetigung abgelaufen. Erneut suchen")
		}
		m, err := verify(p.Manifest, p.Signature, key, p.Tag, p.Channel, fw)
		if err != nil {
			return err
		}
		if !newer(m.Version, current) {
			return errors.New("Version ist nicht neuer")
		}
		if err := os.Remove(pendingPath); err != nil {
			return err
		}
		if err := available(s.state, m); err != nil {
			return err
		}
		if err := os.Mkdir(s.txn(), 0700); err != nil {
			return err
		}
		defer func() {
			if e := s.recover(); e != nil {
				fmt.Fprintln(os.Stderr, e)
			}
		}()
		if err := download(ctx, c, m, s.part("archive.tar.gz")); err != nil {
			return err
		}
		if err := os.Mkdir(s.part("new"), 0755); err != nil {
			return err
		}
		if err := unpack(s.part("archive.tar.gz"), s.part("new"), m); err != nil {
			return err
		}
		inside, err := installedVersion(s.part("new"))
		if err != nil || inside != m.Version {
			return errors.New("Paketversion stimmt nicht mit Manifest ueberein")
		}
		if ctx.Err() != nil {
			return errors.New("Abgebrochen")
		}
		if err := s.activate(false, func() error { return probe(s.app) }); err != nil {
			return err
		}
		fmt.Printf("OK\tVersion %s installiert\n", m.Version)
		return nil
	default:
		return errors.New("Unbekannte Aktion")
	}
}

func main() {
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	if err := run(ctx, os.Args[1:]); err != nil {
		fmt.Fprintf(os.Stderr, "%v\n", err)
		msg := strings.NewReplacer("\n", " ", "\r", " ", "\t", " ").Replace(err.Error())
		fmt.Printf("ERROR\t%.180s\n", msg)
		os.Exit(1)
	}
}

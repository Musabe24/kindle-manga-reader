package main

import (
	"context"
	"encoding/json"
	"encoding/xml"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"
	"time"
)

type journal struct {
	HadApp    bool `json:"had_app"`
	Rollback  bool `json:"rollback"`
	Committed bool `json:"committed"`
}

type store struct{ app, state string }

func (s store) txn() string             { return filepath.Join(s.state, "transaction") }
func (s store) previous() string        { return filepath.Join(s.state, "previous") }
func (s store) part(name string) string { return filepath.Join(s.txn(), name) }

func exists(p string) bool { _, err := os.Lstat(p); return err == nil }

func writeAtomic(dest string, data []byte) error {
	f, err := os.CreateTemp(filepath.Dir(dest), ".metadata-")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	if _, err = f.Write(data); err == nil {
		err = f.Sync()
	}
	closeErr := f.Close()
	if err != nil {
		return err
	}
	if closeErr != nil {
		return closeErr
	}
	if err = os.Rename(f.Name(), dest); err != nil {
		return err
	}
	syscall.Sync() // Kindle user storage may not support directory fsync.
	return nil
}

func (s store) writeJournal(j journal) error {
	data, err := json.Marshal(j)
	if err != nil {
		return err
	}
	return writeAtomic(s.part("journal.json"), data)
}

func move(from, to string) error {
	if exists(to) {
		return fmt.Errorf("Ziel fuer Dateitausch schon vorhanden: %s", filepath.Base(to))
	}
	if err := os.Rename(from, to); err != nil {
		return err
	}
	syscall.Sync()
	return nil
}

func (s store) recover() error {
	if !exists(s.txn()) {
		return nil
	}
	// Without a journal, only download/staging could have happened. Do not
	// discard unexplained rollback material or a damaged journal.
	data, err := os.ReadFile(s.part("journal.json"))
	if errors.Is(err, os.ErrNotExist) && !exists(s.part("old")) && !exists(s.part("rejected")) {
		return os.RemoveAll(s.txn())
	}
	if err != nil {
		return err
	}
	var j journal
	if err = strictJSON(data, &j); err != nil {
		return err
	}
	old, incoming, rejected := s.part("old"), s.part("new"), s.part("rejected")
	if j.Committed {
		if !exists(s.app) {
			return errors.New("Aktive Version nach Umschaltung fehlt")
		}
		if exists(old) {
			if exists(s.previous()) {
				if err := move(s.previous(), s.part("superseded")); err != nil {
					return err
				}
			}
			if err := move(old, s.previous()); err != nil {
				return err
			}
		}
	} else {
		if exists(old) {
			if exists(s.app) {
				if err := move(s.app, rejected); err != nil {
					return err
				}
			}
			if err := move(old, s.app); err != nil {
				return err
			}
		} else if !j.HadApp && !exists(incoming) && exists(s.app) {
			if err := move(s.app, rejected); err != nil {
				return err
			}
		} else if j.HadApp && !exists(s.app) {
			return errors.New("Sicherung fehlt: Wiederherstellung angehalten")
		}
		if j.Rollback && !exists(s.previous()) {
			candidate := incoming
			if !exists(candidate) {
				candidate = rejected
			}
			if !exists(candidate) {
				return errors.New("Vorherige Version fehlt")
			}
			if err := move(candidate, s.previous()); err != nil {
				return err
			}
		}
	}
	// Remove the marker last. If power fails once cleanup starts the active and
	// fallback versions are already in their final locations.
	for _, name := range []string{"new", "old", "rejected", "superseded", "archive.tar.gz"} {
		if err := os.RemoveAll(s.part(name)); err != nil {
			return err
		}
	}
	if err := os.Remove(s.part("journal.json")); err != nil {
		return err
	}
	syscall.Sync()
	return os.RemoveAll(s.txn())
}

func (s store) activate(rollback bool, check func() error) (err error) {
	j := journal{HadApp: exists(s.app), Rollback: rollback}
	if err := s.writeJournal(j); err != nil {
		return err
	}
	defer func() {
		if recovery := s.recover(); recovery != nil {
			err = errors.Join(err, fmt.Errorf("Wiederherstellung: %w", recovery))
		}
	}()
	if rollback {
		if err := move(s.previous(), s.part("new")); err != nil {
			return err
		}
	}
	if j.HadApp {
		if err := move(s.app, s.part("old")); err != nil {
			return err
		}
	}
	if err := move(s.part("new"), s.app); err != nil {
		return err
	}
	if err := check(); err != nil {
		return fmt.Errorf("Starttest fehlgeschlagen: %w", err)
	}
	j.Committed = true
	return s.writeJournal(j)
}

func installedVersion(app string) (string, error) {
	f, err := os.Open(filepath.Join(app, "config.xml"))
	if errors.Is(err, os.ErrNotExist) && !exists(app) {
		return "", nil
	}
	if err != nil {
		return "", err
	}
	defer f.Close()
	var config struct {
		Version string `xml:"information>version"`
		ID      string `xml:"information>id"`
	}
	d := xml.NewDecoder(io.LimitReader(f, maxMeta))
	if err := d.Decode(&config); err != nil {
		return "", err
	}
	if _, ok := version(config.Version); !ok || config.ID != "kindlemanga" {
		return "", errors.New("Installierte App-Version oder Paket-ID unbekannt")
	}
	return config.Version, nil
}

func available(p string, m manifest) error {
	var st syscall.Statfs_t
	if err := syscall.Statfs(p, &st); err != nil {
		return err
	}
	// The current and previous versions are already included in used blocks.
	if uint64(st.Bavail)*uint64(st.Bsize) < uint64(m.Asset.Bytes+m.Asset.Unpacked+(24<<20)) {
		return errors.New("Zu wenig Speicher fuer Download und Rueckfallversion")
	}
	return nil
}

func probe(app string) error {
	runtime := filepath.Join(app, "runtime")
	compat := filepath.Join(runtime, "compat")
	service := filepath.Join(runtime, "hakuneko-service")
	node := filepath.Join(service, "runtime")
	ctx, cancel := context.WithTimeout(context.Background(), 25*time.Second)
	defer cancel()
	for _, args := range [][]string{
		{filepath.Join(compat, "ld-linux-armhf.so.3"), "--inhibit-cache", "--library-path", compat + ":" + runtime, filepath.Join(runtime, "manga-reader"), "--check"},
		{filepath.Join(node, "ld-linux-armhf.so.3"), "--inhibit-cache", "--library-path", node, filepath.Join(node, "node"), "--check", filepath.Join(service, "server.mjs")},
	} {
		cmd := exec.CommandContext(ctx, args[0], args[1:]...)
		cmd.Env = []string{"PATH=/usr/bin:/bin", "LC_ALL=C"}
		data, err := cmd.CombinedOutput()
		if err != nil {
			fmt.Fprintln(os.Stderr, strings.TrimSpace(string(data)))
			return err
		}
	}
	// Run the bundled service locally with disposable state; never touch
	// the owner's library, favorites or usual cache during a probe.
	scratch, err := os.MkdirTemp("/tmp", "kindle-package-probe-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(scratch)
	ready := filepath.Join(scratch, "ready")
	cmd := exec.CommandContext(ctx, filepath.Join(node, "ld-linux-armhf.so.3"),
		"--inhibit-cache", "--library-path", node, filepath.Join(node, "node"),
		"--max-old-space-size=150", "--v8-pool-size=2", filepath.Join(service, "server.mjs"))
	cmd.Env = []string{"PATH=/usr/bin:/bin", "LC_ALL=C",
		"HAKUNEKO_CACHE=" + filepath.Join(scratch, "cache"),
		"HAKUNEKO_FAVORITES_DIR=" + filepath.Join(scratch, "favorites"),
		"KINDLE_LIBRARY=" + filepath.Join(scratch, "library"), "HAKUNEKO_READY=" + ready}
	cmd.Stdout, cmd.Stderr = os.Stderr, os.Stderr
	if err := cmd.Start(); err != nil {
		return err
	}
	stopped := make(chan error, 1)
	go func() { stopped <- cmd.Wait() }()
	timer := time.NewTicker(250 * time.Millisecond)
	defer timer.Stop()
	for {
		select {
		case err := <-stopped:
			return fmt.Errorf("Lokaler Dienst wurde vor Bereitschaft beendet: %v", err)
		case <-ctx.Done():
			<-stopped
			return errors.New("Lokaler Dienst antwortet nicht")
		case <-timer.C:
			if exists(ready) {
				_ = cmd.Process.Kill()
				<-stopped
				return nil
			}
		}
	}
}

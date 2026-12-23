package main

import (
	"archive/tar"
	"compress/gzip"
	"crypto/rand"
	"encoding/json"
	"errors"
	"fmt"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"aead.dev/minisign"
)

func signedManifest(t *testing.T) (manifest, []byte, []byte, minisign.PublicKey, minisign.PrivateKey) {
	t.Helper()
	var m manifest
	m.Schema, m.Package, m.Version, m.Channel, m.Tag, m.Target = 1, packageID, "2.3.0-beta.17", "beta", "v2.3.0-beta.17", targetID
	m.Firmware = []string{"5.18.1"}
	m.Asset.Name = stem(m.Version) + ".tar.gz"
	m.Asset.Bytes, m.Asset.Unpacked, m.Asset.SHA256 = 100, 100, strings.Repeat("a", 64)
	key, priv, err := minisign.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	raw, _ := json.Marshal(m)
	return m, raw, minisign.Sign(priv, raw), key, priv
}

func TestSignedManifest(t *testing.T) {
	m, raw, sig, key, priv := signedManifest(t)
	if _, err := verify(raw, sig, key, m.Tag, "beta", "5.18.1"); err != nil {
		t.Fatal(err)
	}
	wrong, _, _ := minisign.GenerateKey(rand.Reader)
	mutations := []struct {
		name         string
		content, sig []byte
		key          minisign.PublicKey
		channel, fw  string
	}{
		{"wrong key", raw, sig, wrong, "beta", "5.18.1"},
		{"modified manifest", append(append([]byte{}, raw...), ' '), sig, key, "beta", "5.18.1"},
		{"wrong firmware", raw, sig, key, "beta", "5.18.1.1"},
		{"wrong channel", raw, sig, key, "stable", "5.18.1"},
	}
	dup := []byte(strings.Replace(string(raw), `"schema":1`, `"schema":1,"Schema":1`, 1))
	mutations = append(mutations, struct {
		name         string
		content, sig []byte
		key          minisign.PublicKey
		channel, fw  string
	}{"duplicate member", dup, minisign.Sign(priv, dup), key, "beta", "5.18.1"})
	for _, tc := range mutations {
		t.Run(tc.name, func(t *testing.T) {
			if _, err := verify(tc.content, tc.sig, tc.key, m.Tag, tc.channel, tc.fw); err == nil {
				t.Fatal("accepted invalid manifest")
			}
		})
	}
}

type entry struct {
	name string
	kind byte
	data string
}

func testArchive(t *testing.T, dir string, entries []entry) (string, manifest) {
	t.Helper()
	p := filepath.Join(dir, "archive")
	f, err := os.Create(p)
	if err != nil {
		t.Fatal(err)
	}
	z := gzip.NewWriter(f)
	w := tar.NewWriter(z)
	var m manifest
	for _, e := range entries {
		h := tar.Header{Name: e.name, Mode: 0644, Typeflag: e.kind, Size: int64(len(e.data))}
		if e.kind == tar.TypeSymlink {
			h.Linkname = "/etc/passwd"
		}
		if err := w.WriteHeader(&h); err != nil {
			t.Fatal(err)
		}
		if _, err := w.Write([]byte(e.data)); err != nil {
			t.Fatal(err)
		}
		m.Asset.Unpacked += h.Size
	}
	if err := w.Close(); err != nil {
		t.Fatal(err)
	}
	if err := z.Close(); err != nil {
		t.Fatal(err)
	}
	if err := f.Close(); err != nil {
		t.Fatal(err)
	}
	b, err := os.ReadFile(p)
	if err != nil {
		t.Fatal(err)
	}
	m.Asset.Bytes, m.Asset.SHA256 = int64(len(b)), hexDigest(b)
	return p, m
}

func TestArchive(t *testing.T) {
	entries := []entry{}
	for _, name := range required {
		entries = append(entries, entry{name, tar.TypeReg, "fixture"})
	}
	t.Run("valid payload", func(t *testing.T) {
		d := t.TempDir()
		p, m := testArchive(t, d, entries)
		if err := unpack(p, filepath.Join(d, "staged"), m); err != nil {
			t.Fatal(err)
		}
		m.Asset.SHA256 = strings.Repeat("0", 64)
		if err := unpack(p, filepath.Join(d, "invalid"), m); err == nil {
			t.Fatal("wrong hash verified")
		}
	})
	for _, extra := range []entry{
		{"runtime/../outside", tar.TypeReg, "x"}, {"runtime//bad", tar.TypeReg, "x"},
		{"/etc/altered", tar.TypeReg, "x"}, {"runtime/sym", tar.TypeSymlink, ""},
		{"RUNTIME/manga-reader", tar.TypeReg, "duplicate"}, {"runtime/MANGA-READER", tar.TypeReg, "duplicate"},
		{"runtime/manga-reader/child", tar.TypeReg, "x"},
	} {
		t.Run(extra.name, func(t *testing.T) {
			d := t.TempDir()
			p, m := testArchive(t, d, append(append([]entry{}, entries...), extra))
			if err := unpack(p, filepath.Join(d, "staged"), m); err == nil {
				t.Fatal("accepted invalid archive")
			}
		})
	}
}

func fixtureApp(t *testing.T, p, v string) {
	t.Helper()
	if err := os.MkdirAll(p, 0755); err != nil {
		t.Fatal(err)
	}
	content := fmt.Sprintf("<extension><information><id>kindlemanga</id><version>%s</version></information></extension>", v)
	if err := os.WriteFile(filepath.Join(p, "config.xml"), []byte(content), 0600); err != nil {
		t.Fatal(err)
	}
}
func wantVersion(t *testing.T, p, want string) {
	t.Helper()
	got, err := installedVersion(p)
	if err != nil || got != want {
		t.Fatalf("expected %q, got %q (%v)", want, got, err)
	}
}

func TestActivationAndRollback(t *testing.T) {
	d := t.TempDir()
	s := store{app: filepath.Join(d, "extensions", "kindlemanga"), state: filepath.Join(d, "updates")}
	fixtureApp(t, s.app, "2.3.0-beta.16")
	fixtureApp(t, s.part("new"), "2.3.0-beta.17")
	if err := s.activate(false, func() error { wantVersion(t, s.app, "2.3.0-beta.17"); return nil }); err != nil {
		t.Fatal(err)
	}
	wantVersion(t, s.previous(), "2.3.0-beta.16")
	if err := os.Mkdir(s.txn(), 0700); err != nil {
		t.Fatal(err)
	}
	if err := s.activate(true, func() error { return nil }); err != nil {
		t.Fatal(err)
	}
	wantVersion(t, s.app, "2.3.0-beta.16")
	wantVersion(t, s.previous(), "2.3.0-beta.17")
	fixtureApp(t, s.part("new"), "2.3.0-beta.18")
	if err := s.activate(false, func() error { return errors.New("launch failure") }); err == nil {
		t.Fatal("missing failure")
	}
	wantVersion(t, s.app, "2.3.0-beta.16")
	wantVersion(t, s.previous(), "2.3.0-beta.17")
}

func TestInterruptedSwap(t *testing.T) {
	for _, step := range []string{"before first rename", "old moved", "new active", "marker committed"} {
		t.Run(step, func(t *testing.T) {
			d := t.TempDir()
			s := store{app: filepath.Join(d, "kindlemanga"), state: filepath.Join(d, "updates")}
			fixtureApp(t, s.app, "2.3.0-beta.16")
			fixtureApp(t, s.part("new"), "2.3.0-beta.17")
			if err := s.writeJournal(journal{HadApp: true, Committed: step == "marker committed"}); err != nil {
				t.Fatal(err)
			}
			if step != "before first rename" {
				if err := os.Rename(s.app, s.part("old")); err != nil {
					t.Fatal(err)
				}
				if step != "old moved" {
					if err := os.Rename(s.part("new"), s.app); err != nil {
						t.Fatal(err)
					}
				}
			}
			if err := s.recover(); err != nil {
				t.Fatal(err)
			}
			if err := s.recover(); err != nil {
				t.Fatal(err)
			}
			if step == "marker committed" {
				wantVersion(t, s.app, "2.3.0-beta.17")
				wantVersion(t, s.previous(), "2.3.0-beta.16")
			} else {
				wantVersion(t, s.app, "2.3.0-beta.16")
			}
			if exists(s.txn()) {
				t.Fatal("stale transaction")
			}
		})
	}
}

func TestReleasePolicy(t *testing.T) {
	if !newer("2.3.0", "2.3.0-beta.99") || !newer("2.3.0-beta.17", "2.3.0-beta.9") || newer("2.3.0-beta.17", "2.3.0") {
		t.Fatal("version precedence wrong")
	}
	m, _, _, _, _ := signedManifest(t)
	r := release{Tag: m.Tag, Prerelease: true}
	if candidate, _ := choose([]byte(`[]`), "beta"); candidate != "" {
		t.Fatal(candidate)
	}
	type asset struct{ Name string }
	for _, suffix := range []string{".json", ".json.minisig", ".tar.gz"} {
		r.Assets = append(r.Assets, struct {
			Name string `json:"name"`
		}{stem(m.Version) + suffix})
	}
	data, _ := json.Marshal([]release{r})
	if got, err := choose(data, "beta"); err != nil || got != m.Version {
		t.Fatalf("%q %v", got, err)
	}
	if _, err := choose(data, "stable"); err == nil {
		t.Fatal("beta leaking to stable")
	}
}

func TestRealPackage(t *testing.T) {
	dir := os.Getenv("PACKAGE_FIXTURE")
	if dir == "" {
		t.Skip("set PACKAGE_FIXTURE to the staged release directory")
	}
	paths, _ := filepath.Glob(filepath.Join(dir, "*.json"))
	if len(paths) != 1 {
		t.Fatal("expected one manifest")
	}
	raw, err := os.ReadFile(paths[0])
	if err != nil {
		t.Fatal(err)
	}
	var m manifest
	if err := strictJSON(raw, &m); err != nil {
		t.Fatal(err)
	}
	dest := t.TempDir()
	if err := unpack(filepath.Join(dir, m.Asset.Name), dest, m); err != nil {
		t.Fatal(err)
	}
	wantVersion(t, dest, m.Version)
}

func TestRedirectAndDevicePolicies(t *testing.T) {
	for _, tc := range []struct {
		url     string
		allowed bool
	}{
		{"https://api.github.com/repos/Musabe24/kindle-manga-reader/releases?per_page=30", true},
		{"https://github.com/Musabe24/kindle-manga-reader/releases/download/v2.3.0/data", true},
		{"https://release-assets.githubusercontent.com/github-production-release-asset/x", true},
		{"http://github.com/Musabe24/kindle-manga-reader/releases/download/v2.3.0/data", false},
		{"https://api.github.com/repos/other/project/releases", false},
		{"https://github.com.evil.example/Musabe24/kindle-manga-reader/releases/download/v2.3.0/data", false},
		{"https://user@release-assets.githubusercontent.com/data", false},
		{"https://release-assets.githubusercontent.com:443/data", false},
		{"https://127.0.0.1/data", false},
	} {
		parsed, err := url.Parse(tc.url)
		if err != nil {
			t.Fatal(err)
		}
		if allowedURL(parsed) != tc.allowed {
			t.Errorf("%s unexpected policy", tc.url)
		}
	}
	if !targetDevice("G000PP0000000000") || targetDevice("G001Q00000000000") || targetDevice("G000PP") {
		t.Fatal("wrong Paperwhite device filtering")
	}
}

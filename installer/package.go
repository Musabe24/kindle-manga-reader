package main

import (
	"archive/tar"
	"bytes"
	"compress/gzip"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"

	"aead.dev/minisign"
)

const (
	repository    = "Musabe24/kindle-manga-reader"
	packageID     = "kindle-manga-reader"
	targetID      = "kpw4-armv7hf"
	maxCompressed = 128 << 20
	maxPayload    = 320 << 20
	maxEntries    = 8192
	maxMeta       = 8192
)

var versionRE = regexp.MustCompile(`^(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})\.(0|[1-9][0-9]{0,5})(?:-beta\.(0|[1-9][0-9]{0,5}))?$`)
var fwRE = regexp.MustCompile(`^[0-9]+(?:\.[0-9]+){2,4}$`)
var digestRE = regexp.MustCompile(`^[0-9a-f]{64}$`)
var pathRE = regexp.MustCompile(`^[A-Za-z0-9._/-]+$`)
var required = []string{"config.xml", "menu.json", "start.sh",
	"runtime/manga-reader", "runtime/hakuneko", "runtime/libpdfium.so",
	"runtime/compat/ld-linux-armhf.so.3", "runtime/hakuneko-service/server.mjs",
	"runtime/hakuneko-service/connectors.json", "runtime/hakuneko-service/runtime/node",
	"runtime/hakuneko-service/runtime/ld-linux-armhf.so.3"}

type manifest struct {
	Schema   int      `json:"schema"`
	Package  string   `json:"package"`
	Version  string   `json:"version"`
	Channel  string   `json:"channel"`
	Tag      string   `json:"release_tag"`
	Target   string   `json:"target"`
	Firmware []string `json:"firmware_allowlist"`
	Asset    struct {
		Name     string `json:"name"`
		Bytes    int64  `json:"bytes"`
		Unpacked int64  `json:"unpacked_bytes"`
		SHA256   string `json:"sha256"`
	} `json:"asset"`
}

func stem(v string) string { return packageID + "-v" + v + "-" + targetID }

func version(v string) ([4]int, bool) {
	var p [4]int
	m := versionRE.FindStringSubmatch(v)
	if m == nil {
		return p, false
	}
	for i := 0; i < 4; i++ {
		p[i], _ = strconv.Atoi(m[i+1])
	}
	if m[4] == "" {
		p[3] = 1000000
	}
	return p, true
}

func newer(a, b string) bool {
	x, ok := version(a)
	y, old := version(b)
	if !ok {
		return false
	}
	if !old {
		return b == ""
	}
	for i := range x {
		if x[i] != y[i] {
			return x[i] > y[i]
		}
	}
	return false
}

// Walk JSON before decoding to reject ambiguous duplicate members, including
// case-folded aliases accepted by encoding/json. Input size is capped by caller.
func strictJSON(raw []byte, out any) error {
	d := json.NewDecoder(bytes.NewReader(raw))
	var walk func(int) error
	walk = func(depth int) error {
		if depth > 12 {
			return errors.New("JSON zu tief verschachtelt")
		}
		t, err := d.Token()
		if err != nil {
			return err
		}
		switch t {
		case json.Delim('{'):
			seen := map[string]bool{}
			for d.More() {
				key, err := d.Token()
				if err != nil {
					return err
				}
				s, ok := key.(string)
				if !ok || seen[strings.ToLower(s)] {
					return errors.New("Doppelter JSON-Schluessel")
				}
				seen[strings.ToLower(s)] = true
				if err := walk(depth + 1); err != nil {
					return err
				}
			}
			_, err = d.Token()
			return err
		case json.Delim('['):
			for d.More() {
				if err := walk(depth + 1); err != nil {
					return err
				}
			}
			_, err = d.Token()
			return err
		}
		return nil
	}
	if err := walk(0); err != nil {
		return err
	}
	if _, err := d.Token(); err != io.EOF {
		return errors.New("Zusaetzliche JSON-Daten")
	}
	d = json.NewDecoder(bytes.NewReader(raw))
	d.DisallowUnknownFields()
	return d.Decode(out)
}

func verify(raw, sig []byte, key minisign.PublicKey, release, channel, firmware string) (m manifest, err error) {
	if len(raw) > maxMeta || len(sig) > maxMeta || !minisign.Verify(key, raw, sig) {
		return m, errors.New("Signatur konnte nicht bestaetigt werden")
	}
	if err = strictJSON(raw, &m); err != nil {
		return m, err
	}
	_, valid := version(m.Version)
	expected := "stable"
	if strings.Contains(m.Version, "-beta.") {
		expected = "beta"
	}
	if !valid || m.Schema != 1 || m.Package != packageID || m.Target != targetID ||
		m.Tag != "v"+m.Version || m.Tag != release || channel != expected || m.Channel != expected ||
		m.Asset.Name != stem(m.Version)+".tar.gz" || m.Asset.Bytes < 1 || m.Asset.Bytes > maxCompressed ||
		m.Asset.Unpacked < 1 || m.Asset.Unpacked > maxPayload || !digestRE.MatchString(m.Asset.SHA256) {
		return m, errors.New("Manifest passt nicht zu Paket, Version oder Zielgeraet")
	}
	if len(m.Firmware) < 1 || len(m.Firmware) > 16 {
		return m, errors.New("Ungueltige Firmware-Liste")
	}
	supported := false
	for _, f := range m.Firmware {
		if !fwRE.MatchString(f) {
			return m, errors.New("Ungueltige Firmware-Version")
		}
		supported = supported || f == firmware
	}
	if !supported {
		return m, errors.New("Firmware fuer dieses Paket nicht freigegeben")
	}
	return m, nil
}

func hexDigest(data []byte) string { return fmt.Sprintf("%x", sha256.Sum256(data)) }

func safeName(name string, dir bool) bool {
	if dir {
		name = strings.TrimSuffix(name, "/")
	}
	if len(name) == 0 || len(name) > 240 || !pathRE.MatchString(name) || name != path.Clean(name) ||
		strings.HasPrefix(name, "/") {
		return false
	}
	for _, part := range strings.Split(name, "/") {
		if part == "." || part == ".." || strings.HasSuffix(part, ".") {
			return false
		}
	}
	if name == "runtime" {
		return dir
	}
	if strings.HasPrefix(name, "runtime/") {
		return true
	}
	return !dir && (name == "config.xml" || name == "menu.json" || name == "start.sh")
}

func unpack(archive, dest string, m manifest) error {
	f, err := os.Open(archive)
	if err != nil {
		return err
	}
	defer f.Close()
	sum := sha256.New()
	size, err := io.Copy(sum, io.LimitReader(f, m.Asset.Bytes+1))
	if err != nil || size != m.Asset.Bytes || hex.EncodeToString(sum.Sum(nil)) != m.Asset.SHA256 {
		return errors.New("Paketgroesse oder SHA-256 stimmt nicht")
	}
	if _, err = f.Seek(0, io.SeekStart); err != nil {
		return err
	}
	stream, err := gzip.NewReader(f)
	if err != nil {
		return err
	}
	defer stream.Close()
	// Bound tar metadata, padding and raw uncompressed data as well as payload.
	limit := &io.LimitedReader{R: stream, N: m.Asset.Unpacked + 12<<20}
	reader := tar.NewReader(limit)
	seen := map[string]bool{}
	spelling := map[string]string{}
	files := map[string]bool{}
	var actual int64
	for {
		h, e := reader.Next()
		if e == io.EOF {
			break
		}
		if e != nil {
			return e
		}
		dir := h.Typeflag == tar.TypeDir
		if !safeName(h.Name, dir) || (!dir && h.Typeflag != tar.TypeReg) ||
			h.Linkname != "" || h.Mode&07000 != 0 || len(h.PAXRecords) > 0 {
			return errors.New("Ungueltiger Archiveintrag")
		}
		name := strings.TrimSuffix(h.Name, "/")
		key := strings.ToLower(name) // Kindle storage may be case insensitive.
		for parent := name; parent != "."; parent = path.Dir(parent) {
			k := strings.ToLower(parent)
			if old, ok := spelling[k]; ok && old != parent {
				return errors.New("Archiveintraege unterscheiden sich nur in der Schreibweise")
			}
			spelling[k] = parent
			if seen[k] && parent == name {
				return errors.New("Doppelter Archiveintrag")
			}
			if files[k] && parent != name {
				return errors.New("Ungueltiger Unterpfad")
			}
		}
		if len(seen) >= maxEntries {
			return errors.New("Zu viele Archiveintraege")
		}
		seen[key] = true
		destFile := filepath.Join(dest, filepath.FromSlash(name))
		if dir {
			if h.Size != 0 {
				return errors.New("Ungueltiger Ordner")
			}
			if err := os.MkdirAll(destFile, 0755); err != nil {
				return err
			}
			continue
		}
		if h.Size < 0 || h.Size > m.Asset.Unpacked-actual {
			return errors.New("Paket entpackt zu gross")
		}
		actual += h.Size
		files[key] = true
		if err := os.MkdirAll(filepath.Dir(destFile), 0755); err != nil {
			return err
		}
		mode := os.FileMode(0644)
		if h.Mode&0111 != 0 {
			mode = 0755
		}
		out, err := os.OpenFile(destFile, os.O_CREATE|os.O_EXCL|os.O_WRONLY, mode)
		if err != nil {
			return err
		}
		_, copyErr := io.CopyN(out, reader, h.Size)
		closeErr := out.Close()
		if copyErr != nil {
			return copyErr
		}
		if closeErr != nil {
			return closeErr
		}
	}
	if _, err := io.Copy(io.Discard, limit); err != nil || limit.N == 0 || actual != m.Asset.Unpacked {
		return errors.New("Archiv unvollstaendig oder entpackte Groesse abweichend")
	}
	for _, name := range required {
		st, err := os.Stat(filepath.Join(dest, name))
		if err != nil || !st.Mode().IsRegular() || st.Size() == 0 {
			return fmt.Errorf("Pflichtdatei fehlt: %s", name)
		}
	}
	return nil
}

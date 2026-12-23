package main

import (
	"context"
	"crypto/tls"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"strings"
	"time"
)

type release struct {
	Tag        string `json:"tag_name"`
	Draft      bool   `json:"draft"`
	Prerelease bool   `json:"prerelease"`
	Assets     []struct {
		Name string `json:"name"`
	} `json:"assets"`
}

func assetURL(v, name string) string {
	return "https://github.com/" + repository + "/releases/download/v" + v + "/" + name
}

func allowedURL(u *url.URL) bool {
	if u.Scheme != "https" || u.User != nil || u.Host != u.Hostname() {
		return false
	}
	switch u.Host {
	case "api.github.com":
		return u.Path == "/repos/"+repository+"/releases"
	case "github.com":
		return strings.HasPrefix(u.Path, "/"+repository+"/releases/download/")
	case "release-assets.githubusercontent.com", "objects.githubusercontent.com":
		return true
	}
	return false
}

func client() *http.Client {
	transport := http.DefaultTransport.(*http.Transport).Clone()
	transport.Proxy = nil
	transport.DisableCompression = true
	transport.TLSClientConfig = &tls.Config{MinVersion: tls.VersionTLS12}
	transport.ResponseHeaderTimeout = 20 * time.Second
	return &http.Client{Transport: transport, Timeout: 5 * time.Minute, CheckRedirect: func(req *http.Request, via []*http.Request) error {
		if len(via) >= 5 || !allowedURL(req.URL) || via[0].URL.Host == "api.github.com" {
			return errors.New("GitHub-Weiterleitung nicht erlaubt")
		}
		return nil
	}}
}

func fetch(ctx context.Context, c *http.Client, address string, limit int64, dst io.Writer) (int64, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, address, nil)
	if err != nil || !allowedURL(req.URL) {
		return 0, errors.New("Nicht freigegebene Download-Adresse")
	}
	req.Header.Set("User-Agent", "KindlePackageInstaller/1.0")
	if req.URL.Host == "api.github.com" {
		req.Header.Set("Accept", "application/vnd.github+json")
	}
	res, err := c.Do(req)
	if err != nil {
		if ctx.Err() != nil {
			return 0, errors.New("Abgebrochen")
		}
		// Release redirects can carry short-lived tokens; never echo their URLs.
		return 0, errors.New("GitHub-Verbindung fehlgeschlagen (WLAN, Uhrzeit und TLS pruefen)")
	}
	defer res.Body.Close()
	if res.StatusCode != 200 {
		return 0, fmt.Errorf("GitHub: HTTP %d", res.StatusCode)
	}
	if res.ContentLength > limit || res.Header.Get("Content-Encoding") != "" {
		return 0, errors.New("GitHub-Datei zu gross oder unerwartet kodiert")
	}
	n, err := io.Copy(dst, io.LimitReader(res.Body, limit+1))
	if ctx.Err() != nil {
		return 0, errors.New("Abgebrochen")
	}
	if err != nil {
		return 0, errors.New("Download unterbrochen")
	}
	if n > limit {
		return 0, errors.New("Dateigrenze ueberschritten")
	}
	return n, nil
}

func choose(data []byte, channel string) (string, error) {
	var rows []release
	if err := json.Unmarshal(data, &rows); err != nil {
		return "", err
	}
	best := ""
	for _, r := range rows {
		v := strings.TrimPrefix(r.Tag, "v")
		if r.Tag != "v"+v || r.Draft || r.Prerelease != (channel == "beta") || !newer(v, best) ||
			strings.Contains(v, "-beta.") != (channel == "beta") {
			continue
		}
		found := map[string]bool{}
		for _, a := range r.Assets {
			found[a.Name] = true
		}
		base := stem(v)
		if found[base+".json"] && found[base+".json.minisig"] && found[base+".tar.gz"] {
			best = v
		}
	}
	if best == "" {
		return "", errors.New("Kein Paket fuer diesen Kanal veroeffentlicht")
	}
	return best, nil
}

func download(ctx context.Context, c *http.Client, m manifest, file string) error {
	f, err := os.OpenFile(file, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0600)
	if err != nil {
		return err
	}
	n, err := fetch(ctx, c, assetURL(m.Version, m.Asset.Name), m.Asset.Bytes, f)
	closeErr := f.Close()
	if err != nil {
		return err
	}
	if closeErr != nil {
		return closeErr
	}
	if n != m.Asset.Bytes {
		return errors.New("Download ist unvollstaendig")
	}
	return nil
}

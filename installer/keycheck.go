//go:build ignore

package main

import (
	"aead.dev/minisign"
	"fmt"
	"os"
	"strings"
)

func main() {
	if len(os.Args) != 2 {
		os.Exit(2)
	}
	data, err := os.ReadFile(os.Args[1])
	var k minisign.PublicKey
	if err != nil || len(data) > 1024 || strings.Contains(strings.ToLower(string(data)), "secret key") || k.UnmarshalText(data) != nil {
		fmt.Fprintln(os.Stderr, "Erwartet wird ausschliesslich ein oeffentlicher Minisign-Schluessel.")
		os.Exit(1)
	}
}

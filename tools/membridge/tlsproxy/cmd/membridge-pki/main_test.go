package main

import (
	"bytes"
	"crypto/ed25519"
	"crypto/tls"
	"crypto/x509"
	"encoding/pem"
	"errors"
	"io"
	"net"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"testing"
	"time"
)

func TestGenerateCreatesUsableMutualTLS13Bundle(t *testing.T) {
	outputDir := filepath.Join(t.TempDir(), "pki")
	cfg := config{
		outputDir:  outputDir,
		serverName: "bridge.example.test",
		serverIPs: []net.IP{
			net.ParseIP("127.0.0.1"),
			net.ParseIP("fd00::1"),
		},
	}
	if err := generate(cfg); err != nil {
		t.Fatalf("generate() error = %v", err)
	}

	assertFileModes(t, outputDir)
	assertDirectoryEntries(t, filepath.Join(outputDir, deviceDirectory),
		[]string{"ca-cert.pem", "client-allowlist.txt", "membridge.token", "server-cert.pem", "server-key.pem"})
	assertDirectoryEntries(t, filepath.Join(outputDir, hostDirectory),
		[]string{"ca-cert.pem", "client-cert.pem", "client-key.pem", "client-metadata.json", "membridge.token"})
	assertDirectoryEntries(t, filepath.Join(outputDir, offlineDirectory),
		[]string{"ca-cert.pem", "ca-key.pem"})
	caCertificate := readCertificate(t, filepath.Join(outputDir, caCertFilename))
	serverCertificate := readCertificate(t, filepath.Join(outputDir, serverCertFilename))
	clientCertificate := readCertificate(t, filepath.Join(outputDir, clientCertFilename))
	caKey := readPrivateKey(t, filepath.Join(outputDir, caKeyFilename))
	serverKey := readPrivateKey(t, filepath.Join(outputDir, serverKeyFilename))
	clientKey := readPrivateKey(t, filepath.Join(outputDir, clientKeyFilename))
	deviceToken, err := os.ReadFile(filepath.Join(outputDir, deviceTokenFilename))
	if err != nil {
		t.Fatal(err)
	}
	hostToken, err := os.ReadFile(filepath.Join(outputDir, hostTokenFilename))
	if err != nil {
		t.Fatal(err)
	}
	if len(deviceToken) != 32 || !bytes.Equal(deviceToken, hostToken) {
		t.Fatal("device and host tokens are not the same 32-byte value")
	}

	if !caCertificate.IsCA || caCertificate.KeyUsage&x509.KeyUsageCertSign == 0 {
		t.Fatalf("CA certificate is missing CA constraints: IsCA=%v KeyUsage=%v", caCertificate.IsCA, caCertificate.KeyUsage)
	}
	if err := caCertificate.CheckSignatureFrom(caCertificate); err != nil {
		t.Fatalf("CA is not self-signed: %v", err)
	}
	if err := serverCertificate.CheckSignatureFrom(caCertificate); err != nil {
		t.Fatalf("server certificate signature error: %v", err)
	}
	if err := clientCertificate.CheckSignatureFrom(caCertificate); err != nil {
		t.Fatalf("client certificate signature error: %v", err)
	}
	if !slices.Equal(serverCertificate.DNSNames, []string{cfg.serverName}) {
		t.Fatalf("server DNS SANs = %v, want %v", serverCertificate.DNSNames, []string{cfg.serverName})
	}
	for _, want := range cfg.serverIPs {
		if !containsIP(serverCertificate.IPAddresses, want) {
			t.Errorf("server IP SANs %v do not contain %v", serverCertificate.IPAddresses, want)
		}
	}
	if !slices.Equal(serverCertificate.ExtKeyUsage, []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth}) {
		t.Errorf("server EKU = %v, want ServerAuth", serverCertificate.ExtKeyUsage)
	}
	if !slices.Equal(clientCertificate.ExtKeyUsage, []x509.ExtKeyUsage{x509.ExtKeyUsageClientAuth}) {
		t.Errorf("client EKU = %v, want ClientAuth", clientCertificate.ExtKeyUsage)
	}

	assertPublicKeyMatches(t, caCertificate, caKey)
	assertPublicKeyMatches(t, serverCertificate, serverKey)
	assertPublicKeyMatches(t, clientCertificate, clientKey)
	assertMutualTLS13Handshake(t, outputDir, cfg.serverName)
}

func TestGenerateRefusesExistingOutputDirectory(t *testing.T) {
	outputDir := t.TempDir()
	markerPath := filepath.Join(outputDir, "existing.txt")
	marker := []byte("do not replace")
	if err := os.WriteFile(markerPath, marker, 0o600); err != nil {
		t.Fatal(err)
	}

	err := generate(config{outputDir: outputDir, serverName: "bridge.example.test"})
	if err == nil || !strings.Contains(err.Error(), "must not already exist") {
		t.Fatalf("generate() error = %v, want refusal", err)
	}
	got, err := os.ReadFile(markerPath)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(got, marker) {
		t.Fatalf("existing file changed: got %q, want %q", got, marker)
	}

	entries, err := os.ReadDir(outputDir)
	if err != nil {
		t.Fatal(err)
	}
	if len(entries) != 1 || entries[0].Name() != "existing.txt" {
		t.Fatalf("partial bundle created: %v", entryNames(entries))
	}
}

func TestParseFlagsAcceptsRepeatedServerIPAndRejectsBadInput(t *testing.T) {
	var stderr bytes.Buffer
	cfg, err := parseFlags([]string{
		"--output", filepath.Join("tmp", "pki"),
		"--server-name", "bridge.example.test",
		"--server-ip", "127.0.0.1",
		"--server-ip", "fd00::1",
		"--server-ip", "127.0.0.1",
	}, &stderr)
	if err != nil {
		t.Fatalf("parseFlags() error = %v, stderr = %q", err, stderr.String())
	}
	if len(cfg.serverIPs) != 2 || !cfg.serverIPs[0].Equal(net.ParseIP("127.0.0.1")) || !cfg.serverIPs[1].Equal(net.ParseIP("fd00::1")) {
		t.Fatalf("server IPs = %v", cfg.serverIPs)
	}

	tests := []struct {
		name string
		args []string
		want string
	}{
		{name: "missing output", args: []string{"--server-name", "bridge.example.test"}, want: "--output is required"},
		{name: "invalid DNS name", args: []string{"--output", "pki", "--server-name", "bad_name"}, want: "valid DNS name"},
		{name: "numeric server name", args: []string{"--output", "pki", "--server-name", "127.0.0.1"}, want: "valid DNS name"},
		{name: "ambiguous dotted numeric name", args: []string{"--output", "pki", "--server-name", "127.000.000.001"}, want: "valid DNS name"},
		{name: "invalid IP", args: []string{"--output", "pki", "--server-name", "bridge.example.test", "--server-ip", "300.1.1.1"}, want: "not a valid IP"},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			_, err := parseFlags(test.args, io.Discard)
			if err == nil || !strings.Contains(err.Error(), test.want) {
				t.Fatalf("parseFlags() error = %v, want substring %q", err, test.want)
			}
		})
	}
}

func TestRunReportsSuccessWithoutPrintingSecrets(t *testing.T) {
	outputDir := filepath.Join(t.TempDir(), "pki")
	var stdout bytes.Buffer
	var stderr bytes.Buffer
	status := run([]string{
		"--output", outputDir,
		"--server-name", "bridge.example.test",
		"--server-ip", "127.0.0.1",
	}, &stdout, &stderr)
	if status != 0 {
		t.Fatalf("run() status = %d, stderr = %q", status, stderr.String())
	}
	if !strings.Contains(stdout.String(), outputDir) {
		t.Fatalf("stdout = %q, want output path", stdout.String())
	}
	if strings.Contains(stdout.String(), "PRIVATE KEY") || strings.Contains(stderr.String(), "PRIVATE KEY") {
		t.Fatal("run() printed private key material")
	}
}

func readCertificate(t *testing.T, path string) *x509.Certificate {
	t.Helper()
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	block, rest := pem.Decode(data)
	if block == nil || block.Type != "CERTIFICATE" || len(bytes.TrimSpace(rest)) != 0 {
		t.Fatalf("%s is not a single CERTIFICATE PEM block", path)
	}
	certificate, err := x509.ParseCertificate(block.Bytes)
	if err != nil {
		t.Fatal(err)
	}
	return certificate
}

func readPrivateKey(t *testing.T, path string) ed25519.PrivateKey {
	t.Helper()
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	block, rest := pem.Decode(data)
	if block == nil || block.Type != "PRIVATE KEY" || len(bytes.TrimSpace(rest)) != 0 {
		t.Fatalf("%s is not a single PKCS#8 PRIVATE KEY PEM block", path)
	}
	parsed, err := x509.ParsePKCS8PrivateKey(block.Bytes)
	if err != nil {
		t.Fatal(err)
	}
	key, ok := parsed.(ed25519.PrivateKey)
	if !ok {
		t.Fatalf("%s key type = %T, want ed25519.PrivateKey", path, parsed)
	}
	return key
}

func assertPublicKeyMatches(t *testing.T, certificate *x509.Certificate, privateKey ed25519.PrivateKey) {
	t.Helper()
	certificateKey, ok := certificate.PublicKey.(ed25519.PublicKey)
	if !ok {
		t.Fatalf("certificate public key type = %T, want ed25519.PublicKey", certificate.PublicKey)
	}
	if !bytes.Equal(certificateKey, privateKey.Public().(ed25519.PublicKey)) {
		t.Fatal("certificate public key does not match private key")
	}
}

func assertFileModes(t *testing.T, outputDir string) {
	t.Helper()
	wantModes := map[string]os.FileMode{
		caCertFilename:          0o644,
		deviceCACert:            0o644,
		clientAllowlistFilename: 0o644,
		offlineCACert:           0o644,
		caKeyFilename:           0o600,
		serverCertFilename:      0o644,
		serverKeyFilename:       0o600,
		clientCertFilename:      0o644,
		clientKeyFilename:       0o600,
		clientMetadataFilename:  0o644,
		deviceTokenFilename:     0o600,
		hostTokenFilename:       0o600,
	}
	for name, want := range wantModes {
		info, err := os.Stat(filepath.Join(outputDir, name))
		if err != nil {
			t.Fatal(err)
		}
		if runtime.GOOS != "windows" && info.Mode().Perm() != want {
			t.Errorf("%s mode = %04o, want %04o", name, info.Mode().Perm(), want)
		}
	}
}

func assertDirectoryEntries(t *testing.T, directory string, want []string) {
	t.Helper()
	entries, err := os.ReadDir(directory)
	if err != nil {
		t.Fatal(err)
	}
	got := entryNames(entries)
	if !slices.Equal(got, want) {
		t.Fatalf("%s entries = %v, want %v", directory, got, want)
	}
}

func assertMutualTLS13Handshake(t *testing.T, outputDir, serverName string) {
	t.Helper()
	serverKeyPair, err := tls.LoadX509KeyPair(
		filepath.Join(outputDir, serverCertFilename),
		filepath.Join(outputDir, serverKeyFilename),
	)
	if err != nil {
		t.Fatal(err)
	}
	clientKeyPair, err := tls.LoadX509KeyPair(
		filepath.Join(outputDir, clientCertFilename),
		filepath.Join(outputDir, clientKeyFilename),
	)
	if err != nil {
		t.Fatal(err)
	}
	caPEM, err := os.ReadFile(filepath.Join(outputDir, caCertFilename))
	if err != nil {
		t.Fatal(err)
	}
	roots := x509.NewCertPool()
	if !roots.AppendCertsFromPEM(caPEM) {
		t.Fatal("failed to add CA certificate to pool")
	}

	serverConnection, clientConnection := net.Pipe()
	defer serverConnection.Close()
	defer clientConnection.Close()
	serverTLS := tls.Server(serverConnection, &tls.Config{
		Certificates: []tls.Certificate{serverKeyPair},
		ClientAuth:   tls.RequireAndVerifyClientCert,
		ClientCAs:    roots,
		MinVersion:   tls.VersionTLS13,
		MaxVersion:   tls.VersionTLS13,
	})
	clientTLS := tls.Client(clientConnection, &tls.Config{
		Certificates: []tls.Certificate{clientKeyPair},
		RootCAs:      roots,
		ServerName:   serverName,
		MinVersion:   tls.VersionTLS13,
		MaxVersion:   tls.VersionTLS13,
	})

	errorsChannel := make(chan error, 2)
	go func() { errorsChannel <- serverTLS.Handshake() }()
	go func() { errorsChannel <- clientTLS.Handshake() }()
	for range 2 {
		select {
		case err := <-errorsChannel:
			if err != nil {
				t.Fatalf("TLS 1.3 handshake error: %v", err)
			}
		case <-time.After(5 * time.Second):
			t.Fatal("TLS 1.3 handshake timed out")
		}
	}
	if clientTLS.ConnectionState().Version != tls.VersionTLS13 {
		t.Fatalf("negotiated TLS version = %#x, want TLS 1.3", clientTLS.ConnectionState().Version)
	}
}

func entryNames(entries []os.DirEntry) []string {
	names := make([]string, len(entries))
	for index, entry := range entries {
		names[index] = entry.Name()
	}
	return names
}

func TestWriteExclusiveDoesNotReplaceExistingFile(t *testing.T) {
	path := filepath.Join(t.TempDir(), "existing.pem")
	if err := os.WriteFile(path, []byte("original"), 0o600); err != nil {
		t.Fatal(err)
	}
	err := writeExclusive(path, []byte("replacement"), 0o600)
	if !errors.Is(err, os.ErrExist) {
		t.Fatalf("writeExclusive() error = %v, want os.ErrExist", err)
	}
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if string(data) != "original" {
		t.Fatalf("file content = %q, want original", data)
	}
}

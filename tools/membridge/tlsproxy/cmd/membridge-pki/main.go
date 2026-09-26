package main

import (
	"bytes"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/pem"
	"errors"
	"flag"
	"fmt"
	"io"
	"math/big"
	"net"
	"os"
	"path/filepath"
	"strings"
	"time"
)

const (
	deviceDirectory         = "device"
	hostDirectory           = "host"
	offlineDirectory        = "offline"
	caCertFilename          = "host/ca-cert.pem"
	deviceCACert            = "device/ca-cert.pem"
	clientAllowlistFilename = "device/client-allowlist.txt"
	offlineCACert           = "offline/ca-cert.pem"
	caKeyFilename           = "offline/ca-key.pem"
	serverCertFilename      = "device/server-cert.pem"
	serverKeyFilename       = "device/server-key.pem"
	clientCertFilename      = "host/client-cert.pem"
	clientKeyFilename       = "host/client-key.pem"
	clientMetadataFilename  = "host/client-metadata.json"
	deviceTokenFilename     = "device/membridge.token"
	hostTokenFilename       = "host/membridge.token"
)

var errInvalidDNSName = errors.New("server name must be a valid DNS name")

type stringList []string

func (values *stringList) String() string {
	return strings.Join(*values, ",")
}

func (values *stringList) Set(value string) error {
	*values = append(*values, value)
	return nil
}

type config struct {
	outputDir  string
	serverName string
	serverIPs  []net.IP
}

type artifact struct {
	name string
	data []byte
	mode os.FileMode
}

func main() {
	os.Exit(run(os.Args[1:], os.Stdout, os.Stderr))
}

func run(args []string, stdout, stderr io.Writer) int {
	cfg, err := parseFlags(args, stderr)
	if errors.Is(err, flag.ErrHelp) {
		return 0
	}
	if err != nil {
		fmt.Fprintf(stderr, "membridge-pki: %v\n", err)
		return 2
	}

	if err := generate(cfg); err != nil {
		fmt.Fprintf(stderr, "membridge-pki: %v\n", err)
		return 1
	}

	fmt.Fprintf(stdout, "created MemBridge PKI in %s\n", cfg.outputDir)
	return 0
}

func parseFlags(args []string, stderr io.Writer) (config, error) {
	var outputDir string
	var serverName string
	var serverIPValues stringList

	flags := flag.NewFlagSet("membridge-pki", flag.ContinueOnError)
	flags.SetOutput(stderr)
	flags.StringVar(&outputDir, "output", "", "directory for the generated PEM files (required)")
	flags.StringVar(&serverName, "server-name", "", "DNS name in the server certificate (required)")
	flags.Var(&serverIPValues, "server-ip", "IP address in the server certificate; may be repeated")
	flags.Usage = func() {
		fmt.Fprintf(flags.Output(), "Usage: membridge-pki --output DIR --server-name NAME [--server-ip IP ...]\n\n")
		flags.PrintDefaults()
	}

	if err := flags.Parse(args); err != nil {
		return config{}, err
	}
	if flags.NArg() != 0 {
		return config{}, fmt.Errorf("unexpected positional argument %q", flags.Arg(0))
	}

	outputDir = strings.TrimSpace(outputDir)
	if outputDir == "" {
		return config{}, errors.New("--output is required")
	}
	serverName = strings.TrimSpace(serverName)
	if err := validateDNSName(serverName); err != nil {
		return config{}, fmt.Errorf("--server-name: %w", err)
	}

	serverIPs := make([]net.IP, 0, len(serverIPValues))
	for _, value := range serverIPValues {
		ip := net.ParseIP(strings.TrimSpace(value))
		if ip == nil {
			return config{}, fmt.Errorf("--server-ip %q is not a valid IP address", value)
		}
		if !containsIP(serverIPs, ip) {
			serverIPs = append(serverIPs, append(net.IP(nil), ip...))
		}
	}

	return config{
		outputDir:  filepath.Clean(outputDir),
		serverName: serverName,
		serverIPs:  serverIPs,
	}, nil
}

func validateDNSName(name string) error {
	if name == "" || len(name) > 253 || strings.HasSuffix(name, ".") ||
		net.ParseIP(name) != nil || strings.Trim(name, "0123456789.") == "" {
		return errInvalidDNSName
	}
	for _, label := range strings.Split(name, ".") {
		if len(label) == 0 || len(label) > 63 || label[0] == '-' || label[len(label)-1] == '-' {
			return errInvalidDNSName
		}
		for _, char := range label {
			if (char < 'a' || char > 'z') && (char < 'A' || char > 'Z') &&
				(char < '0' || char > '9') && char != '-' {
				return errInvalidDNSName
			}
		}
	}
	return nil
}

func containsIP(values []net.IP, candidate net.IP) bool {
	for _, value := range values {
		if value.Equal(candidate) {
			return true
		}
	}
	return false
}

func generate(cfg config) error {
	if err := validateOutputDirectory(cfg.outputDir); err != nil {
		return err
	}

	artifacts, err := createArtifacts(cfg, time.Now().UTC())
	if err != nil {
		return fmt.Errorf("generate certificates: %w", err)
	}
	defer func() {
		for index := range artifacts {
			clear(artifacts[index].data)
		}
	}()
	if err := ensureTargetsAbsent(cfg.outputDir, artifacts); err != nil {
		return err
	}

	if err := createSecureOutputDirectory(cfg.outputDir); err != nil {
		return err
	}
	createdDirectory := true
	createdSubdirectories := make([]string, 0, 3)
	for _, name := range []string{deviceDirectory, hostDirectory, offlineDirectory} {
		directory := filepath.Join(cfg.outputDir, name)
		if err := os.Mkdir(directory, 0o700); err != nil {
			for index := len(createdSubdirectories) - 1; index >= 0; index-- {
				_ = os.Remove(createdSubdirectories[index])
			}
			_ = os.Remove(cfg.outputDir)
			return fmt.Errorf("create %s directory: %w", name, err)
		}
		createdSubdirectories = append(createdSubdirectories, directory)
	}

	created := make([]string, 0, len(artifacts))
	for _, item := range artifacts {
		path := filepath.Join(cfg.outputDir, item.name)
		if err := writeExclusive(path, item.data, item.mode); err != nil {
			for index := len(created) - 1; index >= 0; index-- {
				_ = os.Remove(created[index])
			}
			for index := len(createdSubdirectories) - 1; index >= 0; index-- {
				_ = os.Remove(createdSubdirectories[index])
			}
			if createdDirectory {
				_ = os.Remove(cfg.outputDir)
			}
			return fmt.Errorf("write %s: %w", item.name, err)
		}
		created = append(created, path)
	}
	return nil
}

func validateOutputDirectory(outputDir string) error {
	info, err := os.Stat(outputDir)
	if err == nil {
		if !info.IsDir() {
			return fmt.Errorf("output path %q is not a directory", outputDir)
		}
		return fmt.Errorf("output directory %q must not already exist", outputDir)
	}
	if !errors.Is(err, os.ErrNotExist) {
		return fmt.Errorf("inspect output directory: %w", err)
	}

	parent := filepath.Dir(outputDir)
	parentInfo, err := os.Stat(parent)
	if err != nil {
		return fmt.Errorf("inspect output parent directory: %w", err)
	}
	if !parentInfo.IsDir() {
		return fmt.Errorf("output parent %q is not a directory", parent)
	}
	return nil
}

func ensureTargetsAbsent(outputDir string, artifacts []artifact) error {
	for _, item := range artifacts {
		path := filepath.Join(outputDir, item.name)
		_, err := os.Lstat(path)
		switch {
		case err == nil:
			return fmt.Errorf("refusing to overwrite existing file %q", path)
		case errors.Is(err, os.ErrNotExist):
			continue
		default:
			return fmt.Errorf("inspect %q: %w", path, err)
		}
	}
	return nil
}

func writeExclusive(path string, data []byte, mode os.FileMode) error {
	file, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_EXCL, mode)
	if err != nil {
		return err
	}
	removeOnFailure := true
	defer func() {
		if removeOnFailure {
			_ = file.Close()
			_ = os.Remove(path)
		}
	}()

	if _, err := io.Copy(file, bytes.NewReader(data)); err != nil {
		return err
	}
	if err := file.Sync(); err != nil {
		return err
	}
	if err := file.Chmod(mode); err != nil {
		return err
	}
	if err := file.Close(); err != nil {
		return err
	}
	removeOnFailure = false
	return nil
}

func createArtifacts(cfg config, now time.Time) ([]artifact, error) {
	token := make([]byte, 32)
	defer clear(token)
	if _, err := io.ReadFull(rand.Reader, token); err != nil {
		return nil, err
	}
	caPublic, caPrivate, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		return nil, err
	}
	serverPublic, serverPrivate, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		return nil, err
	}
	clientPublic, clientPrivate, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		return nil, err
	}

	caSerial, err := randomSerial()
	if err != nil {
		return nil, err
	}
	serverSerial, err := randomSerial()
	if err != nil {
		return nil, err
	}
	clientSerial, err := randomSerial()
	if err != nil {
		return nil, err
	}

	notBefore := now.Add(-5 * time.Minute)
	caTemplate := &x509.Certificate{
		SerialNumber: caSerial,
		Subject: pkix.Name{
			Organization: []string{"Neno MemBridge"},
			CommonName:   "MemBridge Local CA",
		},
		NotBefore:             notBefore,
		NotAfter:              now.AddDate(10, 0, 0),
		KeyUsage:              x509.KeyUsageDigitalSignature | x509.KeyUsageCertSign | x509.KeyUsageCRLSign,
		BasicConstraintsValid: true,
		IsCA:                  true,
		MaxPathLen:            0,
		MaxPathLenZero:        true,
	}
	caDER, err := x509.CreateCertificate(rand.Reader, caTemplate, caTemplate, caPublic, caPrivate)
	if err != nil {
		return nil, err
	}
	caCertificate, err := x509.ParseCertificate(caDER)
	if err != nil {
		return nil, err
	}

	serverTemplate := &x509.Certificate{
		SerialNumber: serverSerial,
		Subject: pkix.Name{
			Organization: []string{"Neno MemBridge"},
			CommonName:   cfg.serverName,
		},
		NotBefore:             notBefore,
		NotAfter:              now.AddDate(2, 0, 0),
		KeyUsage:              x509.KeyUsageDigitalSignature,
		ExtKeyUsage:           []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
		BasicConstraintsValid: true,
		DNSNames:              []string{cfg.serverName},
		IPAddresses:           cloneIPs(cfg.serverIPs),
	}
	serverDER, err := x509.CreateCertificate(rand.Reader, serverTemplate, caCertificate, serverPublic, caPrivate)
	if err != nil {
		return nil, err
	}

	clientNotAfter := now.AddDate(2, 0, 0)
	clientTemplate := &x509.Certificate{
		SerialNumber: clientSerial,
		Subject: pkix.Name{
			Organization: []string{"Neno MemBridge"},
			CommonName:   "membridge-client",
		},
		NotBefore:             notBefore,
		NotAfter:              clientNotAfter,
		KeyUsage:              x509.KeyUsageDigitalSignature,
		ExtKeyUsage:           []x509.ExtKeyUsage{x509.ExtKeyUsageClientAuth},
		BasicConstraintsValid: true,
	}
	clientDER, err := x509.CreateCertificate(rand.Reader, clientTemplate, caCertificate, clientPublic, caPrivate)
	if err != nil {
		return nil, err
	}

	caKeyPEM, err := marshalPrivateKey(caPrivate)
	if err != nil {
		return nil, err
	}
	serverKeyPEM, err := marshalPrivateKey(serverPrivate)
	if err != nil {
		return nil, err
	}
	clientKeyPEM, err := marshalPrivateKey(clientPrivate)
	if err != nil {
		return nil, err
	}

	clientFingerprint := sha256.Sum256(clientDER)
	clientAllowlist := []byte(fmt.Sprintf("%x\n", clientFingerprint))
	clientMetadata := []byte(fmt.Sprintf(
		"{\"schema\":1,\"fingerprint_sha256\":\"%x\",\"not_after_utc\":\"%s\"}\n",
		clientFingerprint,
		clientNotAfter.UTC().Format("2006-01-02T15:04:05Z"),
	))

	return []artifact{
		{name: caCertFilename, data: marshalCertificate(caDER), mode: 0o644},
		{name: deviceCACert, data: marshalCertificate(caDER), mode: 0o644},
		{name: clientAllowlistFilename, data: clientAllowlist, mode: 0o644},
		{name: offlineCACert, data: marshalCertificate(caDER), mode: 0o644},
		{name: caKeyFilename, data: caKeyPEM, mode: 0o600},
		{name: serverCertFilename, data: marshalCertificate(serverDER), mode: 0o644},
		{name: serverKeyFilename, data: serverKeyPEM, mode: 0o600},
		{name: clientCertFilename, data: marshalCertificate(clientDER), mode: 0o644},
		{name: clientKeyFilename, data: clientKeyPEM, mode: 0o600},
		{name: clientMetadataFilename, data: clientMetadata, mode: 0o644},
		{name: deviceTokenFilename, data: append([]byte(nil), token...), mode: 0o600},
		{name: hostTokenFilename, data: append([]byte(nil), token...), mode: 0o600},
	}, nil
}

func randomSerial() (*big.Int, error) {
	serialBytes := make([]byte, 20)
	for {
		if _, err := io.ReadFull(rand.Reader, serialBytes); err != nil {
			return nil, err
		}
		serialBytes[0] &= 0x7f
		serial := new(big.Int).SetBytes(serialBytes)
		if serial.Sign() > 0 {
			return serial, nil
		}
	}
}

func cloneIPs(values []net.IP) []net.IP {
	cloned := make([]net.IP, len(values))
	for index, value := range values {
		cloned[index] = append(net.IP(nil), value...)
	}
	return cloned
}

func marshalCertificate(der []byte) []byte {
	return pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: der})
}

func marshalPrivateKey(key ed25519.PrivateKey) ([]byte, error) {
	der, err := x509.MarshalPKCS8PrivateKey(key)
	if err != nil {
		return nil, err
	}
	return pem.EncodeToMemory(&pem.Block{Type: "PRIVATE KEY", Bytes: der}), nil
}

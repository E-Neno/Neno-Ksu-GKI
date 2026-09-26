package proxy

import (
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"encoding/hex"
	"fmt"
	"net"
	"path"
	"strconv"
	"strings"
	"time"
)

const (
	ALPN   = "membridge/1"
	ALPNV2 = "membridge/2"
)

var supportedALPNs = []string{ALPNV2, ALPN}

const maxAllowedClientCertificates = 64

type ClientFingerprintSet map[[sha256.Size]byte]struct{}

const (
	V2UpstreamNetwork = "unix"
	V2UpstreamAddress = "/dev/socket/membridge_v2"
	V2GatewayUID      = 2918
	V2ProxyUID        = 2919
)

const SoftAPCommitFile = "/data/vendor/membridge/softap.host-commit"

type Config struct {
	TLSConfig            *tls.Config
	UpstreamNetwork      string
	UpstreamAddress      string
	VerifyUpstream       func(net.Conn) error
	AllowedPeerIP        net.IP
	AllowedClients       ClientFingerprintSet
	RequiredCapabilities uint32
	OnAuthenticated      func() error
	HandshakeTimeout     time.Duration
	AuthTimeout          time.Duration
	DialTimeout          time.Duration
	IdleTimeout          time.Duration
	ShutdownTimeout      time.Duration
	MaxConnections       int
}

func (c Config) validate() error {
	if c.TLSConfig == nil {
		return fmt.Errorf("TLS config is required")
	}
	if c.TLSConfig.ClientAuth != tls.RequireAndVerifyClientCert ||
		c.TLSConfig.MinVersion != tls.VersionTLS13 ||
		c.TLSConfig.MaxVersion != tls.VersionTLS13 ||
		!equalStrings(c.TLSConfig.NextProtos, supportedALPNs) {
		return fmt.Errorf("TLS config must require verified client certificates, TLS 1.3, and ALPN %q", supportedALPNs)
	}
	if len(c.AllowedClients) == 0 || len(c.AllowedClients) > maxAllowedClientCertificates {
		return fmt.Errorf("one to %d allowed client certificate fingerprints are required",
			maxAllowedClientCertificates)
	}
	switch c.UpstreamNetwork {
	case "tcp":
		if err := ValidateNumericAddress(c.UpstreamAddress, true); err != nil {
			return fmt.Errorf("invalid TCP upstream address: %w", err)
		}
	case "unix":
		if !path.IsAbs(c.UpstreamAddress) || len(c.UpstreamAddress) >= 108 {
			return fmt.Errorf("Unix upstream must be an absolute path shorter than 108 bytes")
		}
		if c.VerifyUpstream == nil {
			return fmt.Errorf("Unix upstream requires peer credential verification")
		}
	default:
		return fmt.Errorf("upstream network must be tcp or unix")
	}
	if c.HandshakeTimeout <= 0 || c.AuthTimeout <= 0 || c.DialTimeout <= 0 ||
		c.IdleTimeout <= 0 ||
		c.ShutdownTimeout <= 0 {
		return fmt.Errorf("timeouts must be positive")
	}
	if c.MaxConnections != 1 {
		return fmt.Errorf("this protocol version supports exactly one TLS client")
	}
	if c.AllowedPeerIP != nil && (c.AllowedPeerIP.IsUnspecified() ||
		c.AllowedPeerIP.IsMulticast()) {
		return fmt.Errorf("allowed peer IP must be a unicast address")
	}
	return nil
}

func equalStrings(left, right []string) bool {
	if len(left) != len(right) {
		return false
	}
	for index := range left {
		if left[index] != right[index] {
			return false
		}
	}
	return true
}

func ParseClientAllowlist(data []byte) (ClientFingerprintSet, error) {
	if len(data) == 0 || data[len(data)-1] != '\n' {
		return nil, fmt.Errorf("client allowlist must be nonempty and end with LF")
	}
	lines := strings.Split(string(data[:len(data)-1]), "\n")
	if len(lines) > maxAllowedClientCertificates {
		return nil, fmt.Errorf("client allowlist exceeds %d entries",
			maxAllowedClientCertificates)
	}
	result := make(ClientFingerprintSet, len(lines))
	for index, line := range lines {
		if len(line) != sha256.Size*2 || line != strings.ToLower(line) {
			return nil, fmt.Errorf("client allowlist line %d must be 64 lowercase hex characters",
				index+1)
		}
		decoded, err := hex.DecodeString(line)
		if err != nil {
			return nil, fmt.Errorf("client allowlist line %d is not hexadecimal: %w",
				index+1, err)
		}
		var fingerprint [sha256.Size]byte
		copy(fingerprint[:], decoded)
		if _, exists := result[fingerprint]; exists {
			return nil, fmt.Errorf("client allowlist line %d is a duplicate", index+1)
		}
		result[fingerprint] = struct{}{}
	}
	return result, nil
}

func ValidateNumericAddress(address string, requireLoopback bool) error {
	host, portText, err := net.SplitHostPort(address)
	if err != nil {
		return err
	}
	ip := net.ParseIP(host)
	if ip == nil {
		return fmt.Errorf("host %q must be a numeric IP address", host)
	}
	if requireLoopback && !ip.IsLoopback() {
		return fmt.Errorf("host %q is not loopback", host)
	}
	if ip.IsUnspecified() || ip.IsMulticast() {
		return fmt.Errorf("host %q is not a unicast address", host)
	}
	port, err := strconv.Atoi(portText)
	if err != nil || port < 1 || port > 65535 {
		return fmt.Errorf("invalid port %q", portText)
	}
	return nil
}

// ValidateListenAddress keeps the production listener scoped to loopback or
// one explicitly selected private SoftAP interface.
func ValidateListenAddress(address string, allowInterface bool, interfaceName string) error {
	if !allowInterface {
		if interfaceName != "" {
			return fmt.Errorf("--interface requires --allow-interface-listen")
		}
		return ValidateNumericAddress(address, true)
	}
	if interfaceName == "" {
		return fmt.Errorf("--allow-interface-listen requires --interface")
	}
	if len(interfaceName) > 15 || strings.ContainsAny(interfaceName, " \t\r\n/") {
		return fmt.Errorf("invalid network interface name %q", interfaceName)
	}
	if err := ValidateNumericAddress(address, false); err != nil {
		return err
	}
	host, _, _ := net.SplitHostPort(address)
	ip := net.ParseIP(host)
	if ip.IsLoopback() {
		return fmt.Errorf("interface listener address must not be loopback")
	}
	if !ip.IsPrivate() && !ip.IsLinkLocalUnicast() {
		return fmt.Errorf("interface listener address must be private or link-local")
	}
	return nil
}

// ParsePeerIPFile validates the single-line peer file used by the SoftAP
// services. It deliberately shares the numeric/private checks with the CLI.
func ParsePeerIPFile(data []byte, requirePrivate bool) (net.IP, error) {
	value := strings.TrimSuffix(string(data), "\n")
	if strings.ContainsAny(value, "\r\n \t") || value == "" {
		return nil, fmt.Errorf("peer IP file must contain one numeric IPv4 address")
	}
	return ParseAllowedPeerIP(value, requirePrivate)
}

// ParseListenRuntime validates the root-owned listen= / interface= contract
// generated by productctl. Unknown or duplicate fields are rejected.
func ParseListenRuntime(data []byte) (string, string, error) {
	lines := strings.Split(strings.TrimSuffix(string(data), "\n"), "\n")
	listen, iface := "", ""
	for _, line := range lines {
		if line == "" || strings.Count(line, "=") != 1 {
			return "", "", fmt.Errorf("listen runtime contains malformed line")
		}
		parts := strings.SplitN(line, "=", 2)
		if parts[1] == "" || strings.ContainsAny(parts[1], "\r\n \t") {
			return "", "", fmt.Errorf("listen runtime contains malformed value")
		}
		switch parts[0] {
		case "listen":
			if listen != "" {
				return "", "", fmt.Errorf("listen runtime contains duplicate listen")
			}
			listen = parts[1]
		case "interface":
			if iface != "" {
				return "", "", fmt.Errorf("listen runtime contains duplicate interface")
			}
			iface = parts[1]
		default:
			return "", "", fmt.Errorf("listen runtime contains unknown field %q", parts[0])
		}
	}
	if iface == "" {
		return "", "", fmt.Errorf("listen runtime interface is required")
	}
	if err := ValidateListenAddress(listen, true, iface); err != nil {
		return "", "", err
	}
	return listen, iface, nil
}

// ValidateCommitFilePath limits authenticated-commit markers to the
// SoftAP-owned transaction path.
func ValidateCommitFilePath(value string) error {
	if value != "/data/vendor/membridge/softap.host-commit" {
		return fmt.Errorf("commit file path is outside the product allowlist")
	}
	return nil
}

func ParseAllowedPeerIP(value string, requirePrivate bool) (net.IP, error) {
	if value == "" {
		if requirePrivate {
			return nil, fmt.Errorf("interface mode requires --peer-ip")
		}
		return nil, nil
	}
	ip := net.ParseIP(value)
	if ip == nil || ip.IsUnspecified() || ip.IsMulticast() {
		return nil, fmt.Errorf("peer %q must be a numeric unicast IP address", value)
	}
	if requirePrivate {
		if ip.IsLoopback() || (!ip.IsPrivate() && !ip.IsLinkLocalUnicast()) {
			return nil, fmt.Errorf("interface peer IP must be private or link-local")
		}
	} else if !ip.IsLoopback() {
		return nil, fmt.Errorf("loopback mode only accepts a loopback peer IP")
	}
	return append(net.IP(nil), ip...), nil
}

func LoadTLSConfigPEM(clientCAPEM, certificatePEM, keyPEM []byte) (*tls.Config, error) {
	clientCAs := x509.NewCertPool()
	if !clientCAs.AppendCertsFromPEM(clientCAPEM) {
		return nil, fmt.Errorf("client CA file contains no certificates")
	}
	certificate, err := tls.X509KeyPair(certificatePEM, keyPEM)
	if err != nil {
		return nil, fmt.Errorf("load server certificate: %w", err)
	}
	return &tls.Config{
		Certificates:           []tls.Certificate{certificate},
		ClientAuth:             tls.RequireAndVerifyClientCert,
		ClientCAs:              clientCAs,
		MinVersion:             tls.VersionTLS13,
		MaxVersion:             tls.VersionTLS13,
		NextProtos:             append([]string(nil), supportedALPNs...),
		CurvePreferences:       []tls.CurveID{tls.X25519, tls.CurveP256},
		SessionTicketsDisabled: true,
	}, nil
}

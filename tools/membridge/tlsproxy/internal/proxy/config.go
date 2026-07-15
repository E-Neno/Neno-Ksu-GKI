package proxy

import (
	"crypto/tls"
	"crypto/x509"
	"fmt"
	"net"
	"path"
	"strconv"
	"strings"
	"time"
)

const ALPN = "membridge/1"

type Config struct {
	TLSConfig            *tls.Config
	UpstreamNetwork      string
	UpstreamAddress      string
	VerifyUpstream       func(net.Conn) error
	AllowedPeerIP        net.IP
	RequiredCapabilities uint32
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
		len(c.TLSConfig.NextProtos) != 1 || c.TLSConfig.NextProtos[0] != ALPN {
		return fmt.Errorf("TLS config must require verified client certificates, TLS 1.3, and ALPN %q", ALPN)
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

// ValidateListenAddress keeps the production listener scoped to one explicitly
// selected USB network interface. Loopback remains the default for bring-up.
func ValidateListenAddress(address string, allowNCM bool, interfaceName string) error {
	if !allowNCM {
		if interfaceName != "" {
			return fmt.Errorf("--interface requires --allow-ncm-listen")
		}
		return ValidateNumericAddress(address, true)
	}
	if interfaceName == "" {
		return fmt.Errorf("--allow-ncm-listen requires --interface")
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
		return fmt.Errorf("NCM listener address must not be loopback")
	}
	if !ip.IsPrivate() && !ip.IsLinkLocalUnicast() {
		return fmt.Errorf("NCM listener address must be private or link-local")
	}
	return nil
}

func ParseAllowedPeerIP(value string, requireNCM bool) (net.IP, error) {
	if value == "" {
		if requireNCM {
			return nil, fmt.Errorf("--allow-ncm-listen requires --peer-ip")
		}
		return nil, nil
	}
	ip := net.ParseIP(value)
	if ip == nil || ip.IsUnspecified() || ip.IsMulticast() {
		return nil, fmt.Errorf("peer %q must be a numeric unicast IP address", value)
	}
	if requireNCM {
		if ip.IsLoopback() || (!ip.IsPrivate() && !ip.IsLinkLocalUnicast()) {
			return nil, fmt.Errorf("NCM peer IP must be private or link-local")
		}
	} else if !ip.IsLoopback() {
		return nil, fmt.Errorf("loopback mode only accepts a loopback peer IP")
	}
	return append(net.IP(nil), ip...), nil
}

func ParseUpstream(value string) (string, string, error) {
	if !strings.HasPrefix(value, "unix:") {
		return "", "", fmt.Errorf("production upstream must use unix:PATH")
	}
	path := strings.TrimPrefix(value, "unix:")
	if !strings.HasPrefix(path, "/") || len(path) >= 108 {
		return "", "", fmt.Errorf("Unix upstream must be an absolute path shorter than 108 bytes")
	}
	return "unix", path, nil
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
		NextProtos:             []string{ALPN},
		CurvePreferences:       []tls.CurveID{tls.X25519, tls.CurveP256},
		SessionTicketsDisabled: true,
	}, nil
}

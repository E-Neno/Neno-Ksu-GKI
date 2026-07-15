package proxy

import (
	"crypto/tls"
	"testing"
	"time"
)

func TestValidateNumericAddress(t *testing.T) {
	t.Parallel()
	tests := []struct {
		name            string
		address         string
		requireLoopback bool
		wantError       bool
	}{
		{"ipv4 loopback", "127.0.0.1:27183", true, false},
		{"ipv6 loopback", "[::1]:27183", true, false},
		{"non-loopback listener", "192.168.42.2:27443", false, false},
		{"non-loopback upstream", "192.168.42.2:27183", true, true},
		{"hostname", "localhost:27183", true, true},
		{"zero port", "127.0.0.1:0", true, true},
		{"missing port", "127.0.0.1", true, true},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			err := ValidateNumericAddress(test.address, test.requireLoopback)
			if (err != nil) != test.wantError {
				t.Fatalf("ValidateNumericAddress(%q) error = %v", test.address, err)
			}
		})
	}
}

func TestValidateListenAddress(t *testing.T) {
	t.Parallel()
	tests := []struct {
		name          string
		address       string
		allowNCM      bool
		interfaceName string
		wantError     bool
	}{
		{"default loopback", "127.0.0.1:27443", false, "", false},
		{"interface without opt in", "127.0.0.1:27443", false, "usb0", true},
		{"NCM missing interface", "192.168.42.1:27443", true, "", true},
		{"NCM private address", "192.168.42.1:27443", true, "usb0", false},
		{"NCM link local address", "169.254.42.1:27443", true, "ncm0", false},
		{"NCM public address", "8.8.8.8:27443", true, "usb0", true},
		{"NCM wildcard address", "0.0.0.0:27443", true, "usb0", true},
		{"invalid interface", "192.168.42.1:27443", true, "usb/0", true},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			err := ValidateListenAddress(test.address, test.allowNCM, test.interfaceName)
			if (err != nil) != test.wantError {
				t.Fatalf("ValidateListenAddress() error = %v", err)
			}
		})
	}
}

func TestParseAllowedPeerIP(t *testing.T) {
	t.Parallel()
	tests := []struct {
		name       string
		value      string
		requireNCM bool
		wantError  bool
	}{
		{"optional loopback peer", "", false, false},
		{"explicit loopback peer", "127.0.0.1", false, false},
		{"NCM missing peer", "", true, true},
		{"NCM private peer", "192.168.42.2", true, false},
		{"NCM link-local peer", "169.254.42.2", true, false},
		{"NCM loopback peer", "127.0.0.1", true, true},
		{"NCM public peer", "8.8.8.8", true, true},
		{"hostname peer", "membridge.local", true, true},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			_, err := ParseAllowedPeerIP(test.value, test.requireNCM)
			if (err != nil) != test.wantError {
				t.Fatalf("ParseAllowedPeerIP(%q) error = %v", test.value, err)
			}
		})
	}
}

func TestConfigRequiresStrictMutualTLS(t *testing.T) {
	validTLS := &tls.Config{
		ClientAuth: tls.RequireAndVerifyClientCert,
		MinVersion: tls.VersionTLS13,
		MaxVersion: tls.VersionTLS13,
		NextProtos: []string{ALPN},
	}
	base := Config{
		TLSConfig:        validTLS,
		UpstreamNetwork:  "tcp",
		UpstreamAddress:  "127.0.0.1:27183",
		HandshakeTimeout: time.Second,
		AuthTimeout:      time.Second,
		DialTimeout:      time.Second,
		IdleTimeout:      time.Second,
		ShutdownTimeout:  time.Second,
		MaxConnections:   1,
	}
	if err := base.validate(); err != nil {
		t.Fatalf("valid config: %v", err)
	}

	tests := []struct {
		name   string
		mutate func(*tls.Config)
	}{
		{"unverified client certificate", func(c *tls.Config) { c.ClientAuth = tls.RequireAnyClientCert }},
		{"TLS 1.2 minimum", func(c *tls.Config) { c.MinVersion = tls.VersionTLS12 }},
		{"wrong ALPN", func(c *tls.Config) { c.NextProtos = []string{"wrong"} }},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			candidate := base
			candidate.TLSConfig = validTLS.Clone()
			test.mutate(candidate.TLSConfig)
			if err := candidate.validate(); err == nil {
				t.Fatal("insecure TLS config was accepted")
			}
		})
	}
}

func TestParseUpstream(t *testing.T) {
	t.Parallel()
	network, address, err := ParseUpstream("unix:/data/local/tmp/membridge-runtime/control.sock")
	if err != nil || network != "unix" || address != "/data/local/tmp/membridge-runtime/control.sock" {
		t.Fatalf("ParseUpstream(unix) = %q, %q, %v", network, address, err)
	}
	if _, _, err := ParseUpstream("127.0.0.1:27183"); err == nil {
		t.Fatal("TCP production upstream was accepted")
	}
}

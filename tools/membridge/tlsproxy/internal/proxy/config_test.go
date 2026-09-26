package proxy

import (
	"crypto/sha256"
	"crypto/tls"
	"strings"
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
		{"non-loopback listener", "10.0.0.2:27443", false, false},
		{"non-loopback upstream", "10.0.0.2:27183", true, true},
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
		name           string
		address        string
		allowInterface bool
		interfaceName  string
		wantError      bool
	}{
		{"default loopback", "127.0.0.1:27443", false, "", false},
		{"interface without opt in", "127.0.0.1:27443", false, "wlan-test", true},
		{"interface missing name", "10.0.0.1:27443", true, "", true},
		{"private interface address", "10.0.0.1:27443", true, "wlan-test", false},
		{"link local interface address", "169.254.42.1:27443", true, "wlan-test", false},
		{"public interface address", "8.8.8.8:27443", true, "wlan-test", true},
		{"wildcard interface address", "0.0.0.0:27443", true, "wlan-test", true},
		{"invalid interface", "10.0.0.1:27443", true, "wlan/test", true},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			err := ValidateListenAddress(test.address, test.allowInterface, test.interfaceName)
			if (err != nil) != test.wantError {
				t.Fatalf("ValidateListenAddress() error = %v", err)
			}
		})
	}
}

func TestParseAllowedPeerIP(t *testing.T) {
	t.Parallel()
	tests := []struct {
		name           string
		value          string
		requirePrivate bool
		wantError      bool
	}{
		{"optional loopback peer", "", false, false},
		{"explicit loopback peer", "127.0.0.1", false, false},
		{"interface missing peer", "", true, true},
		{"private peer", "10.0.0.2", true, false},
		{"link-local peer", "169.254.42.2", true, false},
		{"loopback peer", "127.0.0.1", true, true},
		{"public peer", "8.8.8.8", true, true},
		{"hostname peer", "membridge.local", true, true},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			_, err := ParseAllowedPeerIP(test.value, test.requirePrivate)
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
		NextProtos: append([]string(nil), supportedALPNs...),
	}
	base := Config{
		TLSConfig:        validTLS,
		UpstreamNetwork:  "tcp",
		UpstreamAddress:  "127.0.0.1:27183",
		AllowedClients:   ClientFingerprintSet{sha256.Sum256([]byte("client")): {}},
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

func TestParseClientAllowlist(t *testing.T) {
	t.Parallel()
	first := strings.Repeat("01", sha256.Size)
	second := strings.Repeat("ab", sha256.Size)
	parsed, err := ParseClientAllowlist([]byte(first + "\n" + second + "\n"))
	if err != nil || len(parsed) != 2 {
		t.Fatalf("ParseClientAllowlist() = %v, %v", parsed, err)
	}
	tests := []string{
		"",
		first,
		strings.ToUpper(second) + "\n",
		first + "\r\n",
		first + "\n\n",
		first + "\n" + first + "\n",
		strings.Repeat("gg", sha256.Size) + "\n",
	}
	for _, value := range tests {
		if _, err := ParseClientAllowlist([]byte(value)); err == nil {
			t.Fatalf("invalid allowlist %q was accepted", value)
		}
	}
}

func TestV2ProductionContract(t *testing.T) {
	t.Parallel()
	if V2UpstreamNetwork != "unix" || V2UpstreamAddress != "/dev/socket/membridge_v2" ||
		V2GatewayUID != 2918 || V2ProxyUID != 2919 {
		t.Fatalf("unexpected v2 production contract: %s:%s gateway=%d proxy=%d",
			V2UpstreamNetwork, V2UpstreamAddress, V2GatewayUID, V2ProxyUID)
	}
}

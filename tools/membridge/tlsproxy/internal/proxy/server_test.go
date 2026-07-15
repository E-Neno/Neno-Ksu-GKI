package proxy

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/binary"
	"encoding/pem"
	"io"
	"math/big"
	"net"
	"testing"
	"time"
)

func TestMutualTLSProxy(t *testing.T) {
	serverTLS, clientTLS := testTLSConfigs(t)
	upstream := startEchoServer(t)
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	server, err := NewServer(Config{
		TLSConfig:        serverTLS,
		UpstreamNetwork:  "tcp",
		UpstreamAddress:  upstream.Addr().String(),
		HandshakeTimeout: 2 * time.Second,
		AuthTimeout:      2 * time.Second,
		DialTimeout:      2 * time.Second,
		IdleTimeout:      2 * time.Second,
		ShutdownTimeout:  time.Second,
		MaxConnections:   1,
	}, nil)
	if err != nil {
		t.Fatal(err)
	}
	serveDone := make(chan error, 1)
	go func() { serveDone <- server.Serve(ctx, listener) }()

	client, err := tls.Dial("tcp", listener.Addr().String(), clientTLS)
	if err != nil {
		cancel()
		t.Fatal(err)
	}
	performTestAuthentication(t, client)
	payload := []byte("membridge mTLS round trip")
	request := makeTestFrame(commandPing, 43, payload, 0)
	if _, err := client.Write(request); err != nil {
		t.Fatal(err)
	}
	responseHeader := make([]byte, frameHeaderSize)
	if _, err := io.ReadFull(client, responseHeader); err != nil {
		t.Fatal(err)
	}
	responseSize := int(binary.BigEndian.Uint32(responseHeader[12:16]))
	responsePayload := make([]byte, responseSize)
	if _, err := io.ReadFull(client, responsePayload); err != nil {
		t.Fatal(err)
	}
	if binary.BigEndian.Uint16(responseHeader[6:8]) != commandPing ||
		binary.BigEndian.Uint32(responseHeader[8:12]) != 43 ||
		!bytes.Equal(responsePayload, payload) {
		t.Fatalf("unexpected response header=%x payload=%q", responseHeader, responsePayload)
	}
	if state := client.ConnectionState(); state.Version != tls.VersionTLS13 ||
		state.NegotiatedProtocol != ALPN {
		t.Fatalf("unexpected TLS state: version=%x ALPN=%q", state.Version,
			state.NegotiatedProtocol)
	}
	_ = client.Close()
	cancel()
	if err := <-serveDone; err != nil {
		t.Fatal(err)
	}
}

func TestMutualTLSRejectsMissingClientCertificate(t *testing.T) {
	serverTLS, clientTLS := testTLSConfigs(t)
	clientTLS.Certificates = nil
	upstream := startEchoServer(t)
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	server, err := NewServer(Config{
		TLSConfig:        serverTLS,
		UpstreamNetwork:  "tcp",
		UpstreamAddress:  upstream.Addr().String(),
		HandshakeTimeout: time.Second,
		AuthTimeout:      time.Second,
		DialTimeout:      time.Second,
		IdleTimeout:      time.Second,
		ShutdownTimeout:  time.Second,
		MaxConnections:   1,
	}, nil)
	if err != nil {
		t.Fatal(err)
	}
	serveDone := make(chan error, 1)
	go func() { serveDone <- server.Serve(ctx, listener) }()

	client, err := tls.Dial("tcp", listener.Addr().String(), clientTLS)
	if err == nil {
		_ = client.SetDeadline(time.Now().Add(time.Second))
		_, writeErr := client.Write([]byte("must fail"))
		var response [1]byte
		_, readErr := client.Read(response[:])
		err = writeErr
		if err == nil {
			err = readErr
		}
		_ = client.Close()
	}
	if err == nil {
		t.Fatal("TLS connection without a client certificate succeeded")
	}
	cancel()
	if err := <-serveDone; err != nil {
		t.Fatal(err)
	}
}

func TestVerifyUpstreamCapabilitiesRequiresSessionGate(t *testing.T) {
	t.Parallel()
	tests := []struct {
		name         string
		capabilities uint32
		wantError    bool
	}{
		{"all required capabilities", NCMRequiredCapabilities, false},
		{"missing session gate", NCMRequiredCapabilities &^ capabilitySessionGate, true},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			proxySide, daemonSide := net.Pipe()
			defer proxySide.Close()
			defer daemonSide.Close()
			go func() {
				header := make([]byte, frameHeaderSize)
				if _, err := io.ReadFull(daemonSide, header); err != nil {
					return
				}
				payload := make([]byte, 16)
				binary.BigEndian.PutUint32(payload[4:8], test.capabilities)
				response := makeTestFrame(commandInfo, 0, payload, 0)
				_, _ = daemonSide.Write(response)
			}()
			err := verifyUpstreamCapabilities(proxySide, NCMRequiredCapabilities)
			if (err != nil) != test.wantError {
				t.Fatalf("verifyUpstreamCapabilities() error = %v", err)
			}
		})
	}
}

func TestReadOnlyCommandAllowlist(t *testing.T) {
	t.Parallel()
	if err := validateClientRequest(commandBatchRead, 8+12, 0, 1); err != nil {
		t.Fatalf("BATCH_READ request was rejected: %v", err)
	}
	if err := validateClientRequest(5, 0, 0, 1); err == nil {
		t.Fatal("unknown command was accepted")
	}
	if err := validateClientRequest(commandAuth, 32, 0, 2); err == nil {
		t.Fatal("second AUTH command was accepted")
	}
}

func startEchoServer(t *testing.T) net.Listener {
	t.Helper()
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = listener.Close() })
	go func() {
		for {
			connection, err := listener.Accept()
			if err != nil {
				return
			}
			go func() {
				defer connection.Close()
				for {
					header := make([]byte, frameHeaderSize)
					if _, err := io.ReadFull(connection, header); err != nil {
						return
					}
					size := int(binary.BigEndian.Uint32(header[12:16]))
					payload := make([]byte, size)
					if _, err := io.ReadFull(connection, payload); err != nil {
						return
					}
					binary.BigEndian.PutUint32(header[16:20], 0)
					if binary.BigEndian.Uint16(header[6:8]) == commandAuth {
						binary.BigEndian.PutUint32(header[12:16], 0)
						payload = nil
					}
					if _, err := connection.Write(append(header, payload...)); err != nil {
						return
					}
				}
			}()
		}
	}()
	return listener
}

func makeTestFrame(command uint16, requestID uint32, payload []byte, status int32) []byte {
	header := make([]byte, frameHeaderSize)
	copy(header, "MBR1")
	binary.BigEndian.PutUint16(header[4:6], 1)
	binary.BigEndian.PutUint16(header[6:8], command)
	binary.BigEndian.PutUint32(header[8:12], requestID)
	binary.BigEndian.PutUint32(header[12:16], uint32(len(payload)))
	binary.BigEndian.PutUint32(header[16:20], uint32(status))
	return append(header, payload...)
}

func performTestAuthentication(t *testing.T, connection net.Conn) {
	t.Helper()
	header := make([]byte, 20)
	copy(header, "MBR1")
	binary.BigEndian.PutUint16(header[4:6], 1)
	binary.BigEndian.PutUint16(header[6:8], 1)
	binary.BigEndian.PutUint32(header[8:12], 42)
	binary.BigEndian.PutUint32(header[12:16], 32)
	request := append(header, make([]byte, 32)...)
	if _, err := connection.Write(request); err != nil {
		t.Fatal(err)
	}
	response := make([]byte, 20)
	if _, err := io.ReadFull(connection, response); err != nil {
		t.Fatal(err)
	}
	if binary.BigEndian.Uint32(response[8:12]) != 42 ||
		binary.BigEndian.Uint32(response[16:20]) != 0 {
		t.Fatalf("invalid AUTH response: %x", response)
	}
}

func testTLSConfigs(t *testing.T) (*tls.Config, *tls.Config) {
	t.Helper()
	caCertificate, caKey, _ := createCertificate(t, nil, nil, x509.Certificate{
		SerialNumber:          big.NewInt(1),
		Subject:               pkix.Name{CommonName: "membridge test CA"},
		NotBefore:             time.Now().Add(-time.Hour),
		NotAfter:              time.Now().Add(time.Hour),
		IsCA:                  true,
		BasicConstraintsValid: true,
		KeyUsage:              x509.KeyUsageCertSign,
	})
	_, serverKey, serverDER := createCertificate(t, caCertificate,
		caKey, x509.Certificate{
			SerialNumber: big.NewInt(2),
			Subject:      pkix.Name{CommonName: "membridge test server"},
			NotBefore:    time.Now().Add(-time.Hour),
			NotAfter:     time.Now().Add(time.Hour),
			KeyUsage:     x509.KeyUsageDigitalSignature,
			ExtKeyUsage:  []x509.ExtKeyUsage{x509.ExtKeyUsageServerAuth},
			IPAddresses:  []net.IP{net.ParseIP("127.0.0.1")},
		})
	_, clientKey, clientDER := createCertificate(t, caCertificate, caKey,
		x509.Certificate{
			SerialNumber: big.NewInt(3),
			Subject:      pkix.Name{CommonName: "membridge test client"},
			NotBefore:    time.Now().Add(-time.Hour),
			NotAfter:     time.Now().Add(time.Hour),
			KeyUsage:     x509.KeyUsageDigitalSignature,
			ExtKeyUsage:  []x509.ExtKeyUsage{x509.ExtKeyUsageClientAuth},
		})

	roots := x509.NewCertPool()
	roots.AddCert(caCertificate)
	serverPair := tlsKeyPair(t, serverDER, serverKey)
	clientPair := tlsKeyPair(t, clientDER, clientKey)
	return &tls.Config{
			Certificates:           []tls.Certificate{serverPair},
			ClientAuth:             tls.RequireAndVerifyClientCert,
			ClientCAs:              roots,
			MinVersion:             tls.VersionTLS13,
			MaxVersion:             tls.VersionTLS13,
			NextProtos:             []string{ALPN},
			SessionTicketsDisabled: true,
		}, &tls.Config{
			Certificates: []tls.Certificate{clientPair},
			RootCAs:      roots,
			ServerName:   "127.0.0.1",
			MinVersion:   tls.VersionTLS13,
			MaxVersion:   tls.VersionTLS13,
			NextProtos:   []string{ALPN},
		}
}

func createCertificate(t *testing.T, parent *x509.Certificate,
	parentKey ed25519.PrivateKey, template x509.Certificate) (*x509.Certificate,
	ed25519.PrivateKey, []byte) {
	t.Helper()
	publicKey, privateKey, err := ed25519.GenerateKey(rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	if parent == nil {
		parent = &template
		parentKey = privateKey
	}
	der, err := x509.CreateCertificate(rand.Reader, &template, parent, publicKey,
		parentKey)
	if err != nil {
		t.Fatal(err)
	}
	certificate, err := x509.ParseCertificate(der)
	if err != nil {
		t.Fatal(err)
	}
	return certificate, privateKey, der
}

func tlsKeyPair(t *testing.T, certificateDER []byte,
	privateKey ed25519.PrivateKey) tls.Certificate {
	t.Helper()
	privateDER, err := x509.MarshalPKCS8PrivateKey(privateKey)
	if err != nil {
		t.Fatal(err)
	}
	pair, err := tls.X509KeyPair(
		pem.EncodeToMemory(&pem.Block{Type: "CERTIFICATE", Bytes: certificateDER}),
		pem.EncodeToMemory(&pem.Block{Type: "PRIVATE KEY", Bytes: privateDER}),
	)
	if err != nil {
		t.Fatal(err)
	}
	return pair
}

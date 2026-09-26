package proxy

import (
	"bytes"
	"context"
	"crypto/ed25519"
	"crypto/rand"
	"crypto/sha256"
	"crypto/tls"
	"crypto/x509"
	"crypto/x509/pkix"
	"encoding/binary"
	"encoding/pem"
	"fmt"
	"io"
	"math/big"
	"net"
	"testing"
	"time"
)

func TestMutualTLSProxy(t *testing.T) {
	serverTLS, clientTLS, clientFingerprint := testTLSConfigs(t)
	upstream := startEchoServer(t)
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	server, err := NewServer(Config{
		TLSConfig:            serverTLS,
		UpstreamNetwork:      "tcp",
		UpstreamAddress:      upstream.Addr().String(),
		AllowedClients:       ClientFingerprintSet{clientFingerprint: {}},
		RequiredCapabilities: V2RequiredCapabilities,
		HandshakeTimeout:     2 * time.Second,
		AuthTimeout:          2 * time.Second,
		DialTimeout:          2 * time.Second,
		IdleTimeout:          2 * time.Second,
		ShutdownTimeout:      time.Second,
		MaxConnections:       1,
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

func TestMutualTLSProxyProtocolV2(t *testing.T) {
	serverTLS, clientTLS, clientFingerprint := testTLSConfigs(t)
	clientTLS.NextProtos = []string{ALPNV2}
	upstream := startEchoServer(t)
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	server, err := NewServer(Config{
		TLSConfig:            serverTLS,
		UpstreamNetwork:      "tcp",
		UpstreamAddress:      upstream.Addr().String(),
		AllowedClients:       ClientFingerprintSet{clientFingerprint: {}},
		RequiredCapabilities: V2RequiredCapabilities,
		HandshakeTimeout:     2 * time.Second,
		AuthTimeout:          2 * time.Second,
		DialTimeout:          2 * time.Second,
		IdleTimeout:          2 * time.Second,
		ShutdownTimeout:      time.Second,
		MaxConnections:       1,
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
	performTestAuthenticationVersion(t, client, protocolVersion2)
	if _, err := client.Write(makeTestFrameVersion(protocolVersion2, commandInfo,
		44, nil, 0)); err != nil {
		t.Fatal(err)
	}
	infoResponse := make([]byte, frameHeaderSize+32)
	if _, err := io.ReadFull(client, infoResponse); err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(infoResponse[frameHeaderSize:], makeProtocolV2Info()) {
		t.Fatalf("unexpected protocol v2 INFO: %x", infoResponse)
	}
	payload := []byte("protocol v2 ping")
	if _, err := client.Write(makeTestFrameVersion(protocolVersion2, commandPing,
		43, payload, 0)); err != nil {
		t.Fatal(err)
	}
	response := make([]byte, frameHeaderSize+len(payload))
	if _, err := io.ReadFull(client, response); err != nil {
		t.Fatal(err)
	}
	if binary.BigEndian.Uint16(response[4:6]) != protocolVersion2 ||
		binary.BigEndian.Uint16(response[6:8]) != commandPing ||
		!bytes.Equal(response[frameHeaderSize:], payload) {
		t.Fatalf("unexpected protocol v2 response: %x", response)
	}
	if state := client.ConnectionState(); state.NegotiatedProtocol != ALPNV2 {
		t.Fatalf("unexpected ALPN: %q", state.NegotiatedProtocol)
	}
	_ = client.Close()
	cancel()
	if err := <-serveDone; err != nil {
		t.Fatal(err)
	}
}

func TestAuthenticatedCommitRunsOnlyAfterAUTH(t *testing.T) {
	serverTLS, clientTLS, clientFingerprint := testTLSConfigs(t)
	clientTLS.NextProtos = []string{ALPNV2}
	upstream := startEchoServer(t)
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	committed := make(chan struct{}, 1)
	server, err := NewServer(Config{
		TLSConfig:            serverTLS,
		UpstreamNetwork:      "tcp",
		UpstreamAddress:      upstream.Addr().String(),
		AllowedClients:       ClientFingerprintSet{clientFingerprint: {}},
		RequiredCapabilities: V2RequiredCapabilities,
		OnAuthenticated: func() error {
			committed <- struct{}{}
			return nil
		},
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
	select {
	case <-committed:
		t.Fatal("TLS handshake committed SoftAP before AUTH")
	case <-time.After(100 * time.Millisecond):
	}
	performTestAuthenticationVersion(t, client, protocolVersion2)
	select {
	case <-committed:
	case <-time.After(time.Second):
		t.Fatal("successful AUTH did not commit SoftAP")
	}
	_ = client.Close()
	cancel()
	if err := <-serveDone; err != nil {
		t.Fatal(err)
	}
}

func TestAuthenticatedCommitFailureDoesNotReturnAUTHSuccess(t *testing.T) {
	serverTLS, clientTLS, clientFingerprint := testTLSConfigs(t)
	clientTLS.NextProtos = []string{ALPNV2}
	upstream := startEchoServer(t)
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	server, err := NewServer(Config{
		TLSConfig:            serverTLS,
		UpstreamNetwork:      "tcp",
		UpstreamAddress:      upstream.Addr().String(),
		AllowedClients:       ClientFingerprintSet{clientFingerprint: {}},
		RequiredCapabilities: V2RequiredCapabilities,
		OnAuthenticated: func() error {
			return fmt.Errorf("injected commit failure")
		},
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
	header := make([]byte, frameHeaderSize)
	copy(header, "MBR1")
	binary.BigEndian.PutUint16(header[4:6], protocolVersion2)
	binary.BigEndian.PutUint16(header[6:8], commandAuth)
	binary.BigEndian.PutUint32(header[8:12], 42)
	binary.BigEndian.PutUint32(header[12:16], 32)
	if _, err := client.Write(append(header, make([]byte, 32)...)); err != nil {
		t.Fatal(err)
	}
	response := make([]byte, frameHeaderSize)
	if _, err := io.ReadFull(client, response); err != nil {
		t.Fatal(err)
	}
	if int32(binary.BigEndian.Uint32(response[16:20])) == 0 {
		t.Fatalf("commit failure returned AUTH success: %x", response)
	}
	_ = client.Close()
	cancel()
	if err := <-serveDone; err != nil {
		t.Fatal(err)
	}
}

func TestMutualTLSRejectsMissingClientCertificate(t *testing.T) {
	serverTLS, clientTLS, clientFingerprint := testTLSConfigs(t)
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
		AllowedClients:   ClientFingerprintSet{clientFingerprint: {}},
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

func TestMutualTLSRejectsClientOutsideAllowlist(t *testing.T) {
	serverTLS, clientTLS, _ := testTLSConfigs(t)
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
		AllowedClients:   ClientFingerprintSet{sha256.Sum256([]byte("other client")): {}},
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
		_, writeErr := client.Write(makeTestFrame(commandAuth, 42, make([]byte, 32), 0))
		var response [1]byte
		_, readErr := client.Read(response[:])
		if writeErr == nil && readErr == nil {
			t.Fatal("allowlist-rejected client exchanged application data")
		}
		_ = client.Close()
	}
	cancel()
	if err := <-serveDone; err != nil {
		t.Fatal(err)
	}
}

func TestVerifyUpstreamInfoRequiresExactProtocolV1Contract(t *testing.T) {
	t.Parallel()
	tests := []struct {
		name      string
		mutate    func([]byte)
		wantError bool
	}{
		{"exact contract", func([]byte) {}, false},
		{"missing local-only", func(payload []byte) {
			binary.BigEndian.PutUint32(payload[4:8], V2RequiredCapabilities&^capabilityLocalOnly)
		}, true},
		{"missing session gate", func(payload []byte) {
			binary.BigEndian.PutUint32(payload[4:8], V2RequiredCapabilities&^capabilitySessionGate)
		}, true},
		{"unknown capability", func(payload []byte) {
			binary.BigEndian.PutUint32(payload[4:8], V2RequiredCapabilities|(1<<31))
		}, true},
		{"wrong gateway API", func(payload []byte) {
			binary.BigEndian.PutUint16(payload[0:2], 1)
		}, true},
		{"wrong protocol", func(payload []byte) {
			binary.BigEndian.PutUint16(payload[2:4], 2)
		}, true},
		{"wrong max batch", func(payload []byte) {
			binary.BigEndian.PutUint16(payload[8:10], v2MaxBatch-1)
		}, true},
		{"wrong max read", func(payload []byte) {
			binary.BigEndian.PutUint16(payload[10:12], v2MaxReadSize-1)
		}, true},
		{"unexpected port", func(payload []byte) {
			binary.BigEndian.PutUint16(payload[12:14], 27443)
		}, true},
		{"nonzero reserved", func(payload []byte) {
			binary.BigEndian.PutUint16(payload[14:16], 1)
		}, true},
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
				binary.BigEndian.PutUint16(payload[0:2], v1GatewayAPIVersion)
				binary.BigEndian.PutUint16(payload[2:4], 1)
				binary.BigEndian.PutUint32(payload[4:8], V2RequiredCapabilities)
				binary.BigEndian.PutUint16(payload[8:10], v2MaxBatch)
				binary.BigEndian.PutUint16(payload[10:12], v2MaxReadSize)
				test.mutate(payload)
				response := makeTestFrame(commandInfo, 0, payload, 0)
				_, _ = daemonSide.Write(response)
			}()
			err := verifyUpstreamInfo(proxySide, protocolVersion1,
				V2RequiredCapabilities)
			if (err != nil) != test.wantError {
				t.Fatalf("verifyUpstreamInfo() error = %v", err)
			}
		})
	}
}

func TestReadOnlyCommandAllowlist(t *testing.T) {
	t.Parallel()
	if err := validateClientRequest(protocolVersion1, commandBatchRead, 8+12, 0, 1); err != nil {
		t.Fatalf("BATCH_READ request was rejected: %v", err)
	}
	if err := validateClientRequest(protocolVersion1, 5, 0, 0, 1); err == nil {
		t.Fatal("unknown command was accepted")
	}
	if err := validateClientRequest(protocolVersion1, commandAuth, 32, 0, 2); err == nil {
		t.Fatal("second AUTH command was accepted")
	}
}

func TestProtocolV2RequestValidation(t *testing.T) {
	t.Parallel()
	headerCases := []struct {
		command uint16
		size    int
	}{
		{commandPing, 8},
		{commandInfo, 0},
		{commandTargetOpen, 16},
		{commandTargetClose, 8},
		{commandTargetBatchRead, 28},
		{commandProcessFind, v2ProcessNameSize},
		{commandTargetMaps, 24},
		{commandHWBPAdd, 32},
		{commandHWBPAddCapture, v2CaptureAddBase + v2CaptureDescriptorSize},
		{commandHWBPEnable, 8},
		{commandHWBPDisable, 8},
		{commandHWBPClear, 8},
		{commandHWBPGetHits, 24},
		{commandSWSampleAdd, 48},
		{commandSWSampleEnable, 8},
		{commandSWSampleDisable, 8},
		{commandSWSampleClear, 8},
		{commandSWSampleGet, 24},
		{commandSessionReset, 0},
		{commandSnapshotSubscribe, 24},
		{commandSnapshotUpdate, 24},
		{commandSnapshotRead, 24},
		{commandSnapshotUnsubscribe, 16},
	}
	for _, test := range headerCases {
		if err := validateClientRequest(protocolVersion2, test.command, test.size, 0, 7); err != nil {
			t.Fatalf("command %#x header rejected: %v", test.command, err)
		}
	}
	if err := validateClientRequest(protocolVersion2, commandBatchRead, 20, 0, 7); err == nil {
		t.Fatal("legacy BATCH_READ was accepted in protocol version 2")
	}
	if err := validateClientRequest(protocolVersion1, commandTargetOpen, 16, 0, 7); err == nil {
		t.Fatal("TARGET_OPEN was accepted in protocol version 1")
	}
	if err := validateClientRequest(protocolVersion2, 0x99, 0, 0, 7); err == nil {
		t.Fatal("unknown protocol version 2 command was accepted")
	}

	targetOpen := make([]byte, 16)
	binary.BigEndian.PutUint32(targetOpen[0:4], 123)
	binary.BigEndian.PutUint64(targetOpen[8:16], 456)
	if _, err := validateClientPayload(protocolVersion2, commandTargetOpen, targetOpen); err != nil {
		t.Fatalf("valid TARGET_OPEN payload rejected: %v", err)
	}
	processFind := processFindName()
	processMetadata, err := validateClientPayload(protocolVersion2, commandProcessFind, processFind)
	if err != nil || !bytes.Equal(processMetadata.processName, processFind) {
		t.Fatalf("valid PROCESS_FIND payload rejected: %#v %v", processMetadata, err)
	}
	targetMaps := make([]byte, 24)
	binary.BigEndian.PutUint64(targetMaps[0:8], 11)
	binary.BigEndian.PutUint16(targetMaps[16:18], 1)
	mapMetadata, err := validateClientPayload(protocolVersion2, commandTargetMaps, targetMaps)
	if err != nil || mapMetadata.targetHandle != 11 || mapMetadata.mapCapacity != 1 {
		t.Fatalf("valid TARGET_MAPS payload rejected: %#v %v", mapMetadata, err)
	}
	targetBatch := make([]byte, 28)
	binary.BigEndian.PutUint64(targetBatch[0:8], 11)
	binary.BigEndian.PutUint16(targetBatch[8:10], 1)
	binary.BigEndian.PutUint64(targetBatch[16:24], 0x400000)
	binary.BigEndian.PutUint16(targetBatch[24:26], 4)
	metadata, err := validateClientPayload(protocolVersion2, commandTargetBatchRead,
		targetBatch)
	if err != nil || len(metadata.batchSizes) != 1 || metadata.batchSizes[0] != 4 {
		t.Fatalf("valid TARGET_BATCH_READ payload rejected: %#v %v", metadata, err)
	}
	snapshotControl := make([]byte, 24)
	binary.BigEndian.PutUint64(snapshotControl[0:8], 11)
	binary.BigEndian.PutUint16(snapshotControl[8:10], 1)
	binary.BigEndian.PutUint16(snapshotControl[10:12], v2SnapshotVersion)
	binary.BigEndian.PutUint64(snapshotControl[12:20], 0x400000)
	binary.BigEndian.PutUint16(snapshotControl[20:22], 4)
	metadata, err = validateClientPayload(protocolVersion2, commandSnapshotSubscribe,
		snapshotControl)
	if err != nil || metadata.snapshotStream != 11 {
		t.Fatalf("valid SNAPSHOT_SUBSCRIBE payload rejected: %#v %v", metadata, err)
	}
	binary.BigEndian.PutUint16(snapshotControl[10:12], v2SnapshotVersion+1)
	if _, err := validateClientPayload(protocolVersion2, commandSnapshotSubscribe,
		snapshotControl); err == nil {
		t.Fatal("unknown SNAPSHOT_SUBSCRIBE version was accepted")
	}
	binary.BigEndian.PutUint16(snapshotControl[10:12], v2SnapshotVersion)
	snapshotRead := make([]byte, 24)
	binary.BigEndian.PutUint64(snapshotRead[0:8], 11)
	binary.BigEndian.PutUint64(snapshotRead[8:16], 8)
	binary.BigEndian.PutUint16(snapshotRead[16:18], v2MaxWaitMS)
	binary.BigEndian.PutUint16(snapshotRead[18:20], 1)
	binary.BigEndian.PutUint32(snapshotRead[20:24], v2SnapshotVersion)
	metadata, err = validateClientPayload(protocolVersion2, commandSnapshotRead, snapshotRead)
	if err != nil || metadata.snapshotStream != 11 || metadata.snapshotAfter != 8 ||
		metadata.snapshotCapacity != 1 {
		t.Fatalf("valid SNAPSHOT_READ payload rejected: %#v %v", metadata, err)
	}
	binary.BigEndian.PutUint16(snapshotRead[16:18], v2MaxWaitMS+1)
	if _, err := validateClientPayload(protocolVersion2, commandSnapshotRead, snapshotRead); err == nil {
		t.Fatal("excessive SNAPSHOT_READ wait was accepted")
	}
	add := make([]byte, 32)
	binary.BigEndian.PutUint64(add[0:8], 11)
	binary.BigEndian.PutUint32(add[8:12], 123)
	binary.BigEndian.PutUint32(add[12:16], 2)
	binary.BigEndian.PutUint64(add[16:24], 0x400000)
	binary.BigEndian.PutUint32(add[24:28], 8)
	if _, err := validateClientPayload(protocolVersion2, commandHWBPAdd, add); err != nil {
		t.Fatalf("valid HWBP_ADD payload rejected: %v", err)
	}
	captureAdd := make([]byte, v2CaptureAddBase+2*v2CaptureDescriptorSize)
	copy(captureAdd, add)
	binary.BigEndian.PutUint16(captureAdd[32:34], v2CaptureVersion)
	binary.BigEndian.PutUint16(captureAdd[34:36], 2)
	binary.BigEndian.PutUint16(captureAdd[36:38], 12)
	binary.BigEndian.PutUint16(captureAdd[40:42], 1)
	binary.BigEndian.PutUint16(captureAdd[44:46], 4)
	binary.BigEndian.PutUint64(captureAdd[48:56], 0x500000)
	binary.BigEndian.PutUint16(captureAdd[64:66], 2)
	binary.BigEndian.PutUint16(captureAdd[66:68], 31)
	binary.BigEndian.PutUint16(captureAdd[68:70], 8)
	binary.BigEndian.PutUint64(captureAdd[80:88], ^uint64(15))
	if _, err := validateClientPayload(protocolVersion2, commandHWBPAddCapture,
		captureAdd); err != nil {
		t.Fatalf("valid HWBP_ADD_CAPTURE payload rejected: %v", err)
	}
	binary.BigEndian.PutUint16(captureAdd[36:38], 11)
	if _, err := validateClientPayload(protocolVersion2, commandHWBPAddCapture,
		captureAdd); err == nil {
		t.Fatal("capture data-size mismatch was accepted")
	}
	getHits := make([]byte, 24)
	binary.BigEndian.PutUint64(getHits[0:8], 22)
	binary.BigEndian.PutUint64(getHits[8:16], 8)
	binary.BigEndian.PutUint16(getHits[16:18], v2MaxHits)
	binary.BigEndian.PutUint16(getHits[18:20], v2MaxWaitMS)
	if _, err := validateClientPayload(protocolVersion2, commandHWBPGetHits, getHits); err != nil {
		t.Fatalf("valid HWBP_GET_HITS payload rejected: %v", err)
	}
	binary.BigEndian.PutUint16(getHits[18:20], v2MaxWaitMS+1)
	if _, err := validateClientPayload(protocolVersion2, commandHWBPGetHits, getHits); err == nil {
		t.Fatal("excessive HWBP_GET_HITS wait was accepted")
	}
}

func TestProtocolV2SoftwareSamplerRequestValidation(t *testing.T) {
	t.Parallel()
	add := make([]byte, 48)
	binary.BigEndian.PutUint64(add[0:8], 11)
	binary.BigEndian.PutUint32(add[8:12], 123)
	binary.BigEndian.PutUint64(add[16:24], v2SamplePeriodMinNS)
	metadata, err := validateClientPayload(protocolVersion2, commandSWSampleAdd, add)
	if err != nil || metadata.targetHandle != 11 {
		t.Fatalf("valid unfiltered SW_SAMPLE_ADD rejected: %#v %v", metadata, err)
	}
	binary.BigEndian.PutUint64(add[24:32], 0x400000)
	binary.BigEndian.PutUint64(add[32:40], 0x401000)
	binary.BigEndian.PutUint32(add[40:44], v2SampleConfigPCFilter)
	if _, err := validateClientPayload(protocolVersion2, commandSWSampleAdd, add); err != nil {
		t.Fatalf("valid filtered SW_SAMPLE_ADD rejected: %v", err)
	}
	binary.BigEndian.PutUint64(add[32:40], 0x400000)
	if _, err := validateClientPayload(protocolVersion2, commandSWSampleAdd, add); err == nil {
		t.Fatal("empty SW_SAMPLE_ADD PC range was accepted")
	}
	binary.BigEndian.PutUint64(add[32:40], 0x401000)
	binary.BigEndian.PutUint32(add[40:44], 0)
	if _, err := validateClientPayload(protocolVersion2, commandSWSampleAdd, add); err == nil {
		t.Fatal("SW_SAMPLE_ADD range without filter flag was accepted")
	}
	binary.BigEndian.PutUint64(add[24:32], 0)
	binary.BigEndian.PutUint64(add[32:40], 0)
	binary.BigEndian.PutUint64(add[16:24], v2SamplePeriodMinNS-1)
	if _, err := validateClientPayload(protocolVersion2, commandSWSampleAdd, add); err == nil {
		t.Fatal("too-short SW_SAMPLE_ADD period was accepted")
	}

	control := make([]byte, 8)
	if _, err := validateClientPayload(protocolVersion2, commandSWSampleEnable, control); err == nil {
		t.Fatal("zero SW_SAMPLE_ENABLE handle was accepted")
	}
	if _, err := validateClientPayload(protocolVersion2, commandSWSampleClear, control); err != nil {
		t.Fatalf("clear-all SW_SAMPLE_CLEAR rejected: %v", err)
	}
	binary.BigEndian.PutUint64(control, 22)
	if _, err := validateClientPayload(protocolVersion2, commandSWSampleDisable, control); err != nil {
		t.Fatalf("valid SW_SAMPLE_DISABLE rejected: %v", err)
	}

	get := make([]byte, 24)
	binary.BigEndian.PutUint64(get[0:8], 22)
	binary.BigEndian.PutUint64(get[8:16], 8)
	binary.BigEndian.PutUint16(get[16:18], v2MaxHits)
	binary.BigEndian.PutUint16(get[18:20], v2MaxWaitMS)
	metadata, err = validateClientPayload(protocolVersion2, commandSWSampleGet, get)
	if err != nil || metadata.samplerHandle != 22 || metadata.afterSequence != 8 ||
		metadata.hitCapacity != v2MaxHits {
		t.Fatalf("valid SW_SAMPLE_GET rejected: %#v %v", metadata, err)
	}
	binary.BigEndian.PutUint16(get[18:20], v2MaxWaitMS+1)
	if _, err := validateClientPayload(protocolVersion2, commandSWSampleGet, get); err == nil {
		t.Fatal("excessive SW_SAMPLE_GET wait was accepted")
	}
}

func TestProtocolV2ObserverRequestValidation(t *testing.T) {
	t.Parallel()
	add := make([]byte, 64)
	binary.BigEndian.PutUint64(add[0:8], 11)
	binary.BigEndian.PutUint32(add[8:12], 456)
	binary.BigEndian.PutUint32(add[12:16], v2ObserverTidFilter|v2ObserverConfiguredRange)
	binary.BigEndian.PutUint64(add[16:24], 0x400000)
	binary.BigEndian.PutUint64(add[24:32], 0x401000)
	metadata, err := validateClientPayload(protocolVersion2, commandObserverAdd, add)
	if err != nil || metadata.targetHandle != 11 {
		t.Fatalf("valid OBSERVER_ADD rejected: %#v %v", metadata, err)
	}
	binary.BigEndian.PutUint64(add[24:32], 0x400000)
	if _, err := validateClientPayload(protocolVersion2, commandObserverAdd, add); err == nil {
		t.Fatal("empty observer configured range was accepted")
	}

	control := make([]byte, 8)
	if _, err := validateClientPayload(protocolVersion2, commandObserverEnable, control); err == nil {
		t.Fatal("zero OBSERVER_ENABLE handle was accepted")
	}
	if _, err := validateClientPayload(protocolVersion2, commandObserverClear, control); err != nil {
		t.Fatalf("clear-all OBSERVER_CLEAR rejected: %v", err)
	}
	binary.BigEndian.PutUint64(control, 22)
	if _, err := validateClientPayload(protocolVersion2, commandObserverDisable, control); err != nil {
		t.Fatalf("valid OBSERVER_DISABLE rejected: %v", err)
	}

	get := make([]byte, 24)
	binary.BigEndian.PutUint64(get[0:8], 22)
	binary.BigEndian.PutUint64(get[8:16], 8)
	binary.BigEndian.PutUint16(get[16:18], v2MaxHits)
	binary.BigEndian.PutUint16(get[18:20], v2MaxWaitMS)
	metadata, err = validateClientPayload(protocolVersion2, commandObserverGet, get)
	if err != nil || metadata.observerHandle != 22 ||
		metadata.afterSequence != 8 || metadata.hitCapacity != v2MaxHits {
		t.Fatalf("valid OBSERVER_GET rejected: %#v %v", metadata, err)
	}
}

func TestProtocolV2ResponsePayloadValidation(t *testing.T) {
	t.Parallel()
	info := makeProtocolV2Info()
	if err := validateResponsePayload(protocolVersion2, commandInfo, 0, info,
		requestMetadata{}); err != nil {
		t.Fatalf("valid INFO rejected: %v", err)
	}
	futureInfo := append([]byte(nil), info...)
	binary.BigEndian.PutUint32(futureInfo[4:8],
		ProtocolV2RequiredCapabilities|(1<<31))
	if err := validateResponsePayload(protocolVersion2, commandInfo, 0, futureInfo,
		requestMetadata{}); err != nil {
		t.Fatalf("INFO with required capabilities plus a future bit was rejected: %v", err)
	}
	badInfo := append([]byte(nil), info...)
	binary.BigEndian.PutUint16(badInfo[20:22], v2HitRecordSize-1)
	if err := validateResponsePayload(protocolVersion2, commandInfo, 0, badInfo,
		requestMetadata{}); err == nil {
		t.Fatal("wrong INFO hit record size was accepted")
	}

	record := make([]byte, v2HitRecordSize)
	binary.BigEndian.PutUint32(record[0:4], 1)
	binary.BigEndian.PutUint32(record[4:8], 3)
	binary.BigEndian.PutUint64(record[8:16], 9)
	binary.BigEndian.PutUint64(record[24:32], 0x400000)
	binary.BigEndian.PutUint32(record[40:44], 123)
	binary.BigEndian.PutUint32(record[44:48], 123)
	binary.BigEndian.PutUint32(record[52:56], 2)
	binary.BigEndian.PutUint32(record[56:60], 8)
	binary.BigEndian.PutUint32(record[60:64], 3)
	response := make([]byte, 40+len(record))
	binary.BigEndian.PutUint64(response[0:8], 22)
	binary.BigEndian.PutUint16(response[8:10], 1)
	binary.BigEndian.PutUint16(response[10:12], v2HitRecordSize)
	binary.BigEndian.PutUint64(response[16:24], 9)
	copy(response[40:], record)
	metadata := requestMetadata{breakpointHandle: 22, afterSequence: 8, hitCapacity: 1}
	if err := validateResponsePayload(protocolVersion2, commandHWBPGetHits, 0,
		response, metadata); err != nil {
		t.Fatalf("valid HWBP_GET_HITS response rejected: %v", err)
	}
	binary.BigEndian.PutUint16(response[10:12], v2HitRecordSize-1)
	if err := validateResponsePayload(protocolVersion2, commandHWBPGetHits, 0,
		response, metadata); err == nil {
		t.Fatal("wrong HWBP record size was accepted")
	}

	captureRecord := make([]byte, v2CaptureHitRecordSize)
	copy(captureRecord, record)
	binary.BigEndian.PutUint32(captureRecord[0:4], v2CaptureHitVersion)
	binary.BigEndian.PutUint32(captureRecord[352:356], v2CaptureVersion)
	binary.BigEndian.PutUint16(captureRecord[356:358], 2)
	binary.BigEndian.PutUint32(captureRecord[360:364], 8)
	binary.BigEndian.PutUint64(captureRecord[368:376], 0x500000)
	binary.BigEndian.PutUint32(captureRecord[376:380], 4)
	binary.BigEndian.PutUint32(captureRecord[380:384], 4)
	binary.BigEndian.PutUint32(captureRecord[388:392], 4)
	binary.BigEndian.PutUint64(captureRecord[392:400], 0x600000)
	binary.BigEndian.PutUint32(captureRecord[400:404], 4)
	binary.BigEndian.PutUint32(captureRecord[404:408], ^uint32(13))
	binary.BigEndian.PutUint32(captureRecord[408:412], 4)
	copy(captureRecord[560:564], []byte{1, 2, 3, 4})
	captureResponse := make([]byte, 40+len(captureRecord))
	binary.BigEndian.PutUint64(captureResponse[0:8], 22)
	binary.BigEndian.PutUint16(captureResponse[8:10], 1)
	binary.BigEndian.PutUint16(captureResponse[10:12], v2CaptureHitRecordSize)
	binary.BigEndian.PutUint64(captureResponse[16:24], 9)
	copy(captureResponse[40:], captureRecord)
	if err := validateResponsePayload(protocolVersion2, commandHWBPGetHits, 0,
		captureResponse, metadata); err != nil {
		t.Fatalf("valid HWBP capture response rejected: %v", err)
	}
	captureResponse[40+564] = 0xa5
	if err := validateResponsePayload(protocolVersion2, commandHWBPGetHits, 0,
		captureResponse, metadata); err == nil {
		t.Fatal("failed capture with stale data was accepted")
	}

	processResponse := make([]byte, 36)
	binary.BigEndian.PutUint16(processResponse[0:2], 1)
	binary.BigEndian.PutUint32(processResponse[4:8], 123)
	binary.BigEndian.PutUint64(processResponse[12:20], 456)
	copy(processResponse[20:36], processFindName())
	if err := validateResponsePayload(protocolVersion2, commandProcessFind, 0,
		processResponse, requestMetadata{processName: processFindName()}); err != nil {
		t.Fatalf("valid PROCESS_FIND response rejected: %v", err)
	}

	mapResponse := make([]byte, 16+v2MapRecordSize)
	binary.BigEndian.PutUint64(mapResponse[0:8], 0x4000)
	binary.BigEndian.PutUint16(mapResponse[8:10], 1)
	binary.BigEndian.PutUint16(mapResponse[10:12], v2MapRecordSize)
	binary.BigEndian.PutUint32(mapResponse[12:16], v2MapResultMore)
	binary.BigEndian.PutUint64(mapResponse[16:24], 0x4000)
	binary.BigEndian.PutUint64(mapResponse[24:32], 0x5000)
	binary.BigEndian.PutUint32(mapResponse[40:44], 1)
	if err := validateResponsePayload(protocolVersion2, commandTargetMaps, 0,
		mapResponse, requestMetadata{targetHandle: 11, mapCapacity: 1}); err != nil {
		t.Fatalf("valid TARGET_MAPS response rejected: %v", err)
	}

	snapshotResponse := make([]byte, v2SnapshotReplyBase+16)
	binary.BigEndian.PutUint64(snapshotResponse[0:8], 11)
	binary.BigEndian.PutUint64(snapshotResponse[8:16], 9)
	binary.BigEndian.PutUint64(snapshotResponse[16:24], 10)
	binary.BigEndian.PutUint64(snapshotResponse[24:32], 1)
	binary.BigEndian.PutUint16(snapshotResponse[32:34], 1)
	binary.BigEndian.PutUint16(snapshotResponse[60:62], 1)
	binary.BigEndian.PutUint16(snapshotResponse[v2SnapshotReplyBase:v2SnapshotReplyBase+2], 1)
	binary.BigEndian.PutUint32(snapshotResponse[v2SnapshotReplyBase+4:v2SnapshotReplyBase+8], 4)
	binary.BigEndian.PutUint16(snapshotResponse[v2SnapshotReplyBase+8:v2SnapshotReplyBase+10], 4)
	if err := validateResponsePayload(protocolVersion2, commandSnapshotRead, 0,
		snapshotResponse, requestMetadata{snapshotStream: 11, snapshotAfter: 8, snapshotCapacity: 1}); err != nil {
		t.Fatalf("valid SNAPSHOT_READ response rejected: %v", err)
	}
	binary.BigEndian.PutUint16(snapshotResponse[62:64], 1)
	if err := validateResponsePayload(protocolVersion2, commandSnapshotRead, 0,
		snapshotResponse, requestMetadata{snapshotStream: 11, snapshotAfter: 8, snapshotCapacity: 1}); err == nil {
		t.Fatal("SNAPSHOT_READ response with nonzero reserved field was accepted")
	}
}

func processFindName() []byte {
	name := make([]byte, v2ProcessNameSize)
	copy(name, "membridge_gatew")
	return name
}

func TestProtocolV2SoftwareSamplerResponseValidation(t *testing.T) {
	t.Parallel()
	if err := validateResponse(protocolVersion2, commandSWSampleAdd, 7, 8, 0,
		commandSWSampleAdd, 7); err != nil {
		t.Fatalf("valid SW_SAMPLE_ADD response header rejected: %v", err)
	}
	if err := validateResponse(protocolVersion2, commandSWSampleEnable, 7, 0, 0,
		commandSWSampleEnable, 7); err != nil {
		t.Fatalf("valid SW_SAMPLE_ENABLE response header rejected: %v", err)
	}
	if err := validateResponse(protocolVersion2, commandSWSampleGet, 7,
		40+v2SampleRecordSize, 0, commandSWSampleGet, 7); err != nil {
		t.Fatalf("valid SW_SAMPLE_GET response header rejected: %v", err)
	}

	addResponse := make([]byte, 8)
	binary.BigEndian.PutUint64(addResponse, 0x66)
	if err := validateResponsePayload(protocolVersion2, commandSWSampleAdd, 0,
		addResponse, requestMetadata{}); err != nil {
		t.Fatalf("valid SW_SAMPLE_ADD response rejected: %v", err)
	}

	record := make([]byte, v2SampleRecordSize)
	binary.BigEndian.PutUint32(record[0:4], v2SampleRecordVersion)
	binary.BigEndian.PutUint32(record[4:8], 7)
	binary.BigEndian.PutUint64(record[8:16], 9)
	binary.BigEndian.PutUint64(record[16:24], 123456789)
	binary.BigEndian.PutUint32(record[24:28], 123)
	binary.BigEndian.PutUint32(record[28:32], 456)
	binary.BigEndian.PutUint32(record[32:36], 2)
	binary.BigEndian.PutUint32(record[36:40], v2SampleUserMode|v2SamplePCFilterMatch)
	binary.BigEndian.PutUint64(record[288:296], 0x70000000)
	binary.BigEndian.PutUint64(record[296:304], 0x400100)
	binary.BigEndian.PutUint32(record[320:324], ^uint32(0))
	response := make([]byte, 40+len(record))
	binary.BigEndian.PutUint64(response[0:8], 0x66)
	binary.BigEndian.PutUint16(response[8:10], 1)
	binary.BigEndian.PutUint16(response[10:12], v2SampleRecordSize)
	binary.BigEndian.PutUint64(response[16:24], 9)
	binary.BigEndian.PutUint64(response[24:32], 9)
	copy(response[40:], record)
	metadata := requestMetadata{samplerHandle: 0x66, afterSequence: 8, hitCapacity: 1}
	if err := validateResponsePayload(protocolVersion2, commandSWSampleGet, 0,
		response, metadata); err != nil {
		t.Fatalf("valid SW_SAMPLE_GET response rejected: %v", err)
	}
	binary.BigEndian.PutUint32(response[40+36:40+40], 0)
	if err := validateResponsePayload(protocolVersion2, commandSWSampleGet, 0,
		response, metadata); err == nil {
		t.Fatal("software sample without user-mode flag was accepted")
	}
	binary.BigEndian.PutUint32(response[40+36:40+40], v2SampleUserMode)
	binary.BigEndian.PutUint64(response[16:24], 10)
	if err := validateResponsePayload(protocolVersion2, commandSWSampleGet, 0,
		response, metadata); err == nil {
		t.Fatal("software sample response with mismatched next sequence was accepted")
	}
}

func TestProtocolV2ObserverResponseValidation(t *testing.T) {
	t.Parallel()
	if err := validateResponse(protocolVersion2, commandObserverGet, 7,
		40+v2ObserverRecordSize, 0, commandObserverGet, 7); err != nil {
		t.Fatalf("valid OBSERVER_GET response header rejected: %v", err)
	}
	record := make([]byte, v2ObserverRecordSize)
	binary.BigEndian.PutUint32(record[0:4], v2ObserverRecordVersion)
	binary.BigEndian.PutUint32(record[4:8], v2ObserverUserMode|v2ObserverX2Captured)
	binary.BigEndian.PutUint64(record[8:16], 9)
	binary.BigEndian.PutUint64(record[16:24], 123456789)
	binary.BigEndian.PutUint64(record[24:32], 0x400100)
	binary.BigEndian.PutUint64(record[32:40], 0x400100)
	binary.BigEndian.PutUint32(record[40:44], 123)
	binary.BigEndian.PutUint32(record[44:48], 456)
	binary.BigEndian.PutUint32(record[48:52], 2)
	binary.BigEndian.PutUint32(record[52:56], 4)
	binary.BigEndian.PutUint32(record[56:60], 4)
	binary.BigEndian.PutUint64(record[64:72], 777)
	binary.BigEndian.PutUint64(record[72:80], 0x70001000)
	binary.BigEndian.PutUint32(record[80:84], v2ObserverX2Size)
	binary.BigEndian.PutUint32(record[84:88], v2ObserverX2Size)
	binary.BigEndian.PutUint64(record[104:112], 0x70001000)
	binary.BigEndian.PutUint64(record[336:344], 0x70002000)
	binary.BigEndian.PutUint64(record[344:352], 0x400100)
	copy(record[376:388], []byte("abcdefghijkl"))
	response := make([]byte, 40+len(record))
	binary.BigEndian.PutUint64(response[0:8], 0x77)
	binary.BigEndian.PutUint16(response[8:10], 1)
	binary.BigEndian.PutUint16(response[10:12], v2ObserverRecordSize)
	binary.BigEndian.PutUint64(response[16:24], 9)
	binary.BigEndian.PutUint64(response[24:32], 9)
	copy(response[40:], record)
	metadata := requestMetadata{observerHandle: 0x77, afterSequence: 8, hitCapacity: 1}
	if err := validateResponsePayload(protocolVersion2, commandObserverGet, 0,
		response, metadata); err != nil {
		t.Fatalf("valid OBSERVER_GET response rejected: %v", err)
	}
	binary.BigEndian.PutUint32(response[40+80:40+84], ^uint32(13))
	binary.BigEndian.PutUint32(response[40+4:40+8], v2ObserverUserMode)
	clear(response[40+376 : 40+388])
	if err := validateResponsePayload(protocolVersion2, commandObserverGet, 0,
		response, metadata); err != nil {
		t.Fatalf("valid EFAULT observer record rejected: %v", err)
	}
}

func TestVerifyUpstreamInfoProtocolV2(t *testing.T) {
	t.Parallel()
	proxySide, daemonSide := net.Pipe()
	defer proxySide.Close()
	defer daemonSide.Close()
	go func() {
		header := make([]byte, frameHeaderSize)
		if _, err := io.ReadFull(daemonSide, header); err != nil {
			return
		}
		_, _ = daemonSide.Write(makeTestFrameVersion(protocolVersion2, commandInfo,
			0, makeProtocolV2Info(), 0))
	}()
	if err := verifyUpstreamInfo(proxySide, protocolVersion2,
		V2RequiredCapabilities); err != nil {
		t.Fatalf("valid protocol version 2 INFO rejected: %v", err)
	}
}

func TestVerifyUpstreamInfoProtocolV2AllowsProcessScanCapability(t *testing.T) {
	t.Parallel()
	proxySide, daemonSide := net.Pipe()
	defer proxySide.Close()
	defer daemonSide.Close()
	go func() {
		header := make([]byte, frameHeaderSize)
		if _, err := io.ReadFull(daemonSide, header); err != nil {
			return
		}
		payload := makeProtocolV2Info()
		binary.BigEndian.PutUint32(payload[4:8], ProtocolV2RequiredCapabilities|
			capabilityReadDiscovery|capabilityProcessScan)
		_, _ = daemonSide.Write(makeTestFrameVersion(protocolVersion2, commandInfo,
			0, payload, 0))
	}()
	if err := verifyUpstreamInfo(proxySide, protocolVersion2,
		V2RequiredCapabilities); err != nil {
		t.Fatalf("optional process-scan capability rejected: %v", err)
	}
}

func makeProtocolV2Info() []byte {
	payload := make([]byte, 32)
	binary.BigEndian.PutUint16(payload[0:2], v2GatewayAPIVersion)
	binary.BigEndian.PutUint16(payload[2:4], protocolVersion2)
	binary.BigEndian.PutUint32(payload[4:8], ProtocolV2RequiredCapabilities)
	binary.BigEndian.PutUint16(payload[8:10], v2MaxBatch)
	binary.BigEndian.PutUint16(payload[10:12], v2MaxReadSize)
	binary.BigEndian.PutUint16(payload[14:16], v2MaxTargets)
	binary.BigEndian.PutUint16(payload[16:18], v2MaxBreakpoints)
	binary.BigEndian.PutUint16(payload[18:20], v2MaxHits)
	binary.BigEndian.PutUint16(payload[20:22], v2HitRecordSize)
	binary.BigEndian.PutUint16(payload[22:24], v2SessionLeaseMS)
	binary.BigEndian.PutUint16(payload[24:26], v2MaxWaitMS)
	return payload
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
					} else if binary.BigEndian.Uint16(header[6:8]) == commandInfo {
						if binary.BigEndian.Uint16(header[4:6]) == protocolVersion2 {
							payload = makeProtocolV2Info()
						} else {
							payload = make([]byte, 16)
							binary.BigEndian.PutUint16(payload[0:2], v1GatewayAPIVersion)
							binary.BigEndian.PutUint16(payload[2:4], protocolVersion1)
							binary.BigEndian.PutUint32(payload[4:8], V2RequiredCapabilities)
							binary.BigEndian.PutUint16(payload[8:10], v2MaxBatch)
							binary.BigEndian.PutUint16(payload[10:12], v2MaxReadSize)
						}
						binary.BigEndian.PutUint32(header[12:16], uint32(len(payload)))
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
	return makeTestFrameVersion(protocolVersion1, command, requestID, payload, status)
}

func makeTestFrameVersion(protocolVersion, command uint16, requestID uint32,
	payload []byte, status int32) []byte {
	header := make([]byte, frameHeaderSize)
	copy(header, "MBR1")
	binary.BigEndian.PutUint16(header[4:6], protocolVersion)
	binary.BigEndian.PutUint16(header[6:8], command)
	binary.BigEndian.PutUint32(header[8:12], requestID)
	binary.BigEndian.PutUint32(header[12:16], uint32(len(payload)))
	binary.BigEndian.PutUint32(header[16:20], uint32(status))
	return append(header, payload...)
}

func performTestAuthentication(t *testing.T, connection net.Conn) {
	performTestAuthenticationVersion(t, connection, protocolVersion1)
}

func performTestAuthenticationVersion(t *testing.T, connection net.Conn,
	protocolVersion uint16) {
	t.Helper()
	header := make([]byte, 20)
	copy(header, "MBR1")
	binary.BigEndian.PutUint16(header[4:6], protocolVersion)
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
		binary.BigEndian.Uint16(response[4:6]) != protocolVersion ||
		binary.BigEndian.Uint32(response[16:20]) != 0 {
		t.Fatalf("invalid AUTH response: %x", response)
	}
}

func testTLSConfigs(t *testing.T) (*tls.Config, *tls.Config, [sha256.Size]byte) {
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
			NextProtos:             append([]string(nil), supportedALPNs...),
			SessionTicketsDisabled: true,
		}, &tls.Config{
			Certificates: []tls.Certificate{clientPair},
			RootCAs:      roots,
			ServerName:   "127.0.0.1",
			MinVersion:   tls.VersionTLS13,
			MaxVersion:   tls.VersionTLS13,
			NextProtos:   []string{ALPN},
		}, sha256.Sum256(clientDER)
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

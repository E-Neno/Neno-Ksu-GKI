package proxy

import (
	"bytes"
	"context"
	"crypto/sha256"
	"crypto/tls"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"log"
	"net"
	"sync"
	"time"
)

const maxConcurrentHandshakes = 8

const (
	frameHeaderSize            = 20
	maxFramePayload            = 64 * 1024
	protocolVersion1           = 1
	protocolVersion2           = 2
	commandAuth                = 1
	commandPing                = 2
	commandInfo                = 3
	commandBatchRead           = 4
	commandTargetOpen          = 0x10
	commandTargetClose         = 0x11
	commandTargetBatchRead     = 0x12
	commandProcessFind         = 0x13
	commandTargetMaps          = 0x14
	commandProcessScan         = 0x15
	commandHWBPAdd             = 0x20
	commandHWBPEnable          = 0x21
	commandHWBPDisable         = 0x22
	commandHWBPClear           = 0x23
	commandHWBPGetHits         = 0x24
	commandSessionReset        = 0x25
	commandHWBPAddCapture      = 0x26
	commandSWSampleAdd         = 0x27
	commandSWSampleEnable      = 0x28
	commandSWSampleDisable     = 0x29
	commandSWSampleClear       = 0x2a
	commandSWSampleGet         = 0x2b
	commandObserverAdd         = 0x34
	commandObserverEnable      = 0x35
	commandObserverDisable     = 0x36
	commandObserverClear       = 0x37
	commandObserverGet         = 0x38
	commandSnapshotSubscribe   = 0x30
	commandSnapshotUpdate      = 0x31
	commandSnapshotRead        = 0x32
	commandSnapshotUnsubscribe = 0x33

	capabilityBatchIOCTL     = 1 << 0
	capabilityLocalOnly      = 1 << 1
	capabilityPrivilegeSplit = 1 << 2
	capabilitySessionGate    = 1 << 3
	capabilityUnixUpstream   = 1 << 4
	capabilityProtocolV2     = 1 << 5
	capabilityUnifiedDevice  = 1 << 6
	capabilityTargetHandles  = 1 << 7
	capabilityHWBPControl    = 1 << 8
	capabilityHWBPHits       = 1 << 9
	capabilityReadDiscovery  = 1 << 10
	capabilityProcessScan    = 1 << 11
	capabilitySnapshotStream = 1 << 12
	capabilityHWBPHitMemory  = 1 << 13
	capabilitySWSampling     = 1 << 14
	capabilityPtraceObserver = 1 << 15

	V2RequiredCapabilities = capabilityBatchIOCTL | capabilityLocalOnly |
		capabilityPrivilegeSplit | capabilitySessionGate | capabilityUnixUpstream
	ProtocolV2RequiredCapabilities = V2RequiredCapabilities | capabilityProtocolV2 |
		capabilityUnifiedDevice | capabilityTargetHandles | capabilityHWBPControl |
		capabilityHWBPHits
	v1GatewayAPIVersion          = 2
	v2GatewayAPIVersion          = 3
	v2MaxBatch                   = 128
	v2MaxReadSize                = 256
	v2MaxTargets                 = 16
	v2MaxBreakpoints             = 16
	v2MaxHits                    = 64
	v2HitRecordSize              = 352
	v2CaptureHitRecordSize       = 1072
	v2CaptureVersion             = 1
	v2CaptureHitVersion          = 2
	v2CaptureMaxItems            = 8
	v2CaptureItemMax             = 256
	v2CaptureDataMax             = 512
	v2CaptureMaxHits             = 61
	v2CaptureAddBase             = 40
	v2CaptureDescriptorSize      = 24
	v2CaptureResultSize          = 24
	v2CaptureRegisterPC          = 32
	v2SampleRecordSize           = 328
	v2SampleRecordVersion        = 1
	v2SamplePeriodMinNS          = 100000
	v2SamplePeriodMaxNS          = 100000000
	v2SampleConfigPCFilter       = 0x00000001
	v2SampleUserMode             = 0x00000001
	v2SamplePCFilterMatch        = 0x00000002
	v2ObserverRecordSize         = 392
	v2ObserverRecordVersion      = 1
	v2ObserverRecordSizeStack    = 416
	v2ObserverRecordVersionStack = 2
	v2ObserverX2Size             = 12
	v2ObserverStackDataMax       = 16
	v2ObserverStackOffsetMax     = 0x1000
	v2ObserverAddSize            = 64
	v2ObserverAddSizeStack       = 72
	v2ObserverTidFilter          = 0x00000001
	v2ObserverConfiguredRange    = 0x00000002
	v2ObserverTriggerRange       = 0x00000004
	v2ObserverStackCapture       = 0x00000008
	v2ObserverUserMode           = 0x00000001
	v2ObserverX2Captured         = 0x00000002
	v2ObserverSpCaptured         = 0x00000004
	v2MaxErrno                   = 4095
	v2SessionLeaseMS             = 5000
	v2MaxWaitMS                  = 1000
	v2MaxProcesses               = 16
	v2ProcessNameSize            = 16
	v2MaxScanResults             = 32
	v2ScanRecordSize             = 96
	v2ScanPatternMax             = 128
	v2ScanRequestBase            = 8
	v2ScanReplyBase              = 4
	v2ScanFlagIgnoreCase         = 0x0001
	v2MaxMaps                    = 128
	v2MapRecordSize              = 96
	v2MapNameSize                = 64
	v2MapResultMore              = 1
	v2MapKnownFlags              = 0x1f
	v2MapFile                    = 0x10
	v2SnapshotVersion            = 1
	v2SnapshotRingSlots          = 8
	v2SnapshotFlagMask           = 0x0007
	v2SnapshotReplyBase          = 64
)

type Server struct {
	config             Config
	logger             *log.Logger
	failureMu          sync.Mutex
	lastFailureLog     time.Time
	suppressedFailures uint64
	logQueue           chan string
}

func NewServer(config Config, logger *log.Logger) (*Server, error) {
	if err := config.validate(); err != nil {
		return nil, err
	}
	if logger == nil {
		logger = log.New(io.Discard, "", 0)
	}
	return &Server{config: config, logger: logger}, nil
}

func (s *Server) Serve(ctx context.Context, listener net.Listener) error {
	handshakeSlots := make(chan struct{}, maxConcurrentHandshakes)
	sessionSlots := make(chan struct{}, s.config.MaxConnections)
	queue := make(chan string, 16)
	s.logQueue = queue
	go func(messages <-chan string) {
		for message := range messages {
			s.logger.Print(message)
		}
	}(queue)
	var active sync.Map
	var clients sync.WaitGroup

	go func() {
		<-ctx.Done()
		_ = listener.Close()
		active.Range(func(key, _ any) bool {
			_ = key.(net.Conn).Close()
			return true
		})
	}()

	for {
		connection, err := listener.Accept()
		if err != nil {
			if ctx.Err() != nil || errors.Is(err, net.ErrClosed) {
				break
			}
			return fmt.Errorf("accept TLS connection: %w", err)
		}
		select {
		case handshakeSlots <- struct{}{}:
			active.Store(connection, struct{}{})
			clients.Add(1)
			go func() {
				defer clients.Done()
				defer active.Delete(connection)
				s.handleConnection(ctx, connection, handshakeSlots, sessionSlots)
			}()
		default:
			_ = connection.Close()
		}
	}

	clients.Wait()
	close(queue)
	s.logQueue = nil
	return nil
}

func (s *Server) handleConnection(ctx context.Context, raw net.Conn,
	handshakeSlots, sessionSlots chan struct{}) {
	handshakeHeld := true
	defer func() {
		if handshakeHeld {
			<-handshakeSlots
		}
	}()
	defer raw.Close()
	if s.config.AllowedPeerIP != nil && !remoteIPMatches(raw.RemoteAddr(), s.config.AllowedPeerIP) {
		s.logRejectedConnection("peer IP", raw.RemoteAddr(),
			fmt.Errorf("source does not match configured peer"))
		return
	}
	tlsConnection := tls.Server(raw, s.config.TLSConfig)
	if err := tlsConnection.SetDeadline(time.Now().Add(s.config.HandshakeTimeout)); err != nil {
		s.queueLog("set handshake deadline for %s: %v", raw.RemoteAddr(), err)
		return
	}
	if err := tlsConnection.HandshakeContext(ctx); err != nil {
		s.logHandshakeFailure(raw.RemoteAddr(), err)
		return
	}
	state := tlsConnection.ConnectionState()
	protocolVersion, ok := protocolVersionForALPN(state.NegotiatedProtocol)
	if state.Version != tls.VersionTLS13 || !ok || len(state.VerifiedChains) == 0 {
		s.logRejectedConnection("TLS policy", raw.RemoteAddr(),
			fmt.Errorf("negotiated policy mismatch"))
		return
	}
	fingerprint := sha256.Sum256(state.PeerCertificates[0].Raw)
	if _, allowed := s.config.AllowedClients[fingerprint]; !allowed {
		s.logRejectedConnection("client certificate", raw.RemoteAddr(),
			fmt.Errorf("fingerprint is not authorized"))
		return
	}
	<-handshakeSlots
	handshakeHeld = false
	select {
	case sessionSlots <- struct{}{}:
		defer func() { <-sessionSlots }()
	default:
		return
	}
	if err := tlsConnection.SetDeadline(time.Time{}); err != nil {
		s.queueLog("clear handshake deadline for %s: %v", raw.RemoteAddr(), err)
		return
	}

	dialer := net.Dialer{Timeout: s.config.DialTimeout, KeepAlive: 15 * time.Second}
	upstream, err := dialer.DialContext(ctx, s.config.UpstreamNetwork,
		s.config.UpstreamAddress)
	if err != nil {
		s.logRejectedConnection("upstream connect", raw.RemoteAddr(), err)
		return
	}
	defer upstream.Close()
	if s.config.VerifyUpstream != nil {
		if err := s.config.VerifyUpstream(upstream); err != nil {
			s.logRejectedConnection("upstream peer", raw.RemoteAddr(), err)
			return
		}
	}
	if err := forwardAuthentication(tlsConnection, upstream, s.config.AuthTimeout,
		protocolVersion, s.config.RequiredCapabilities, s.config.OnAuthenticated); err != nil {
		s.logRejectedConnection("AUTH prelude", raw.RemoteAddr(), err)
		return
	}

	s.queueLog("accepted %s client=%x", raw.RemoteAddr(), fingerprint[:8])
	if err := relayReadOnlyProtocol(tlsConnection, upstream, s.config.IdleTimeout,
		protocolVersion); err != nil && !isExpectedClose(err) {
		s.queueLog("proxy %s: %v", raw.RemoteAddr(), err)
	}
}

func protocolVersionForALPN(alpn string) (uint16, bool) {
	switch alpn {
	case ALPN:
		return protocolVersion1, true
	case ALPNV2:
		return protocolVersion2, true
	default:
		return 0, false
	}
}

func forwardAuthentication(client, upstream net.Conn, timeout time.Duration,
	protocolVersion uint16, requiredCapabilities uint32, onAuthenticated func() error) error {
	const (
		headerSize = frameHeaderSize
		tokenSize  = 32
	)
	deadline := time.Now().Add(timeout)
	if err := client.SetDeadline(deadline); err != nil {
		return err
	}
	if err := upstream.SetDeadline(deadline); err != nil {
		return err
	}
	header := make([]byte, headerSize)
	token := make([]byte, tokenSize)
	defer clear(header)
	defer clear(token)
	if _, err := io.ReadFull(client, header); err != nil {
		return fmt.Errorf("read AUTH header: %w", err)
	}
	requestID := binary.BigEndian.Uint32(header[8:12])
	if string(header[:4]) != "MBR1" || binary.BigEndian.Uint16(header[4:6]) != protocolVersion ||
		binary.BigEndian.Uint16(header[6:8]) != commandAuth ||
		requestID == 0 ||
		binary.BigEndian.Uint32(header[12:16]) != tokenSize ||
		binary.BigEndian.Uint32(header[16:20]) != 0 {
		return fmt.Errorf("first frame is not a valid AUTH request")
	}
	if _, err := io.ReadFull(client, token); err != nil {
		return fmt.Errorf("read AUTH token: %w", err)
	}
	if err := writeRaw(upstream, header); err != nil {
		return fmt.Errorf("forward AUTH header: %w", err)
	}
	if err := writeRaw(upstream, token); err != nil {
		return fmt.Errorf("forward AUTH token: %w", err)
	}
	if _, err := io.ReadFull(upstream, header); err != nil {
		return fmt.Errorf("read AUTH response: %w", err)
	}
	if string(header[:4]) != "MBR1" || binary.BigEndian.Uint16(header[4:6]) != protocolVersion ||
		binary.BigEndian.Uint16(header[6:8]) != commandAuth ||
		binary.BigEndian.Uint32(header[8:12]) != requestID ||
		binary.BigEndian.Uint32(header[12:16]) != 0 {
		return fmt.Errorf("invalid AUTH response")
	}
	if int32(binary.BigEndian.Uint32(header[16:20])) != 0 {
		if err := writeRaw(client, header); err != nil {
			return fmt.Errorf("return rejected AUTH response: %w", err)
		}
		return fmt.Errorf("gateway rejected AUTH")
	}
	if requiredCapabilities != 0 {
		if err := verifyUpstreamInfo(upstream, protocolVersion,
			requiredCapabilities); err != nil {
			binary.BigEndian.PutUint32(header[16:20], 0xfffffff3) // -EACCES
			if writeErr := writeRaw(client, header); writeErr != nil {
				return fmt.Errorf("%v; return policy failure: %w", err, writeErr)
			}
			return err
		}
	}
	if onAuthenticated != nil {
		if err := onAuthenticated(); err != nil {
			binary.BigEndian.PutUint32(header[16:20], 0xfffffff3) // -EACCES
			if writeErr := writeRaw(client, header); writeErr != nil {
				return fmt.Errorf("authenticated commit failed: %v; return policy failure: %w", err, writeErr)
			}
			return fmt.Errorf("authenticated commit failed: %w", err)
		}
	}
	if err := writeRaw(client, header); err != nil {
		return fmt.Errorf("return AUTH response: %w", err)
	}
	if err := client.SetDeadline(time.Time{}); err != nil {
		return err
	}
	return upstream.SetDeadline(time.Time{})
}

func verifyUpstreamInfo(upstream net.Conn, protocolVersion uint16,
	required uint32) error {
	infoSize := 16
	if protocolVersion == protocolVersion2 {
		infoSize = 32
		required |= ProtocolV2RequiredCapabilities
	}
	header := make([]byte, frameHeaderSize)
	payload := make([]byte, infoSize)
	defer clear(header)
	defer clear(payload)
	copy(header[:4], "MBR1")
	binary.BigEndian.PutUint16(header[4:6], protocolVersion)
	binary.BigEndian.PutUint16(header[6:8], commandInfo)
	if err := writeRaw(upstream, header); err != nil {
		return fmt.Errorf("request upstream INFO: %w", err)
	}
	if _, err := io.ReadFull(upstream, header); err != nil {
		return fmt.Errorf("read upstream INFO header: %w", err)
	}
	if string(header[:4]) != "MBR1" ||
		binary.BigEndian.Uint16(header[4:6]) != protocolVersion ||
		binary.BigEndian.Uint16(header[6:8]) != commandInfo ||
		binary.BigEndian.Uint32(header[8:12]) != 0 ||
		binary.BigEndian.Uint32(header[12:16]) != uint32(infoSize) ||
		int32(binary.BigEndian.Uint32(header[16:20])) != 0 {
		return fmt.Errorf("upstream returned an invalid INFO response")
	}
	if _, err := io.ReadFull(upstream, payload); err != nil {
		return fmt.Errorf("read upstream INFO payload: %w", err)
	}
	if protocolVersion == protocolVersion1 {
		if binary.BigEndian.Uint16(payload[0:2]) != v1GatewayAPIVersion ||
			binary.BigEndian.Uint16(payload[2:4]) != protocolVersion1 ||
			binary.BigEndian.Uint32(payload[4:8]) != required ||
			binary.BigEndian.Uint16(payload[8:10]) != v2MaxBatch ||
			binary.BigEndian.Uint16(payload[10:12]) != v2MaxReadSize ||
			binary.BigEndian.Uint16(payload[12:14]) != 0 ||
			binary.BigEndian.Uint16(payload[14:16]) != 0 {
			return fmt.Errorf("upstream INFO does not match the v1 gateway contract")
		}
		return nil
	}
	capabilities := binary.BigEndian.Uint32(payload[4:8])
	if binary.BigEndian.Uint16(payload[0:2]) != v2GatewayAPIVersion ||
		binary.BigEndian.Uint16(payload[2:4]) != protocolVersion2 ||
		capabilities&required != required ||
		binary.BigEndian.Uint16(payload[8:10]) != v2MaxBatch ||
		binary.BigEndian.Uint16(payload[10:12]) != v2MaxReadSize ||
		binary.BigEndian.Uint16(payload[12:14]) != 0 ||
		binary.BigEndian.Uint16(payload[14:16]) != v2MaxTargets ||
		binary.BigEndian.Uint16(payload[16:18]) != v2MaxBreakpoints ||
		binary.BigEndian.Uint16(payload[18:20]) != v2MaxHits ||
		binary.BigEndian.Uint16(payload[20:22]) != v2HitRecordSize ||
		binary.BigEndian.Uint16(payload[22:24]) != v2SessionLeaseMS ||
		binary.BigEndian.Uint16(payload[24:26]) != v2MaxWaitMS ||
		binary.BigEndian.Uint16(payload[26:28]) != 0 ||
		binary.BigEndian.Uint32(payload[28:32]) != 0 {
		return fmt.Errorf("upstream INFO does not match the v2 gateway contract")
	}
	return nil
}

func remoteIPMatches(address net.Addr, expected net.IP) bool {
	tcpAddress, ok := address.(*net.TCPAddr)
	return ok && tcpAddress.IP.Equal(expected)
}

func writeRaw(destination net.Conn, data []byte) error {
	for len(data) > 0 {
		written, err := destination.Write(data)
		if err != nil {
			return err
		}
		if written == 0 {
			return io.ErrShortWrite
		}
		data = data[written:]
	}
	return nil
}

func (s *Server) logHandshakeFailure(address net.Addr, err error) {
	s.logRejectedConnection("TLS handshake", address, err)
}

func (s *Server) logRejectedConnection(category string, address net.Addr, err error) {
	s.failureMu.Lock()
	now := time.Now()
	if now.Sub(s.lastFailureLog) < time.Second {
		s.suppressedFailures++
		s.failureMu.Unlock()
		return
	}
	suppressed := s.suppressedFailures
	s.lastFailureLog = now
	s.suppressedFailures = 0
	s.failureMu.Unlock()
	s.queueLog("reject %s client %s: %v (suppressed=%d)", category, address,
		err, suppressed)
}

func (s *Server) queueLog(format string, values ...any) {
	message := fmt.Sprintf(format, values...)
	select {
	case s.logQueue <- message:
	default:
	}
}

type requestMetadata struct {
	pingPayload      []byte
	batchSizes       []uint16
	processName      []byte
	targetHandle     uint64
	mapAfterStart    uint64
	mapCapacity      uint16
	breakpointHandle uint64
	samplerHandle    uint64
	observerHandle   uint64
	afterSequence    uint64
	hitCapacity      uint16
	snapshotStream   uint64
	snapshotAfter    uint64
	snapshotCapacity uint16
}

func relayReadOnlyProtocol(client, upstream net.Conn, idleTimeout time.Duration,
	protocolVersion uint16) error {
	requestHeader := make([]byte, frameHeaderSize)
	responseHeader := make([]byte, frameHeaderSize)
	payload := make([]byte, maxFramePayload)
	responsePayload := make([]byte, maxFramePayload)
	defer clear(requestHeader)
	defer clear(responseHeader)
	defer clear(payload)
	defer clear(responsePayload)

	for {
		if err := client.SetReadDeadline(time.Now().Add(idleTimeout)); err != nil {
			return err
		}
		if _, err := io.ReadFull(client, requestHeader); err != nil {
			return err
		}
		command, requestID, payloadSize, status, err := parseFrameHeader(requestHeader,
			protocolVersion)
		if err != nil {
			return fmt.Errorf("invalid client frame: %w", err)
		}
		if err := validateClientRequest(protocolVersion, command, payloadSize, status,
			requestID); err != nil {
			return err
		}
		if _, err := io.ReadFull(client, payload[:payloadSize]); err != nil {
			return fmt.Errorf("read client payload: %w", err)
		}
		metadata, err := validateClientPayload(protocolVersion, command,
			payload[:payloadSize])
		if err != nil {
			return err
		}
		if err := writeAll(upstream, requestHeader, idleTimeout); err != nil {
			return fmt.Errorf("forward client header: %w", err)
		}
		if payloadSize > 0 {
			if err := writeAll(upstream, payload[:payloadSize], idleTimeout); err != nil {
				return fmt.Errorf("forward client payload: %w", err)
			}
		}

		if err := upstream.SetReadDeadline(time.Now().Add(idleTimeout)); err != nil {
			return err
		}
		if _, err := io.ReadFull(upstream, responseHeader); err != nil {
			return fmt.Errorf("read upstream response: %w", err)
		}
		responseCommand, responseID, responseSize, responseStatus, err :=
			parseFrameHeader(responseHeader, protocolVersion)
		if err != nil {
			return fmt.Errorf("invalid upstream frame: %w", err)
		}
		if err := validateResponse(protocolVersion, responseCommand, responseID,
			responseSize, responseStatus, command, requestID); err != nil {
			return err
		}
		if _, err := io.ReadFull(upstream, responsePayload[:responseSize]); err != nil {
			return fmt.Errorf("read upstream payload: %w", err)
		}
		if err := validateResponsePayload(protocolVersion, responseCommand,
			responseStatus, responsePayload[:responseSize], metadata); err != nil {
			return err
		}
		if err := writeAll(client, responseHeader, idleTimeout); err != nil {
			return fmt.Errorf("return response header: %w", err)
		}
		if responseSize > 0 {
			if err := writeAll(client, responsePayload[:responseSize], idleTimeout); err != nil {
				return fmt.Errorf("return response payload: %w", err)
			}
		}
	}
}

func parseFrameHeader(header []byte, protocolVersion uint16) (uint16, uint32, int,
	int32, error) {
	if len(header) != frameHeaderSize || string(header[:4]) != "MBR1" ||
		binary.BigEndian.Uint16(header[4:6]) != protocolVersion {
		return 0, 0, 0, 0, fmt.Errorf("bad magic or protocol version")
	}
	payloadSize := binary.BigEndian.Uint32(header[12:16])
	if payloadSize > maxFramePayload {
		return 0, 0, 0, 0, fmt.Errorf("payload exceeds %d bytes", maxFramePayload)
	}
	return binary.BigEndian.Uint16(header[6:8]), binary.BigEndian.Uint32(header[8:12]),
		int(payloadSize), int32(binary.BigEndian.Uint32(header[16:20])), nil
}

func validateClientRequest(protocolVersion, command uint16, payloadSize int,
	status int32, requestID uint32) error {
	if requestID == 0 || status != 0 {
		return fmt.Errorf("invalid client request metadata")
	}
	if protocolVersion != protocolVersion1 && protocolVersion != protocolVersion2 {
		return fmt.Errorf("unsupported protocol version %d", protocolVersion)
	}
	switch command {
	case commandPing:
		if payloadSize > 64 {
			return fmt.Errorf("PING payload exceeds 64 bytes")
		}
	case commandInfo:
		if payloadSize != 0 {
			return fmt.Errorf("INFO request must have an empty payload")
		}
	case commandBatchRead:
		if protocolVersion != protocolVersion1 {
			return fmt.Errorf("legacy BATCH_READ is only allowed in protocol version 1")
		}
		if payloadSize < 8 || payloadSize > 8+128*12 {
			return fmt.Errorf("invalid BATCH_READ payload size")
		}
	case commandTargetOpen:
		if protocolVersion != protocolVersion2 || payloadSize != 16 {
			return fmt.Errorf("invalid TARGET_OPEN request")
		}
	case commandTargetClose:
		if protocolVersion != protocolVersion2 || payloadSize != 8 {
			return fmt.Errorf("invalid TARGET_CLOSE request")
		}
	case commandTargetBatchRead:
		if protocolVersion != protocolVersion2 || payloadSize < 28 ||
			payloadSize > 16+128*12 {
			return fmt.Errorf("invalid TARGET_BATCH_READ payload size")
		}
	case commandProcessFind:
		if protocolVersion != protocolVersion2 || payloadSize != v2ProcessNameSize {
			return fmt.Errorf("invalid PROCESS_FIND request")
		}
	case commandProcessScan:
		if protocolVersion != protocolVersion2 || payloadSize < v2ScanRequestBase+1 ||
			payloadSize > v2ScanRequestBase+v2ScanPatternMax {
			return fmt.Errorf("invalid PROCESS_SCAN request")
		}
	case commandTargetMaps:
		if protocolVersion != protocolVersion2 || payloadSize != 24 {
			return fmt.Errorf("invalid TARGET_MAPS request")
		}
	case commandHWBPAdd:
		if protocolVersion != protocolVersion2 || payloadSize != 32 {
			return fmt.Errorf("invalid HWBP_ADD request")
		}
	case commandHWBPAddCapture:
		if protocolVersion != protocolVersion2 || payloadSize < v2CaptureAddBase+v2CaptureDescriptorSize ||
			payloadSize > v2CaptureAddBase+v2CaptureMaxItems*v2CaptureDescriptorSize {
			return fmt.Errorf("invalid HWBP_ADD_CAPTURE request")
		}
	case commandHWBPEnable, commandHWBPDisable, commandHWBPClear:
		if protocolVersion != protocolVersion2 || payloadSize != 8 {
			return fmt.Errorf("invalid HWBP control request")
		}
	case commandHWBPGetHits:
		if protocolVersion != protocolVersion2 || payloadSize != 24 {
			return fmt.Errorf("invalid HWBP_GET_HITS request")
		}
	case commandSWSampleAdd:
		if protocolVersion != protocolVersion2 || payloadSize != 48 {
			return fmt.Errorf("invalid SW_SAMPLE_ADD request")
		}
	case commandSWSampleEnable, commandSWSampleDisable, commandSWSampleClear:
		if protocolVersion != protocolVersion2 || payloadSize != 8 {
			return fmt.Errorf("invalid software sampler control request")
		}
	case commandSWSampleGet:
		if protocolVersion != protocolVersion2 || payloadSize != 24 {
			return fmt.Errorf("invalid SW_SAMPLE_GET request")
		}
	case commandObserverAdd:
		if protocolVersion != protocolVersion2 ||
			(payloadSize != v2ObserverAddSize &&
				payloadSize != v2ObserverAddSizeStack) {
			return fmt.Errorf("invalid OBSERVER_ADD request")
		}
	case commandObserverEnable, commandObserverDisable, commandObserverClear:
		if protocolVersion != protocolVersion2 || payloadSize != 8 {
			return fmt.Errorf("invalid observer control request")
		}
	case commandObserverGet:
		if protocolVersion != protocolVersion2 || payloadSize != 24 {
			return fmt.Errorf("invalid OBSERVER_GET request")
		}
	case commandSessionReset:
		if protocolVersion != protocolVersion2 || payloadSize != 0 {
			return fmt.Errorf("invalid SESSION_RESET request")
		}
	case commandSnapshotSubscribe, commandSnapshotUpdate:
		if protocolVersion != protocolVersion2 || payloadSize < 12 ||
			payloadSize > 12+v2MaxBatch*12 {
			return fmt.Errorf("invalid SNAPSHOT control request size")
		}
	case commandSnapshotRead:
		if protocolVersion != protocolVersion2 || payloadSize != 24 {
			return fmt.Errorf("invalid SNAPSHOT_READ request")
		}
	case commandSnapshotUnsubscribe:
		if protocolVersion != protocolVersion2 || payloadSize != 16 {
			return fmt.Errorf("invalid SNAPSHOT_UNSUBSCRIBE request")
		}
	default:
		return fmt.Errorf("command %d is not allowed through TLS proxy", command)
	}
	return nil
}

func validateClientPayload(protocolVersion, command uint16,
	payload []byte) (requestMetadata, error) {
	metadata := requestMetadata{}
	switch command {
	case commandPing:
		metadata.pingPayload = append([]byte(nil), payload...)
	case commandInfo, commandSessionReset:
		if len(payload) != 0 {
			return metadata, fmt.Errorf("command %d payload must be empty", command)
		}
	case commandBatchRead:
		sizes, err := validateBatchPayload(payload, 8, false)
		metadata.batchSizes = sizes
		return metadata, err
	case commandTargetOpen:
		pid := binary.BigEndian.Uint32(payload[0:4])
		if pid == 0 || pid > 0x7fffffff || binary.BigEndian.Uint32(payload[4:8]) != 0 {
			return metadata, fmt.Errorf("invalid TARGET_OPEN payload")
		}
	case commandTargetClose:
		metadata.targetHandle = binary.BigEndian.Uint64(payload)
		if metadata.targetHandle == 0 {
			return metadata, fmt.Errorf("TARGET_CLOSE handle must be nonzero")
		}
	case commandTargetBatchRead:
		metadata.targetHandle = binary.BigEndian.Uint64(payload[0:8])
		if metadata.targetHandle == 0 || binary.BigEndian.Uint16(payload[10:12]) != 0 ||
			binary.BigEndian.Uint32(payload[12:16]) != 0 {
			return metadata, fmt.Errorf("invalid TARGET_BATCH_READ metadata")
		}
		sizes, err := validateBatchPayload(payload, 16, true)
		metadata.batchSizes = sizes
		return metadata, err
	case commandProcessFind:
		if !validProcessName(payload) {
			return metadata, fmt.Errorf("invalid PROCESS_FIND payload")
		}
		metadata.processName = append([]byte(nil), payload...)
	case commandProcessScan:
		if len(payload) < v2ScanRequestBase+1 {
			return metadata, fmt.Errorf("invalid PROCESS_SCAN payload size")
		}
		patternLen := int(binary.BigEndian.Uint16(payload[0:2]))
		scanFlags := binary.BigEndian.Uint16(payload[2:4])
		if binary.BigEndian.Uint32(payload[4:8]) != 0 ||
			patternLen < 1 || patternLen > v2ScanPatternMax ||
			len(payload) != v2ScanRequestBase+patternLen ||
			scanFlags & ^uint16(v2ScanFlagIgnoreCase) != 0 {
			return metadata, fmt.Errorf("invalid PROCESS_SCAN payload")
		}
		for _, b := range payload[v2ScanRequestBase:] {
			if b == 0 {
				return metadata, fmt.Errorf("PROCESS_SCAN pattern contains NUL")
			}
		}
	case commandTargetMaps:
		metadata.targetHandle = binary.BigEndian.Uint64(payload[0:8])
		metadata.mapAfterStart = binary.BigEndian.Uint64(payload[8:16])
		metadata.mapCapacity = binary.BigEndian.Uint16(payload[16:18])
		if metadata.targetHandle == 0 || metadata.mapCapacity == 0 ||
			metadata.mapCapacity > v2MaxMaps ||
			binary.BigEndian.Uint16(payload[18:20]) != 0 ||
			binary.BigEndian.Uint32(payload[20:24]) != 0 {
			return metadata, fmt.Errorf("invalid TARGET_MAPS payload")
		}
	case commandHWBPAdd, commandHWBPAddCapture:
		metadata.targetHandle = binary.BigEndian.Uint64(payload[0:8])
		tid := binary.BigEndian.Uint32(payload[8:12])
		breakpointType := binary.BigEndian.Uint32(payload[12:16])
		address := binary.BigEndian.Uint64(payload[16:24])
		length := binary.BigEndian.Uint32(payload[24:28])
		flags := binary.BigEndian.Uint32(payload[28:32])
		if metadata.targetHandle == 0 || tid == 0 || tid > 0x7fffffff || flags != 0 ||
			!validBreakpoint(breakpointType, address, length) {
			return metadata, fmt.Errorf("invalid HWBP_ADD payload")
		}
		if command == commandHWBPAddCapture {
			if err := validateCaptureAddPayload(payload); err != nil {
				return metadata, err
			}
		}
	case commandHWBPEnable, commandHWBPDisable:
		metadata.breakpointHandle = binary.BigEndian.Uint64(payload)
		if metadata.breakpointHandle == 0 {
			return metadata, fmt.Errorf("HWBP control handle must be nonzero")
		}
	case commandHWBPClear:
		metadata.breakpointHandle = binary.BigEndian.Uint64(payload)
	case commandHWBPGetHits:
		metadata.breakpointHandle = binary.BigEndian.Uint64(payload[0:8])
		metadata.afterSequence = binary.BigEndian.Uint64(payload[8:16])
		metadata.hitCapacity = binary.BigEndian.Uint16(payload[16:18])
		waitMS := binary.BigEndian.Uint16(payload[18:20])
		flags := binary.BigEndian.Uint32(payload[20:24])
		if metadata.breakpointHandle == 0 || metadata.hitCapacity == 0 ||
			metadata.hitCapacity > v2MaxHits || waitMS > v2MaxWaitMS || flags != 0 {
			return metadata, fmt.Errorf("invalid HWBP_GET_HITS payload")
		}
	case commandSWSampleAdd:
		metadata.targetHandle = binary.BigEndian.Uint64(payload[0:8])
		tid := binary.BigEndian.Uint32(payload[8:12])
		periodNS := binary.BigEndian.Uint64(payload[16:24])
		pcStart := binary.BigEndian.Uint64(payload[24:32])
		pcEnd := binary.BigEndian.Uint64(payload[32:40])
		flags := binary.BigEndian.Uint32(payload[40:44])
		if metadata.targetHandle == 0 || tid == 0 || tid > 0x7fffffff ||
			binary.BigEndian.Uint32(payload[12:16]) != 0 ||
			periodNS < v2SamplePeriodMinNS || periodNS > v2SamplePeriodMaxNS ||
			flags&^uint32(v2SampleConfigPCFilter) != 0 ||
			binary.BigEndian.Uint32(payload[44:48]) != 0 {
			return metadata, fmt.Errorf("invalid SW_SAMPLE_ADD payload")
		}
		if flags&v2SampleConfigPCFilter != 0 {
			if pcStart == 0 || pcEnd <= pcStart {
				return metadata, fmt.Errorf("invalid SW_SAMPLE_ADD PC filter")
			}
		} else if pcStart != 0 || pcEnd != 0 {
			return metadata, fmt.Errorf("SW_SAMPLE_ADD range requires PC filter flag")
		}
	case commandSWSampleEnable, commandSWSampleDisable:
		metadata.samplerHandle = binary.BigEndian.Uint64(payload)
		if metadata.samplerHandle == 0 {
			return metadata, fmt.Errorf("software sampler handle must be nonzero")
		}
	case commandSWSampleClear:
		metadata.samplerHandle = binary.BigEndian.Uint64(payload)
	case commandSWSampleGet:
		metadata.samplerHandle = binary.BigEndian.Uint64(payload[0:8])
		metadata.afterSequence = binary.BigEndian.Uint64(payload[8:16])
		metadata.hitCapacity = binary.BigEndian.Uint16(payload[16:18])
		waitMS := binary.BigEndian.Uint16(payload[18:20])
		flags := binary.BigEndian.Uint32(payload[20:24])
		if metadata.samplerHandle == 0 || metadata.hitCapacity == 0 ||
			metadata.hitCapacity > v2MaxHits || waitMS > v2MaxWaitMS || flags != 0 {
			return metadata, fmt.Errorf("invalid SW_SAMPLE_GET payload")
		}
	case commandObserverAdd:
		metadata.targetHandle = binary.BigEndian.Uint64(payload[0:8])
		tid := binary.BigEndian.Uint32(payload[8:12])
		flags := binary.BigEndian.Uint32(payload[12:16])
		configuredStart := binary.BigEndian.Uint64(payload[16:24])
		configuredEnd := binary.BigEndian.Uint64(payload[24:32])
		triggerStart := binary.BigEndian.Uint64(payload[32:40])
		triggerEnd := binary.BigEndian.Uint64(payload[40:48])
		stackOffset := uint32(0)
		stackSize := uint32(0)
		if len(payload) == v2ObserverAddSizeStack {
			stackOffset = binary.BigEndian.Uint32(payload[64:68])
			stackSize = binary.BigEndian.Uint32(payload[68:72])
		}
		knownFlags := uint32(v2ObserverTidFilter | v2ObserverConfiguredRange |
			v2ObserverTriggerRange | v2ObserverStackCapture)
		if metadata.targetHandle == 0 || tid > 0x7fffffff ||
			flags & ^knownFlags != 0 || (tid != 0) != (flags&v2ObserverTidFilter != 0) ||
			binary.BigEndian.Uint64(payload[48:56]) != 0 ||
			binary.BigEndian.Uint64(payload[56:64]) != 0 {
			return metadata, fmt.Errorf("invalid OBSERVER_ADD payload")
		}
		if flags&v2ObserverConfiguredRange != 0 {
			if configuredStart == 0 || configuredEnd <= configuredStart {
				return metadata, fmt.Errorf("invalid observer configured range")
			}
		} else if configuredStart != 0 || configuredEnd != 0 {
			return metadata, fmt.Errorf("observer configured range lacks flag")
		}
		if flags&v2ObserverTriggerRange != 0 {
			if triggerStart == 0 || triggerEnd <= triggerStart {
				return metadata, fmt.Errorf("invalid observer trigger range")
			}
		} else if triggerStart != 0 || triggerEnd != 0 {
			return metadata, fmt.Errorf("observer trigger range lacks flag")
		}
		if flags&v2ObserverStackCapture != 0 {
			if stackSize == 0 || stackSize > v2ObserverStackDataMax ||
				stackOffset > v2ObserverStackOffsetMax-stackSize {
				return metadata, fmt.Errorf("invalid observer stack capture")
			}
		} else if stackOffset != 0 || stackSize != 0 {
			return metadata, fmt.Errorf("observer stack capture lacks flag")
		}
	case commandObserverEnable, commandObserverDisable:
		metadata.observerHandle = binary.BigEndian.Uint64(payload)
		if metadata.observerHandle == 0 {
			return metadata, fmt.Errorf("observer handle must be nonzero")
		}
	case commandObserverClear:
		metadata.observerHandle = binary.BigEndian.Uint64(payload)
	case commandObserverGet:
		metadata.observerHandle = binary.BigEndian.Uint64(payload[0:8])
		metadata.afterSequence = binary.BigEndian.Uint64(payload[8:16])
		metadata.hitCapacity = binary.BigEndian.Uint16(payload[16:18])
		waitMS := binary.BigEndian.Uint16(payload[18:20])
		if metadata.observerHandle == 0 || metadata.hitCapacity == 0 ||
			metadata.hitCapacity > v2MaxHits || waitMS > v2MaxWaitMS ||
			binary.BigEndian.Uint32(payload[20:24]) != 0 {
			return metadata, fmt.Errorf("invalid OBSERVER_GET payload")
		}
	case commandSnapshotSubscribe, commandSnapshotUpdate:
		metadata.snapshotStream = binary.BigEndian.Uint64(payload[0:8])
		count := int(binary.BigEndian.Uint16(payload[8:10]))
		if metadata.snapshotStream == 0 || count < 1 || count > v2MaxBatch ||
			binary.BigEndian.Uint16(payload[10:12]) != v2SnapshotVersion ||
			len(payload) != 12+count*12 {
			return metadata, fmt.Errorf("invalid SNAPSHOT control payload")
		}
		for index := 0; index < count; index++ {
			item := payload[12+index*12 : 12+(index+1)*12]
			if binary.BigEndian.Uint64(item[0:8]) == 0 ||
				binary.BigEndian.Uint16(item[8:10]) == 0 ||
				binary.BigEndian.Uint16(item[8:10]) > v2MaxReadSize ||
				binary.BigEndian.Uint16(item[10:12]) != 0 {
				return metadata, fmt.Errorf("invalid SNAPSHOT descriptor %d", index)
			}
		}
	case commandSnapshotRead:
		metadata.snapshotStream = binary.BigEndian.Uint64(payload[0:8])
		metadata.snapshotAfter = binary.BigEndian.Uint64(payload[8:16])
		waitMS := binary.BigEndian.Uint16(payload[16:18])
		metadata.snapshotCapacity = binary.BigEndian.Uint16(payload[18:20])
		if metadata.snapshotStream == 0 || waitMS > v2MaxWaitMS ||
			metadata.snapshotCapacity == 0 || metadata.snapshotCapacity > v2MaxBatch ||
			binary.BigEndian.Uint32(payload[20:24]) != v2SnapshotVersion {
			return metadata, fmt.Errorf("invalid SNAPSHOT_READ payload")
		}
	case commandSnapshotUnsubscribe:
		metadata.snapshotStream = binary.BigEndian.Uint64(payload[0:8])
		if metadata.snapshotStream == 0 ||
			binary.BigEndian.Uint16(payload[8:10]) != v2SnapshotVersion ||
			binary.BigEndian.Uint16(payload[10:12]) != 0 ||
			binary.BigEndian.Uint32(payload[12:16]) != 0 {
			return metadata, fmt.Errorf("invalid SNAPSHOT_UNSUBSCRIBE payload")
		}
	default:
		return metadata, fmt.Errorf("command %d has no payload validator", command)
	}
	if protocolVersion == protocolVersion1 && command >= commandTargetOpen {
		return metadata, fmt.Errorf("protocol version 1 received a version 2 command")
	}
	return metadata, nil
}

func validateBatchPayload(payload []byte, baseSize int,
	hasHandle bool) ([]uint16, error) {
	if len(payload) < baseSize {
		return nil, fmt.Errorf("batch payload is too short")
	}
	countOffset := 4
	if hasHandle {
		countOffset = 8
	}
	count := int(binary.BigEndian.Uint16(payload[countOffset : countOffset+2]))
	if count < 1 || count > v2MaxBatch || len(payload) != baseSize+count*12 {
		return nil, fmt.Errorf("invalid batch metadata")
	}
	if !hasHandle {
		pid := binary.BigEndian.Uint32(payload[:4])
		if pid == 0 || pid > 0x7fffffff || binary.BigEndian.Uint16(payload[6:8]) != 0 {
			return nil, fmt.Errorf("invalid BATCH_READ metadata")
		}
	}
	sizes := make([]uint16, count)
	for index := 0; index < count; index++ {
		item := payload[baseSize+index*12 : baseSize+(index+1)*12]
		readSize := binary.BigEndian.Uint16(item[8:10])
		if readSize == 0 || readSize > v2MaxReadSize ||
			binary.BigEndian.Uint16(item[10:12]) != 0 {
			return nil, fmt.Errorf("invalid batch item %d", index)
		}
		sizes[index] = readSize
	}
	return sizes, nil
}

func validBreakpoint(breakpointType uint32, address uint64, length uint32) bool {
	if address == 0 || address > ^uint64(0)-uint64(length) {
		return false
	}
	if breakpointType == 4 {
		return length == 4 && address%4 == 0
	}
	if breakpointType < 1 || breakpointType > 3 ||
		(length != 1 && length != 2 && length != 4 && length != 8) {
		return false
	}
	return address%8+uint64(length) <= 8
}

func validateCaptureAddPayload(payload []byte) error {
	if len(payload) < v2CaptureAddBase+v2CaptureDescriptorSize ||
		binary.BigEndian.Uint16(payload[32:34]) != v2CaptureVersion ||
		binary.BigEndian.Uint16(payload[38:40]) != 0 {
		return fmt.Errorf("invalid HWBP_ADD_CAPTURE metadata")
	}
	count := int(binary.BigEndian.Uint16(payload[34:36]))
	dataSize := int(binary.BigEndian.Uint16(payload[36:38]))
	if count < 1 || count > v2CaptureMaxItems || dataSize < 1 ||
		dataSize > v2CaptureDataMax ||
		len(payload) != v2CaptureAddBase+count*v2CaptureDescriptorSize {
		return fmt.Errorf("invalid HWBP_ADD_CAPTURE descriptor count")
	}
	packedSize := 0
	for index := 0; index < count; index++ {
		descriptor := payload[v2CaptureAddBase+index*v2CaptureDescriptorSize : v2CaptureAddBase+(index+1)*v2CaptureDescriptorSize]
		mode := binary.BigEndian.Uint16(descriptor[0:2])
		register := binary.BigEndian.Uint16(descriptor[2:4])
		size := int(binary.BigEndian.Uint16(descriptor[4:6]))
		address := binary.BigEndian.Uint64(descriptor[8:16])
		offset := int64(binary.BigEndian.Uint64(descriptor[16:24]))
		if size < 1 || size > v2CaptureItemMax ||
			binary.BigEndian.Uint16(descriptor[6:8]) != 0 ||
			packedSize > v2CaptureDataMax-size {
			return fmt.Errorf("invalid HWBP_ADD_CAPTURE descriptor %d", index)
		}
		switch mode {
		case 1:
			if register != 0 || address == 0 || offset != 0 ||
				address > ^uint64(0)-uint64(size) {
				return fmt.Errorf("invalid absolute capture descriptor %d", index)
			}
		case 2:
			if register > v2CaptureRegisterPC || address != 0 {
				return fmt.Errorf("invalid register capture descriptor %d", index)
			}
		default:
			return fmt.Errorf("invalid capture mode in descriptor %d", index)
		}
		packedSize += size
	}
	if packedSize != dataSize {
		return fmt.Errorf("HWBP_ADD_CAPTURE data size mismatch")
	}
	return nil
}

func validProcessName(name []byte) bool {
	if len(name) != v2ProcessNameSize {
		return false
	}
	length := bytes.IndexByte(name, 0)
	if length <= 0 {
		return false
	}
	for _, value := range name[length+1:] {
		if value != 0 {
			return false
		}
	}
	return true
}

func validateResponse(protocolVersion, command uint16, responseID uint32,
	responseSize int, responseStatus int32, requestCommand uint16,
	requestID uint32) error {
	if command != requestCommand || responseID != requestID {
		return fmt.Errorf("upstream response does not match request")
	}
	if responseStatus > 0 {
		return fmt.Errorf("upstream returned a positive status")
	}
	if responseStatus != 0 {
		if responseSize != 0 {
			return fmt.Errorf("error response contains a payload")
		}
		return nil
	}
	switch command {
	case commandPing:
		if responseSize > 64 {
			return fmt.Errorf("PING response exceeds 64 bytes")
		}
	case commandInfo:
		expectedSize := 16
		if protocolVersion == protocolVersion2 {
			expectedSize = 32
		}
		if responseSize != expectedSize {
			return fmt.Errorf("INFO response must be %d bytes", expectedSize)
		}
	case commandBatchRead:
		if responseSize < 4 || responseSize > 4+128*(8+256) {
			return fmt.Errorf("invalid BATCH_READ response size")
		}
	case commandTargetOpen:
		if responseSize != 16 {
			return fmt.Errorf("TARGET_OPEN response must be 16 bytes")
		}
	case commandTargetClose, commandHWBPEnable, commandHWBPDisable,
		commandHWBPClear, commandSWSampleEnable, commandSWSampleDisable,
		commandSWSampleClear, commandObserverEnable, commandObserverDisable,
		commandObserverClear, commandSessionReset:
		if responseSize != 0 {
			return fmt.Errorf("command %d response must be empty", command)
		}
	case commandTargetBatchRead:
		if responseSize < 4 || responseSize > 4+128*(8+256) {
			return fmt.Errorf("invalid TARGET_BATCH_READ response size")
		}
	case commandProcessFind:
		if responseSize < 4 || responseSize > 4+v2MaxProcesses*32 {
			return fmt.Errorf("invalid PROCESS_FIND response size")
		}
	case commandProcessScan:
		if responseSize < v2ScanReplyBase ||
			responseSize > v2ScanReplyBase+v2MaxScanResults*v2ScanRecordSize {
			return fmt.Errorf("invalid PROCESS_SCAN response size")
		}
	case commandTargetMaps:
		if responseSize < 16 || responseSize > 16+v2MaxMaps*v2MapRecordSize {
			return fmt.Errorf("invalid TARGET_MAPS response size")
		}
	case commandHWBPAdd, commandHWBPAddCapture:
		if responseSize != 8 {
			return fmt.Errorf("HWBP add response must be 8 bytes")
		}
	case commandSWSampleAdd:
		if responseSize != 8 {
			return fmt.Errorf("SW_SAMPLE_ADD response must be 8 bytes")
		}
	case commandObserverAdd:
		if responseSize != 8 {
			return fmt.Errorf("OBSERVER_ADD response must be 8 bytes")
		}
	case commandHWBPGetHits:
		if responseSize < 40 || responseSize > maxFramePayload {
			return fmt.Errorf("invalid HWBP_GET_HITS response size")
		}
	case commandSWSampleGet:
		if responseSize < 40 || responseSize > 40+v2MaxHits*v2SampleRecordSize {
			return fmt.Errorf("invalid SW_SAMPLE_GET response size")
		}
	case commandObserverGet:
		if responseSize < 40 ||
			responseSize > 40+v2MaxHits*v2ObserverRecordSizeStack {
			return fmt.Errorf("invalid OBSERVER_GET response size")
		}
	case commandSnapshotSubscribe, commandSnapshotUpdate:
		if responseSize != 16 {
			return fmt.Errorf("SNAPSHOT control response must be 16 bytes")
		}
	case commandSnapshotRead:
		if responseSize < v2SnapshotReplyBase+4 ||
			responseSize > v2SnapshotReplyBase+4+v2MaxBatch*(8+v2MaxReadSize) {
			return fmt.Errorf("invalid SNAPSHOT_READ response size")
		}
	case commandSnapshotUnsubscribe:
		if responseSize != 0 {
			return fmt.Errorf("SNAPSHOT_UNSUBSCRIBE response must be empty")
		}
	default:
		return fmt.Errorf("unexpected response command %d", command)
	}
	return nil
}

func validateResponsePayload(protocolVersion, command uint16, status int32,
	payload []byte, metadata requestMetadata) error {
	if status != 0 {
		return nil
	}
	switch command {
	case commandPing:
		if !equalBytes(payload, metadata.pingPayload) {
			return fmt.Errorf("PING response does not echo the request")
		}
	case commandInfo:
		return validateInfoPayload(protocolVersion, payload)
	case commandBatchRead, commandTargetBatchRead:
		return validateBatchResponse(payload, metadata.batchSizes)
	case commandTargetOpen:
		if binary.BigEndian.Uint64(payload[0:8]) == 0 ||
			binary.BigEndian.Uint64(payload[8:16]) == 0 {
			return fmt.Errorf("invalid TARGET_OPEN response")
		}
	case commandProcessFind:
		return validateProcessFindResponse(payload, metadata)
	case commandProcessScan:
		return validateProcessScanResponse(payload)
	case commandTargetMaps:
		return validateTargetMapsResponse(payload, metadata)
	case commandHWBPAdd, commandHWBPAddCapture:
		if binary.BigEndian.Uint64(payload) == 0 {
			return fmt.Errorf("invalid HWBP add response")
		}
	case commandSWSampleAdd:
		if binary.BigEndian.Uint64(payload) == 0 {
			return fmt.Errorf("invalid SW_SAMPLE_ADD response")
		}
	case commandObserverAdd:
		if binary.BigEndian.Uint64(payload) == 0 {
			return fmt.Errorf("invalid OBSERVER_ADD response")
		}
	case commandHWBPGetHits:
		return validateHitResponse(payload, metadata)
	case commandSWSampleGet:
		return validateSoftwareSampleResponse(payload, metadata)
	case commandObserverGet:
		return validateObserverResponse(payload, metadata)
	case commandSnapshotSubscribe:
		if binary.BigEndian.Uint64(payload[0:8]) == 0 ||
			binary.BigEndian.Uint64(payload[8:16]) == 0 {
			return fmt.Errorf("invalid SNAPSHOT_SUBSCRIBE response")
		}
	case commandSnapshotUpdate:
		if binary.BigEndian.Uint64(payload[0:8]) != metadata.snapshotStream ||
			binary.BigEndian.Uint64(payload[8:16]) == 0 {
			return fmt.Errorf("invalid SNAPSHOT_UPDATE response")
		}
	case commandSnapshotRead:
		return validateSnapshotResponse(payload, metadata)
	}
	return nil
}

func validateSnapshotResponse(payload []byte, metadata requestMetadata) error {
	if len(payload) < v2SnapshotReplyBase+4 ||
		binary.BigEndian.Uint64(payload[0:8]) != metadata.snapshotStream ||
		binary.BigEndian.Uint64(payload[8:16]) <= metadata.snapshotAfter ||
		binary.BigEndian.Uint64(payload[16:24]) == 0 ||
		binary.BigEndian.Uint64(payload[24:32]) == 0 ||
		binary.BigEndian.Uint16(payload[34:36])&^uint16(v2SnapshotFlagMask) != 0 ||
		binary.BigEndian.Uint16(payload[60:62]) > v2SnapshotRingSlots ||
		binary.BigEndian.Uint16(payload[62:64]) != 0 {
		return fmt.Errorf("invalid SNAPSHOT_READ response metadata")
	}
	count := int(binary.BigEndian.Uint16(payload[32:34]))
	if count < 1 || count > int(metadata.snapshotCapacity) {
		return fmt.Errorf("invalid SNAPSHOT_READ response count")
	}
	return validateSnapshotBatchResponse(payload[v2SnapshotReplyBase:], count)
}

func validateSnapshotBatchResponse(payload []byte, expectedCount int) error {
	if len(payload) < 4 || binary.BigEndian.Uint16(payload[0:2]) != uint16(expectedCount) ||
		binary.BigEndian.Uint16(payload[2:4]) != 0 {
		return fmt.Errorf("invalid SNAPSHOT_READ batch metadata")
	}
	offset := 4
	for index := 0; index < expectedCount; index++ {
		if offset+8 > len(payload) {
			return fmt.Errorf("truncated SNAPSHOT_READ item %d", index)
		}
		itemStatus := int32(binary.BigEndian.Uint32(payload[offset : offset+4]))
		dataSize := int(binary.BigEndian.Uint16(payload[offset+4 : offset+6]))
		if binary.BigEndian.Uint16(payload[offset+6:offset+8]) != 0 || dataSize > v2MaxReadSize ||
			(itemStatus < 0 && dataSize != 0) ||
			(itemStatus >= 0 && itemStatus != int32(dataSize)) {
			return fmt.Errorf("invalid SNAPSHOT_READ item %d", index)
		}
		offset += 8 + dataSize
		if offset > len(payload) {
			return fmt.Errorf("truncated SNAPSHOT_READ data %d", index)
		}
	}
	if offset != len(payload) {
		return fmt.Errorf("extra SNAPSHOT_READ response bytes")
	}
	return nil
}

func validateProcessFindResponse(payload []byte, metadata requestMetadata) error {
	if len(payload) < 4 || len(metadata.processName) != v2ProcessNameSize ||
		binary.BigEndian.Uint16(payload[2:4]) != 0 {
		return fmt.Errorf("invalid PROCESS_FIND response metadata")
	}
	count := int(binary.BigEndian.Uint16(payload[:2]))
	if count > v2MaxProcesses || len(payload) != 4+count*32 {
		return fmt.Errorf("invalid PROCESS_FIND response count")
	}
	for index := 0; index < count; index++ {
		record := payload[4+index*32 : 4+(index+1)*32]
		if binary.BigEndian.Uint32(record[0:4]) == 0 ||
			binary.BigEndian.Uint32(record[0:4]) > 0x7fffffff ||
			binary.BigEndian.Uint32(record[4:8]) != 0 ||
			binary.BigEndian.Uint64(record[8:16]) == 0 ||
			!validProcessName(record[16:32]) ||
			!equalBytes(record[16:32], metadata.processName) {
			return fmt.Errorf("invalid PROCESS_FIND response record %d", index)
		}
	}
	return nil
}

func validateProcessScanResponse(payload []byte) error {
	if len(payload) < v2ScanReplyBase ||
		binary.BigEndian.Uint16(payload[2:4]) != 0 {
		return fmt.Errorf("invalid PROCESS_SCAN response metadata")
	}
	count := int(binary.BigEndian.Uint16(payload[:2]))
	if count > v2MaxScanResults ||
		len(payload) != v2ScanReplyBase+count*v2ScanRecordSize {
		return fmt.Errorf("invalid PROCESS_SCAN response count")
	}
	for index := 0; index < count; index++ {
		record := payload[v2ScanReplyBase+index*v2ScanRecordSize : v2ScanReplyBase+(index+1)*v2ScanRecordSize]
		if binary.BigEndian.Uint32(record[0:4]) == 0 ||
			binary.BigEndian.Uint32(record[0:4]) > 0x7fffffff ||
			binary.BigEndian.Uint32(record[4:8]) != 0 ||
			binary.BigEndian.Uint64(record[8:16]) == 0 {
			return fmt.Errorf("invalid PROCESS_SCAN response record %d", index)
		}
	}
	return nil
}

func validateTargetMapsResponse(payload []byte, metadata requestMetadata) error {
	if len(payload) < 16 || metadata.targetHandle == 0 || metadata.mapCapacity == 0 ||
		binary.BigEndian.Uint16(payload[10:12]) != v2MapRecordSize {
		return fmt.Errorf("invalid TARGET_MAPS response metadata")
	}
	nextAfterStart := binary.BigEndian.Uint64(payload[0:8])
	count := int(binary.BigEndian.Uint16(payload[8:10]))
	flags := binary.BigEndian.Uint32(payload[12:16])
	if count > int(metadata.mapCapacity) || flags&^uint32(v2MapResultMore) != 0 ||
		(nextAfterStart != 0) != (flags != 0) ||
		len(payload) != 16+count*v2MapRecordSize {
		return fmt.Errorf("invalid TARGET_MAPS response count")
	}
	previousStart := metadata.mapAfterStart
	for index := 0; index < count; index++ {
		record := payload[16+index*v2MapRecordSize : 16+(index+1)*v2MapRecordSize]
		start := binary.BigEndian.Uint64(record[0:8])
		end := binary.BigEndian.Uint64(record[8:16])
		fileOffset := binary.BigEndian.Uint64(record[16:24])
		mapFlags := binary.BigEndian.Uint32(record[24:28])
		nameLength := int(binary.BigEndian.Uint16(record[28:30]))
		name := record[32:96]
		if start == 0 || end <= start || start <= previousStart ||
			mapFlags&^uint32(v2MapKnownFlags) != 0 || nameLength >= v2MapNameSize ||
			binary.BigEndian.Uint16(record[30:32]) != 0 || name[nameLength] != 0 ||
			!allZero(name[nameLength+1:]) ||
			(mapFlags&v2MapFile == 0 && (fileOffset != 0 || nameLength != 0)) {
			return fmt.Errorf("invalid TARGET_MAPS response record %d", index)
		}
		previousStart = start
	}
	if flags != 0 && (count == 0 || nextAfterStart != previousStart) {
		return fmt.Errorf("invalid TARGET_MAPS response cursor")
	}
	return nil
}

func allZero(data []byte) bool {
	for _, value := range data {
		if value != 0 {
			return false
		}
	}
	return true
}

func validateInfoPayload(protocolVersion uint16, payload []byte) error {
	if protocolVersion == protocolVersion1 {
		if len(payload) != 16 || binary.BigEndian.Uint16(payload[0:2]) != v1GatewayAPIVersion ||
			binary.BigEndian.Uint16(payload[2:4]) != protocolVersion1 ||
			binary.BigEndian.Uint16(payload[8:10]) != v2MaxBatch ||
			binary.BigEndian.Uint16(payload[10:12]) != v2MaxReadSize ||
			binary.BigEndian.Uint16(payload[14:16]) != 0 {
			return fmt.Errorf("invalid protocol version 1 INFO response")
		}
		return nil
	}
	if len(payload) != 32 {
		return fmt.Errorf("invalid protocol version 2 INFO response")
	}
	capabilities := binary.BigEndian.Uint32(payload[4:8])
	if binary.BigEndian.Uint16(payload[0:2]) != v2GatewayAPIVersion ||
		binary.BigEndian.Uint16(payload[2:4]) != protocolVersion2 ||
		capabilities&ProtocolV2RequiredCapabilities != ProtocolV2RequiredCapabilities ||
		binary.BigEndian.Uint16(payload[8:10]) != v2MaxBatch ||
		binary.BigEndian.Uint16(payload[10:12]) != v2MaxReadSize ||
		binary.BigEndian.Uint16(payload[12:14]) != 0 ||
		binary.BigEndian.Uint16(payload[14:16]) != v2MaxTargets ||
		binary.BigEndian.Uint16(payload[16:18]) != v2MaxBreakpoints ||
		binary.BigEndian.Uint16(payload[18:20]) != v2MaxHits ||
		binary.BigEndian.Uint16(payload[20:22]) != v2HitRecordSize ||
		binary.BigEndian.Uint16(payload[22:24]) != v2SessionLeaseMS ||
		binary.BigEndian.Uint16(payload[24:26]) != v2MaxWaitMS ||
		binary.BigEndian.Uint16(payload[26:28]) != 0 ||
		binary.BigEndian.Uint32(payload[28:32]) != 0 {
		return fmt.Errorf("invalid protocol version 2 INFO response")
	}
	return nil
}

func validateBatchResponse(payload []byte, expectedSizes []uint16) error {
	if len(payload) < 4 || binary.BigEndian.Uint16(payload[2:4]) != 0 {
		return fmt.Errorf("invalid BATCH_READ response metadata")
	}
	count := int(binary.BigEndian.Uint16(payload[:2]))
	if count < 1 || count > v2MaxBatch || count != len(expectedSizes) {
		return fmt.Errorf("invalid BATCH_READ response count")
	}
	offset := 4
	for index := 0; index < count; index++ {
		if offset+8 > len(payload) {
			return fmt.Errorf("truncated BATCH_READ response item %d", index)
		}
		itemStatus := int32(binary.BigEndian.Uint32(payload[offset : offset+4]))
		dataSize := int(binary.BigEndian.Uint16(payload[offset+4 : offset+6]))
		if binary.BigEndian.Uint16(payload[offset+6:offset+8]) != 0 ||
			dataSize > int(expectedSizes[index]) {
			return fmt.Errorf("invalid BATCH_READ response item %d", index)
		}
		if (itemStatus < 0 && dataSize != 0) ||
			(itemStatus >= 0 && itemStatus != int32(dataSize)) {
			return fmt.Errorf("inconsistent BATCH_READ response item %d", index)
		}
		offset += 8
		if offset+dataSize > len(payload) {
			return fmt.Errorf("truncated BATCH_READ response data %d", index)
		}
		offset += dataSize
	}
	if offset != len(payload) {
		return fmt.Errorf("extra BATCH_READ response bytes")
	}
	return nil
}

func validateHitResponse(payload []byte, metadata requestMetadata) error {
	if len(payload) < 40 || binary.BigEndian.Uint64(payload[0:8]) != metadata.breakpointHandle ||
		binary.BigEndian.Uint32(payload[12:16]) != 0 {
		return fmt.Errorf("invalid HWBP_GET_HITS response metadata")
	}
	recordSize := int(binary.BigEndian.Uint16(payload[10:12]))
	if recordSize != v2HitRecordSize && recordSize != v2CaptureHitRecordSize {
		return fmt.Errorf("invalid HWBP_GET_HITS record size")
	}
	if recordSize == v2CaptureHitRecordSize && metadata.hitCapacity > v2CaptureMaxHits {
		return fmt.Errorf("capture hit capacity exceeds frame limit")
	}
	count := int(binary.BigEndian.Uint16(payload[8:10]))
	if count > int(metadata.hitCapacity) || len(payload) != 40+count*recordSize {
		return fmt.Errorf("invalid HWBP_GET_HITS response count")
	}
	nextSequence := binary.BigEndian.Uint64(payload[16:24])
	previousSequence := metadata.afterSequence
	for index := 0; index < count; index++ {
		record := payload[40+index*recordSize : 40+(index+1)*recordSize]
		sequence := binary.BigEndian.Uint64(record[8:16])
		expectedVersion := uint32(1)
		if recordSize == v2CaptureHitRecordSize {
			expectedVersion = v2CaptureHitVersion
		}
		if sequence <= previousSequence || !validHitRecord(record, expectedVersion) {
			return fmt.Errorf("invalid HWBP hit record %d", index)
		}
		if recordSize == v2CaptureHitRecordSize {
			if err := validateCaptureHitRecord(record); err != nil {
				return fmt.Errorf("invalid HWBP capture record %d: %w", index, err)
			}
		}
		previousSequence = sequence
	}
	if count > 0 && nextSequence != previousSequence {
		return fmt.Errorf("HWBP next sequence does not match the final record")
	}
	return nil
}

func validateSoftwareSampleResponse(payload []byte, metadata requestMetadata) error {
	if len(payload) < 40 ||
		binary.BigEndian.Uint64(payload[0:8]) != metadata.samplerHandle ||
		binary.BigEndian.Uint16(payload[10:12]) != v2SampleRecordSize ||
		binary.BigEndian.Uint32(payload[12:16]) != 0 {
		return fmt.Errorf("invalid SW_SAMPLE_GET response metadata")
	}
	count := int(binary.BigEndian.Uint16(payload[8:10]))
	if count > int(metadata.hitCapacity) || len(payload) != 40+count*v2SampleRecordSize {
		return fmt.Errorf("invalid SW_SAMPLE_GET response count")
	}
	nextSequence := binary.BigEndian.Uint64(payload[16:24])
	previousSequence := metadata.afterSequence
	for index := 0; index < count; index++ {
		record := payload[40+index*v2SampleRecordSize : 40+(index+1)*v2SampleRecordSize]
		sequence := binary.BigEndian.Uint64(record[8:16])
		flags := binary.BigEndian.Uint32(record[36:40])
		if binary.BigEndian.Uint32(record[0:4]) != v2SampleRecordVersion ||
			binary.BigEndian.Uint32(record[4:8]) == 0 || sequence <= previousSequence ||
			int32(binary.BigEndian.Uint32(record[24:28])) <= 0 ||
			int32(binary.BigEndian.Uint32(record[28:32])) <= 0 ||
			flags&v2SampleUserMode == 0 ||
			flags&^uint32(v2SampleUserMode|v2SamplePCFilterMatch) != 0 ||
			binary.BigEndian.Uint32(record[324:328]) != 0 {
			return fmt.Errorf("invalid software sample record %d", index)
		}
		previousSequence = sequence
	}
	if count > 0 && nextSequence != previousSequence {
		return fmt.Errorf("software sample next sequence does not match the final record")
	}
	return nil
}

func validateObserverResponse(payload []byte, metadata requestMetadata) error {
	if len(payload) < 40 ||
		binary.BigEndian.Uint64(payload[0:8]) != metadata.observerHandle ||
		binary.BigEndian.Uint32(payload[12:16]) != 0 {
		return fmt.Errorf("invalid OBSERVER_GET response metadata")
	}
	recordSize := int(binary.BigEndian.Uint16(payload[10:12]))
	expectedVersion := uint32(v2ObserverRecordVersion)
	if recordSize == v2ObserverRecordSizeStack {
		expectedVersion = v2ObserverRecordVersionStack
	} else if recordSize != v2ObserverRecordSize {
		return fmt.Errorf("invalid OBSERVER_GET record size")
	}
	count := int(binary.BigEndian.Uint16(payload[8:10]))
	if count > int(metadata.hitCapacity) ||
		len(payload) != 40+count*recordSize {
		return fmt.Errorf("invalid OBSERVER_GET response count")
	}
	nextSequence := binary.BigEndian.Uint64(payload[16:24])
	previousSequence := metadata.afterSequence
	for index := 0; index < count; index++ {
		record := payload[40+index*recordSize : 40+(index+1)*recordSize]
		sequence := binary.BigEndian.Uint64(record[8:16])
		flags := binary.BigEndian.Uint32(record[4:8])
		typ := binary.BigEndian.Uint32(record[52:56])
		length := binary.BigEndian.Uint32(record[56:60])
		x2Status := int32(binary.BigEndian.Uint32(record[80:84]))
		if binary.BigEndian.Uint32(record[0:4]) != expectedVersion ||
			sequence <= previousSequence || flags&v2ObserverUserMode == 0 ||
			flags & ^uint32(v2ObserverUserMode|v2ObserverX2Captured|v2ObserverSpCaptured) != 0 ||
			int32(binary.BigEndian.Uint32(record[40:44])) <= 0 ||
			int32(binary.BigEndian.Uint32(record[44:48])) <= 0 ||
			!validBreakpoint(typ, binary.BigEndian.Uint64(record[24:32]), length) ||
			binary.BigEndian.Uint32(record[60:64]) != 0 ||
			binary.BigEndian.Uint64(record[64:72]) == 0 ||
			binary.BigEndian.Uint64(record[72:80]) !=
				binary.BigEndian.Uint64(record[104:112]) ||
			binary.BigEndian.Uint32(record[84:88]) != v2ObserverX2Size ||
			binary.BigEndian.Uint64(record[344:352]) == 0 ||
			binary.BigEndian.Uint32(record[372:376]) != 0 ||
			binary.BigEndian.Uint32(record[388:392]) != 0 {
			return fmt.Errorf("invalid observer record %d", index)
		}
		if x2Status == v2ObserverX2Size {
			if flags&v2ObserverX2Captured == 0 {
				return fmt.Errorf("observer record %d lacks x2 captured flag", index)
			}
		} else if x2Status != -14 || flags&v2ObserverX2Captured != 0 ||
			!bytes.Equal(record[376:388], make([]byte, v2ObserverX2Size)) {
			return fmt.Errorf("invalid observer x2 status in record %d", index)
		}
		if recordSize == v2ObserverRecordSizeStack {
			spStatus := int32(binary.BigEndian.Uint32(record[408:412]))
			spSize := binary.BigEndian.Uint32(record[412:416])
			if flags&v2ObserverSpCaptured != 0 {
				if spStatus <= 0 || spStatus != int32(spSize) ||
					spSize > v2ObserverStackDataMax {
					return fmt.Errorf("invalid observer sp capture in record %d", index)
				}
			} else if spStatus != -14 || spSize != 0 ||
				!bytes.Equal(record[392:408], make([]byte, v2ObserverStackDataMax)) {
				return fmt.Errorf("invalid observer sp status in record %d", index)
			}
		}
		previousSequence = sequence
	}
	if count > 0 && nextSequence != previousSequence {
		return fmt.Errorf("observer next sequence does not match the final record")
	}
	return nil
}

func validHitRecord(record []byte, expectedVersion uint32) bool {
	breakpointType := binary.BigEndian.Uint32(record[52:56])
	address := binary.BigEndian.Uint64(record[24:32])
	length := binary.BigEndian.Uint32(record[56:60])
	flags := binary.BigEndian.Uint32(record[60:64])
	return binary.BigEndian.Uint32(record[0:4]) == expectedVersion &&
		binary.BigEndian.Uint32(record[4:8]) != 0 &&
		int32(binary.BigEndian.Uint32(record[40:44])) > 0 &&
		int32(binary.BigEndian.Uint32(record[44:48])) > 0 &&
		validBreakpoint(breakpointType, address, length) && flags&^uint32(3) == 0 &&
		binary.BigEndian.Uint32(record[348:352]) == 0
}

func validateCaptureHitRecord(record []byte) error {
	if len(record) != v2CaptureHitRecordSize ||
		binary.BigEndian.Uint32(record[352:356]) != v2CaptureVersion ||
		binary.BigEndian.Uint16(record[358:360]) != 0 ||
		binary.BigEndian.Uint32(record[364:368]) != 0 {
		return fmt.Errorf("invalid capture metadata")
	}
	count := int(binary.BigEndian.Uint16(record[356:358]))
	dataSize := int(binary.BigEndian.Uint32(record[360:364]))
	if count < 1 || count > v2CaptureMaxItems || dataSize < 1 || dataSize > v2CaptureDataMax {
		return fmt.Errorf("invalid capture count or data size")
	}
	packedSize := 0
	for index := 0; index < count; index++ {
		result := record[368+index*v2CaptureResultSize : 368+(index+1)*v2CaptureResultSize]
		address := binary.BigEndian.Uint64(result[0:8])
		requested := int(binary.BigEndian.Uint32(result[8:12]))
		status := int32(binary.BigEndian.Uint32(result[12:16]))
		dataOffset := int(binary.BigEndian.Uint32(result[16:20]))
		resultSize := int(binary.BigEndian.Uint32(result[20:24]))
		if requested < 1 || requested > v2CaptureItemMax || dataOffset != packedSize ||
			packedSize > dataSize-requested {
			return fmt.Errorf("invalid capture result %d metadata", index)
		}
		data := record[560+dataOffset : 560+dataOffset+requested]
		if status < 0 {
			if status < -v2MaxErrno || resultSize != 0 || !bytesAreZero(data) {
				return fmt.Errorf("invalid failed capture result %d", index)
			}
		} else if address == 0 || status != int32(requested) || resultSize != requested {
			return fmt.Errorf("invalid successful capture result %d", index)
		}
		packedSize += requested
	}
	if packedSize != dataSize ||
		!bytesAreZero(record[368+count*v2CaptureResultSize:560]) ||
		!bytesAreZero(record[560+dataSize:]) {
		return fmt.Errorf("nonzero capture padding")
	}
	return nil
}

func bytesAreZero(data []byte) bool {
	for _, value := range data {
		if value != 0 {
			return false
		}
	}
	return true
}

func equalBytes(left, right []byte) bool {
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

func writeAll(destination net.Conn, data []byte, idleTimeout time.Duration) error {
	for len(data) > 0 {
		if err := destination.SetWriteDeadline(time.Now().Add(idleTimeout)); err != nil {
			return err
		}
		written, err := destination.Write(data)
		if err != nil {
			return err
		}
		if written == 0 {
			return io.ErrShortWrite
		}
		data = data[written:]
	}
	return nil
}

func isExpectedClose(err error) bool {
	return err == nil || errors.Is(err, io.EOF) || errors.Is(err, net.ErrClosed)
}

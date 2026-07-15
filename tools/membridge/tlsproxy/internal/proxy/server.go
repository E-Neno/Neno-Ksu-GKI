package proxy

import (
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
	frameHeaderSize  = 20
	maxFramePayload  = 64 * 1024
	commandAuth      = 1
	commandPing      = 2
	commandInfo      = 3
	commandBatchRead = 4

	capabilityBatchIOCTL     = 1 << 0
	capabilityPrivilegeSplit = 1 << 2
	capabilitySessionGate    = 1 << 3
	capabilityUnixUpstream   = 1 << 4

	NCMRequiredCapabilities = capabilityBatchIOCTL | capabilityPrivilegeSplit |
		capabilitySessionGate | capabilityUnixUpstream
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
	if state.Version != tls.VersionTLS13 || state.NegotiatedProtocol != ALPN ||
		len(state.VerifiedChains) == 0 {
		s.logRejectedConnection("TLS policy", raw.RemoteAddr(),
			fmt.Errorf("negotiated policy mismatch"))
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
		s.config.RequiredCapabilities); err != nil {
		s.logRejectedConnection("AUTH prelude", raw.RemoteAddr(), err)
		return
	}

	fingerprint := sha256.Sum256(state.PeerCertificates[0].Raw)
	s.queueLog("accepted %s client=%x", raw.RemoteAddr(), fingerprint[:8])
	if err := relayReadOnlyProtocol(tlsConnection, upstream, s.config.IdleTimeout); err != nil && !isExpectedClose(err) {
		s.queueLog("proxy %s: %v", raw.RemoteAddr(), err)
	}
}

func forwardAuthentication(client, upstream net.Conn, timeout time.Duration,
	requiredCapabilities uint32) error {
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
	if string(header[:4]) != "MBR1" || binary.BigEndian.Uint16(header[4:6]) != 1 ||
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
	if string(header[:4]) != "MBR1" || binary.BigEndian.Uint16(header[4:6]) != 1 ||
		binary.BigEndian.Uint16(header[6:8]) != commandAuth ||
		binary.BigEndian.Uint32(header[8:12]) != requestID ||
		binary.BigEndian.Uint32(header[12:16]) != 0 {
		return fmt.Errorf("invalid AUTH response")
	}
	if int32(binary.BigEndian.Uint32(header[16:20])) != 0 {
		if err := writeRaw(client, header); err != nil {
			return fmt.Errorf("return rejected AUTH response: %w", err)
		}
		return fmt.Errorf("daemon rejected AUTH")
	}
	if requiredCapabilities != 0 {
		if err := verifyUpstreamCapabilities(upstream, requiredCapabilities); err != nil {
			binary.BigEndian.PutUint32(header[16:20], 0xfffffff3) // -EACCES
			if writeErr := writeRaw(client, header); writeErr != nil {
				return fmt.Errorf("%v; return policy failure: %w", err, writeErr)
			}
			return err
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

func verifyUpstreamCapabilities(upstream net.Conn, required uint32) error {
	const (
		headerSize  = frameHeaderSize
		infoSize    = 16
		infoCommand = commandInfo
	)
	header := make([]byte, headerSize)
	payload := make([]byte, infoSize)
	defer clear(header)
	defer clear(payload)
	copy(header[:4], "MBR1")
	binary.BigEndian.PutUint16(header[4:6], 1)
	binary.BigEndian.PutUint16(header[6:8], infoCommand)
	if err := writeRaw(upstream, header); err != nil {
		return fmt.Errorf("request upstream INFO: %w", err)
	}
	if _, err := io.ReadFull(upstream, header); err != nil {
		return fmt.Errorf("read upstream INFO header: %w", err)
	}
	if string(header[:4]) != "MBR1" || binary.BigEndian.Uint16(header[4:6]) != 1 ||
		binary.BigEndian.Uint16(header[6:8]) != infoCommand ||
		binary.BigEndian.Uint32(header[8:12]) != 0 ||
		binary.BigEndian.Uint32(header[12:16]) != infoSize ||
		int32(binary.BigEndian.Uint32(header[16:20])) != 0 {
		return fmt.Errorf("upstream returned an invalid INFO response")
	}
	if _, err := io.ReadFull(upstream, payload); err != nil {
		return fmt.Errorf("read upstream INFO payload: %w", err)
	}
	capabilities := binary.BigEndian.Uint32(payload[4:8])
	if capabilities&required != required {
		return fmt.Errorf("upstream capabilities %#x do not satisfy required mask %#x",
			capabilities, required)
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

func relayReadOnlyProtocol(client, upstream net.Conn, idleTimeout time.Duration) error {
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
		command, requestID, payloadSize, status, err := parseFrameHeader(requestHeader)
		if err != nil {
			return fmt.Errorf("invalid client frame: %w", err)
		}
		if err := validateClientRequest(command, payloadSize, status, requestID); err != nil {
			return err
		}
		if _, err := io.ReadFull(client, payload[:payloadSize]); err != nil {
			return fmt.Errorf("read client payload: %w", err)
		}
		if command == commandBatchRead {
			if err := validateBatchPayload(payload[:payloadSize]); err != nil {
				return err
			}
		}
		expectedBatchCount := -1
		if command == commandBatchRead {
			expectedBatchCount = int(binary.BigEndian.Uint16(payload[4:6]))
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
			parseFrameHeader(responseHeader)
		if err != nil {
			return fmt.Errorf("invalid upstream frame: %w", err)
		}
		if err := validateResponse(responseCommand, responseID, responseSize,
			responseStatus, command, requestID); err != nil {
			return err
		}
		if _, err := io.ReadFull(upstream, responsePayload[:responseSize]); err != nil {
			return fmt.Errorf("read upstream payload: %w", err)
		}
		if err := validateResponsePayload(responseCommand, responseStatus,
			responsePayload[:responseSize], expectedBatchCount); err != nil {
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

func parseFrameHeader(header []byte) (uint16, uint32, int, int32, error) {
	if len(header) != frameHeaderSize || string(header[:4]) != "MBR1" ||
		binary.BigEndian.Uint16(header[4:6]) != 1 {
		return 0, 0, 0, 0, fmt.Errorf("bad magic or protocol version")
	}
	payloadSize := binary.BigEndian.Uint32(header[12:16])
	if payloadSize > maxFramePayload {
		return 0, 0, 0, 0, fmt.Errorf("payload exceeds %d bytes", maxFramePayload)
	}
	return binary.BigEndian.Uint16(header[6:8]), binary.BigEndian.Uint32(header[8:12]),
		int(payloadSize), int32(binary.BigEndian.Uint32(header[16:20])), nil
}

func validateClientRequest(command uint16, payloadSize int, status int32, requestID uint32) error {
	if requestID == 0 || status != 0 {
		return fmt.Errorf("invalid client request metadata")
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
		if payloadSize < 8 || payloadSize > 8+128*12 {
			return fmt.Errorf("invalid BATCH_READ payload size")
		}
	default:
		return fmt.Errorf("command %d is not allowed through TLS proxy", command)
	}
	return nil
}

func validateBatchPayload(payload []byte) error {
	if len(payload) < 8 {
		return fmt.Errorf("BATCH_READ payload is too short")
	}
	pid := binary.BigEndian.Uint32(payload[:4])
	count := int(binary.BigEndian.Uint16(payload[4:6]))
	if pid == 0 || pid > 0x7fffffff || count < 1 || count > 128 ||
		binary.BigEndian.Uint16(payload[6:8]) != 0 || len(payload) != 8+count*12 {
		return fmt.Errorf("invalid BATCH_READ metadata")
	}
	for index := 0; index < count; index++ {
		item := payload[8+index*12:]
		readSize := binary.BigEndian.Uint16(item[8:10])
		if readSize == 0 || readSize > 256 || binary.BigEndian.Uint16(item[10:12]) != 0 {
			return fmt.Errorf("invalid BATCH_READ item %d", index)
		}
	}
	return nil
}

func validateResponse(command uint16, responseID uint32, responseSize int,
	responseStatus int32, requestCommand uint16, requestID uint32) error {
	if command != requestCommand || responseID != requestID {
		return fmt.Errorf("upstream response does not match request")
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
		if responseSize != 16 {
			return fmt.Errorf("INFO response must be 16 bytes")
		}
	case commandBatchRead:
		if responseSize < 4 || responseSize > 4+128*(8+256) {
			return fmt.Errorf("invalid BATCH_READ response size")
		}
	default:
		return fmt.Errorf("unexpected response command %d", command)
	}
	return nil
}

func validateResponsePayload(command uint16, status int32, payload []byte,
	expectedCount int) error {
	if status != 0 || command != commandBatchRead {
		return nil
	}
	if len(payload) < 4 || binary.BigEndian.Uint16(payload[2:4]) != 0 {
		return fmt.Errorf("invalid BATCH_READ response metadata")
	}
	count := int(binary.BigEndian.Uint16(payload[:2]))
	if count < 1 || count > 128 || expectedCount >= 0 && count != expectedCount {
		return fmt.Errorf("invalid BATCH_READ response count")
	}
	offset := 4
	for index := 0; index < count; index++ {
		if offset+8 > len(payload) {
			return fmt.Errorf("truncated BATCH_READ response item %d", index)
		}
		itemStatus := int32(binary.BigEndian.Uint32(payload[offset : offset+4]))
		dataSize := int(binary.BigEndian.Uint16(payload[offset+4 : offset+6]))
		if binary.BigEndian.Uint16(payload[offset+6:offset+8]) != 0 || dataSize > 256 {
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

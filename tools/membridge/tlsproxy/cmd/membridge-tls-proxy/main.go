package main

import (
	"context"
	"flag"
	"log"
	"net"
	"os"
	"os/signal"
	"runtime"
	"runtime/debug"
	"time"

	"neno.local/membridge/tlsproxy/internal/hardening"
	"neno.local/membridge/tlsproxy/internal/proxy"
)

func main() {
	os.Exit(run())
}

func run() int {
	listenAddress := flag.String("listen", "127.0.0.1:27443", "numeric listen address")
	listenInterface := flag.String("interface", "", "Linux network interface to bind (NCM mode only)")
	allowNCMListen := flag.Bool("allow-ncm-listen", false, "explicitly allow a private/link-local NCM listener")
	peerIPValue := flag.String("peer-ip", "", "only accept this numeric client IP (required for NCM mode)")
	allowSharedUIDTest := flag.Bool("allow-shared-uid-test", false, "allow UID 9999 only for an explicit temporary NCM test")
	upstreamValue := flag.String("upstream", "unix:/data/adb/membridge/runtime/control.sock", "absolute unix:PATH")
	clientCA := flag.String("client-ca", "", "PEM client CA file")
	certificate := flag.String("cert", "", "PEM server certificate file")
	key := flag.String("key", "", "PEM server private key file")
	gatewayUID := flag.Int("gateway-uid", 9999, "unprivileged Android UID/GID")
	maxConnections := flag.Int("max-connections", 1, "maximum concurrent TLS clients")
	flag.Parse()

	logger := log.New(os.Stderr, "membridge-tls: ", log.LstdFlags|log.LUTC)
	if *clientCA == "" || *certificate == "" || *key == "" {
		logger.Print("--client-ca, --cert, and --key are required")
		return 2
	}
	if err := proxy.ValidateListenAddress(*listenAddress, *allowNCMListen, *listenInterface); err != nil {
		logger.Printf("invalid listen address: %v", err)
		return 2
	}
	if *allowSharedUIDTest && !*allowNCMListen {
		logger.Print("--allow-shared-uid-test requires --allow-ncm-listen")
		return 2
	}
	if *allowNCMListen && *gatewayUID == 9999 && !*allowSharedUIDTest {
		logger.Print("NCM mode requires an independent gateway UID; use --allow-shared-uid-test only for a temporary test")
		return 2
	}
	peerIP, err := proxy.ParseAllowedPeerIP(*peerIPValue, *allowNCMListen)
	if err != nil {
		logger.Printf("invalid peer IP: %v", err)
		return 2
	}
	upstreamNetwork, upstreamAddress, err := proxy.ParseUpstream(*upstreamValue)
	if err != nil {
		logger.Printf("invalid upstream address: %v", err)
		return 2
	}
	if err := hardening.DisableCoreDumps(); err != nil {
		logger.Print(err)
		return 1
	}
	var verifyUpstream func(net.Conn) error
	if upstreamNetwork == "unix" {
		// The root worker creates the listener before the gateway drops UID.
		verifyUpstream = func(connection net.Conn) error {
			return hardening.VerifyUnixPeer(connection, 0)
		}
	}
	var pemFiles [][]byte
	for _, file := range []struct {
		path    string
		private bool
	}{{*clientCA, false}, {*certificate, false}, {*key, true}} {
		data, err := hardening.ReadRootFile(file.path, file.private, 1<<20)
		if err != nil {
			logger.Print(err)
			return 1
		}
		pemFiles = append(pemFiles, data)
	}
	tlsConfig, err := proxy.LoadTLSConfigPEM(pemFiles[0], pemFiles[1], pemFiles[2])
	for _, data := range pemFiles {
		clear(data)
	}
	pemFiles = nil
	if err != nil {
		logger.Print(err)
		return 1
	}
	listener, err := hardening.ListenTCP(*listenAddress, *listenInterface)
	if err != nil {
		logger.Printf("listen: %v", err)
		return 1
	}
	defer listener.Close()
	if err := hardening.DropPrivileges(*gatewayUID); err != nil {
		logger.Print(err)
		return 1
	}

	runtime.GOMAXPROCS(2)
	debug.SetGCPercent(50)
	debug.SetMemoryLimit(48 << 20)
	requiredCapabilities := uint32(0)
	if *allowNCMListen {
		requiredCapabilities = proxy.NCMRequiredCapabilities
	}
	server, err := proxy.NewServer(proxy.Config{
		TLSConfig:            tlsConfig,
		UpstreamNetwork:      upstreamNetwork,
		UpstreamAddress:      upstreamAddress,
		VerifyUpstream:       verifyUpstream,
		AllowedPeerIP:        peerIP,
		RequiredCapabilities: requiredCapabilities,
		HandshakeTimeout:     3 * time.Second,
		AuthTimeout:          5 * time.Second,
		DialTimeout:          2 * time.Second,
		IdleTimeout:          30 * time.Second,
		ShutdownTimeout:      5 * time.Second,
		MaxConnections:       *maxConnections,
	}, logger)
	if err != nil {
		logger.Print(err)
		return 2
	}

	ctx, stop := signal.NotifyContext(context.Background(), shutdownSignals()...)
	defer stop()
	mode := "loopback"
	if *allowNCMListen {
		mode = "NCM interface " + *listenInterface
	}
	logger.Printf("listening on %s (%s) -> %s as uid %d", *listenAddress,
		mode, *upstreamValue, *gatewayUID)
	if err := server.Serve(ctx, listener); err != nil {
		logger.Print(err)
		return 1
	}
	return 0
}

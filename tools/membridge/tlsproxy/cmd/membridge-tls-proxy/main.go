package main

import (
	"context"
	"flag"
	"io"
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
	listenInterface := flag.String("interface", "", "Linux network interface to bind")
	allowInterfaceListen := flag.Bool("allow-interface-listen", false, "explicitly allow a private interface listener")
	peerIPValue := flag.String("peer-ip", "", "only accept this numeric client IP (required for interface mode)")
	peerIPFile := flag.String("peer-ip-file", "", "root-owned mode-0600 file carrying the peer IP")
	listenRuntime := flag.String("listen-runtime", "", "root-owned mode-0600 file carrying listen= and interface=")
	clientCA := flag.String("client-ca", "", "PEM client CA file")
	certificate := flag.String("cert", "", "PEM server certificate file")
	key := flag.String("key", "", "PEM server private key file")
	clientAllowlist := flag.String("client-allowlist", "", "allowed client certificate SHA-256 fingerprints")
	softApCommitFile := flag.String("softap-commit-file", "", "SoftAP authenticated-commit marker")
	checkCredentials := flag.Bool("check-credentials", false, "validate credentials and exit without listening")
	maxConnections := flag.Int("max-connections", 1, "maximum concurrent TLS clients")
	flag.Parse()
	if *listenRuntime != "" {
		runtimeData, runtimeErr := hardening.ReadRootFile(*listenRuntime, true, 4096)
		if runtimeErr != nil {
			logger := newStartupLogger("membridge-tls: ")
			logger.Printf("read listen runtime file: %v", runtimeErr)
			return 1
		}
		runtimeListen, runtimeInterface, parseErr := proxy.ParseListenRuntime(runtimeData)
		clear(runtimeData)
		if parseErr != nil {
			logger := newStartupLogger("membridge-tls: ")
			logger.Printf("invalid listen runtime file: %v", parseErr)
			return 2
		}
		*listenAddress = runtimeListen
		*listenInterface = runtimeInterface
		*allowInterfaceListen = true
	}

	logger := newStartupLogger("membridge-tls: ")
	if *clientCA == "" || *certificate == "" || *key == "" || *clientAllowlist == "" {
		logger.Print("--client-ca, --cert, --key, and --client-allowlist are required")
		return 2
	}
	var peerIP net.IP
	if !*checkCredentials {
		if err := proxy.ValidateListenAddress(*listenAddress, *allowInterfaceListen, *listenInterface); err != nil {
			logger.Printf("invalid listen address: %v", err)
			return 2
		}
		var err error
		if *peerIPFile != "" && *peerIPValue != "" {
			logger.Print("--peer-ip and --peer-ip-file must not both be set")
			return 2
		}
		if *peerIPFile != "" {
			data, readErr := hardening.ReadRootFile(*peerIPFile, true, 4096)
			if readErr != nil {
				logger.Printf("read peer IP file: %v", readErr)
				return 1
			}
			peerIP, err = proxy.ParsePeerIPFile(data, true)
			clear(data)
		} else {
			peerIP, err = proxy.ParseAllowedPeerIP(*peerIPValue, *allowInterfaceListen)
		}
		if err != nil {
			logger.Printf("invalid peer IP: %v", err)
			return 2
		}
		if *allowInterfaceListen && *softApCommitFile == "" {
			logger.Print("--allow-interface-listen requires a commit file")
			return 2
		}
		if *softApCommitFile != "" && proxy.ValidateCommitFilePath(*softApCommitFile) != nil {
			logger.Print("invalid SoftAP commit file path")
			return 2
		}
	}
	if err := hardening.DisableCoreDumps(); err != nil {
		logger.Print(err)
		return 1
	}
	verifyUpstream := func(connection net.Conn) error {
		return hardening.VerifyUnixPeer(connection, proxy.V2GatewayUID,
			proxy.V2GatewayUID)
	}
	var pemFiles [][]byte
	for _, file := range []struct {
		path    string
		private bool
	}{{*clientCA, false}, {*certificate, false}, {*key, true}, {*clientAllowlist, false}} {
		data, err := hardening.ReadRootFile(file.path, file.private, 1<<20)
		if err != nil {
			logger.Print(err)
			return 1
		}
		pemFiles = append(pemFiles, data)
	}
	tlsConfig, err := proxy.LoadTLSConfigPEM(pemFiles[0], pemFiles[1], pemFiles[2])
	allowedClients, allowlistErr := proxy.ParseClientAllowlist(pemFiles[3])
	for _, data := range pemFiles {
		clear(data)
	}
	pemFiles = nil
	if err != nil {
		logger.Print(err)
		return 1
	}
	if allowlistErr != nil {
		logger.Print(allowlistErr)
		return 1
	}
	if *checkCredentials {
		logger.Printf("credential validation passed (%d allowed client certificate(s))",
			len(allowedClients))
		return 0
	}
	listener, err := hardening.ListenTCP(*listenAddress, *listenInterface)
	if err != nil {
		logger.Printf("listen: %v", err)
		return 1
	}
	defer listener.Close()
	var commitFile *os.File
	commitPath := *softApCommitFile
	if commitPath != "" {
		commitFile, err = os.OpenFile(commitPath, os.O_RDWR, 0)
		if err != nil {
			logger.Printf("open SoftAP commit file: %v", err)
			return 1
		}
		defer commitFile.Close()
		info, statErr := commitFile.Stat()
		if statErr != nil || !info.Mode().IsRegular() || info.Mode().Perm() != 0600 ||
			(info.Size() != 0 && info.Size() != int64(len("authenticated\n"))) {
			logger.Print("commit file must be a regular mode-0600 transaction marker")
			return 1
		}
		if info.Size() != 0 {
			content := make([]byte, len("authenticated\n"))
			if _, readErr := commitFile.ReadAt(content, 0); readErr != nil || string(content) != "authenticated\n" {
				logger.Print("SoftAP commit file contains an invalid transaction marker")
				return 1
			}
		}
	}
	if err := hardening.DropPrivileges(proxy.V2ProxyUID); err != nil {
		logger.Print(err)
		return 1
	}

	runtime.GOMAXPROCS(2)
	debug.SetGCPercent(50)
	debug.SetMemoryLimit(48 << 20)
	var onAuthenticated func() error
	if commitFile != nil {
		onAuthenticated = func() error {
			if _, err := commitFile.WriteAt([]byte("authenticated\n"), 0); err != nil {
				return err
			}
			return commitFile.Sync()
		}
	}
	server, err := proxy.NewServer(proxy.Config{
		TLSConfig:            tlsConfig,
		UpstreamNetwork:      proxy.V2UpstreamNetwork,
		UpstreamAddress:      proxy.V2UpstreamAddress,
		VerifyUpstream:       verifyUpstream,
		AllowedPeerIP:        peerIP,
		AllowedClients:       allowedClients,
		RequiredCapabilities: proxy.V2RequiredCapabilities,
		OnAuthenticated:      onAuthenticated,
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
	if *allowInterfaceListen {
		mode = "interface " + *listenInterface
	}
	logger.Printf("listening on %s (%s) -> unix:%s as proxy uid %d",
		*listenAddress, mode, proxy.V2UpstreamAddress, proxy.V2ProxyUID)
	if err := server.Serve(ctx, listener); err != nil {
		logger.Print(err)
		return 1
	}
	return 0
}

// Open the product log while still root. The FD remains writable after the
// privilege drop, so init-service failures are visible even when DAC denies a
// fresh open to UID 2919.
func newStartupLogger(prefix string) *log.Logger {
	file, err := os.OpenFile("/data/vendor/membridge/softap-up.log",
		os.O_WRONLY|os.O_APPEND|os.O_CREATE, 0600)
	if err != nil {
		return log.New(os.Stderr, prefix, log.LstdFlags|log.LUTC)
	}
	return log.New(io.MultiWriter(os.Stderr, file), prefix, log.LstdFlags|log.LUTC)
}

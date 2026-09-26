//go:build linux

package hardening

import (
	"bufio"
	"context"
	"fmt"
	"io"
	"net"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"unsafe"
)

const (
	prSetDumpable   = 4
	prSetNoNewPrivs = 38
	capVersion3     = 0x20080522
)

type capUserHeader struct {
	version uint32
	pid     int32
}

type capUserData struct {
	effective   uint32
	permitted   uint32
	inheritable uint32
}

// ListenTCP binds the socket to a named interface before the privilege drop.
// Android exposes SO_BINDTODEVICE through the Linux socket API; keeping this
// here avoids adding a third-party syscall dependency to the proxy.
func ListenTCP(address, interfaceName string) (net.Listener, error) {
	if interfaceName == "" {
		return net.Listen("tcp", address)
	}
	selectedInterface, err := net.InterfaceByName(interfaceName)
	if err != nil {
		return nil, fmt.Errorf("find interface %s: %w", interfaceName, err)
	}
	if selectedInterface.Flags&net.FlagUp == 0 {
		return nil, fmt.Errorf("interface %s is not up", interfaceName)
	}
	host, _, err := net.SplitHostPort(address)
	if err != nil {
		return nil, err
	}
	listenIP := net.ParseIP(host)
	addresses, err := selectedInterface.Addrs()
	if err != nil {
		return nil, fmt.Errorf("read addresses for interface %s: %w", interfaceName, err)
	}
	addressFound := false
	for _, candidate := range addresses {
		var candidateIP net.IP
		switch network := candidate.(type) {
		case *net.IPNet:
			candidateIP = network.IP
		case *net.IPAddr:
			candidateIP = network.IP
		}
		if candidateIP != nil && candidateIP.Equal(listenIP) {
			addressFound = true
			break
		}
	}
	if !addressFound {
		return nil, fmt.Errorf("listen IP %s is not assigned to interface %s", host, interfaceName)
	}
	listenConfig := net.ListenConfig{
		Control: func(_, _ string, raw syscall.RawConn) error {
			var socketErr error
			if err := raw.Control(func(fd uintptr) {
				socketErr = syscall.SetsockoptString(int(fd), syscall.SOL_SOCKET,
					syscall.SO_BINDTODEVICE, interfaceName)
			}); err != nil {
				return err
			}
			return socketErr
		},
	}
	return listenConfig.Listen(context.Background(), "tcp", address)
}

func DisableCoreDumps() error {
	limit := syscall.Rlimit{Cur: 0, Max: 0}
	if err := syscall.Setrlimit(syscall.RLIMIT_CORE, &limit); err != nil {
		return fmt.Errorf("disable core files: %w", err)
	}
	if err := prctl(prSetDumpable, 0); err != nil {
		return fmt.Errorf("disable dumpable state: %w", err)
	}
	return nil
}

func DropPrivileges(uid int) error {
	if uid < 1 {
		return fmt.Errorf("gateway UID must be positive")
	}
	if os.Geteuid() != 0 {
		return fmt.Errorf("TLS proxy must start as root before dropping to UID %d", uid)
	}
	if err := syscall.Setgroups([]int{}); err != nil {
		return fmt.Errorf("clear supplementary groups: %w", err)
	}
	if err := syscall.Setgid(uid); err != nil {
		return fmt.Errorf("set GID %d: %w", uid, err)
	}
	if err := syscall.Setuid(uid); err != nil {
		return fmt.Errorf("set UID %d: %w", uid, err)
	}
	if os.Getuid() != uid || os.Geteuid() != uid || os.Getgid() != uid ||
		os.Getegid() != uid {
		return fmt.Errorf("process credentials do not match UID/GID %d", uid)
	}
	groups, err := syscall.Getgroups()
	if err != nil {
		return fmt.Errorf("read supplementary groups: %w", err)
	}
	if len(groups) != 0 {
		return fmt.Errorf("supplementary groups remain after privilege drop: %v", groups)
	}
	if err := prctl(prSetNoNewPrivs, 1); err != nil {
		return fmt.Errorf("enable no_new_privs: %w", err)
	}
	if err := clearCapabilities(); err != nil {
		return err
	}
	fileLimit := syscall.Rlimit{Cur: 64, Max: 64}
	if err := syscall.Setrlimit(syscall.RLIMIT_NOFILE, &fileLimit); err != nil {
		return fmt.Errorf("limit open files: %w", err)
	}
	if err := DisableCoreDumps(); err != nil {
		return err
	}
	return verifyPrivilegeState()
}

func clearCapabilities() error {
	header := capUserHeader{version: capVersion3}
	data := [2]capUserData{}
	_, _, errno := syscall.Syscall(syscall.SYS_CAPSET,
		uintptr(unsafe.Pointer(&header)), uintptr(unsafe.Pointer(&data[0])), 0)
	if errno != 0 {
		return fmt.Errorf("clear Linux capabilities: %w", errno)
	}
	return nil
}

func ReadRootFile(path string, private bool, maxSize int64) ([]byte, error) {
	if !filepath.IsAbs(path) {
		return nil, fmt.Errorf("%s must be an absolute path", path)
	}
	parentPath := filepath.Dir(path)
	parentFD, err := syscall.Open(parentPath,
		syscall.O_RDONLY|syscall.O_DIRECTORY|syscall.O_CLOEXEC|syscall.O_NOFOLLOW, 0)
	if err != nil {
		return nil, fmt.Errorf("inspect parent directory for %s: %w", path, err)
	}
	defer syscall.Close(parentFD)
	var parentStat syscall.Stat_t
	if err := syscall.Fstat(parentFD, &parentStat); err != nil {
		return nil, fmt.Errorf("inspect open parent directory for %s: %w", path, err)
	}
	if parentStat.Mode&syscall.S_IFMT != syscall.S_IFDIR || parentStat.Uid != 0 ||
		parentStat.Mode&0o022 != 0 {
		return nil, fmt.Errorf("parent directory for %s must be root-owned and not writable by group/other", path)
	}
	fd, err := syscall.Openat(parentFD, filepath.Base(path),
		syscall.O_RDONLY|syscall.O_CLOEXEC|syscall.O_NOFOLLOW, 0)
	if err != nil {
		return nil, fmt.Errorf("open %s without following symlinks: %w", path, err)
	}
	file := os.NewFile(uintptr(fd), path)
	if file == nil {
		_ = syscall.Close(fd)
		return nil, fmt.Errorf("wrap file descriptor for %s", path)
	}
	defer file.Close()

	var stat syscall.Stat_t
	if err := syscall.Fstat(fd, &stat); err != nil {
		return nil, fmt.Errorf("inspect open file %s: %w", path, err)
	}
	if stat.Mode&syscall.S_IFMT != syscall.S_IFREG || stat.Uid != 0 {
		return nil, fmt.Errorf("%s must be a root-owned regular file", path)
	}
	if stat.Mode&0o022 != 0 || private && stat.Mode&0o077 != 0 {
		return nil, fmt.Errorf("%s has unsafe permissions", path)
	}
	if stat.Size < 1 || stat.Size > maxSize {
		return nil, fmt.Errorf("%s size must be between 1 and %d bytes", path, maxSize)
	}
	data, err := io.ReadAll(io.LimitReader(file, maxSize+1))
	if err != nil {
		return nil, fmt.Errorf("read %s: %w", path, err)
	}
	if int64(len(data)) != stat.Size {
		clear(data)
		return nil, fmt.Errorf("%s changed while it was being read", path)
	}
	return data, nil
}

func prctl(option, value uintptr) error {
	_, _, callErr := syscall.AllThreadsSyscall(syscall.SYS_PRCTL, option, value, 0)
	if callErr != 0 {
		return callErr
	}
	return nil
}

func verifyPrivilegeState() error {
	file, err := os.Open("/proc/self/status")
	if err != nil {
		return fmt.Errorf("open /proc/self/status: %w", err)
	}
	defer file.Close()

	wantZero := map[string]bool{
		"CapInh": false,
		"CapPrm": false,
		"CapEff": false,
		"CapAmb": false,
	}
	noNewPrivs := false
	scanner := bufio.NewScanner(file)
	for scanner.Scan() {
		fields := strings.Fields(scanner.Text())
		if len(fields) != 2 {
			continue
		}
		name := strings.TrimSuffix(fields[0], ":")
		if _, tracked := wantZero[name]; tracked {
			value, parseErr := strconv.ParseUint(fields[1], 16, 64)
			if parseErr != nil || value != 0 {
				return fmt.Errorf("%s is not zero after privilege drop", name)
			}
			wantZero[name] = true
		}
		if name == "NoNewPrivs" {
			noNewPrivs = fields[1] == "1"
		}
	}
	if err := scanner.Err(); err != nil {
		return fmt.Errorf("read /proc/self/status: %w", err)
	}
	for name, found := range wantZero {
		if !found {
			return fmt.Errorf("%s is missing from /proc/self/status", name)
		}
	}
	if !noNewPrivs {
		return fmt.Errorf("NoNewPrivs is not enabled after privilege drop")
	}
	return nil
}

func VerifyUnixPeer(connection net.Conn, expectedUID int, expectedGID ...int) error {
	unixConnection, ok := connection.(*net.UnixConn)
	if !ok {
		return fmt.Errorf("upstream is not a Unix connection")
	}
	raw, err := unixConnection.SyscallConn()
	if err != nil {
		return fmt.Errorf("access Unix connection fd: %w", err)
	}
	var credentials *syscall.Ucred
	var socketErr error
	if err := raw.Control(func(fd uintptr) {
		credentials, socketErr = syscall.GetsockoptUcred(int(fd), syscall.SOL_SOCKET,
			syscall.SO_PEERCRED)
	}); err != nil {
		return fmt.Errorf("inspect Unix peer: %w", err)
	}
	if socketErr != nil {
		return fmt.Errorf("read Unix peer credentials: %w", socketErr)
	}
	if credentials == nil || credentials.Uid != uint32(expectedUID) {
		return fmt.Errorf("Unix peer UID does not match %d", expectedUID)
	}
	if len(expectedGID) > 1 {
		return fmt.Errorf("at most one expected Unix peer GID is supported")
	}
	if len(expectedGID) == 1 && credentials.Gid != uint32(expectedGID[0]) {
		return fmt.Errorf("Unix peer GID does not match %d", expectedGID[0])
	}
	return nil
}

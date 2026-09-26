//go:build !linux

package hardening

import (
	"fmt"
	"io"
	"net"
	"os"
)

func DisableCoreDumps() error {
	return nil
}

func ListenTCP(address, interfaceName string) (net.Listener, error) {
	if interfaceName != "" {
		return nil, fmt.Errorf("interface binding is only supported on Linux/Android")
	}
	return net.Listen("tcp", address)
}

func DropPrivileges(uid int) error {
	return fmt.Errorf("privilege drop to UID %d is only supported on Linux/Android", uid)
}

func ReadRootFile(path string, private bool, maxSize int64) ([]byte, error) {
	file, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer file.Close()
	data, err := io.ReadAll(io.LimitReader(file, maxSize+1))
	if err != nil {
		return nil, err
	}
	if len(data) == 0 || int64(len(data)) > maxSize {
		clear(data)
		return nil, fmt.Errorf("%s size must be between 1 and %d bytes", path, maxSize)
	}
	return data, nil
}

func VerifyUnixPeer(connection net.Conn, expectedUID int, expectedGID ...int) error {
	return fmt.Errorf("Unix peer verification is unsupported on this platform")
}

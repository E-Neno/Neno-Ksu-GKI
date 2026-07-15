//go:build windows

package main

import (
	"fmt"
	"os/user"
	"strings"
	"syscall"
	"unsafe"
)

const sddlRevision1 = 1

type securityAttributes struct {
	length             uint32
	securityDescriptor uintptr
	inheritHandle      int32
}

var (
	advapi32                        = syscall.NewLazyDLL("advapi32.dll")
	kernel32                        = syscall.NewLazyDLL("kernel32.dll")
	convertStringSecurityDescriptor = advapi32.NewProc(
		"ConvertStringSecurityDescriptorToSecurityDescriptorW",
	)
	createDirectory = kernel32.NewProc("CreateDirectoryW")
	localFree       = kernel32.NewProc("LocalFree")
)

func createSecureOutputDirectory(path string) error {
	currentUser, err := user.Current()
	if err != nil {
		return fmt.Errorf("resolve current Windows user: %w", err)
	}
	if !strings.HasPrefix(currentUser.Uid, "S-1-") {
		return fmt.Errorf("current Windows user has invalid SID %q", currentUser.Uid)
	}
	sddl := fmt.Sprintf("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;%s)", currentUser.Uid)
	sddlPointer, err := syscall.UTF16PtrFromString(sddl)
	if err != nil {
		return fmt.Errorf("encode output directory SDDL: %w", err)
	}
	var descriptor uintptr
	result, _, callErr := convertStringSecurityDescriptor.Call(
		uintptr(unsafe.Pointer(sddlPointer)),
		sddlRevision1,
		uintptr(unsafe.Pointer(&descriptor)),
		0,
	)
	if result == 0 {
		return fmt.Errorf("create output directory security descriptor: %w", callErr)
	}
	defer localFree.Call(descriptor)

	pathPointer, err := syscall.UTF16PtrFromString(path)
	if err != nil {
		return fmt.Errorf("encode output directory path: %w", err)
	}
	attributes := securityAttributes{
		length:             uint32(unsafe.Sizeof(securityAttributes{})),
		securityDescriptor: descriptor,
	}
	result, _, callErr = createDirectory.Call(
		uintptr(unsafe.Pointer(pathPointer)),
		uintptr(unsafe.Pointer(&attributes)),
	)
	if result == 0 {
		return fmt.Errorf("create protected output directory: %w", callErr)
	}
	return nil
}

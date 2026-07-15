//go:build !windows

package main

import (
	"fmt"
	"os"
)

func createSecureOutputDirectory(path string) error {
	if err := os.Mkdir(path, 0o700); err != nil {
		return fmt.Errorf("create protected output directory: %w", err)
	}
	return nil
}

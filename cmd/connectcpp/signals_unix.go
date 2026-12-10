// signals_unix.go | cmd/connectcpp/signals_unix.go | rev 0.1.0

//go:build unix

package main

import (
	"os"
	"syscall"
)

func terminationSignals() []os.Signal {
	return []os.Signal{os.Interrupt, syscall.SIGTERM}
}

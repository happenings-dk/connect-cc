// signals_other.go | cmd/connectcpp/signals_other.go | rev 0.1.0

//go:build !unix

package main

import "os"

func terminationSignals() []os.Signal {
	return []os.Signal{os.Interrupt}
}

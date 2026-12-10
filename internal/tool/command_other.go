// command_other.go | internal/tool/command_other.go | rev 0.1.0

//go:build !unix

package tool

import (
	"context"
	"os/exec"
)

func runCommand(_ context.Context, command *exec.Cmd) error {
	// Keep CommandContext's direct-child cancellation on these platforms.
	return command.Run()
}

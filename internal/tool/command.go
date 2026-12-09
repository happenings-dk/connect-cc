// command.go | internal/tool/command.go | rev 0.1.0
package tool

import (
	"context"
	"io"
	"os/exec"
	"time"
)

func executeCommand(ctx context.Context, out, errOut io.Writer, name string, args ...string) error {
	if err := ctx.Err(); err != nil {
		return err
	}
	command := exec.CommandContext(ctx, name, args...)
	if command.Err != nil {
		return command.Err
	}
	command.Stdout, command.Stderr = out, errOut
	// A descendant can inherit a logging pipe and hold it open after the
	// immediate child has exited.
	command.WaitDelay = 2 * time.Second
	return runCommand(ctx, command)
}

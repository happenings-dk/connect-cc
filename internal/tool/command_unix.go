// command_unix.go | internal/tool/command_unix.go | rev 0.1.0

//go:build unix

package tool

import (
	"context"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"syscall"
)

func runCommand(ctx context.Context, command *exec.Cmd) error {
	// Keep the group leader as our unreaped child until command.Run and
	// cancellation finish, so the numeric group ID cannot be recycled.
	leader := exec.Command("/bin/sh", "-c", "read -r hold || :")
	leader.SysProcAttr = &syscall.SysProcAttr{Setpgid: true}
	input, err := leader.StdinPipe()
	if err != nil {
		return fmt.Errorf("open command group pipe: %w", err)
	}
	if err := leader.Start(); err != nil {
		input.Close()
		return fmt.Errorf("start command group: %w", err)
	}
	defer func() {
		input.Close()
		// The group leader may have been killed by cancellation.
		_ = leader.Wait()
	}()

	group := leader.Process.Pid
	stop := func() error {
		err := syscall.Kill(-group, syscall.SIGKILL)
		if errors.Is(err, syscall.ESRCH) {
			return os.ErrProcessDone
		}
		return err
	}
	command.SysProcAttr = &syscall.SysProcAttr{Setpgid: true, Pgid: group}
	command.Cancel = stop
	result := command.Run()
	// The cancellation hook may already be disabled when the command
	// exited but a descendant still holds an output pipe.
	if result != nil || ctx.Err() != nil {
		if err := stop(); err != nil && !errors.Is(err, os.ErrProcessDone) {
			return errors.Join(result, fmt.Errorf("cancel command group: %w", err))
		}
	}
	return result
}

// command_unix_test.go | internal/tool/command_unix_test.go | rev 0.1.0

//go:build unix

package tool

import (
	"context"
	"errors"
	"io"
	"net"
	"os"
	"os/exec"
	"testing"
	"time"
)

func TestCommandCancellationStopsProcessGroup(t *testing.T) {
	conn, cancel, done := startCommandFixture(t, "wait")
	cancel()
	var data [1]byte
	if _, err := conn.Read(data[:]); err != io.EOF {
		t.Fatalf("grandchild connection stayed open: %v", err)
	}
	if err := waitCommandFixture(t, done); err == nil {
		t.Fatal("canceled command returned success")
	}
}

func TestCommandWaitDelayBoundsInheritedPipe(t *testing.T) {
	for _, mode := range []string{"exit", "fail"} {
		t.Run(mode, func(t *testing.T) {
			t.Parallel()
			conn, _, done := startCommandFixture(t, mode)
			err := waitCommandFixture(t, done)
			if mode == "exit" {
				if !errors.Is(err, exec.ErrWaitDelay) {
					t.Fatalf("command result = %v, want ErrWaitDelay", err)
				}
			} else {
				var exit *exec.ExitError
				if !errors.As(err, &exit) || exit.ExitCode() != 1 {
					t.Fatalf("command result = %v, want exit status 1", err)
				}
			}
			var data [1]byte
			if _, err := conn.Read(data[:]); err != io.EOF {
				t.Fatalf("grandchild connection stayed open after WaitDelay: %v", err)
			}
		})
	}
}

func startCommandFixture(t *testing.T, mode string) (net.Conn, context.CancelFunc, <-chan error) {
	t.Helper()
	listener, err := net.ListenTCP("tcp4", &net.TCPAddr{IP: net.IPv4(127, 0, 0, 1)})
	if err != nil {
		t.Fatal(err)
	}
	defer listener.Close()
	if err := listener.SetDeadline(time.Now().Add(10 * time.Second)); err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(t.Context())
	t.Cleanup(cancel)
	done := make(chan error, 1)
	go func() {
		done <- run(ctx, io.Discard, io.Discard, os.Args[0],
			"-test.run=^TestCommandFixture$", "--", mode, listener.Addr().String())
	}()

	conn, err := listener.Accept()
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { conn.Close() })
	if err := conn.SetReadDeadline(time.Now().Add(10 * time.Second)); err != nil {
		t.Fatal(err)
	}
	return conn, cancel, done
}

func waitCommandFixture(t *testing.T, done <-chan error) error {
	t.Helper()
	select {
	case err := <-done:
		return err
	case <-time.After(10 * time.Second):
		t.Fatal("command did not return")
		return nil
	}
}

func TestCommandFixture(t *testing.T) {
	if len(os.Args) != 5 || os.Args[2] != "--" {
		return
	}
	mode, address := os.Args[3], os.Args[4]
	if mode == "leaf" {
		conn, err := net.DialTimeout("tcp4", address, 10*time.Second)
		if err != nil {
			t.Fatal(err)
		}
		defer conn.Close()
		// The test closes the connection to release any surviving helper.
		if _, err := io.Copy(io.Discard, conn); err != nil {
			t.Fatal(err)
		}
		return
	}
	child := exec.Command(os.Args[0], "-test.run=^TestCommandFixture$", "--", "leaf", address)
	child.Stdout, child.Stderr = os.Stdout, os.Stderr
	switch mode {
	case "wait":
		if err := child.Run(); err != nil {
			t.Fatal(err)
		}
	case "exit", "fail":
		if err := child.Start(); err != nil {
			t.Fatal(err)
		}
		if err := child.Process.Release(); err != nil {
			t.Fatal(err)
		}
		if mode == "fail" {
			t.Fatal("intentional fixture failure")
		}
	default:
		t.Fatalf("unknown fixture mode %q", mode)
	}
}

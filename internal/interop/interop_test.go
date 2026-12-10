// Package interop tests generated C++ bindings against connect-go in both directions.
package interop

import (
	"bufio"
	"bytes"
	"context"
	"errors"
	"fmt"
	"net"
	"net/http"
	"os"
	"os/exec"
	"strconv"
	"strings"
	"testing"
	"time"

	"connectrpc.com/connect"
	"google.golang.org/protobuf/types/known/wrapperspb"
)

const (
	procedure       = "/interop.v1.Echo/Unary"
	streamProcedure = "/interop.v1.Echo/Stream"
)

func binary(t *testing.T) string {
	t.Helper()
	name := os.Getenv("CONNECTCPP_INTEROP_BINARY")
	if name == "" {
		t.Skip("run through CTest Interop.Go or set CONNECTCPP_INTEROP_BINARY")
	}
	return name
}

func denied() (*connect.Error, error) {
	result := connect.NewError(connect.CodePermissionDenied, errors.New("denied"))
	detail, err := connect.NewErrorDetail(wrapperspb.String("reason"))
	if err != nil {
		return nil, err
	}
	result.AddDetail(detail)
	return result, nil
}

func TestCppClientAgainstGoServer(t *testing.T) {
	program := binary(t)
	listener, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	protocols := new(http.Protocols)
	protocols.SetUnencryptedHTTP2(true)
	mux := http.NewServeMux()
	mux.Handle(procedure, connect.NewUnaryHandler(
		procedure,
		func(_ context.Context, request *connect.Request[wrapperspb.StringValue]) (*connect.Response[wrapperspb.StringValue], error) {
			if request.Header().Get("request-id") != "cpp" {
				return nil, connect.NewError(connect.CodeInvalidArgument, errors.New("missing request metadata"))
			}
			if request.Msg.Value == "error" {
				result, err := denied()
				if err != nil {
					return nil, err
				}
				// Connect unary errors have one metadata map. This prefix requests
				// trailing wire metadata for the cross-language assertion.
				result.Meta().Set("Trailer-Cost", "1")
				return nil, result
			}
			response := connect.NewResponse(wrapperspb.String(request.Msg.Value))
			response.Header().Set("request-id", request.Header().Get("request-id"))
			response.Trailer().Set("cost", "1")
			return response, nil
		},
		connect.WithCompressMinBytes(0),
	))
	mux.Handle(streamProcedure, connect.NewServerStreamHandler(
		streamProcedure,
		func(_ context.Context, request *connect.Request[wrapperspb.StringValue], stream *connect.ServerStream[wrapperspb.StringValue]) error {
			if request.Header().Get("request-id") != "cpp" {
				return connect.NewError(connect.CodeInvalidArgument, errors.New("missing request metadata"))
			}
			stream.ResponseHeader().Set("request-id", "cpp")
			stream.ResponseTrailer().Set("cost", "2")
			if err := stream.Send(request.Msg); err != nil {
				return err
			}
			if request.Msg.Value == "error" {
				result, err := denied()
				if err != nil {
					return err
				}
				return result
			}
			return stream.Send(request.Msg)
		},
		connect.WithCompressMinBytes(0),
	))
	server := &http.Server{
		Protocols: protocols, ReadHeaderTimeout: 5 * time.Second, Handler: mux,
	}
	done := make(chan error, 1)
	go func() { done <- server.Serve(listener) }()
	t.Cleanup(func() {
		if err := server.Close(); err != nil {
			t.Error(err)
		}
		if err := <-done; !errors.Is(err, http.ErrServerClosed) {
			t.Errorf("server: %v", err)
		}
	})
	_, port, err := net.SplitHostPort(listener.Addr().String())
	if err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithTimeout(t.Context(), 20*time.Second)
	defer cancel()
	output, err := exec.CommandContext(ctx, program, "client", port).CombinedOutput()
	if err != nil {
		t.Fatalf("C++ client: %v\n%s", err, output)
	}
}

func checkDenied(t *testing.T, err error) {
	t.Helper()
	var rpcError *connect.Error
	if !errors.As(err, &rpcError) || rpcError.Code() != connect.CodePermissionDenied || rpcError.Message() != "denied" {
		t.Fatalf("error response: %v", err)
	}
	if len(rpcError.Details()) != 1 {
		t.Fatalf("details: %v", rpcError.Details())
	}
	detail, err := rpcError.Details()[0].Value()
	if err != nil {
		t.Fatal(err)
	}
	text, ok := detail.(*wrapperspb.StringValue)
	if !ok || text.Value != "reason" {
		t.Fatalf("detail: %v", detail)
	}
}

func checkServerStream(
	t *testing.T,
	ctx context.Context,
	client *connect.Client[wrapperspb.StringValue, wrapperspb.StringValue],
	value string,
) {
	t.Helper()
	request := connect.NewRequest(wrapperspb.String(value))
	request.Header().Set("request-id", "go")
	stream, err := client.CallServerStream(ctx, request)
	if err != nil {
		t.Fatalf("open stream: %v", err)
	}
	defer func() {
		if err := stream.Close(); err != nil {
			t.Error(err)
		}
	}()
	count := 0
	for stream.Receive() {
		count++
		if stream.Msg().Value != value || count > 2 {
			t.Fatal("stream payload differs")
		}
	}
	if value == "error" {
		checkDenied(t, stream.Err())
		if count != 1 {
			t.Fatalf("received %d messages before terminal error, want 1", count)
		}
	} else if stream.Err() != nil || count != 2 {
		t.Fatalf("stream completion: %d messages, %v", count, stream.Err())
	}
	if stream.ResponseHeader().Get("request-id") != "go" || stream.ResponseTrailer().Get("cost") != "2" {
		t.Fatalf("stream metadata: %v, %v", stream.ResponseHeader(), stream.ResponseTrailer())
	}
}

func TestGoClientAgainstCppServer(t *testing.T) {
	program := binary(t)
	ctx, cancel := context.WithTimeout(t.Context(), 20*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, program, "server")
	stdout, err := cmd.StdoutPipe()
	if err != nil {
		t.Fatal(err)
	}
	var stderr bytes.Buffer
	cmd.Stderr = &stderr
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	// Always reap the helper, including assertion failures and startup timeouts.
	defer func() {
		cancel()
		if cmd.ProcessState == nil {
			_ = cmd.Wait()
		}
	}()
	scanner := bufio.NewScanner(stdout)
	if !scanner.Scan() {
		t.Fatalf("C++ server did not announce a port: %v", scanner.Err())
	}
	port, err := strconv.ParseUint(scanner.Text(), 10, 16)
	if err != nil || port == 0 {
		t.Fatalf("invalid server port %q", scanner.Text())
	}
	protocols := new(http.Protocols)
	protocols.SetUnencryptedHTTP2(true)
	transport := &http.Transport{Protocols: protocols}
	defer transport.CloseIdleConnections()
	httpClient := &http.Client{Transport: transport, Timeout: 5 * time.Second}
	for _, json := range []bool{false, true} {
		for _, compressed := range []bool{false, true} {
			t.Run(fmt.Sprintf("json=%v/gzip=%v", json, compressed), func(t *testing.T) {
				options := []connect.ClientOption{connect.WithCompressMinBytes(0)}
				if json {
					options = append(options, connect.WithProtoJSON())
				}
				if compressed {
					options = append(options, connect.WithSendCompression("gzip"))
				}
				client := connect.NewClient[wrapperspb.StringValue, wrapperspb.StringValue](httpClient, fmt.Sprintf("http://127.0.0.1:%d%s", port, procedure), options...)
				request := connect.NewRequest(wrapperspb.String(strings.Repeat("x", 70000)))
				request.Header().Set("request-id", "go")
				response, err := client.CallUnary(ctx, request)
				if err != nil {
					t.Fatalf("unary: %v", err)
				}
				if response.Msg.Value != request.Msg.Value {
					t.Fatal("response payload differs")
				}
				if response.Header().Get("request-id") != "go" || response.Trailer().Get("cost") != "1" {
					t.Fatalf("metadata: %v, %v", response.Header(), response.Trailer())
				}
				_, err = client.CallUnary(ctx, connect.NewRequest(wrapperspb.String("error")))
				checkDenied(t, err)

				streamClient := connect.NewClient[wrapperspb.StringValue, wrapperspb.StringValue](httpClient, fmt.Sprintf("http://127.0.0.1:%d%s", port, streamProcedure), options...)
				checkServerStream(t, ctx, streamClient, request.Msg.Value)
				checkServerStream(t, ctx, streamClient, "error")
			})
		}
	}
	transport.CloseIdleConnections()
	if err := cmd.Wait(); err != nil {
		t.Fatalf("C++ server: %v\n%s", err, stderr.String())
	}
}

package codegen

import (
	"os"
	"path/filepath"
	"strings"
	"testing"

	"google.golang.org/protobuf/encoding/prototext"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/types/descriptorpb"
	"google.golang.org/protobuf/types/pluginpb"
)

func fixture(t *testing.T) *pluginpb.CodeGeneratorRequest {
	t.Helper()
	data, err := os.ReadFile("testdata/descriptors.textproto")
	if err != nil {
		t.Fatal(err)
	}
	var files descriptorpb.FileDescriptorSet
	if err := prototext.Unmarshal(data, &files); err != nil {
		t.Fatal(err)
	}
	return &pluginpb.CodeGeneratorRequest{
		FileToGenerate: []string{"test/v1/echo.proto", "shared/v1/types.proto"},
		ProtoFile:      files.File,
	}
}

func TestGenerateGolden(t *testing.T) {
	t.Parallel()
	request := fixture(t)
	response, err := Generate(request)
	if err != nil {
		t.Fatal(err)
	}
	if len(response.File) != 2 {
		t.Fatalf("generated %d files, want 2", len(response.File))
	}
	for _, file := range response.File {
		want, err := os.ReadFile(filepath.Join("testdata", filepath.Base(file.GetName())+".golden"))
		if err != nil {
			t.Fatal(err)
		}
		if file.GetContent() != string(want) {
			t.Errorf("%s differs from golden:\n%s", file.GetName(), file.GetContent())
		}
	}
	if response.GetSupportedFeatures()&uint64(pluginpb.CodeGeneratorResponse_FEATURE_PROTO3_OPTIONAL) == 0 {
		t.Error("proto3 optional support not advertised")
	}
	again, err := Generate(request)
	if err != nil || !proto.Equal(response, again) {
		t.Fatalf("generation is nondeterministic: %v", err)
	}
}

func TestGenerateRejectsUnsupportedInputs(t *testing.T) {
	tests := []struct {
		name   string
		mutate func(*pluginpb.CodeGeneratorRequest)
		want   string
	}{
		{name: "parameter", mutate: func(r *pluginpb.CodeGeneratorRequest) { r.Parameter = proto.String("typo=true") }, want: "unsupported parameter"},
		{name: "missing file", mutate: func(r *pluginpb.CodeGeneratorRequest) { r.FileToGenerate = []string{"missing.proto"} }, want: "find"},
		{name: "path traversal", mutate: func(r *pluginpb.CodeGeneratorRequest) { r.FileToGenerate = []string{"../escape.proto"} }, want: "invalid proto path"},
		{name: "duplicate", mutate: func(r *pluginpb.CodeGeneratorRequest) {
			r.FileToGenerate = append(r.FileToGenerate, r.FileToGenerate[0])
		}, want: "duplicate input"},
	}
	for _, tt := range tests {
		t.Run(tt.name, func(t *testing.T) {
			t.Parallel()
			request := fixture(t)
			tt.mutate(request)
			_, err := Generate(request)
			if err == nil || !strings.Contains(err.Error(), tt.want) {
				t.Fatalf("Generate() error = %v, want containing %q", err, tt.want)
			}
		})
	}
}

func TestGeneratedBindingNames(t *testing.T) {
	for _, tt := range []struct {
		name          string
		secondPackage string
		secondService string
		want          string
	}{
		{"escaped package", "example.class_", "Echo", "example::class_::EchoClient"},
		{"registration and type", "example.class", "RegisterEcho", "example::class_::RegisterEchoHandler"},
		{"nested namespace", "example.class.EchoClient.child", "Other", "example::class_::EchoClient"},
		{"distinct bindings", "example.class_", "Other", ""},
	} {
		t.Run(tt.name, func(t *testing.T) {
			t.Parallel()
			first := &descriptorpb.FileDescriptorProto{
				Name:    proto.String("first.proto"),
				Package: proto.String("example.class"),
				Syntax:  proto.String("proto3"),
				Service: []*descriptorpb.ServiceDescriptorProto{{Name: proto.String("Echo")}},
			}
			second := &descriptorpb.FileDescriptorProto{
				Name:    proto.String("second.proto"),
				Package: proto.String(tt.secondPackage),
				Syntax:  proto.String("proto3"),
				Service: []*descriptorpb.ServiceDescriptorProto{{Name: proto.String(tt.secondService)}},
			}
			for _, files := range [][]*descriptorpb.FileDescriptorProto{{first, second}, {second, first}} {
				request := &pluginpb.CodeGeneratorRequest{
					FileToGenerate: []string{files[0].GetName(), files[1].GetName()},
					ProtoFile:      files,
				}
				response, err := Generate(request)
				if tt.want == "" {
					if err != nil || len(response.GetFile()) != 4 {
						t.Fatalf("Generate() = %v, %v, want four output files", response, err)
					}
					continue
				}
				if err == nil || !strings.Contains(err.Error(), tt.want) || !strings.Contains(err.Error(), "first.proto") || !strings.Contains(err.Error(), "second.proto") || response != nil {
					t.Fatalf("Generate() = %v, %v, want collision for %q with both paths", response, err, tt.want)
				}
			}
		})
	}
}

func TestStreamingShapesGenerate(t *testing.T) {
	for _, tt := range []struct {
		name           string
		client, server bool
		wantCall       string
	}{
		{name: "client", client: true, wantCall: "ClientStream"},
		{name: "server", server: true, wantCall: "ServerStream"},
		{name: "bidi", client: true, server: true, wantCall: "BidiStream"},
	} {
		t.Run(tt.name, func(t *testing.T) {
			t.Parallel()
			request := fixture(t)
			for _, file := range request.ProtoFile {
				if len(file.Service) == 0 {
					continue
				}
				method := file.Service[0].Method[0]
				method.ClientStreaming = proto.Bool(tt.client)
				method.ServerStreaming = proto.Bool(tt.server)
			}
			response, err := Generate(request)
			if err != nil {
				t.Fatal(err)
			}
			const typeArgs = `<::shared::v1::Outer_Nested, ::shared::v1::Outer_Nested>("/test.v1.Echo/Say"`
			for _, want := range []string{"client_." + tt.wantCall + typeArgs, "server.Register" + tt.wantCall + typeArgs} {
				if !strings.Contains(response.File[1].GetContent(), want) {
					t.Errorf("generated source missing %q", want)
				}
			}
		})
	}
}

func TestHeaderGuardsDistinguishNormalizedPaths(t *testing.T) {
	guards := make(map[string]bool)
	for _, filename := range []string{"foo-bar.proto", "foo_bar.proto"} {
		request := fixture(t)
		for _, file := range request.ProtoFile {
			if file.GetName() == "test/v1/echo.proto" {
				file.Name = proto.String(filename)
			}
		}
		request.FileToGenerate = []string{filename}
		response, err := Generate(request)
		if err != nil {
			t.Fatal(err)
		}
		guard := strings.Split(response.File[0].GetContent(), "\n")[1]
		if guards[guard] {
			t.Fatalf("duplicate include guard: %s", guard)
		}
		guards[guard] = true
	}
}

func TestMessageNamesMatchProtoc(t *testing.T) {
	t.Parallel()
	var file descriptorpb.FileDescriptorProto
	if err := prototext.Unmarshal([]byte(`
		name: "names.proto"
		package: "names"
		syntax: "proto3"
		message_type: { name: "class" nested_type: { name: "Nested" } }
		message_type: { name: "GetDescriptor" }
		message_type: { name: "NULL" }
		service: {
			name: "Naming"
			method: {
				name: "Convert"
				input_type: ".names.class.Nested"
				output_type: ".names.GetDescriptor"
			}
			method: {
				name: "assert"
				input_type: ".names.NULL"
				output_type: ".names.NULL"
			}
		}
	`), &file); err != nil {
		t.Fatal(err)
	}
	response, err := Generate(&pluginpb.CodeGeneratorRequest{
		FileToGenerate: []string{file.GetName()},
		ProtoFile:      []*descriptorpb.FileDescriptorProto{&file},
	})
	if err != nil {
		t.Fatal(err)
	}
	if len(response.File) != 2 {
		t.Fatalf("generated %d files, want 2", len(response.File))
	}
	header, source := response.File[0].GetContent(), response.File[1].GetContent()
	for _, want := range []string{
		"Convert(::names::class__Nested request",
		"Response<::names::GetDescriptor_>",
		"assert_(::names::NULL_ request",
	} {
		if !strings.Contains(header, want) {
			t.Errorf("generated header missing %q", want)
		}
	}
	for _, want := range []string{
		`Unary<::names::class__Nested, ::names::GetDescriptor_>("/names.Naming/Convert"`,
		`RegisterUnary<::names::NULL_, ::names::NULL_>("/names.Naming/assert"`,
	} {
		if !strings.Contains(source, want) {
			t.Errorf("generated source missing %q", want)
		}
	}
}

func TestGenerateIdempotency(t *testing.T) {
	t.Parallel()
	for _, tt := range []struct {
		name string
		give descriptorpb.MethodOptions_IdempotencyLevel
		want string
	}{
		{name: "side effect free", give: descriptorpb.MethodOptions_NO_SIDE_EFFECTS, want: "kNoSideEffects"},
		{name: "idempotent only", give: descriptorpb.MethodOptions_IDEMPOTENT, want: "kIdempotent"},
	} {
		t.Run(tt.name, func(t *testing.T) {
			t.Parallel()
			request := fixture(t)
			for _, file := range request.ProtoFile {
				if file.GetName() == "test/v1/echo.proto" {
					file.Service[0].Method[0].Options = &descriptorpb.MethodOptions{IdempotencyLevel: tt.give.Enum()}
				}
			}
			response, err := Generate(request)
			if err != nil {
				t.Fatal(err)
			}
			var source string
			for _, file := range response.File {
				if strings.HasSuffix(file.GetName(), ".connect.cc") {
					source = file.GetContent()
				}
			}
			if count := strings.Count(source, "::connectrpc::Idempotency::"+tt.want); count != 2 {
				t.Errorf("idempotency in client and server: got %d references, want 2:\n%s", count, source)
			}
		})
	}
}

func TestEditions(t *testing.T) {
	for _, edition := range []descriptorpb.Edition{
		descriptorpb.Edition_EDITION_2023,
		descriptorpb.Edition_EDITION_2024,
		descriptorpb.Edition_EDITION_2026,
		descriptorpb.Edition_EDITION_UNKNOWN,
		descriptorpb.Edition_EDITION_UNSTABLE,
	} {
		t.Run(edition.String(), func(t *testing.T) {
			t.Parallel()
			request := fixture(t)
			for _, file := range request.ProtoFile {
				file.Syntax = proto.String("editions")
				file.Edition = edition.Enum()
				// The fixture's proto3 optional synthetic oneof is not an Edition field.
				for _, message := range file.MessageType {
					for _, nested := range message.NestedType {
						nested.OneofDecl = nil
						for _, field := range nested.Field {
							field.Proto3Optional = nil
							field.OneofIndex = nil
						}
					}
				}
			}
			response, err := Generate(request)
			supported := edition == descriptorpb.Edition_EDITION_2023 ||
				edition == descriptorpb.Edition_EDITION_2024 ||
				edition == descriptorpb.Edition_EDITION_2026
			if !supported {
				if err == nil || !strings.Contains(err.Error(), "unsupported edition") {
					t.Fatalf("Generate() = %v; want range error", err)
				}
				return
			}
			if err != nil {
				t.Fatal(err)
			}
			if response.GetSupportedFeatures()&uint64(pluginpb.CodeGeneratorResponse_FEATURE_SUPPORTS_EDITIONS) == 0 ||
				response.GetMinimumEdition() != int32(descriptorpb.Edition_EDITION_2023) ||
				response.GetMaximumEdition() != int32(descriptorpb.Edition_EDITION_2026) {
				t.Fatal("incorrect Editions capability")
			}
			if !strings.Contains(response.File[1].GetContent(), "::shared::v1::Outer_Nested") {
				t.Fatal("missing imported nested message")
			}
		})
	}
}

func TestLiteServiceBindings(t *testing.T) {
	t.Parallel()
	request := fixture(t)
	for _, file := range request.ProtoFile {
		if file.Options == nil {
			file.Options = &descriptorpb.FileOptions{}
		}
		file.Options.OptimizeFor = descriptorpb.FileOptions_LITE_RUNTIME.Enum()
	}
	response, err := Generate(request)
	if err != nil {
		t.Fatal(err)
	}
	if len(response.File) != 2 {
		t.Fatalf("generated %d files, want 2", len(response.File))
	}
}

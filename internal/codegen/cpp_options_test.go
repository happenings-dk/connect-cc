// cpp_options_test.go | internal/codegen/cpp_options_test.go | rev 0.1.0
package codegen

import (
	"strings"
	"testing"

	"google.golang.org/protobuf/encoding/protowire"
	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protodesc"
	"google.golang.org/protobuf/types/descriptorpb"
	"google.golang.org/protobuf/types/pluginpb"
)

func editionCppRequest(importedNamespace, serviceNamespace string) *pluginpb.CodeGeneratorRequest {
	const optionFile = "google/protobuf/cpp_file_options.proto"
	const optionImport = "google/protobuf/cpp_options.proto"
	descriptor := protodesc.ToFileDescriptorProto(descriptorpb.File_google_protobuf_descriptor_proto)
	option := &descriptorpb.FileDescriptorProto{
		Name:       proto.String(optionFile),
		Package:    proto.String("pb.file"),
		Syntax:     proto.String("editions"),
		Edition:    descriptorpb.Edition_EDITION_2024.Enum(),
		Dependency: []string{descriptor.GetName()},
		MessageType: []*descriptorpb.DescriptorProto{{
			Name: proto.String("CppFileOptions"),
			Field: []*descriptorpb.FieldDescriptorProto{{
				Name:   proto.String("namespace"),
				Number: proto.Int32(1),
				Label:  descriptorpb.FieldDescriptorProto_LABEL_OPTIONAL.Enum(),
				Type:   descriptorpb.FieldDescriptorProto_TYPE_STRING.Enum(),
			}},
		}},
		Extension: []*descriptorpb.FieldDescriptorProto{{
			Name:     proto.String("cpp"),
			Number:   proto.Int32(990),
			Label:    descriptorpb.FieldDescriptorProto_LABEL_OPTIONAL.Enum(),
			Type:     descriptorpb.FieldDescriptorProto_TYPE_MESSAGE.Enum(),
			TypeName: proto.String(".pb.file.CppFileOptions"),
			Extendee: proto.String(".google.protobuf.FileOptions"),
		}},
	}
	public := &descriptorpb.FileDescriptorProto{
		Name:             proto.String(optionImport),
		Package:          proto.String("pb"),
		Syntax:           proto.String("editions"),
		Edition:          descriptorpb.Edition_EDITION_2024.Enum(),
		Dependency:       []string{optionFile},
		PublicDependency: []int32{0},
	}
	withNamespace := func(filename, pkg, namespace, message string) *descriptorpb.FileDescriptorProto {
		// External protoc plug-ins receive the custom option as an unknown
		// field in the generated Go FileOptions message.
		value := protowire.AppendString(protowire.AppendTag(nil, 1, protowire.BytesType), namespace)
		options := &descriptorpb.FileOptions{}
		options.ProtoReflect().SetUnknown(protowire.AppendBytes(protowire.AppendTag(nil, 990, protowire.BytesType), value))
		return &descriptorpb.FileDescriptorProto{
			Name:             proto.String(filename),
			Package:          proto.String(pkg),
			Syntax:           proto.String("editions"),
			Edition:          descriptorpb.Edition_EDITION_2026.Enum(),
			OptionDependency: []string{optionImport},
			Options:          options,
			MessageType:      []*descriptorpb.DescriptorProto{{Name: proto.String(message)}},
		}
	}
	imported := withNamespace("payload.proto", "test.payload", importedNamespace, "Input")
	service := withNamespace("service.proto", "test.api", serviceNamespace, "Output")
	service.Dependency = []string{imported.GetName()}
	service.Service = []*descriptorpb.ServiceDescriptorProto{{
		Name: proto.String("Echo"),
		Method: []*descriptorpb.MethodDescriptorProto{{
			Name:       proto.String("Call"),
			InputType:  proto.String(".test.payload.Input"),
			OutputType: proto.String(".test.api.Output"),
		}},
	}}
	return &pluginpb.CodeGeneratorRequest{
		FileToGenerate: []string{service.GetName()},
		ProtoFile:      []*descriptorpb.FileDescriptorProto{descriptor, option, public, imported, service},
	}
}

func TestEditionCppNamespaceOverrides(t *testing.T) {
	t.Parallel()
	for _, test := range []struct {
		name, imported, wantInput, wantError string
	}{
		{"nested override", "renamed::values", "::renamed::values::Input", ""},
		{"global override", "", "::Input", ""},
		{"function-like macro", "renamed::assert", "::renamed::assert::Input", ""},
		{"invalid namespace", "renamed::class", "", `payload.proto: invalid C++ namespace "renamed::class"`},
	} {
		t.Run(test.name, func(t *testing.T) {
			t.Parallel()
			response, err := Generate(editionCppRequest(test.imported, "local::types"))
			if test.wantError != "" {
				if err == nil || !strings.Contains(err.Error(), test.wantError) {
					t.Fatalf("Generate() error = %v, want %q", err, test.wantError)
				}
				return
			}
			if err != nil {
				t.Fatal(err)
			}
			if len(response.File) != 2 {
				t.Fatalf("generated %d files, want 2", len(response.File))
			}
			header, source := response.File[0].GetContent(), response.File[1].GetContent()
			if !strings.Contains(header, "#include \"payload.pb.h\"") ||
				!strings.Contains(header, "namespace connectrpc::generated::test::api") ||
				!strings.Contains(header, "Call("+test.wantInput+" request") ||
				!strings.Contains(source, `Unary<`+test.wantInput+`, ::local::types::Output>("/test.api.Echo/Call"`) {
				t.Fatalf("wrong generated API or wire name:\n%s\n%s", header, source)
			}
		})
	}
}

func TestCppNamespaceOptionNameInLegacySchema(t *testing.T) {
	t.Parallel()
	file := &descriptorpb.FileDescriptorProto{
		Name:        proto.String("ordinary.proto"),
		Package:     proto.String("pb.file"),
		Syntax:      proto.String("proto3"),
		MessageType: []*descriptorpb.DescriptorProto{{Name: proto.String("cpp")}},
		Service: []*descriptorpb.ServiceDescriptorProto{{
			Name: proto.String("Compatibility"),
			Method: []*descriptorpb.MethodDescriptorProto{{
				Name:       proto.String("Call"),
				InputType:  proto.String(".pb.file.cpp"),
				OutputType: proto.String(".pb.file.cpp"),
			}},
		}},
	}
	response, err := Generate(&pluginpb.CodeGeneratorRequest{
		FileToGenerate: []string{file.GetName()},
		ProtoFile:      []*descriptorpb.FileDescriptorProto{file},
	})
	if err != nil {
		t.Fatal(err)
	}
	if len(response.File) != 2 {
		t.Fatalf("generated %d files, want 2", len(response.File))
	}
	if !strings.Contains(response.File[1].GetContent(), `Unary<::pb::file::cpp, ::pb::file::cpp>("/pb.file.Compatibility/Call"`) {
		t.Fatalf("wrong generated API or wire name:\n%s", response.File[1].GetContent())
	}
}

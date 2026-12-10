// cpp_options.go | internal/codegen/cpp_options.go | rev 0.1.0
package codegen

import (
	"fmt"
	"strings"

	"google.golang.org/protobuf/proto"
	"google.golang.org/protobuf/reflect/protoreflect"
	"google.golang.org/protobuf/reflect/protoregistry"
	"google.golang.org/protobuf/types/descriptorpb"
	"google.golang.org/protobuf/types/dynamicpb"
)

type cppNamespaces map[string]string

func cppNamespaceOverrides(files *protoregistry.Files, descriptors []*descriptorpb.FileDescriptorProto) (cppNamespaces, error) {
	const optionName = "pb.file.cpp"
	optionFile, err := files.FindFileByPath("google/protobuf/cpp_file_options.proto")
	if err == protoregistry.NotFound {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	extension := optionFile.Extensions().ByName("cpp")
	if extension == nil || extension.FullName() != optionName || extension.Number() != 990 ||
		extension.Kind() != protoreflect.MessageKind || extension.Cardinality() != protoreflect.Optional ||
		extension.ContainingMessage().FullName() != "google.protobuf.FileOptions" ||
		extension.Message().FullName() != "pb.file.CppFileOptions" {
		return nil, fmt.Errorf("invalid schema for Protobuf C++ file option %s", optionName)
	}
	namespace := extension.Message().Fields().ByName("namespace")
	if namespace == nil || namespace.Number() != 1 ||
		namespace.Kind() != protoreflect.StringKind || !namespace.HasPresence() {
		return nil, fmt.Errorf("invalid namespace field for Protobuf C++ file option %s", optionName)
	}
	optionType := dynamicpb.NewExtensionType(extension)
	var options protoregistry.Types
	if err := options.RegisterExtension(optionType); err != nil {
		return nil, fmt.Errorf("register %s: %w", optionName, err)
	}
	optionField := optionType.TypeDescriptor()
	// protoc includes option-only imports in the request. Its C++ extension
	// arrives as unknown fields until decoded with the option's descriptor.
	decode := proto.UnmarshalOptions{Resolver: &options}
	namespaces := make(cppNamespaces)
	for _, file := range descriptors {
		if file.GetOptions() == nil {
			continue
		}
		data, err := proto.Marshal(file.GetOptions())
		if err != nil {
			return nil, fmt.Errorf("%s: encode file options: %w", file.GetName(), err)
		}
		var decoded descriptorpb.FileOptions
		if err := decode.Unmarshal(data, &decoded); err != nil {
			return nil, fmt.Errorf("%s: decode file options: %w", file.GetName(), err)
		}
		message := decoded.ProtoReflect()
		if !message.Has(optionField) {
			continue
		}
		cpp := message.Get(optionField).Message()
		if !cpp.Has(namespace) {
			continue
		}
		value := cpp.Get(namespace).String()
		if !validCppNamespace(value) {
			return nil, fmt.Errorf("%s: invalid C++ namespace %q", file.GetName(), value)
		}
		// An explicitly empty namespace selects the global namespace.
		namespaces[file.GetName()] = value
	}
	return namespaces, nil
}

func validCppNamespace(value string) bool {
	if value == "" {
		return true
	}
	for _, name := range strings.Split(value, "::") {
		// The function-like assert macro does not expand in a namespace name.
		if !protoreflect.Name(name).IsValid() || (name != "assert" && protobufIdentifier(name) != name) {
			return false
		}
	}
	return true
}

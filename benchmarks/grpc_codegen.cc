// grpc_codegen.cc | benchmarks/grpc_codegen.cc | rev 0.1.0
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>

#include "google/protobuf/compiler/cpp/names.h"
#include "google/protobuf/compiler/plugin.h"
#include "src/compiler/cpp_generator.h"
#include "src/compiler/protobuf_plugin.h"

namespace {
namespace protobuf = google::protobuf;

class GrpcMethod final : public ProtoBufMethod {
 public:
  explicit GrpcMethod(const protobuf::MethodDescriptor* method)
      : ProtoBufMethod(method), method_(method) {}

  std::string input_type_name() const override {
    return protobuf::compiler::cpp::QualifiedClassName(method_->input_type());
  }

  std::string output_type_name() const override {
    return protobuf::compiler::cpp::QualifiedClassName(method_->output_type());
  }

 private:
  const protobuf::MethodDescriptor* method_;
};

class GrpcService final : public ProtoBufService {
 public:
  explicit GrpcService(const protobuf::ServiceDescriptor* service)
      : ProtoBufService(service), service_(service) {}

  std::unique_ptr<const grpc_generator::Method> method(
      int index) const override {
    return std::make_unique<GrpcMethod>(service_->method(index));
  }

 private:
  const protobuf::ServiceDescriptor* service_;
};

// The upstream emitter still derives service paths from the Protobuf package.
class GrpcFile final : public ProtoBufFile {
 public:
  explicit GrpcFile(const protobuf::FileDescriptor* file)
      : ProtoBufFile(file), file_(file) {}

  std::unique_ptr<const grpc_generator::Service> service(
      int index) const override {
    return std::make_unique<GrpcService>(file_->service(index));
  }

 private:
  const protobuf::FileDescriptor* file_;
};

bool WriteFile(protobuf::compiler::GeneratorContext* context,
               const std::string& name, const std::string& contents,
               std::string* error) {
  if (contents.size() <=
      static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    std::unique_ptr<protobuf::io::ZeroCopyOutputStream> stream(
        context->Open(name));
    protobuf::io::CodedOutputStream output(stream.get());
    output.WriteRaw(contents.data(), static_cast<int>(contents.size()));
    if (!output.HadError()) return true;
  }
  *error = "Could not write " + name;
  return false;
}

class GrpcEditionGenerator final : public protobuf::compiler::CodeGenerator {
 public:
  std::uint64_t GetSupportedFeatures() const override {
    return FEATURE_PROTO3_OPTIONAL | FEATURE_SUPPORTS_EDITIONS;
  }

  protobuf::Edition GetMinimumEdition() const override {
    return protobuf::EDITION_PROTO2;
  }
  protobuf::Edition GetMaximumEdition() const override {
    return protobuf::EDITION_2026;
  }

  bool Generate(const protobuf::FileDescriptor* file,
                const std::string& parameter,
                protobuf::compiler::GeneratorContext* context,
                std::string* error) const override {
    if (!parameter.empty()) {
      *error = "The gRPC benchmark generator does not accept parameters";
      return false;
    }
    if (file->options().cc_generic_services()) {
      *error =
          "The gRPC benchmark generator requires cc_generic_services=false";
      return false;
    }

    GrpcFile schema(file);
    grpc_cpp_generator::Parameters parameters{};
    parameters.use_system_headers = true;
    parameters.allow_sync_server_api = true;
    parameters.allow_cq_api = true;

    namespace emit = grpc_cpp_generator;
    const std::string base = schema.filename_without_ext() + ".grpc.pb.";
    return WriteFile(context, base + "h",
                     emit::GetHeaderPrologue(&schema, parameters) +
                         emit::GetHeaderIncludes(&schema, parameters) +
                         emit::GetHeaderServices(&schema, parameters) +
                         emit::GetHeaderEpilogue(&schema, parameters),
                     error) &&
           WriteFile(context, base + "cc",
                     emit::GetSourcePrologue(&schema, parameters) +
                         emit::GetSourceIncludes(&schema, parameters) +
                         emit::GetSourceServices(&schema, parameters) +
                         emit::GetSourceEpilogue(&schema, parameters),
                     error);
  }
};
}  // namespace

int main(int argc, char* argv[]) {
  GrpcEditionGenerator generator;
  return protobuf::compiler::PluginMain(argc, argv, &generator);
}

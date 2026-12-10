# GrpcSourceIncludes.cmake | cmake/source-deps/GrpcSourceIncludes.cmake | rev 0.1.0
# gRPC compiles its bundled upb. Prefer those headers over Protobuf's upb
# headers in the shared dependency prefix.
include_directories(BEFORE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/upb")

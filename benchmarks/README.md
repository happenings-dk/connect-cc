# RPC comparison harness

`main.cc` compares this library's public typed unary API with native gRPC C++.
The schemas define a common bytes echo service. `run.sh` runs five compatible
client/server pairs and writes per-run CSV measurements. The harness links
gRPC C++ for the native client and server.

The pinned Linux and UCRT64 source build generates gRPC C++ bindings from
`edition2026/echo.proto` and `edition2026/payload.proto`. The payload schema
uses the C++ namespace `connectcpp_benchmark::payload`. It encodes bytes in
field 1 with implicit presence, as in the proto3 benchmark. Both schemas use
`/connectcpp.benchmark.v1.EchoService/Echo`. The first-party
`protoc-gen-connectcpp-grpc` uses the upstream gRPC 1.86.0 C++ emitter and
Protobuf 37.0's C++ names. [Build from pinned sources](../docs/INSTALLATION.md#build-from-pinned-sources)

After the Linux source build, run:

```sh
benchmarks/run.sh "$PWD/build-source/project/benchmarks/connectcpp_benchmark" \
  "$PWD/build-source/benchmark-results"
```

Configure the root project with `CONNECTCPP_BUILD_BENCHMARKS=ON` and vcpkg's
`benchmarks` feature to use the package-manager workflow. It builds the proto3
`echo.proto` schema with the stock `grpc_cpp_plugin`. Build the
`connectcpp_benchmark` target, then run:

```sh
benchmarks/run.sh "$PWD/build-benchmarks/benchmarks/connectcpp_benchmark" \
  "$PWD/build/benchmark-results"
```

For the pinned Linux GCC 14 toolchain, `ci/run-benchmarks.sh NEW_OUTPUT_DIR`
configures, builds, runs and records dependency/compiler/source information.
Set `VCPKG_ROOT` to the pinned checkout described in `docs/DEPENDENCIES.md`.
The GitHub benchmark workflow performs a short correctness smoke run, not a
performance gate. No throughput or latency threshold is imposed.

The output directory must not exist. The script needs Bash and GNU `timeout`
(`gtimeout` from Homebrew coreutils works on macOS). It starts only loopback
servers and terminates its own server processes on exit. No services or fixed
ports are required. Optional `REPETITIONS`, `REQUESTS` and `WARMUP` environment
variables default to 3 repetitions, approximately 5,000 measured requests per
row, and 100 warmup requests per concurrent lane. Requests are rounded down to
a multiple of concurrency. A failed RPC or incorrect echo fails the run.

The workload is cleartext HTTP/2, protobuf binary, unary POST, no compression,
no retries, one reused connection/channel per client process, payload sizes
0/1,024/65,536 bytes in each direction, and concurrency 1/16. Both servers copy
the decoded request into the response. Requests have a 10-second deadline.
Each row uses a fresh client process, warms up, waits for all warmup calls, and
then measures the next batch. Channel setup, warmup, sorting and teardown are
outside elapsed time. Per-call latency includes client message handling and
scheduling; throughput uses wall time from launching the batch until all calls
complete. Percentiles use nearest rank over successful calls. Response contents
are checked after the latency timestamp and before another call starts.

The Connectcpp transport adapter explicitly advertises only identity response
encoding; the native gRPC channel enables only its identity compression bit.
This avoids benchmarking compressed responses from a Connectcpp server against
uncompressed responses from the native server's default configuration.

Connectcpp uses one application-owned Asio thread in each process. Native gRPC
uses an asynchronous completion-queue client with one application polling
thread and a callback server; gRPC also owns internal worker threads. This is
an end-to-end comparison of those APIs, not equal thread counts or isolated
codec cost. Both processes share the machine/container CPU allocation. Other
host workloads, scheduling and container throttling can affect measurements.
No TLS, streaming, JSON, WAN, allocator tuning or overload behavior is measured.
Closed-loop concurrency does not describe latency under a fixed arrival rate.

`results.csv` contains every repetition; `environment.txt`, CPU quota counters
and logs describe the execution environment. Keep dependency versions, compiler
flags, source fingerprints and machine details alongside published results.
Do not pool latency percentiles across runs or treat a single run as a universal
performance claim. Native APIs follow the upstream [callback server tutorial](https://grpc.io/docs/languages/cpp/callback/)
and [completion-queue client tutorial](https://grpc.io/docs/languages/cpp/async/).

## Typed RPC loopback profiling

`CONNECTCPP_BUILD_LOOPBACK_BENCHMARK=ON` builds
`connectcpp_loopback_benchmark` with the full Protobuf runtime and the regular
Connect dependencies. It uses the typed client and server over a reused
cleartext TCP connection, running both endpoints on one Asio event loop. Each
Connect unary call returns one byte message. Each server-streaming call returns
three byte messages and a terminal record. The client verifies every payload and
completion trailer. Both shapes use identity encoding and one in-flight call.

```sh
cmake -S . -B build-loopback -DCMAKE_BUILD_TYPE=Release \
  -DCONNECTCPP_BUILD_LOOPBACK_BENCHMARK=ON
cmake --build build-loopback --target connectcpp_loopback_benchmark
build-loopback/connectcpp_loopback_benchmark http1 unary 1024 10000 1000
build-loopback/connectcpp_loopback_benchmark http2 server-stream 65536 3000 300
```

Arguments select `http1` or `http2`, `unary` or `server-stream`, bytes in
each message, measured calls and warmup calls. Each invocation emits a CSV
header and one row with elapsed time, process CPU time, throughput and
nearest-rank percentiles. Call latency includes reply verification. Connection
setup, warmup, percentile sorting and joined shutdown are outside the measured
batch. In the CSV, `-1` means process CPU time was unavailable, including on
Windows where the CRT clock reports elapsed time. [Windows clock documentation](https://learn.microsoft.com/en-us/cpp/c-runtime-library/reference/clock)

On Linux, use a build with debug symbols for CPU attribution. Record a longer
case separately from the repeat timing runs. Select user-space software CPU
sampling where hardware counters are unavailable.

```sh
perf record -e cpu-clock:u -F 997 -o loopback.perf -- \
  build-loopback/connectcpp_loopback_benchmark http2 server-stream 65536 40000 1000
perf report --stdio --no-children -i loopback.perf
```

GNU `gprof` is an alternative for GCC environments without `perf` sampling.
Configure a separate build with `-pg` in both compilation and linking flags,
and run `gprof -b -p build-profile/connectcpp_loopback_benchmark gmon.out`
after a benchmark invocation. Function-entry instrumentation adds overhead,
and uninstrumented shared libraries are outside the flat symbol profile.
[GNU gprof build instructions](https://sourceware.org/binutils/docs/gprof/Compiling.html)

Repeat the release runs for comparison under the same compiler, dependency
versions, message sizes and environment. Keep profiler runs separate from
throughput results. Samples show on-CPU execution at the chosen scope and
exclude off-CPU waits. In-process loopback covers RPC framing, Protobuf
serialization, HTTP transport and application task scheduling. Use a separate
workload for TLS, compression, concurrent streams, allocation counts, or a
network with latency. See [Google Benchmark's guidance on repeatability](https://github.com/google/benchmark/blob/main/docs/reducing_variance.md).

package tool

import (
	"bufio"
	"bytes"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
)

type sdk struct {
	Format        int      `json:"format"`
	CMakeArgs     []string `json:"cmake_args"`
	Configuration string   `json:"configuration"`
}

const (
	installBinDir     = "CMAKE_INSTALL_BINDIR"
	installLibDir     = "CMAKE_INSTALL_LIBDIR"
	installIncludeDir = "CMAKE_INSTALL_INCLUDEDIR"
)

type arguments []string

func (a *arguments) String() string         { return strings.Join(*a, " ") }
func (a *arguments) Set(value string) error { *a = append(*a, value); return nil }

func defaultPrefix() (string, error) {
	if root := os.Getenv("CONNECTCPP_ROOT"); root != "" {
		return filepath.Abs(root)
	}
	executable, err := os.Executable()
	if err == nil {
		if prefix := prefixForExecutable(executable); prefix != "" {
			return prefix, nil
		}
		if resolved, resolveErr := filepath.EvalSymlinks(executable); resolveErr == nil && resolved != executable {
			if prefix := prefixForExecutable(resolved); prefix != "" {
				return prefix, nil
			}
		}
	}
	home, err := os.UserHomeDir()
	if err != nil {
		return "", err
	}
	return filepath.Join(home, ".local"), nil
}

// Nested binary directories can still identify their SDK by its metadata.
func prefixForExecutable(executable string) string {
	bin := filepath.Dir(executable)
	for prefix := bin; ; prefix = filepath.Dir(prefix) {
		config, err := loadSDK(prefix)
		if err == nil {
			if relative, err := filepath.Rel(config.binPath(prefix), bin); err == nil && relative == "." {
				return prefix
			}
		}
		if prefix == filepath.Dir(prefix) {
			return ""
		}
	}
}

func sdkPrefix(prefix string) (string, error) {
	if prefix != "" {
		return filepath.Abs(prefix)
	}
	return defaultPrefix()
}

func metadataPath(prefix string) string {
	return filepath.Join(prefix, "share", "connectcpp", "sdk.json")
}

func isInstallDir(key string) bool {
	switch key {
	case installBinDir, installLibDir, installIncludeDir:
		return true
	default:
		return false
	}
}

func (config sdk) installPath(prefix, key, fallback string) string {
	path := fallback
	for _, argument := range config.CMakeArgs {
		if value, ok := strings.CutPrefix(argument, "-D"+key+"="); ok && value != "" {
			path = value
		}
	}
	path = filepath.FromSlash(path)
	if filepath.IsAbs(path) {
		return filepath.Clean(path)
	}
	return filepath.Join(prefix, path)
}

func (config sdk) binPath(prefix string) string {
	return config.installPath(prefix, installBinDir, "bin")
}

func (config sdk) packagePath(prefix string) string {
	return filepath.Join(config.installPath(prefix, installLibDir, "lib"), "cmake", "connectcpp")
}

func (config sdk) generatorPath(prefix string) string {
	return filepath.Join(config.binPath(prefix), "protoc-gen-connect-cpp"+exeSuffix())
}

func (config sdk) checkFiles(prefix string) error {
	for _, path := range []string{
		filepath.Join(config.installPath(prefix, installIncludeDir, "include"), "connectrpc", "rpc.h"),
		filepath.Join(config.packagePath(prefix), "connectcppConfig.cmake"),
		config.generatorPath(prefix),
		filepath.Join(config.binPath(prefix), "connectcpp"+exeSuffix()),
	} {
		info, err := os.Stat(path)
		if err != nil {
			return fmt.Errorf("incomplete SDK: %w", err)
		}
		if !info.Mode().IsRegular() {
			return fmt.Errorf("incomplete SDK: %s is not a regular file", path)
		}
	}
	return nil
}

func run(ctx context.Context, out, errOut io.Writer, name string, args ...string) error {
	fmt.Fprintf(out, "+ %s %q\n", name, args)
	if err := executeCommand(ctx, out, errOut, name, args...); err != nil {
		return fmt.Errorf("%s: %w", name, err)
	}
	return nil
}

func configureCMake(ctx context.Context, out, errOut io.Writer, source, buildDir string, args []string) error {
	stamp := filepath.Join(buildDir, "CMakeFiles", "connectcpp-configure.sha256")
	fingerprint := fmt.Sprintf("%x\n", sha256.Sum256([]byte(strings.Join(args, "\x00"))))
	previous, err := os.ReadFile(stamp)
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return fmt.Errorf("read CMake configuration: %w", err)
	}
	if cmakeSourceMatches(source, buildDir) {
		if string(previous) != fingerprint {
			// A CMake cache can retain a toolchain or dependency that the new arguments omit.
			args = append([]string{"--fresh"}, args...)
		}
		// A failed configure can still update the cache. Record only successful arguments.
		if err := os.Remove(stamp); err != nil && !errors.Is(err, os.ErrNotExist) {
			return fmt.Errorf("clear CMake configuration: %w", err)
		}
	}
	if err := run(ctx, out, errOut, "cmake", args...); err != nil {
		return err
	}
	if err := os.WriteFile(stamp, []byte(fingerprint), 0o644); err != nil {
		return fmt.Errorf("record CMake configuration: %w", err)
	}
	return nil
}

func cmakeSourceMatches(source, buildDir string) bool {
	cache, err := os.Open(filepath.Join(buildDir, "CMakeCache.txt"))
	if err != nil {
		return false
	}
	defer cache.Close()
	scanner := bufio.NewScanner(cache)
	for scanner.Scan() {
		if cached, ok := strings.CutPrefix(scanner.Text(), "CMAKE_HOME_DIRECTORY:INTERNAL="); ok {
			// Leave a cache belonging to a different source tree for CMake to reject.
			current, err := os.Stat(source)
			previous, cacheErr := os.Stat(cached)
			return err == nil && cacheErr == nil && os.SameFile(current, previous)
		}
	}
	return false
}

func setup(ctx context.Context, args []string, out, errOut io.Writer) error {
	flags := flag.NewFlagSet("setup", flag.ContinueOnError)
	flags.SetOutput(errOut)
	source := flags.String("source", ".", "Connect C++ source checkout")
	prefixFlag := flags.String("prefix", "", "SDK installation prefix (default installed SDK or ~/.local)")
	buildDir := flags.String("build-dir", "", "CMake build directory (default SOURCE/build/sdk)")
	configuration := flags.String("config", "Release", "SDK build configuration")
	var extra arguments
	flags.Var(&extra, "cmake-arg", "additional CMake configure argument; repeat for multiple arguments")
	if err := flags.Parse(args); err != nil {
		return err
	}
	if flags.NArg() != 0 {
		return errors.New("setup accepts flags only")
	}
	prefix, err := sdkPrefix(*prefixFlag)
	if err != nil {
		return err
	}
	*source, err = filepath.Abs(*source)
	if err != nil {
		return err
	}
	if _, err := os.Stat(filepath.Join(*source, "include", "connectrpc", "rpc.h")); err != nil {
		return fmt.Errorf("--source must be a Connect C++ checkout: %w", err)
	}
	if *buildDir == "" {
		*buildDir = filepath.Join(*source, "build", "sdk")
	}
	*buildDir, err = filepath.Abs(*buildDir)
	if err != nil {
		return err
	}
	configure := []string{"-S", *source, "-B", *buildDir, "-G", "Ninja", "-DBUILD_TESTING=OFF", "-DCONNECTCPP_BUILD_GENERATOR=ON", "-DVCPKG_MANIFEST_NO_DEFAULT_FEATURES=ON", "-DCMAKE_INSTALL_LIBDIR=lib"}
	if paths := os.Getenv("CMAKE_PREFIX_PATH"); paths != "" {
		configure = append(configure, "-DCMAKE_PREFIX_PATH="+strings.Join(filepath.SplitList(paths), ";"))
	}
	// Homebrew installs keg-only OpenSSL/nghttp2 outside the default search path.
	if runtime.GOOS == "darwin" && os.Getenv("CMAKE_PREFIX_PATH") == "" {
		var result bytes.Buffer
		if err := executeCommand(ctx, &result, io.Discard, "brew", "--prefix"); err == nil {
			root := strings.TrimSpace(result.String())
			configure = append(configure, "-DCMAKE_PREFIX_PATH="+root+";"+filepath.Join(root, "opt", "openssl@3")+";"+filepath.Join(root, "opt", "libnghttp2"))
		}
	}
	configure = append(configure, extra...)
	// Use the same prefix and configuration for configure, build, and install.
	configure = append(configure, "-DCMAKE_INSTALL_PREFIX="+filepath.ToSlash(prefix),
		"-DCMAKE_BUILD_TYPE="+*configuration)
	if err := configureCMake(ctx, out, errOut, *source, *buildDir, configure); err != nil {
		return err
	}
	if err := run(ctx, out, errOut, "cmake", "--build", *buildDir, "--config", *configuration, "--parallel", "3"); err != nil {
		return err
	}
	config, err := readCache(filepath.Join(*buildDir, "CMakeCache.txt"))
	if err != nil {
		return err
	}
	staged, err := stageSDK(prefix, config)
	if err != nil {
		return err
	}
	defer os.Remove(staged)
	if err := run(ctx, out, errOut, "cmake", "--install", *buildDir, "--config", *configuration, "--prefix", prefix); err != nil {
		return err
	}
	if err := config.checkFiles(prefix); err != nil {
		return err
	}
	if err := ctx.Err(); err != nil {
		return err
	}
	// Publish metadata only after the installed files are present.
	if err := os.Rename(staged, metadataPath(prefix)); err != nil {
		return fmt.Errorf("publish SDK metadata: %w", err)
	}
	buildCommand := "connectcpp build"
	if prefixForExecutable(config.generatorPath(prefix)) == "" {
		buildCommand += " --prefix " + fmt.Sprintf("%q", filepath.ToSlash(prefix))
	}
	_, err = fmt.Fprintf(out, "SDK installed in %s\nAdd %s to PATH. Then: connectcpp new hello; cd hello; %s\n", prefix, config.binPath(prefix), buildCommand)
	return err
}

func stageSDK(prefix string, config sdk) (string, error) {
	data, err := json.MarshalIndent(config, "", "  ")
	if err != nil {
		return "", err
	}
	path := metadataPath(prefix)
	dir := filepath.Dir(path)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return "", fmt.Errorf("create SDK metadata directory: %w", err)
	}
	mode := os.FileMode(0o644)
	if current, err := os.Stat(path); err == nil {
		if !current.Mode().IsRegular() {
			return "", fmt.Errorf("SDK metadata path %s is not a regular file", path)
		}
		mode = current.Mode().Perm()
	} else if !errors.Is(err, os.ErrNotExist) {
		return "", fmt.Errorf("inspect SDK metadata: %w", err)
	}
	staged := filepath.Join(dir, ".sdk-"+rand.Text()+".json")
	file, err := os.OpenFile(staged, os.O_WRONLY|os.O_CREATE|os.O_EXCL, mode)
	if err != nil {
		return "", fmt.Errorf("stage SDK metadata: %w", err)
	}
	_, writeErr := file.Write(append(data, '\n'))
	if err := errors.Join(writeErr, file.Close()); err != nil {
		_ = os.Remove(staged)
		return "", fmt.Errorf("stage SDK metadata: %w", err)
	}
	return staged, nil
}

func readCache(path string) (sdk, error) {
	config := sdk{Format: 1, Configuration: "Release"}
	file, err := os.Open(path)
	if err != nil {
		return config, err
	}
	defer file.Close()
	keys := map[string]bool{
		"CMAKE_TOOLCHAIN_FILE": true, "CMAKE_PREFIX_PATH": true,
		"CMAKE_CXX_COMPILER": true, "CMAKE_MSVC_RUNTIME_LIBRARY": true,
		"VCPKG_INSTALLED_DIR": true, "VCPKG_TARGET_TRIPLET": true, "VCPKG_HOST_TRIPLET": true,
		"VCPKG_OVERLAY_TRIPLETS": true,
		"ASIO_INCLUDE_DIR":       true, "Protobuf_DIR": true, "absl_DIR": true, "llhttp_DIR": true,
		"OPENSSL_ROOT_DIR": true, "PKG_CONFIG_EXECUTABLE": true,
	}
	scanner := bufio.NewScanner(file)
	installDirs := make(map[string]string, 3)
	effectiveDirs := make(map[string]string, 3)
	for scanner.Scan() {
		keyAndType, value, ok := strings.Cut(scanner.Text(), "=")
		key, _, typed := strings.Cut(keyAndType, ":")
		if !ok || !typed || value == "" {
			continue
		}
		if key == "CMAKE_BUILD_TYPE" {
			config.Configuration = value
		}
		if isInstallDir(key) {
			installDirs[key] = value
		}
		if directory, ok := strings.CutPrefix(key, "CONNECTCPP_SDK_"); ok && isInstallDir(directory) {
			effectiveDirs[directory] = value
		}
		if keys[key] && !strings.HasSuffix(value, "-NOTFOUND") {
			config.CMakeArgs = append(config.CMakeArgs, "-D"+key+"="+value)
		}
	}
	if err := scanner.Err(); err != nil {
		return config, err
	}
	for _, key := range []string{installBinDir, installLibDir, installIncludeDir} {
		value := effectiveDirs[key]
		if value == "" {
			value = installDirs[key]
		}
		if value == "" {
			return config, fmt.Errorf("CMake cache %s does not record %s", path, key)
		}
		config.CMakeArgs = append(config.CMakeArgs, "-D"+key+"="+value)
	}
	return config, nil
}

func loadSDK(prefix string) (sdk, error) {
	var config sdk
	data, err := os.ReadFile(metadataPath(prefix))
	if err != nil {
		return config, fmt.Errorf("read SDK in %s; run connectcpp setup first or use --prefix: %w", prefix, err)
	}
	if err := json.Unmarshal(data, &config); err != nil {
		return config, fmt.Errorf("parse SDK metadata: %w", err)
	}
	if config.Format != 1 {
		return config, fmt.Errorf("unsupported SDK metadata format %d", config.Format)
	}
	return config, nil
}

func (config sdk) consumerArgs() []string {
	args := make([]string, 0, len(config.CMakeArgs))
	for _, argument := range config.CMakeArgs {
		name, _, defined := strings.Cut(argument, "=")
		if key, definition := strings.CutPrefix(name, "-D"); definition && defined && isInstallDir(key) {
			continue
		}
		args = append(args, argument)
	}
	return args
}

func build(ctx context.Context, args []string, out, errOut io.Writer) error {
	flags := flag.NewFlagSet("build", flag.ContinueOnError)
	flags.SetOutput(errOut)
	prefixFlag := flags.String("prefix", "", "SDK installation prefix (default installed SDK or ~/.local)")
	configuration := flags.String("config", "", "CMake build configuration (default SDK configuration)")
	if err := flags.Parse(args); err != nil {
		return err
	}
	if flags.NArg() > 1 {
		return errors.New("usage: connectcpp build [--prefix PATH] [DIRECTORY]")
	}
	prefix, err := sdkPrefix(*prefixFlag)
	if err != nil {
		return err
	}
	config, err := loadSDK(prefix)
	if err != nil {
		return err
	}
	if *configuration == "" {
		*configuration = config.Configuration
		if *configuration == "" {
			*configuration = "Release"
		}
	}
	source := "."
	if flags.NArg() == 1 {
		source = flags.Arg(0)
	}
	source, err = filepath.Abs(source)
	if err != nil {
		return err
	}
	buildDir := filepath.Join(source, "build")
	consumerArgs := config.consumerArgs()
	configure := append([]string{"-S", source, "-B", buildDir, "-G", "Ninja"}, consumerArgs...)
	// A consumer reuses installed vcpkg dependencies rather than creating a manifest.
	for _, argument := range consumerArgs {
		if strings.HasPrefix(argument, "-DVCPKG_INSTALLED_DIR=") {
			configure = append(configure, "-DVCPKG_MANIFEST_MODE=OFF")
			break
		}
	}
	configure = append(configure, "-Dconnectcpp_DIR="+filepath.ToSlash(config.packagePath(prefix)),
		"-DCONNECTCPP_PROTOC_GEN="+filepath.ToSlash(config.generatorPath(prefix)),
		"-DCMAKE_BUILD_TYPE="+*configuration)
	if err := configureCMake(ctx, out, errOut, source, buildDir, configure); err != nil {
		return err
	}
	if err := run(ctx, out, errOut, "cmake", "--build", buildDir, "--config", *configuration, "--parallel", "3"); err != nil {
		return err
	}
	return run(ctx, out, errOut, "ctest", "--test-dir", buildDir, "-C", *configuration, "--output-on-failure")
}
func exeSuffix() string {
	if runtime.GOOS == "windows" {
		return ".exe"
	}
	return ""
}

func doctor(args []string, out, errOut io.Writer) error {
	flags := flag.NewFlagSet("doctor", flag.ContinueOnError)
	flags.SetOutput(errOut)
	prefixFlag := flags.String("prefix", "", "SDK installation prefix (default installed SDK or ~/.local)")
	if err := flags.Parse(args); err != nil {
		return err
	}
	if flags.NArg() != 0 {
		return errors.New("doctor accepts flags only")
	}
	prefix, err := sdkPrefix(*prefixFlag)
	if err != nil {
		return err
	}
	config, err := loadSDK(prefix)
	if err != nil {
		return err
	}
	for _, name := range []string{"cmake", "ctest", "ninja"} {
		path, err := exec.LookPath(name)
		if err != nil {
			return fmt.Errorf("required tool %s: %w", name, err)
		}
		fmt.Fprintf(out, "%s: %s\n", name, path)
	}
	if err := config.checkFiles(prefix); err != nil {
		return err
	}
	_, err = fmt.Fprintf(out, "SDK: %s\nFiles and tools are present. Run connectcpp build to verify compilation and dependencies.\n", prefix)
	return err
}

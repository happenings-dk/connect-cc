package tool

import (
	"bytes"
	"encoding/json"
	"errors"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

func TestNewProject(t *testing.T) {
	t.Parallel()
	parent := t.TempDir()
	directory := filepath.Join(parent, "hello-world")
	if err := Run(t.Context(), []string{"new", directory}, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	for _, path := range []string{"CMakeLists.txt", "proto/greet/v1/greet.proto", "src/main.cc", ".gitignore"} {
		if _, err := os.Stat(filepath.Join(directory, path)); err != nil {
			t.Fatal(err)
		}
	}
	// Existing user work must survive a second invocation unchanged.
	sentinel := filepath.Join(directory, "src", "main.cc")
	if err := os.WriteFile(sentinel, []byte("user edits"), 0o644); err != nil {
		t.Fatal(err)
	}
	err := Run(t.Context(), []string{"new", directory}, io.Discard, io.Discard)
	if !errors.Is(err, os.ErrExist) {
		t.Fatalf("second new error = %v, want ErrExist", err)
	}
	data, err := os.ReadFile(sentinel)
	if err != nil {
		t.Fatal(err)
	}
	if string(data) != "user edits" {
		t.Fatalf("existing source overwritten: %q", data)
	}
}

func TestInvalidNames(t *testing.T) {
	t.Parallel()
	for _, name := range []string{"1project", "bad;name", "bad\nname", "-argument", "name space"} {
		t.Run(name, func(t *testing.T) {
			t.Parallel()
			parent := t.TempDir()
			directory := filepath.Join(parent, name)
			if err := Run(t.Context(), []string{"new", directory}, io.Discard, io.Discard); err == nil {
				t.Fatal("accepted unsafe project name")
			}
			entries, err := os.ReadDir(parent)
			if err != nil {
				t.Fatal(err)
			}
			if len(entries) != 0 {
				t.Fatalf("invalid project name created files: %v", entries)
			}
		})
	}
}

func TestCachePreservesPaths(t *testing.T) {
	t.Parallel()
	path := filepath.Join(t.TempDir(), "CMakeCache.txt")
	cache := "CMAKE_CXX_COMPILER:FILEPATH=C:/Program Files/compiler/bin/cl.exe\nCMAKE_PREFIX_PATH:STRING=/a path;/another\nCMAKE_TOOLCHAIN_FILE:FILEPATH=/tool chain/vcpkg.cmake\nVCPKG_INSTALLED_DIR:PATH=/deps\nOPENSSL_ROOT_DIR:PATH=OPENSSL_ROOT_DIR-NOTFOUND\nBUILD_TESTING:BOOL=ON\nIGNORED:STRING=secret\n" +
		"CMAKE_INSTALL_BINDIR:PATH=bin\nCMAKE_INSTALL_LIBDIR:PATH=lib\nCMAKE_INSTALL_INCLUDEDIR:PATH=include\n"
	if err := os.WriteFile(path, []byte(cache), 0o644); err != nil {
		t.Fatal(err)
	}
	config, err := readCache(path)
	if err != nil {
		t.Fatal(err)
	}
	want := []string{"-DCMAKE_CXX_COMPILER=C:/Program Files/compiler/bin/cl.exe", "-DCMAKE_PREFIX_PATH=/a path;/another", "-DCMAKE_TOOLCHAIN_FILE=/tool chain/vcpkg.cmake", "-DVCPKG_INSTALLED_DIR=/deps"}
	if got := config.consumerArgs(); strings.Join(got, "\n") != strings.Join(want, "\n") {
		t.Fatalf("consumer cache arguments = %q, want %q", got, want)
	}
}

func TestConfigureCMakeRefreshesChangedArguments(t *testing.T) {
	t.Parallel()
	if _, err := exec.LookPath("cmake"); err != nil {
		t.Skipf("CMake unavailable: %v", err)
	}
	if _, err := exec.LookPath("ninja"); err != nil {
		t.Skipf("Ninja unavailable: %v", err)
	}
	source := t.TempDir()
	buildDir := filepath.Join(source, "build")
	fixture := `cmake_minimum_required(VERSION 3.25)
project(ConfigureCMake NONE)
if(SDK_FAIL)
  message(FATAL_ERROR "test configuration failed")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/dependency.txt" "${SDK_DEPENDENCY}")
`
	if err := os.WriteFile(filepath.Join(source, "CMakeLists.txt"), []byte(fixture), 0o644); err != nil {
		t.Fatal(err)
	}
	configure := func(extra ...string) error {
		args := append([]string{"-S", source, "-B", buildDir, "-G", "Ninja"}, extra...)
		var output bytes.Buffer
		err := configureCMake(t.Context(), &output, &output, source, buildDir, args)
		t.Log(output.String())
		return err
	}
	checkDependency := func(want string) {
		t.Helper()
		data, err := os.ReadFile(filepath.Join(buildDir, "dependency.txt"))
		if err != nil || string(data) != want {
			t.Fatalf("configured dependency = %q, %v, want %q", data, err, want)
		}
	}
	// Adopt a CMake tree created by a prior CLI or a direct configure.
	if err := run(t.Context(), io.Discard, io.Discard, "cmake", "-S", source, "-B", buildDir, "-G", "Ninja", "-DSDK_DEPENDENCY=legacy"); err != nil {
		t.Fatal(err)
	}
	if err := configure(); err != nil {
		t.Fatal(err)
	}
	checkDependency("")
	if err := configure("-DSDK_DEPENDENCY=first"); err != nil {
		t.Fatal(err)
	}
	checkDependency("first")
	sentinel := filepath.Join(buildDir, "CMakeFiles", "incremental")
	if err := os.WriteFile(sentinel, nil, 0o644); err != nil {
		t.Fatal(err)
	}
	if err := configure("-DSDK_DEPENDENCY=first"); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(sentinel); err != nil {
		t.Fatalf("same arguments reset CMake files: %v", err)
	}
	if err := configure(); err != nil {
		t.Fatal(err)
	}
	checkDependency("")
	if _, err := os.Stat(sentinel); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("changed arguments retained CMake files: %v", err)
	}
	if err := configure("-DSDK_FAIL=ON", "-DSDK_DEPENDENCY=stale"); err == nil {
		t.Fatal("configure unexpectedly succeeded")
	}
	if err := configure(); err != nil {
		t.Fatal(err)
	}
	checkDependency("")
}

func TestConfigureCMakePreservesOtherSourceCache(t *testing.T) {
	t.Parallel()
	if _, err := exec.LookPath("cmake"); err != nil {
		t.Skipf("CMake unavailable: %v", err)
	}
	if _, err := exec.LookPath("ninja"); err != nil {
		t.Skipf("Ninja unavailable: %v", err)
	}
	first, second, buildDir := t.TempDir(), t.TempDir(), t.TempDir()
	for _, source := range []string{first, second} {
		if err := os.WriteFile(filepath.Join(source, "CMakeLists.txt"),
			[]byte("cmake_minimum_required(VERSION 3.25)\nproject(ConfigureCMake NONE)\n"), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	var output bytes.Buffer
	firstArgs := []string{"-S", first, "-B", buildDir, "-G", "Ninja"}
	if err := configureCMake(t.Context(), &output, &output, first, buildDir, firstArgs); err != nil {
		t.Fatalf("configure fixture: %v\n%s", err, &output)
	}
	cache := filepath.Join(buildDir, "CMakeCache.txt")
	before, err := os.ReadFile(cache)
	if err != nil {
		t.Fatal(err)
	}
	output.Reset()
	args := []string{"-S", second, "-B", buildDir, "-G", "Ninja"}
	if err := configureCMake(t.Context(), &output, &output, second, buildDir, args); err == nil {
		t.Fatal("configure accepted the wrong source tree")
	}
	after, err := os.ReadFile(cache)
	if err != nil || !bytes.Equal(before, after) {
		t.Fatalf("configure changed another source's cache: %v\n%s", err, &output)
	}
	if _, err := os.Stat(filepath.Join(buildDir, "CMakeFiles", "connectcpp-configure.sha256")); err != nil {
		t.Fatalf("configure removed another source's record: %v", err)
	}
}

func TestCacheRejectsIncompleteInstallLayout(t *testing.T) {
	t.Parallel()
	path := filepath.Join(t.TempDir(), "CMakeCache.txt")
	if err := os.WriteFile(path, []byte("CMAKE_INSTALL_BINDIR:PATH=bin\nCMAKE_INSTALL_LIBDIR:PATH=lib\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if _, err := readCache(path); err == nil || !strings.Contains(err.Error(), "CMAKE_INSTALL_INCLUDEDIR") {
		t.Fatalf("readCache incomplete layout error = %v, want missing CMAKE_INSTALL_INCLUDEDIR", err)
	}
}

func TestSDKInstallLayout(t *testing.T) {
	t.Parallel()
	prefix := t.TempDir()
	absoluteLib := filepath.Join(t.TempDir(), "library directory")
	cache := "CMAKE_INSTALL_BINDIR:PATH=bin\n" +
		"CMAKE_INSTALL_LIBDIR:PATH=" + filepath.ToSlash(absoluteLib) + "\n" +
		"CMAKE_INSTALL_INCLUDEDIR:PATH=headers/SDK\n" +
		"CONNECTCPP_SDK_CMAKE_INSTALL_BINDIR:INTERNAL=tools/bin directory\n"
	path := filepath.Join(t.TempDir(), "CMakeCache.txt")
	if err := os.WriteFile(path, []byte(cache), 0o644); err != nil {
		t.Fatal(err)
	}
	config, err := readCache(path)
	if err != nil {
		t.Fatal(err)
	}
	bin := filepath.Join(prefix, "tools", "bin directory")
	packageDir := filepath.Join(absoluteLib, "cmake", "connectcpp")
	if config.binPath(prefix) != bin || config.packagePath(prefix) != packageDir {
		t.Fatalf("resolved SDK paths = %q, %q, want %q, %q",
			config.binPath(prefix), config.packagePath(prefix), bin, packageDir)
	}
	if got := config.consumerArgs(); len(got) != 0 {
		t.Fatalf("install paths leaked into consumer CMake flags: %q", got)
	}
	staged, err := stageSDK(prefix, config)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Rename(staged, metadataPath(prefix)); err != nil {
		t.Fatal(err)
	}
	data, err := os.ReadFile(metadataPath(prefix))
	if err != nil {
		t.Fatal(err)
	}
	var fields map[string]json.RawMessage
	if err := json.Unmarshal(data, &fields); err != nil {
		t.Fatal(err)
	}
	if len(fields) != 3 || fields["format"] == nil || fields["configuration"] == nil || fields["cmake_args"] == nil {
		t.Fatalf("SDK metadata fields = %s", data)
	}
	executable := filepath.Join(bin, "connectcpp"+exeSuffix())
	if found := prefixForExecutable(executable); found != prefix {
		t.Fatalf("SDK discovery from nested bindir = %q, want %q", found, prefix)
	}
	if found := prefixForExecutable(filepath.Join(prefix, "other", "connectcpp"+exeSuffix())); found != "" {
		t.Fatalf("unrelated executable selected SDK %q", found)
	}
	if err := config.checkFiles(prefix); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("check before installation = %v, want ErrNotExist", err)
	}
	for _, name := range []string{
		filepath.Join(prefix, "headers", "SDK", "connectrpc", "rpc.h"),
		filepath.Join(packageDir, "connectcppConfig.cmake"),
		filepath.Join(bin, "protoc-gen-connect-cpp"+exeSuffix()),
		executable,
	} {
		if err := os.MkdirAll(filepath.Dir(name), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(name, nil, 0o644); err != nil {
			t.Fatal(err)
		}
	}
	published, err := loadSDK(prefix)
	if err != nil {
		t.Fatal(err)
	}
	want := []string{"-DCMAKE_INSTALL_BINDIR=tools/bin directory",
		"-DCMAKE_INSTALL_LIBDIR=" + filepath.ToSlash(absoluteLib), "-DCMAKE_INSTALL_INCLUDEDIR=headers/SDK"}
	if strings.Join(published.CMakeArgs, "\n") != strings.Join(want, "\n") {
		t.Fatalf("SDK layout arguments = %q, want %q", published.CMakeArgs, want)
	}
	if err := published.checkFiles(prefix); err != nil {
		t.Fatal(err)
	}
}

func TestDefaultSDKInstallLayout(t *testing.T) {
	t.Parallel()
	prefix := t.TempDir()
	path := metadataPath(prefix)
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, []byte(`{"format":1,"configuration":"Release","cmake_args":[]}`), 0o644); err != nil {
		t.Fatal(err)
	}
	config, err := loadSDK(prefix)
	if err != nil {
		t.Fatal(err)
	}
	if got, want := config.generatorPath(prefix), filepath.Join(prefix, "bin", "protoc-gen-connect-cpp"+exeSuffix()); got != want {
		t.Errorf("default generator = %q, want %q", got, want)
	}
	if got, want := config.packagePath(prefix), filepath.Join(prefix, "lib", "cmake", "connectcpp"); got != want {
		t.Errorf("default package = %q, want %q", got, want)
	}
	if got := prefixForExecutable(filepath.Join(prefix, "bin", "connectcpp"+exeSuffix())); got != prefix {
		t.Errorf("default binary SDK = %q, want %q", got, prefix)
	}
}

func TestStageSDKLeavesPublishedMetadataIntact(t *testing.T) {
	t.Parallel()
	prefix := t.TempDir()
	published, err := stageSDK(prefix, sdk{Format: 1, Configuration: "Release"})
	if err != nil {
		t.Fatal(err)
	}
	if err := os.Rename(published, metadataPath(prefix)); err != nil {
		t.Fatal(err)
	}
	if err := os.Chmod(metadataPath(prefix), 0o600); err != nil {
		t.Fatal(err)
	}
	staged, err := stageSDK(prefix, sdk{Format: 1, Configuration: "Debug"})
	if err != nil {
		t.Fatal(err)
	}
	defer os.Remove(staged)
	if filepath.Dir(staged) != filepath.Dir(metadataPath(prefix)) {
		t.Fatalf("staged SDK metadata is outside the publication directory: %s", staged)
	}
	config, err := loadSDK(prefix)
	if err != nil || config.Configuration != "Release" {
		t.Fatalf("before publication, got configuration %q and error %v", config.Configuration, err)
	}
	if err := os.Rename(staged, metadataPath(prefix)); err != nil {
		t.Fatal(err)
	}
	config, err = loadSDK(prefix)
	if err != nil || config.Configuration != "Debug" {
		t.Fatalf("after publication, got configuration %q and error %v", config.Configuration, err)
	}
	if runtime.GOOS != "windows" {
		info, err := os.Stat(metadataPath(prefix))
		if err != nil {
			t.Fatal(err)
		}
		if info.Mode().Perm() != 0o600 {
			t.Errorf("published SDK metadata mode = %o, want 600", info.Mode().Perm())
		}
	}
}

func TestStageSDKRejectsDirectory(t *testing.T) {
	t.Parallel()
	prefix := t.TempDir()
	if err := os.MkdirAll(metadataPath(prefix), 0o755); err != nil {
		t.Fatal(err)
	}
	if staged, err := stageSDK(prefix, sdk{Format: 1}); err == nil {
		t.Fatalf("staged metadata %q for a directory destination", staged)
	}
}

func TestExplicitPathsWithoutHomeDirectory(t *testing.T) {
	t.Setenv("HOME", "")
	t.Setenv("USERPROFILE", "")
	t.Setenv("CONNECTCPP_ROOT", "")
	for _, args := range [][]string{
		{"setup", "--help"}, {"build", "--help"}, {"doctor", "--help"},
		{"skill", "install", "--help"},
	} {
		if err := Run(t.Context(), args, io.Discard, io.Discard); err != nil {
			t.Errorf("Run(%q): %v", args, err)
		}
	}
	prefix := t.TempDir()
	for _, args := range [][]string{
		{"setup", "--prefix", prefix, "--source", t.TempDir()},
		{"build", "--prefix", prefix}, {"doctor", "--prefix", prefix},
	} {
		if err := Run(t.Context(), args, io.Discard, io.Discard); !errors.Is(err, os.ErrNotExist) {
			t.Errorf("Run(%q): got %v, want missing source or SDK file", args, err)
		}
	}
	dir := filepath.Join(prefix, "skill")
	if err := Run(t.Context(), []string{"skill", "install", "--dir", dir}, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(dir, "SKILL.md")); err != nil {
		t.Fatal(err)
	}
}

func TestErrorsAndHelp(t *testing.T) {
	t.Parallel()
	for _, tt := range []struct {
		name      string
		args      []string
		wantError bool
	}{
		{name: "help", args: []string{"--help"}},
		{name: "setup help", args: []string{"setup", "--help"}},
		{name: "new help", args: []string{"new", "--help"}},
		{name: "unknown", args: []string{"typo"}, wantError: true},
		{name: "missing directory", args: []string{"new"}, wantError: true},
		{name: "missing SDK", args: []string{"build", "--prefix", t.TempDir()}, wantError: true},
		{name: "wrong source", args: []string{"setup", "--source", t.TempDir()}, wantError: true},
	} {
		t.Run(tt.name, func(t *testing.T) {
			t.Parallel()
			var output bytes.Buffer
			err := Run(t.Context(), tt.args, &output, &output)
			if (err != nil) != tt.wantError {
				t.Fatalf("Run(%q) = %v, wantError %v", tt.args, err, tt.wantError)
			}
		})
	}
}

func TestCommandFailure(t *testing.T) {
	t.Parallel()
	// CMake -E false works on every supported platform; errors must propagate.
	if err := run(t.Context(), io.Discard, io.Discard, "cmake", "--version"); err != nil {
		t.Fatal(err)
	}
	if err := run(t.Context(), io.Discard, io.Discard, "cmake", "-E", "false"); err == nil {
		t.Fatal("discarded child command failure")
	}
}

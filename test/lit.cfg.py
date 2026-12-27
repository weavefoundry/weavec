# -*- Python -*-
"""lit configuration for WeaveC's integration tests.

Test files are C and C++ sources with `// RUN:` lines. Available
substitutions:

  %weavec_cc      the weavec-cc compiler driver
  %weavec_cxx     weavec-c++, its C++ driver (RFC 0039)
  %weavec         weavec, the command (RFC 0059)
  %resource_dir   directory containing weavec.h
  %cxx_threads    the flags under which the C++ library has std::jthread
  FileCheck, not, count   LLVM test utilities
"""

import os
import platform
import shutil
import subprocess

import lit.formats

config.name = "WeaveC"
config.test_format = lit.formats.ShTest(execute_external=False)
config.suffixes = [".c", ".cpp"]
# `cases/` and `corpus/` are run by scripts/run-cases.py and
# scripts/corpus-gate.py (RFC 0030 sections 15 and 17), not lit.
config.excludes = ["Inputs", "cases", "corpus", "CMakeLists.txt", "README.md"]

config.test_source_root = os.path.dirname(__file__)
config.test_exec_root = os.path.join(config.weavec_obj_root, "test")

# Tools --------------------------------------------------------------------

weavec_cc = os.path.join(config.weavec_tools_dir, "weavec-cc")
if not os.path.exists(weavec_cc):
    lit_config.fatal(f"weavec-cc binary not found at {weavec_cc}; build it first")

config.substitutions.append(("%weavec_cxx", os.path.join(config.weavec_tools_dir, "weavec-c++")))
config.substitutions.append(("%weavec_cc", weavec_cc))
config.substitutions.append((r"%weavec\b(?!_)", os.path.join(config.weavec_tools_dir, "weavec")))
# RFC 0038: the runtime's library, the extension of shared libraries, and
# the reference compiler's flags for one.
shared = ".dylib" if platform.system() == "Darwin" else ".so"
config.substitutions.append(
    ("%weavec_rt", os.path.join(config.weavec_lib_dir, "libweavec_rt" + shared))
)
config.substitutions.append(("%so", shared))
config.substitutions.append(("%{rt_dir}", config.weavec_lib_dir))
config.substitutions.append(
    ("%shared", "-dynamiclib" if platform.system() == "Darwin" else "-shared -fPIC")
)
# The reference compiler: the clang of the LLVM WeaveC is built against.
config.substitutions.append(("%clang", config.clang or "clang"))
config.substitutions.append(
    ("%resource_dir", os.path.join(config.weavec_resource_dir, "include"))
)

path = os.pathsep.join(
    [config.weavec_tools_dir, config.llvm_tools_dir, config.environment.get("PATH", "")]
)
config.environment["PATH"] = path

# Sanitizer runtimes and other environment passthroughs.
for var in ("ASAN_OPTIONS", "UBSAN_OPTIONS", "MSAN_OPTIONS", "TSAN_OPTIONS"):
    if var in os.environ:
        config.environment[var] = os.environ[var]

# What `weavec` remembers of a project (RFC 0059): nothing of an earlier run.
cache = os.path.join(config.test_exec_root, "Cache")
shutil.rmtree(cache, ignore_errors=True)
config.environment["WEAVEC_CACHE_DIR"] = cache

# Features -----------------------------------------------------------------

config.available_features.add(f"host-{platform.system().lower()}")
if config.sanitizers:
    for san in config.sanitizers.split(";"):
        config.available_features.add(f"sanitizer-{san}")

major = config.llvm_version.split(".")[0]
config.available_features.add(f"llvm-{major}")

# RFC 0046: the thread tests use std::jthread. A libc++ older than LLVM 20
# (the Xcode 16 SDK's) declares it only under _LIBCPP_ENABLE_EXPERIMENTAL;
# `%cxx_threads` names that macro there and nothing elsewhere.
def jthread_flags():
    probe = "#include <thread>\nstd::jthread t;\n"
    for flags in ([], ["-D_LIBCPP_ENABLE_EXPERIMENTAL"]):
        compiled = subprocess.run(
            [os.path.join(config.weavec_tools_dir, "weavec-c++"), "-std=c++20", "-fsyntax-only",
             "-x", "c++", "-", *flags],
            input=probe, capture_output=True, text=True, check=False,
        )
        if compiled.returncode == 0:
            return " ".join(flags)
    return ""


config.substitutions.append(("%cxx_threads", jthread_flags()))

# RFC 0058 amendment 18: a libc++ older than LLVM 20 (the Xcode 16 SDK's)
# allocates a container's blocks through an untyped `__libcpp_allocate(size,
# align)`, so they have no type and go through the sweep, not a pool, and
# keeps a std::unique_ptr's pointer in a `__compressed_pair` element, which is
# no link; the tests of typed library blocks and their marks need a newer one
# (or libstdc++). What a test expects of one library is under `libcxx` or
# `libstdcxx`.
def libcxx_version():
    probe = "#include <cstddef>\n"
    defined = subprocess.run(
        [os.path.join(config.weavec_tools_dir, "weavec-c++"), "-std=c++20", "-E", "-dM",
         "-x", "c++", "-"],
        input=probe, capture_output=True, text=True, check=False,
    )
    for line in defined.stdout.splitlines():
        words = line.split()
        if len(words) == 3 and words[:2] == ["#define", "_LIBCPP_VERSION"]:
            return int(words[2]) if words[2].isdigit() else 0
    return None


libcxx = libcxx_version()
config.available_features.add("libstdcxx" if libcxx is None else "libcxx")
if libcxx is not None and libcxx < 200000:
    config.available_features.add("libcxx-before-20")


# GCC 12's libstdc++ (Ubuntu 22.04's) has no <format>.
def has_header(name):
    probe = f"#if !__has_include(<{name}>)\n#error none\n#endif\n"
    return subprocess.run(
        [os.path.join(config.weavec_tools_dir, "weavec-c++"), "-std=c++20", "-fsyntax-only",
         "-x", "c++", "-"],
        input=probe, capture_output=True, text=True, check=False,
    ).returncode == 0


if has_header("format"):
    config.available_features.add("cxx-format")

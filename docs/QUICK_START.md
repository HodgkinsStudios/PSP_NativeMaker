# Quick start

## Requirements

The initial supported build target is Linux x86-64, C++20 (GCC or Clang), CMake 3.20+, Python 3 and Ninja. Development binaries are built from source for the host's own C/C++ libraries; do not replace a system glibc to run a binary built on another distro. Windows and other architectures are not validated release targets.

Install the Ubuntu dependencies listed in the [project README](../README.md). Mesa EGL/OpenGL, X11 and FFmpeg/FFplay are optional for headless use, but install them to exercise the corresponding fixtures. Build with `--parallel 2` on memory-constrained machines. No PSP SDK is required for the synthetic tests.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
ctest --test-dir build -j2 --output-on-failure
```

Use `CC=clang CXX=clang++ cmake -S . -B build-clang -G Ninja -DCMAKE_BUILD_TYPE=Release` for a distinct Clang build. Do not switch compilers inside an existing CMake build directory. For core tools without fixtures set `-DPSPRECOMP_BUILD_TESTS=OFF`; for a test run without X11 fixtures set `-DPSP_NATIVEMAKER_X11_TESTS=OFF`. GL comparisons may skip when no appropriate driver context is available.

## Asset-free demonstration

`bash examples/run_synthetic.sh build` builds and runs the existing generated native fixture. It exercises guest delay slots, memory writes and two scheduled contexts. See [example details](../examples/README.md). No copyrighted images, SDK or firmware files are needed.

## CLI reference

```bash
build/psp_analyze /path/to/decrypted.elf report.json
build/psp_import_audit /path/to/decrypted.elf
build/psp_recomp /path/to/decrypted.elf --auto generated
build/psp_recomp /path/to/decrypted.elf functions.csv generated.cpp
```

Use a fresh output directory and trusted, legally obtained decrypted ELF/PRX. `psp_import_audit` exits 0 for registered discovered imports, 1 for missing, 2 for unknown coverage or input errors. Registration is not proof of correctness. Manual function ranges are described by `configs/functions.example.csv`. Automatic discovery and relocation have incomplete coverage. See [title integration](TITLE_INTEGRATION.md) before attempting a full native host build.

## Diagnostics

Preserve the error text, OS version, compiler versions, build options and minimal asset-free reproducer. Do not post raw commercial executables, game content, generated game code, save files, private paths or memory dumps. For graphics issues retry the default software renderer and disable optional media/audio flags before comparing driver-dependent paths. A startup failure can occur before the window exists. For a running X11 window retain the startup, periodic and exit `window_progress` / `window_threads` records; compare guest time, frame fingerprints and waiting threads before declaring a deadlock. See [host diagnostics](HOST_AND_GRAPHICS.md).

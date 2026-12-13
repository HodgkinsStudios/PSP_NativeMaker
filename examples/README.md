# First static AOT program

This example uses the independently authored synthetic generator in `tests/fixtures/make_aot_fixture.cpp` and the native host in `tests/fixtures/aot_fixture_host.cpp`. Both are shipped as source. CMake connects the stages and tracks dependencies, so no precompiled guest code is required.

From the repository root, configure the Release build as shown in the README, then run:

```bash
bash examples/run_synthetic.sh build
```

The script builds the analyzer and synthetic target, prints the generated ELF analysis, and runs the native executable. It returns a nonzero exit status on failure. The fixture writes `6` to guest memory, returns `7` in V0 and leaves `3` in T0; the host verifies those values and two interleaved scheduled contexts. The result is a deterministic functional demonstration, not a benchmark.

For inspection, generated files are in `build/aot_fixture/` and include `fixture.elf`, `generated_unit_0000.cpp`, `generated_registry.cpp`, `generated_units.hpp`, and `auto_codegen_report.json`. You can run the recompiler yourself into a separate directory:

```bash
build/psp_recomp build/aot_fixture/fixture.elf --auto build/manual-example
```

The `nativemaker_aot_fixture` host is linked with the CMake-generated native objects. Its checks do not depend on any commercial software. Run the other logical-partition and module fixtures via CTest.

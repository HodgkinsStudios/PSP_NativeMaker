# PSP_NativeMaker 0.1.0 — Developer Preview

Initial source-only pre-release of the experimental static PSP recompilation toolkit. This release is intended for developers, researchers and early contributors, not as a finished game player.

**Highlights:** Ahead-of-time C++ generation, ELF/PRX analysis, import coverage auditing, reusable native PSP runtime, scheduler and system service subsets, optional branded X11 presentation with startup diagnostics, experimental software/OpenGL graphics, hash-bound title tooling, profile-guided optimization and synthetic integration tests.

**Getting started:** Extract the source archive, follow the README's Linux build steps, and run `bash examples/run_synthetic.sh build`. No game or PSP firmware is required for this demonstration.

**Limitations:** PSP hardware behavior is incomplete; generated C++ ABI and the host interface are experimental. Not all PSP software can be translated or executed. Physical device startup, graphics performance, audible output and complete game progression remain unverified. Some optional graphics tests skip without a supported context. No universal game converter, decryption tools, games, firmware, or commercial generated code are included.

See the README, capability guide and provenance notes before attempting integration. Preserve the MIT license and original attribution. Source builds are the recommended distribution format at this stage.

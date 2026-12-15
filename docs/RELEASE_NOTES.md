# PSP_NativeMaker 0.1.0 — Developer Preview

Initial source-only pre-release of the experimental static PSP recompilation toolkit. This release is intended for developers, researchers and early contributors, not as a finished game player.

**Highlights:** Ahead-of-time C++ generation, ELF/PRX analysis, import coverage auditing, reusable native PSP runtime, scheduler and system service subsets, optional branded X11 presentation with startup diagnostics, experimental software/OpenGL graphics, hash-bound title tooling, profile-guided optimization and synthetic integration tests.

**Unreleased main-branch improvements:** Disc extent indexing and file mutations, virtual power/WLAN/volatile-memory services, VCRS/VDET lowering, reference-checked GE optimizations with optional textured/untextured row workers and persistent worker reuse, persistent memory-stick storage, native-only AUTOLOAD/AUTOSAVE integration, X11 keymap/progress diagnostics, and ATRAC context/metadata services. See the changelog and detailed capability guides. These are incremental developer-preview improvements, not a new release or a claim of universal commercial compatibility.

**Getting started:** Extract the source archive, follow the README's Linux build steps, and run `bash examples/run_synthetic.sh build`. No game or PSP firmware is required for this demonstration.

**Limitations:** PSP hardware behavior is incomplete; generated C++ ABI and the host interface are experimental. Not all PSP software can be translated or executed. Physical device startup, graphics performance, audible output and complete game progression remain unverified. Some optional graphics tests skip without a supported context. No universal game converter, decryption tools, games, firmware, or commercial generated code are included.

See the README, capability guide and provenance notes before attempting integration. Special thanks to [psprecomp](https://github.com/sp00nznet/psprecomp) (sp00nznet and contributors) and [PPSSPP](https://github.com/hrydgard/PPSSPP) (hrydgard and contributors), both used as technical references; the former also provides the inherited framework. Preserve the MIT license and original attribution, and consult the [provenance guide](PROVENANCE.md) for reference and licensing details. Source builds are the recommended distribution format at this stage.

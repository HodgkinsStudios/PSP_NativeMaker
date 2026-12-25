# Roadmap

The 0.1.0 pre-release is an early source-based developer preview. The following goals are open; dates and completeness percentages are intentionally not promised.

## Development priorities

| Priority | Work | Acceptance |
|---|---|---|
| P0 | Build portability and startup diagnostics | Clean GCC/Clang Linux CI, synthetic launch on physical hardware, validate periodic progress and startup diagnostics |
| P0 | CPU/memory/loader and kernel | Independently authored instruction, exception, relocation, timing, waiting and ownership tests |
| P1 | GE correctness and throughput | Exact modeled software/hardware comparisons, complete barriers, physical GPU validation |
| P1 | Audio/media and storage | Validated streaming, audible output and timing, standard PSP save formats, list dialogs, isolated saves and device behavior |
| P1 | Developer experience | Reproducible examples, API documentation, strict manifest compatibility, bounded diagnostics |
| P2 | Wider PSP software and hardware | Legally distributable homebrew fixtures, reference observations, explicit compatibility gates |
| P2 | Host portability | Tested additional Linux versions and architectures, portable presentation/runtime service boundaries |

Keep optimization opt-in until matched correctness and performance comparisons support it. Preserve the software fallback. Do not lower system accuracy to improve throughput or use title-specific behavior in the generic service runtime. A stable SDK or full-speed claim requires separate evidence.

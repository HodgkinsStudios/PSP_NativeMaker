# Contributing

Use a separate branch and keep changes small enough to review. Describe the documented guest behavior, the affected generic subsystem, test expectations and actual results. Prefer minimal original synthetic fixtures that reproduce the issue without a proprietary program.

## Contribution requirements

1. Build in Release mode and run `ctest --test-dir build --output-on-failure`.
2. Add a regression covering the changed behavior, including invalid input and recovery paths where applicable.
3. For optimization, compare the same guest workload and exact outputs; record baseline/candidate settings, host and variation. Do not hide guest timing changes, drops or skipped tests.
4. Preserve original license and copyright notices. Identify any reference documentation and third-party source; do not copy incompatible implementations. Submit only contributions you have the right to license under the project's license.
5. Keep commercial images, decryption keys, firmware, title-specific generated code, personal data and saves outside the repository and public issue tracker.

## Runtime and API standards

Public API and generated-facing changes must document compatibility implications. No forced readiness, guest-specific shortcuts or interpreter/JIT fallback in the reusable core. Experimental graphics/optimization settings stay opt-in until validated. A new binding needs semantics and tests, not merely a name in the import registry.

Follow the [community conduct guidelines](CODE_OF_CONDUCT.md) in all project interactions.

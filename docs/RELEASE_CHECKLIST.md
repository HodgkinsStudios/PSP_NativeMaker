# 0.1.0 pre-release checklist

This source tree targets the initial `0.1.0` developer preview (tag `v0.1.0`, GitHub pre-release), not a general-purpose player or a stable SDK. Publication requires maintainer approval.

## Repository preparation

- Review source provenance and confirm redistribution rights for inherited material, extensions, tables and branding; preserve all applicable notices.
- Run `python3 tools/check_public_tree.py --tracked` from the reviewed Git checkout. Only the curated source and the project branding asset belong in the repository.
- Check README links, version, release notes, examples, security reporting settings and contribution guidance.

## Release verification

- Configure, build and run the full asset-free suite on clean Linux checkouts; review failures and skipped tests. Run the synthetic example. A passing suite does not establish complete hardware accuracy.
- Verify the actual GCC/Clang Ubuntu CI jobs after repository creation. Do not claim platform support that has not been tested.
- Investigate physical-device startup reports with minimal, shareable fixtures and retain diagnostic logs. Do not promise general title compatibility or real-time performance.
- After reviewing the exact commit and confirming rights, dispatch the manual pre-release workflow on `main` with `PREPARE v0.1.0`. The workflow rebuilds and tests, archives tracked source and produces a **draft** pre-release with SHA-256 checksums. Review the draft, verify the archive and publish only after separate approval.

Do not include commercial assets, firmware images, title-specific generated code, personal test packages, saves or private diagnostics in the repository or release.

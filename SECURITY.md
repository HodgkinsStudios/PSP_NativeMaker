# Security

This developer preview is not a sandbox for malicious guest programs. It parses executable data, compiles generated C++, runs native host code and may spawn optional external media tools. Use trusted inputs, an unprivileged account, read-only disc mounts, isolated writable memory-stick directories and trusted compilers/decoders. Never mount sensitive host directories. Do not execute unknown generated binaries or untrusted profiles.

Before public release, the owner should enable GitHub private vulnerability reporting and confirm the repository's security contact workflow. After publication, use the repository Security tab's private reporting feature if available; do not publish sensitive exploit inputs, keys or private assets. Report versions, platform, a minimal legally shareable reproducer and expected versus observed behavior. No support SLA or security hardening certification is claimed for 0.1.0.

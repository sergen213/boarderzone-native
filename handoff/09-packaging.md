# 09 · Prepare a clean local build and packages

1. Review [packaging](../docs/packaging.md), [import](../docs/import.md) and the [release audit](../docs/progress.md#release-gate-audit). Identify the exact source revision, build separately from other sessions and retain compiler, dependency and artifact versions.

2. **Production verification.** Re-evaluate every deliverable in §§22–27 including the full deterministic matrix, clean-system install and repair, both renderers, clean builds, sanitizers, packaging and content inspection. The [independent userland checks](../docs/progress.md#release-gate-audit) used a Debian 13 build, not the Arch package. Build and package in the same frozen environment with `packaging/build-appimage.sh build` under `cpu-slot` per [packaging](../docs/packaging.md); verify `SHA256SUMS` and the runtime symbol requirements in `RELEASE-NOTES.txt`. Audit dependency notices, corresponding sources and file hashes against user media. Repeat import and offline reopening on full desktop systems when authorized.

3. Check the archive and extracted AppImage separately, including startup without Windows programs and the permanent importer. Use fresh XDG directories. Cover cancellation, corruption, repair, save migration and the installed data with the source media removed. Never change the user’s actual data.

4. Report PASS, FAIL, PARTIAL, BLOCKED or NOT TESTED individually. Do not publish packages or change external CI. Defer checks requiring live interaction or physical hardware until authorized.

[Next: external gates](10-external-gates.md) · [Handoff index](README.md)

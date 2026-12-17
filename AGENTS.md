# OSF Identity

- The mod is unreleased. Prefer the cleanest current schema and runtime contract; do not add backward-compatibility aliases or migrations unless release status changes.
- Commit completed changes as you go in small, logical, self-contained commits, staging only relevant files and reviewing each staged diff before committing. Push only when explicitly requested.

## Build and verification

```powershell
pwsh -NoProfile -File .\tools\verify.ps1
pwsh -NoProfile -File .\tools\build-release.ps1
```

Or build directly:

```powershell
xmake f -m debug
xmake build "OSF Identity"
```

`verify.ps1` builds into private verification staging and runs offline regression tests.
For the separate live appearance comparison and offline replay, see
[Runtime verification](docs/TESTING.md). Only submit the live runner
through the desktop watcher when a game test is requested.

For performance work, see [Benchmarking](docs/PROFILING.md). `tools/bench.ps1`
runs offline. Keep the separate `identity-profile` DLL private.

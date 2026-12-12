# Nythera Files Agent Instructions

Repository-specific guidance supplementing global agent instructions. Follow global rules alongside this document; do not treat this file as replacing them.

See the [Nythera Knowledge Base](https://github.com/Nythera-Dev/NytheraKnowledgeBase) for shared decisions and context. This file remains authoritative for this repository’s agent workflow.

## Engineering philosophy

Keep Nythera lightweight, responsive, reliable and maintainable. Prefer proven approaches and practical fallbacks to unnecessary complexity. Judge safeguards against realistic risks and their costs to performance, compatibility, usability and maintenance; benchmark potentially expensive ones. Respect accepted risks and do not expand agreed safeguards without approval.

## Common development rules

### Workflow, scope and tool efficiency

- **Orient and inspect:** Check `git status --short` before edits. Identify the owning subsystem with `rg --files`, focused `rg -n` searches, and bounded `sed -n` reads. Exclude `third_party/`, build trees, generated output, caches, and unrelated large assets unless relevant.
- **Implement coherently:** Keep related edits together. Avoid touching unrelated code, speculative abstractions, unnecessary refactoring, or mass reformatting. For research-only requests, inspect and explain without editing.
- **Preserve behaviour and invariants:** Preserve dark sci-fi/fantasy aesthetics, configurable styling, Umbriel compatibility, and approved architectural decisions. Surface conflicts with documented technical invariants rather than silently bypassing them.
- **Tool efficiency:** Prefer repository source over external browsing; prefer direct Git, `rg`/`sed`, and focused patches over heavy scripts (use Python or shell only for structured processing or reproducible diagnostics). Keep compiler/test output in local logs and inspect excerpts rather than dumping full logs. Await completion without repeated polling; check exit codes. Do not use subagents for routine work; delegate only independent bounded work where coordination costs are justified. Reuse existing visual captures for unchanged visual states.

### Build, formatting and validation safeguards

- Use the existing `build-debug/` directory (`debugoptimized` default) and incremental `just build` (which configures if necessary; do not run `just configure` before every build).
- **Development deployment (`just build`, not `just install`):** `justfile` intentionally configures `build-debug/` with `--prefix /usr/local` so `nythera-file-manager` resolves the root-owned Polkit helpers in `/usr/local/libexec/`. For routine development, `just build` updates the live development executable (`build-debug/nythera-file-manager`, symlinked from `~/.local/bin/nythera-file-manager` and targeted by `dev.nythera.Files.Dev.desktop`) and refreshes `~/.local/share/nythera/shared/config-schemas/files.json`. Do not run `just install` for routine development updates; `just install` targets `/usr/local` and `/usr/share/polkit-1/actions/` (requiring `sudo`, and only needed when updating Polkit helpers or policy files with explicit authorisation).
- Do not run `just rebuild`, `just clean`, ASan, release builds, full `just lint`, or full `just test` by default.
- After an implementation has been accepted and before committing, run `just validate-changes`. It applies available Clang fixes to the changed C/C++ files and affected translation units, runs ShellCheck on changed shell scripts, and checks diff hygiene. Resolve any remaining diagnostics before committing and stage the resulting fixes. Use the existing development build metadata for C/C++ checks and continue to run implementation-appropriate targeted builds and tests.
- Before a targeted Meson test, use `meson test -C build-debug --list` once if the exact test name is unknown, then run `meson test -C build-debug <test-name> --print-errorlogs`. Add a focused isolated regression test when protecting a deterministic contract not already covered; do not invent arbitrary tests merely to tick a box.
- **Review before finishing:** Run `git diff --check`, review the changed-file list and focused diff, check affected architectural invariants, and report actual checks run, scope, and unresolved items. Never cite unverified claims or inferred test passes.

- **Runtime compatibility during coordinated changes:** Before changing shared assets, resource layouts, public library interfaces or other files consumed at runtime, account for currently running applications and any subprocesses/helpers they may launch. Preserve compatibility with the active runtime until the coordinated build, installation and authorised restart are complete. If compatibility cannot be maintained, stop before the incompatible change and agree a safe transition and recovery plan with the maintainer. Validate affected runtime paths, including security-critical helpers where relevant, before removing temporary compatibility measures. Never weaken authentication or other safety checks to conceal a deployment mismatch.

- **Shell restart safety (NoNewPrivs):** Before any authorised live Nythera Shell restart, including coordinated downstream restarts, check `NoNewPrivs` in `/proc/<pid>/status` for the actual launching process/environment. Never launch or restart live Shell from an environment with `NoNewPrivs: 1`; this restriction is inherited and cannot be cleared by exec or disown. If the launch environment is restricted or cannot be verified, leave the restart to the maintainer from an unrestricted terminal or use an explicitly authorised, verified unrestricted launch mechanism. After restarting, verify `NoNewPrivs: 0` in `/proc/<nythera-pid>/status` for the actual running Shell before declaring deployment successful or asking the maintainer to test locking. Do not change PAM or authentication permissions to work around this deployment problem.

### Authorisation and Git safety

- Do not modify live user configuration (`~/.config/nythera`, `~/.local/state/nythera`), install host packages, modify global system configuration, restart running applications/services, commit, or push without explicit authorisation.
- Protect uncommitted work: do not reset, overwrite, stash, rebase, force-push, or merge into `main` without explicit approval and an accounted-for state.
- Use `dev` for ordinary development; create a temporary task branch or worktree only for substantial or risky changes.
- When authorised to commit or push "your changes", identify and stage the complete relevant session change set across implementation, tests, assets, and docs (never blindly staging the entire working tree; ask if ownership is uncertain). Verify the remote branch after pushing and report what was committed, what was pushed, and any relevant uncommitted files.

#### Publishing `dev`

- GitHub (`github`) is the canonical development remote. GitGud (`gitgud`) is the publishing mirror. Keep one push destination per remote.
- For issue-backed work, after acceptance and publication authorisation, open and merge a pull request targeting `dev` that references the associated issue so the issue links to the fixing code. For bug fixes, briefly record the root cause and relevant source files in the pull request.
- For work without an associated issue, when authorised to publish, run commands individually rather than chaining them:
  1. Commit the approved changes to `dev`.
  2. Run `git push github dev`.
  3. Run `git push gitgud dev`.
  4. Verify both remote `dev` branches match local `dev`.
- If a push fails, investigate the failure before retrying. Preserve history and use the same commit on both remotes; never force-push without explicit authorisation.
- Use Conventional Commits for development changes: `fix` produces a patch increment, `feat` a minor increment, breaking changes a minor increment while pre-1.0, and documentation-only changes no increment. Release Please manages independent version checkpoints through PRs targeting `dev`; do not manually bump versions for routine releases.

#### CI/CD and release authorisation

- Follow the shared [release process in the Nythera Knowledge Base](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/main/subsystems/release.md). `dev` is the ordinary development branch. Pushing to `dev` does not automatically run heavyweight GitHub builds; Release Please still maintains version PRs there. AUR publication targets `testing`. Leave application `main` untouched.
- A maintainer's explicit instruction to release one or more projects authorises the release. Normal development publication and manual acceptance are separate.
- After authorisation and once the entry point is deployed, dispatch `orchestrate-release.yml` on NytheraLib's `dev` using `gh workflow run orchestrate-release.yml -R Nythera-Dev/NytheraLib --ref dev -f projects=files`. Supply the authorised project keys as a comma-separated subset of `lib` and `files`. Shell is outside the AUR release process until the maintainer separately approves its first AUR release. Follow the resulting run through publication.
- The workflow validates and promotes only explicitly authorised Lib/Files projects. It resolves their dependencies, merges applicable Release Please PRs, validates exact revisions and promotes them to `testing`; dependent Files promotion waits for confirmed Lib publication. Shell does not participate in Lib/Files validation, coordination, publication or release eligibility until separately approved for its first AUR release.
- **Rollout status.** Orchestration is implemented in the workflow source. Deployment, default-branch registration, credentials and verification through a separately authorised release are tracked in the release guide.
- Implementation validation must leave `testing` and AUR untouched. Report local checks, hosted CI and actual release verification separately.

### Test isolation and data safety

- Use only isolated, disposable fixtures for tests that mutate files or use user/system services. Do not use live configuration, home directory contents, existing files, mounted data or the actual Wastebin as destructive test targets, or use the live session bus. Isolate or mock any GIO, GVfs, D-Bus or other system backend that can modify live user data.
- Before constructing `ConfigService`, `FileManager`, `FileOperationManager` or other application services in tests, fully isolate `HOME` and the relevant `NYTHERA_*` and `XDG_*` paths (including `NYTHERA_{CONFIG,STATE,DATA}_HOME` and `XDG_{CONFIG,STATE,DATA,CACHE}_HOME`), set `GIO_USE_VFS=local`, and disable or privately isolate `DBUS_SESSION_BUS_ADDRESS`. Never fall back silently to the live session bus.
- Wastebin tests must use an injected isolated `WastebinBackend` or a fully isolated Trash environment with fail-closed production Wastebin guards enabled. Changing `XDG_DATA_HOME` alone does not isolate mounted Wastebins. Automated tests must never inspect or delete entries under a live mount's `.Trash-*` directory.
- For fixtures, including real filesystem and network mount tests, create uniquely named disposable roots using `mkdtemp` or exclusive `create_directory`. Clean up only artefacts created by the test, by exact owned path, never via prefix or wildcard sweeps. Before running unfamiliar destructive tests, verify isolation of targets and backends. If it cannot be guaranteed, skip the test and report the limitation.
- **Mandatory temporary artefact cleanup:** Before finishing any task, remove all temporary build trees, worktrees, test fixtures, profiling artefacts, logs, screenshots and disposable environments created solely for that task, including those from failed or interrupted attempts. Track exact owned paths as they are created. Retain only explicitly requested artefacts or those necessary for review, diagnostics or rollback; report retained paths and reasons, and any cleanup failures. Never remove pre-existing files, user data, active build/install directories or unrelated work. Verify cleanup before reporting completion.
- Drain asynchronous workers and helper sessions cleanly before teardown; avoid `std::exit()` or unguarded paths that skip fixture disposal. Immediately stop and report any unintended user-data modification or isolation gap.

---

## Nythera Files context and invariants

- **Nythera Files** is a standalone C++23 native Wayland file manager (`nythera-file-manager`) with Polkit helpers (`nythera-properties-helper`, `nythera-admin-helper`) and its own application asset bundle (`files-assets/`), built with **Meson/Ninja** and orchestrated by `just`.
- Development primarily targets **Umbriel**. Preserve dark sci-fi/fantasy aesthetics and configurable styling rendered through **NytheraLib**.
- Maintain strict independence from **Nythera Shell**: do not introduce build-time or mandatory runtime dependencies on `nythera-shell` sources, IPC, or Shell-owned assets (`FileManager` reads shared Shell config read-only and falls back to built-in palettes).
- **Asset ownership and GVfs:** `files-assets/` owns Files-specific templates, dialogue artwork, and icons; shared fonts, Tabler glyph metadata, and library translations come from **NytheraLib**. Require GVfs and its AFC, DNS-SD, GPhoto2, SMB, MTP and NFS backends, UDisks2, FFmpeg and Poppler in Arch packaging. Keep graceful runtime fallbacks when tools or services are unavailable. Keep fzf, ripgrep, ripgrep-all, Pandoc, 7zip and ffmpegthumbnailer optional. Require Polkit itself, but remain authentication-agent agnostic; do not prescribe a specific agent.
- Preserve Polkit action IDs (`data/polkit/dev.nythera.Files.*.policy.in`), helper IPC contracts, and root-ownership security checks. Do not run privileged installs (`sudo just install`, `makepkg -si`), modify host Polkit files, or mix `/usr/local/libexec/` and `/usr/lib/` helper prefixes without explicit authorisation.
- **Visual and manual acceptance is maintainer-only.** Do not launch Files or a separate desktop preview for acceptance. Use the normal Dev build and applicable automated tests, then report what ran and whether the Dev launcher points to the rebuilt executable. Any launch or restart for another purpose still requires explicit authorisation and a successful build and applicable tests.

### Architectural guardrails

- Keep `FileManager` and other coordinators focused on orchestration. Extract cohesive behaviour and its state into encapsulated controllers. Splitting member definitions across translation units leaves ownership with `FileManager`.
- Build specialised dialogs as controllers using `ModalDialogHost::CustomContent`. Centralise menu action IDs and reuse existing shared helpers for common behaviour.
- Keep backend operation families in dedicated implementations and keep shared execution logic with its owning family. Pass narrow operation context values across backend boundaries so backends stay independent of UI objects.
- Keep Files-specific serialization, namespaces and UI semantics in Files. Use NytheraLib for application-agnostic infrastructure and preserve its public ABI where possible.
- Decompose cohesive implementations only when the change demonstrably improves maintainability, correctness, testability or reuse. File size alone does not justify extraction.

## Cross-repository dependencies (NytheraLib)

- `nythera-files` dynamically links `nythera-lib` (`>=0.1.1, <0.2.0`) via `pkg-config`.
- `justfile` automatically discovers `$HOME/.local/opt/nythera-lib/lib/pkgconfig` when `nythera-lib` is not already found by system `pkg-config` or an explicit `PKG_CONFIG_PATH`, without permanently modifying the shell environment.
- Follow the coordinated `0.1.x` rebuild discipline in `../nythera-lib/README.md`: build and install `nythera-lib` before building or testing `nythera-files` against library changes; rebuild `nythera-files` whenever `nythera-lib` public headers, inline/template implementations, or ABI-affecting build options (`debug`/`debugoptimized` vs `release`, sanitizers, toolchain/stdlib) change; restart running `nythera-file-manager` processes (only when authorised) to load reinstalled `.cpp`-only library updates.

## Choose validation by change type

| Change                                                                                      | Default validation                                                                                                                                                              |
| ------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Documentation or comments only                                                              | `git diff --check`. No C++ build/tests.                                                                                                                                         |
| Pure UI styling, spacing, geometry or animations                                            | Incremental `just build` if C++ changed. Leave visual acceptance to the maintainer. Do not run the entire test suite needlessly.   |
| Normal C++ behaviour changes                                                                | Incremental `just build`; run only directly related Meson tests using `meson test -C build-debug <test-name> --print-errorlogs`.                                                 |
| File operations, Wastebin, Polkit protocols, configuration, persistence or state transitions | Incremental `just build` and directly relevant tests; add a focused isolated regression test when protecting a deterministic contract not already covered.                      |
| Internal shared headers, event loop, or `meson.build` changes                               | Incremental `just build` plus a reasoned selection of affected tests; expand to full suite only when impact cannot be bounded.                                                  |

## Working with project documentation

- `README.md`: maintainer-owned public project introduction. Do not edit, expand, rewrite or add implementation notes to it without explicit maintainer authorisation for README changes. Keep implementation details, subsystem invariants and acceptance procedures in this repository's engineering docs or the Knowledge Base.
- `docs/FILE-MANAGER-CONFLICTS.md`, `docs/FILE-MANAGER-PLACES.md`, `docs/FILE-PROPERTIES.md`: subsystem design and behavioural invariants.
- `../nythera-lib/README.md`: user-local NytheraLib installation and coordinated `0.1.x` rebuild discipline.

### User-facing documentation ownership

- `nythera-files` owns its user-facing documentation in `docs/user/` and screenshots and supporting assets in `docs/assets/`.
- `nythera-shell` owns its `docs/user/`, `docs/assets/` and `docs/plugin-api.json`; `nythera-lib` owns its `docs/user/` and `docs/assets/`.
- [NytheraDocs](https://github.com/Nythera-Dev/NytheraDocs) synchronises and publishes this content as a unified Astro Starlight website at `https://nythera.kangy.uk`, replacing individual project GitHub Wikis. [NytheraKnowledgeBase](https://github.com/Nythera-Dev/NytheraKnowledgeBase) retains architectural decisions, rationale and development workflows.

### User-facing writing

- Write for technically capable Linux users without assuming they are software developers.
- Explain what features do, how to use them, and any relevant limitations.
- Keep explanations clear, concise, and practical, with enough technical depth to be useful.
- Avoid unnecessary implementation details, excessive hand-holding, and explanations of basic Linux concepts.

### Automatic documentation maintenance

- Incremental commits and pushes during active development do not trigger documentation updates.
- When a feature is complete and accepted, or when an accepted change or bug fix alters existing documented behaviour, update the relevant user documentation in `docs/user/` (and `docs/assets/` where applicable) to describe the finished behaviour, verified against application source.
- Do not document incomplete features as available, and do not use user documentation to record development progress, temporary implementation states or ongoing work.
- If a completed change does not affect user-facing documentation, no documentation update is necessary.
- Documentation maintenance is triggered by completion and acceptance, **not** by individual commits or pushes. Preserve existing Git authorisation requirements.

### Explicit publishing command: Publish NytheraDocs

When the maintainer gives the instruction **Publish NytheraDocs**:

1. Use the existing NytheraDocs synchronisation tooling (`tools/sync-docs.sh`) to synchronise Shell, Files and Lib documentation, assets, `_nav.yml` manifests and Shell plugin API metadata from their owning repositories into `NytheraDocs`.
2. Preserve unrelated changes in all repositories.
3. Run `/mnt/Vegito/containers/nytheradocs-starlight/sync-from-nytheradocs.sh --host kangylabs` to validate links, convert content, build the static Astro Starlight + Pagefind bundle and redeploy `nytheradocs-starlight` (`https://nythera.kangy.uk`).
4. Commit and push the resulting NytheraDocs changes to `main`.
5. Report what was synchronised, validation results and any outstanding issues.

This instruction explicitly authorises the documentation publishing operation only. It does not authorise application releases, AUR publication, application code changes or unrelated commits. Do not automatically publish NytheraDocs following ordinary development commits or pushes.

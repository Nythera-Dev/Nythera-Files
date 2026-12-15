# Nythera testing audit

**Final review · 15 December 2026 · Nythera Files, NytheraLib and Nythera Shell**

## Decision summary

**Audit closed on 15 December 2026.** The maintainer accepted all six phases and the [technical follow-up](#accepted-technical-follow-up), including manual verification of Files Dev. The strongest results are lower costs for focused work and better detection of asynchronous regressions. The evidence does not establish a faster clean build of every target or a project-wide change in flake rate.

Keep the existing proportionate [validation policy](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/4e3fdc74d08d701d393882e8107c79386f88fe1dbb6c4325618617f3634c51c2/standards/development-workflow.md#choose-validation-by-change-type) and [shared testing standard](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/4e3fdc74d08d701d393882e8107c79386f88fe1dbb6c4325618617f3634c51c2/standards/testing.md). This review introduces no new gates, benchmarks, quotas or recurring tasks. The [original investigation](#original-investigation) below preserves the baseline, proposals and historical source references. Its findings describe the pre-change revisions.

### Outcomes across all six phases

| Phase | Result | Evidence |
|---|---|---|
| 1 · Shared instructions | Added practical examples, repository references and links from the engineering, workflow and validation guidance. | Knowledge Base `412ac7b`, Files `d86c1be`, Lib `b5bcf75`, Shell `95432be08`. |
| 2 · Missing protection | Resolved all 17 unregistered Shell programs. Nine stayed in Shell, including reworked PipeWire coverage. Three moved to Lib, three merged into Lib tests and two obsolete programs retired. Fixed quoted plugin keys, input composition and delayed paste. Closed isolation gaps and added the [registration check](https://github.com/Nythera-Dev/Nythera-Shell/blob/9f207b0f36f708d1f1046b7043b362065703f0ab/tests/check_test_registration.py). | Shell `5952ffc6b`, Lib `d22622e`. Full Dev inventory grew from 317 to 330 cases. |
| 3 · Development overhead | Shared production objects, retained strict diagnostics, corrected test configuration switching and enabled picker assertions in release. Verified 39 subsystem suites across Files (16), Lib (9) and Shell (14). | Files `99af2f2`, Lib `7b4d567`, Shell `a44aeac51`. |
| 4 · Files architecture | Separated component rules from interactions, split settings and tab responsibilities, shared fixtures and replaced two global Wastebin hooks with scoped dependencies. Preserved gesture, focus and accessibility checks. | Files `eb78666`. Files grew from 72 to 79 selectable cases, bringing the combined inventory to 337. |
| 5 · Determinism | Extended eight registered programs. Added monitor and refresh regressions, explicit worker readiness, controlled file timestamps and timer-driven debounce checks. No production changes. | [Files](https://github.com/Nythera-Dev/Nythera-Files/commit/2cc2197dc74350d3240494cd9e2fcb98ebd882db), [Lib](https://github.com/Nythera-Dev/NytheraLib/commit/7915751c900827f64d4b2192eabf79fe7c2353ae), [Shell](https://github.com/Nythera-Dev/Nythera-Shell/commit/9f207b0f36f708d1f1046b7043b362065703f0ab), Knowledge Base `4e3fdc7`. |
| 6 · Evidence review | Compared like-for-like measurements, separated retries and environmental issues from final passes, and sampled agent-written changes. | The original review reused existing results. Subsequent technical changes are recorded separately below. |

## Performance by cost

### Compilation

The original Ninja histories in §6.3 covered 65 Files, 74 Lib and 157 Shell test objects. Median recorded compile times were 11.92, 6.04 and 6.44 seconds respectively. Different machine loads and source mixes limit comparison. The matched measurements below are more useful.

| Work measured | Before | After | Reduction |
|---|---:|---:|---:|
| Two Files picker targets, four parallel jobs, fresh trees | 6.624 s | 4.298 s | 35.1% |
| Picker compilation units | 8 | 5 | 37.5% |
| Files compilation database entries, Phase 3 | 232 | 218 | 6.0% |
| Repeated Files compilation entries | 17 | 3 | 82.4% |
| Tab integration translation unit | 18.20 s | 14.96 s | 17.8% |
| Address-bar edit | 18.20 s | 8.14 s | 55.3% |
| Pattern matching edit | 18.20 s | 3.14 s | 82.7% |
| Settings window translation unit | 12.72 s | 11.60 s | 8.8% |
| Palette preference edit | 12.72 s | 6.42 s | 49.5% |

Picker medians use three runs per version (6.689, 6.624, 6.602 s versus 4.298, 4.304, 4.225 s). The three remaining repeated sources belong to distinct privileged helper builds. No equivalent duplication warranted changes in Lib or Shell.

Phase 4 timings use individual Dev compilation commands. The original tab or settings unit was the cost of changing each extracted area. Those shared baselines overlap, so adding the savings would double-count work. The three new subsystem targets avoid `file_manager.h`. Building all of them together incurs additional work, and no matched whole-tree comparison was recorded.

### Validation and configuration

The [validator](tools/validate-changes.py) took **2.374 → 1.252 s** on the two clean Files picker sources, a **47.3%** reduction. Three-run timings were 2.400, 2.371, 2.374 s and 1.279, 1.252, 1.210 s. Strict analysis calls fell from four to two. Exported fixes still trigger application and strict rechecking. Failure and repair paths were exercised. The measured elapsed saving applies to this sample only.

For the historical 77-unit directory header, one clean pass implies 77 instead of 154 invocations at unchanged fan-out. This is a projection. The original 130 stale Shell dependency records (§6.6) also limit historical estimates. No new count was measured.

| Repeated `just test MODE --list` | Release before → after | ASan before → after |
|---|---:|---:|
| Files | 0.686 → 0.295 s | 0.724 → 0.297 s |
| Lib | 0.740 → 0.280 s | 0.770 → 0.287 s |
| Shell | 0.935 → 0.302 s | 0.964 → 0.300 s |

These runs measured discovery only. Repeated requests caused zero unnecessary reconfigurations. Ordinary builds retained their normal automatic test selection.

### Test execution

The original logs (§7.1) covered only 13 cases. They cannot establish a full-suite runtime. Phase 5 recorded comparable warm Dev selections with Meson rebuilds disabled. Each before/after column is a single observation. The final two columns describe ten additional executions per program after the change.

| Program | Before, ms | After, ms | Repeat median, ms | Repeat max, ms |
|---|---:|---:|---:|---:|
| Files · network_plumbing | 166.7 | 106.1 | 57.5 | 213.2 |
| Files · directory_session | 137.3 | 124.5 | 86.3 | 235.9 |
| Files · performance_management | 273.1 | 225.5 | 186.9 | 339.7 |
| Lib · network_discovery_service | 179.0 | 83.3 | 51.1 | 212.0 |
| Lib · declarative_schema | 175.3 | 74.9 | 45.0 | 199.7 |
| Lib · tooltip_manager | 866.3 | 196.5 | 176.3 | 310.5 |
| Shell · shell_config_persistence | 1122.2 | 915.0 | 883.9 | 1125.8 |
| Shell · idle_manager | 2371.8 | 1126.9 | 1120.7 | 1335.9 |

Summing unrounded Meson durations gives **5.292 → 2.853 s**, down **46.1%**. The earlier 5.30 → 2.86 s totals summed rounded display values. Idle and tooltip account for about 79% of the observed saving. Parallel tests overlap, so this sum does not measure wall-clock time. Small differences in fast cases may reflect load. No matched repeated baseline exists for a percentile comparison.

Source data came from each repository’s local `build-debug/meson-logs/pre5.json` and `phase5.json`, plus `repeat-final.json` for Files and Lib and `repeats.json` for Shell. The table preserves the measurements independently of those temporary logs.

## Reliability and regression detection

| Stage | Successful evidence | Scope and exceptions |
|---|---|---|
| Phase 2 | 330/330 Dev cases and live acceptance | Registration recovered previously dormant regressions. The quoted-key IPC case failed before the repair. |
| Phase 3 | 330/330 Dev, 330/330 release and 330/330 ASan/UBSan after repairs | 72 Files, 77 Lib and 181 Shell per configuration. Seven repaired Shell cases also passed 35/35 repeats. |
| Phase 4 | 79/79 Files Dev and release | Sanitizers initially passed 78/79. The failed transfer fixture passed 30 consecutive instrumented runs after correction. The other 78 were carried forward. |
| Phase 5 | 8/8 in each of Dev, release with LTO and ASan/UBSan. Shell registration passed separately in all three. | Final repeated sample passed 80/80 Dev and 30/30 additional Files and Lib sanitizer executions. This was a targeted run. |
| Phase 6 | Reconciled retained results and reviewed published sources | No additional test runs or deployment. |

**Failures.** Phase 3 exposed lifetime and cleanup defects in Files transfer callbacks and tab teardown, Lib HEIF decoding and Shell D-Bus termination. It also exposed misaligned image processing, sanitizer allocator conflicts and unsafe fixtures. Phase 4 exposed a transfer callback racing assignment of its operation ID. The corrected fixture installs its observer before submission. Successful repeats support the specific fixes. They do not establish a long-term failure rate.

**Timeouts.** Intermediate Phase 3 sanitizer output includes two Lib timeouts in a three-case diagnostic run and a Files settings-window timeout at 15.06 s. Repeated excerpts of the same log count once. The final suites passed. The available history does not establish a complete timeout rate or an independent cause for each incident.

**Skips and exclusions.** No skipped cases were reported in the successful selections above. Cases outside targeted selections are unexecuted for that selection. Phase 3 Lib and Shell sanitizer validation isolated the host’s optional Twemoji Fontconfig rule after an independent Fontconfig/Pango reproducer showed the same 112-byte leak. No diagnostics were suppressed. The host rule remains an external caveat.

**Deliberate failures.** Disposable Phase 5 builds detected all four injected faults. Remote monitor content sniffing changed the expected MIME classification. Removing the navigation guard published a stale entry briefly. Reusing the first scan’s results lost a newer device during the third scan. Allowing a cancelled observation reached both the snapshot and subscriber. Restored builds passed. These four expected failures are separate from spontaneous failures.

## Review of subsequent agent-written tests

The sample covers known work from Phases 4 and 5, after adoption of the shared standard. No unrelated authorship is inferred. The review checked behaviour, duplication, production access, isolation and execution against the [ten shared criteria](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/4e3fdc74d08d701d393882e8107c79386f88fe1dbb6c4325618617f3634c51c2/standards/testing.md).

| Sample | Assessment |
|---|---|
| Files [matching rules](tests/pattern_selection_test.cpp) and [interaction dispatch](tests/file_manager_tabs_test.cpp#L2668) | The component exercises wildcard, regex and selection modes directly. The integration case covers focus, gestures and tab lifecycle. Both are registered under navigation. Their overlap has a distinct purpose. Private access remains concentrated in the interaction fixture. |
| Files [directory session](tests/directory_session_test.cpp#L91) | Uses disposable local files and injected classification. Multi-batch loading and supersession exercise existing boundaries. The callback observes transient stale publication before final state could hide it. The 260-file fixture depends on spanning the current batch size. |
| Files [refresh presentation](tests/network_plumbing_test.cpp#L483) and [Lib discovery](https://github.com/Nythera-Dev/NytheraLib/blob/7915751c900827f64d4b2192eabf79fe7c2353ae/tests/network_discovery_service_test.cpp#L232) | Distinct responsibilities. Files retains completed results until refresh finishes. Lib checks cancellation, unsubscription, recovery and empty completion through injected providers. Neither needs live discovery. Both extend existing network programs. |
| Shell [idle renewal](https://github.com/Nythera-Dev/Nythera-Shell/blob/9f207b0f36f708d1f1046b7043b362065703f0ab/tests/idle_manager_test.cpp#L419) and [configuration reload](https://github.com/Nythera-Dev/Nythera-Shell/blob/9f207b0f36f708d1f1046b7043b362065703f0ab/tests/shell_config_persistence_test.cpp#L482) | The shared [timer helper](https://github.com/Nythera-Dev/Nythera-Shell/blob/9f207b0f36f708d1f1046b7043b362065703f0ab/tests/test_timers.h) follows scheduled deadlines and bounds the wait. The assertions still check notification identity and applied configuration. The helper assumes one-shot timers and is unsuitable for recurring timers. |
| Lib [schema reload](https://github.com/Nythera-Dev/NytheraLib/blob/7915751c900827f64d4b2192eabf79fe7c2353ae/tests/declarative_schema_test.cpp#L242) and [tooltip scheduling](https://github.com/Nythera-Dev/NytheraLib/blob/7915751c900827f64d4b2192eabf79fe7c2353ae/tests/tooltip_manager_test.cpp#L54) | Explicit timestamps remove filesystem-resolution guesses. The tooltip checks early firing, same-target validation and recycling. The published revision still used four 400 ms thresholds. The follow-up below removes them. |

The sample found no missing registration, unnecessary new production access or clearly redundant program. Meson membership and execution were verified in the implementation phases. The Shell checker validates program registration, while argument dispatch still depends on the individual test. The sample supports retaining the current guidance. It cannot establish how consistently unrelated future feature work will follow it.

## Accepted technical follow-up

**15 December 2026 · Follow-up baselines were Files `2cc2197` and Lib `7915751`.** The original Phase 6 review remains the baseline for this work. The only production edit removes an archive controller friendship and its forward declaration. It changes neither class layout nor runtime logic.

### Files settings and policy reloads

[FileManagerSettings::reload](src/filemanager/config/file_manager_settings.cpp#L519) explicitly reloads the settings. [Policy tokens](src/filemanager/wastebin/wastebin_maintenance_controller.cpp#L42) depend on retention, the winning sources and file metadata. Waiting 15 ms proves neither a source transition nor a timestamp change.

Removed all six fixed sleeps in [the policy test](tests/stage3b_settings_behaviour_test.cpp#L717). The two instances now verify the new retention values and disabled/re-enabled states directly. The [in-place change](tests/stage3b_settings_behaviour_test.cpp#L882) advances only the symlink target’s modification time, keeping content, size and inode fixed. Changing the unrelated parent configuration still leaves the policy token unchanged. The injected cleanup backend and cross-instance deduplication checks remain.

The fixture no longer requests 90 ms of sleep. Serial Dev observations of the whole settings executable had a median of 254 ms before (three runs) and 169 ms after (five runs). The small sample is indicative. A disposable build that ignored the target modification time failed at the intended token inequality.

### Lib tooltip scheduling

The four fixed 400 ms thresholds have been removed from [the tooltip test](https://github.com/Nythera-Dev/NytheraLib/blob/d4e35065130dc1940589ea8264b5cbbd206b2064/tests/tooltip_manager_test.cpp). The test samples the scheduled delay, lets part of it elapse and checks that an early tick leaves the tooltip pending. Revalidating the same target must preserve the deadline. Recycling, changing targets, lifting suppression and running stale deferred callbacks must leave a fresh delay longer than the partially elapsed interval. Hiding and leaving still cancel pending work.

One proportional wait remains because distinguishing an unchanged deadline from a restarted one needs measurable time progression. The existing timer has no injected clock. A disposable 250 ms delay passed in place of 500 ms. Forcing same-target validation to restart the timer failed the remaining-time assertion. Severe process suspension can still affect this real-time test.

### Files private access

A syntax-only compiler probe removed all 28 `FileManagerTestAccess` friendships from disposable copies and examined the diagnostics from 24 test translation units. All 28 were used. The sole archive dependency cleared the controller’s private list, which forced the outcome being tested. The [archive exercise](tests/file_manager_tabs_test.cpp#L1248) now returns the exported path after checking survival across navigation. The [caller](tests/file_manager_tabs_test.cpp#L2682) checks cleanup after normal owner destruction. Removed the obsolete grant from [ArchiveController](src/filemanager/archive/archive_controller.h).

Across the edited tests, 111 direct references to selection, directory entries, loading, generations, paths, menu targets and archive temporary storage were replaced or removed. Examples include [BrowserTab selection](src/filemanager/workspace/browser_tab.h#L79), [DirectorySession queries](src/filemanager/directory/directory_session.h#L242) and [the menu target setter](src/filemanager/menus/file_menu_controller.h#L253). This count covers the changed lines and those fields only. The unrelated paste-selection edit was excluded.

The follow-up compiler probe still found uses for all 27 remaining grants. They fall into three broad groups.

- Application, workspace and UI fixtures connect off-screen surfaces, focus, gestures, dialog presentation and tab lifecycles. Public actions alone cannot assemble all those fixtures.
- Directory, network, clipboard and metadata tests arrange stale or out-of-order completions. Replacing deliberate state injection with live services would reduce control over the regression.
- Input and transfer tests model elapsed typeahead time, pending operations and cancellation. For example, [the typeahead test](tests/file_manager_keyboard_audit_test.cpp#L319) ages a timestamp without sleeping. Clearing the query would bypass the expiry behaviour.

Compiler diagnostics establish use, not permanent necessity. Further extraction is best assessed when the relevant subsystem changes. No new production test API was added.

### Lib thumbnail hooks

Kept the existing worker-side observation and cache-write interception points in `src/render/core/thumbnail_service.cpp`. They expose memory reservation during decode, cache hits and the interval between temporary-file creation and publication. The fallback decoder and final image alone cannot reproduce those conditions. No measured mutex cost justified a service redesign or a second test-only build of the implementation.

The mutex protects copying a callback. Clearing the stored callback cannot revoke a copy already held by a worker. In [the thumbnail test](https://github.com/Nythera-Dev/NytheraLib/blob/d4e35065130dc1940589ea8264b5cbbd206b2064/tests/thumbnail_service_test.cpp), eight decode registrations and two cache-write registrations now use scoped cleanup. Captured state outlives the guard, and services join workers before the guard clears the hook. Separate blocks prevent observers leaking into later cancellation or re-entrant destruction scenarios. Both waits for worker entry now have a five-second bound and retain release guards on failure.

The hooks remain process-wide in a serial executable. Simultaneous independent hook users in one process would need a different ownership boundary. Short holds in the memory-budget checks intentionally create overlapping decode opportunities. They do not signal worker readiness.

### Follow-up validation and deployment

| Check | Outcome |
|---|---|
| Files Dev | 15 distinct affected Meson cases passed, including the archive-enabled tab test and three alternate dispatch modes. Five additional settings runs passed. |
| Lib Dev | Thumbnail and tooltip programs each passed five times, 10/10 executions. |
| Lib ASan/UBSan | Both affected programs passed. Disposable fault checks above are separate from these results. |
| Changed-file validation | `just validate-changes` passed on isolated Files changes (28 translation units, then seven updated tests) and both Lib tests. Formatting and whitespace checks passed. |
| Deployment | Rebuilt Files Dev and helpers. The running process matched the Dev launcher executable and user-local Lib. The maintainer accepted the running application. Lib changes were test-only, so no shared installation or Shell restart was needed. |

Focused checks used disposable filesystem and service environments. No full-suite or release rerun was needed for the test changes and compile-time access removal. The earlier release and sanitizer figures describe their original revisions. Lib changes were isolated from the separate modularisation work.

### Remaining evidence limits

No comparable cold full-build, full-suite wall-time or longitudinal flake-rate series is available. Long-term reliability observation continues during normal development. No new testing requirement follows from these limits.

---

# Original investigation

**14 December 2026 · Historical baseline and proposals**

The investigation was read-only. Sections 1–11 describe the source revisions listed below. Line references and proposed actions reflect that date. The final review above supersedes their implementation status.

## 1. Scope and methodology

I consulted the repository agent instructions, shared Knowledge Base standards, validation skill, Meson definitions, Just recipes, validation scripts, test implementations, production testing interfaces, existing build metadata and retained execution logs.

The maintainer supplied the authorship context after the technical review. The audit did not attribute individual tests to agents or establish that missing guidance caused any particular defect. The examples below show where clearer instructions could change future decisions.

### Repository state at the original audit

| Repository | Branch | Revision | Working tree |
|---|---|---|---|
| Nythera Files | `dev` | `bc96c22` | Two existing modified files |
| NytheraLib | `dev` | `e17f573` | Clean, one commit ahead |
| Nythera Shell | `dev` | `4ea5ddc49` | Clean |
| Knowledge Base | `main` | `26fc69b` | Clean |

### Suite inventory

These figures come from the existing `build-debug` Meson configuration and compilation databases.

| Metric | Files | Lib | Shell | Total |
|---|---:|---:|---:|---:|
| Registered Meson tests | 72 | 74 | 171 | **317** |
| Configured C++ test executables | 65 | 74 | 157 | **296** |
| C++ test-directory source files | 65 | 74 | 176 | 315 |
| Unregistered C++ test programs | 0 | 0 | 17 | **17** |
| Test sources using `ScopedTestEnv` | 56 | 15 | 13 | 84 |
| Test sources using `sleep_for` | 25 | 15 | 24 | 64 |
| Production `TestAccess` friendships | 32 | 5 | 8 | 45 |

The fixture and sleep counts are indicators for investigation. Many tests operate entirely on values and require no filesystem fixture, while bounded polling can be appropriate.

### Measurement limitations

I inspected existing execution records without running builds, test executables or modifying validators.

Consequently:

- Compilation measurements are historical Ninja observations.
- Execution measurements come from retained Meson logs.
- Timing-related findings identify credible flakiness risks.
- No fresh full-suite pass or failure rate is claimed.
- Coverage gaps are based on source and registration analysis, without instrumented line coverage.

This distinction matters particularly for Shell, where the current build contains historical dependency records for test objects that are no longer present.

---

# 2. Prioritised findings

| Priority | Finding | Project | Impact | Effort |
|---|---|---|---|---|
| **P1** | Shared guidance leaves test design, reuse and retirement decisions largely implicit | All | High | Low |
| **P1** | Unregistered regression tests and likely quoted-key IPC defect | Shell | High | Medium |
| **P1** | Inconsistent filesystem and service isolation | Shell, Lib | High | Medium |
| **P1** | Excessive dependence on application internals | Files | High | Medium–high |
| **P1** | Expensive repeated static analysis for shared headers | All | High | Medium |
| **P2** | Duplicate compilation of production sources | Files | Medium–high | Low–medium |
| **P2** | Tests locking down incidental UI implementation | Files, Lib, Shell | Medium–high | Medium |
| **P2** | Missing behavioural coverage around asynchronous operations | Files, Lib | Medium–high | Medium |
| **P2** | Real-time waits and timing-sensitive assertions | All | Medium | Medium |
| **P2** | Poor discoverability of targeted test groups | All | Medium | Low |
| **P3** | Repeated test infrastructure and monolithic fixtures | All | Medium | Medium |
| **P3** | Redundant release/ASan configuration changes | All | Low–medium | Low |
| **P3** | Insufficient historical performance and reliability measurements | All | Medium | Low |

Priority reflects risk and potential benefit. Section 10 sequences the work so that agents have review criteria before broad refactoring begins. Urgent isolation and correctness fixes can proceed independently.

## 2.1 Agent instructions leave test design decisions open

The [validation matrix](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/26fc69b5d252174a5a60c2ed93e78922266a80a59240af7c45f055f36a2d7106/standards/development-workflow.md#L42) already calls for isolated tests when a meaningful deterministic contract lacks coverage. The [engineering standards](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/26fc69b5d252174a5a60c2ed93e78922266a80a59240af7c45f055f36a2d7106/standards/engineering.md#L26) specify isolation and cleanup. The missing detail is how to decide whether existing coverage is enough, which assertions should survive a redesign and what to do when an old expectation fails.

| Existing guidance | Decision an agent still has to make | Example from this audit |
|---|---|---|
| [Files prefers subsystem tests](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/AGENTS.md#L32) | Can an existing subsystem test protect this regression without constructing private state? | The paste-selection test calls a private enumeration continuation (§3.1). |
| [Lib owns an independent suite](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/AGENTS.md#L22) | Which checks belong in Lib and which belong in consumers? | Files and Lib both inspect toggle internals (§§3.3 and 4.4). |
| [Shell requires disposable fixtures](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/AGENTS.md#L9) | Is a historical test safe, current and actually executed? | The inactive quoted-key test points at obsolete configuration roots (§5.2). |
| Shared workflow selects tests by change type | Should the agent extend a test, add one, or rely on existing coverage? | A local UI adjustment and a data-loss regression warrant different decisions (§8). |

The proposed standard in §8.1 addresses these decisions. Registration checks, fixture isolation and performance measurements remain necessary because written guidance alone cannot verify execution.

---

# 3. Nythera Files

## 3.1 Excessive coupling to `FileManager` internals

**Priority — P1**

This is the largest structural weakness in the Files suite.

Of the 65 configured C++ test sources:

- 24 include `file_manager.h`.
- 24 define `FileManagerTestAccess`.
- Production headers contain 29 friendships specifically for `FileManagerTestAccess`.

Approximately **37% of the test sources depend directly on the application coordinator**.

That is a considerable maintenance burden for an application whose architectural direction explicitly favours subsystem ownership.

Relevant sources:

- [Files architectural guardrails](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/AGENTS.md)
- [File manager tab tests](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/file_manager_tabs_test.cpp#L86)
- [Paste selection tests](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/file_manager_paste_selection_test.cpp#L737)

### A concrete example from the current working tree

The existing uncommitted changes illustrate the problem particularly well.

[directory_session.h](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/src/filemanager/directory/directory_session.h#L303) removes a default argument from the private `fetchNext()` method.

The corresponding [paste selection test](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/file_manager_paste_selection_test.cpp#L752) must now explicitly supply `false` when calling that private method.

The test also manipulates:

- `m_enumerationCancellable`
- `m_enumerationGeneration`
- The private enumeration continuation function

The regression being protected is valuable. Destroying a directory session during asynchronous enumeration must remain safe.

The maintenance problem is that the test reproduces part of the production implementation to reach that state.

### Recommendation

Gradually move these tests towards subsystem-level behavioural entry points.

| Current approach | Preferred approach |
|---|---|
| Manually construct private enumeration state | Start enumeration and control completion through an isolated backend |
| Mutate private navigation fields | Exercise navigation operations and inspect resulting state |
| Access workspace internals to test settings | Test the owning settings controller directly |
| Call private continuation functions | Control asynchronous completion through the existing operation boundary |
| Inspect application-level dialog fields | Test the owning dialog or controller |

Retain a smaller set of genuine `FileManager` integration tests for composition, cross-subsystem coordination, lifecycle and application-wide behaviour.

I would not impose an immediate removal requirement on existing friendships. That could encourage adding artificial public methods purely to satisfy tests, which would make the architecture worse.

---

## 3.2 Large mixed-responsibility test executables

**Priority — P2**

The clearest example is [file_manager_tabs_test.cpp](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/file_manager_tabs_test.cpp#L3504), currently **3,559 lines**.

It covers considerably more than tabs:

- Address bar behaviour
- Picker preferences
- Network status
- Transfer report actions
- Pattern selection
- Selection contrast
- Folder count caching
- Mount removal
- Tab shutdown
- Tab appearance and overflow

Meson exposes four targeted registrations from this executable.

- `file_manager_tabs`
- `precision_address_bar`
- `picker_address_bar`
- `network_status`

[Meson registrations](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/meson.build#L812)

The command-line dispatch correctly separates these paths, so the four registrations do not simply execute the same tests repeatedly.

However, touching any one of those areas can require recompiling the entire translation unit.

There is also an unexpected association between `network_status` and transfer report actions at [line 3511](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/file_manager_tabs_test.cpp#L3511).

### Recommendation

Separate responsibilities where the same change also allows narrower dependencies or better test selection.

Good candidates include:

| Proposed responsibility | Existing location |
|---|---|
| Address bar | `file_manager_tabs_test.cpp` |
| Pattern selection | `file_manager_tabs_test.cpp` |
| Network status and destination ownership | `file_manager_tabs_test.cpp` |
| Transfer report actions | `file_manager_tabs_test.cpp` |
| Tab lifecycle and navigation | Retain in the existing tab suite |

Simply splitting a large test into several files that all include `file_manager.h` could increase compilation work. Extraction should accompany improved ownership.

---

## 3.3 Tests locking down evolving UI details

**Priority — P2**

The Files test suite sometimes mixes user-facing behaviour with exact implementation structure.

A particularly clear example is the [pattern-selection test](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/file_manager_tabs_test.cpp#L1239).

It verifies:

- Keyboard focus.
- Clicking the caption.
- Clicking the toggle.
- Synchronisation between the toggle and selection options.

These are useful behavioural contracts.

It additionally requires:

- A specific parent type.
- The caption to occupy child index zero.
- The housing to occupy child index one.
- The housing to measure exactly `40 × 22`.
- The caption to have exact English wording.

The practical consequence is that a valid shared control redesign could break Files tests even when interaction remains correct.

Other examples include exact address-bar heights and decoration dimensions at [line 644](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/file_manager_tabs_test.cpp#L644) and [line 869](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/file_manager_tabs_test.cpp#L869).

### Recommendation

Draw a distinction between three categories.

| Category | Treatment |
|---|---|
| Established interaction and accessibility | Protect strongly |
| Intentional design specifications | Test in the owning component |
| Incidental child order, widget composition and arbitrary dimensions | Remove or relax when unnecessary |

For example, a Files integration test should establish that clicking the caption changes the correct setting. NytheraLib should own the standard toggle's geometry.

Some exact geometry tests are entirely justified, especially where alignment, hit areas or a specific historical regression matter. Those should remain explicit.

---

## 3.4 Production code supporting tests

**Priority — P2**

Files has production-level hooks specifically for testing Wastebin failure conditions.

Examples:

- [wastebin_fallback.h:79](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/src/filemanager/wastebin/wastebin_fallback.h#L79)
- [wastebin_fallback.cpp:886](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/src/filemanager/wastebin/wastebin_fallback.cpp#L886)
- [file_operation_manager_test.cpp:3759](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/file_operation_manager_test.cpp#L3759)
- [destination_free_space_test.cpp:893](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/destination_free_space_test.cpp#L893)

These include:

- `setWastebinAvailableSpaceHookForTesting`
- `setFileOperationTrashHookForTesting`

They allow important failure scenarios to be tested deterministically, but introduce mutable process-wide testing state into production code.

### Recommendation

Where an existing backend or operation context can own the dependency, prefer per-operation injection.

This would allow:

- Independent failure scenarios.
- Automatic fixture lifetime management.
- Less global mutable state.
- Smaller production testing interfaces.
- Safer future concurrency.

Preserve the failure-path coverage throughout any migration.

---

## 3.5 Redundancy and fixture duplication

**Priority — P3**

I found repeated fixture infrastructure across multiple Files tests.

For example:

- [admin_mode_stage2_test.cpp:80](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/admin_mode_stage2_test.cpp#L80)
- [admin_mode_stage3_test.cpp:88](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/admin_mode_stage3_test.cpp#L88)

These repeat main-context pumping, timeout reporting, draining and rendering stubs.

Thirteen Files test files contain a `StubRenderer` declaration.

There are also settings and integrations suites named after historical development stages, including `stage3b_settings_behaviour` and `stage4c_context_menus`.

These names make relevant coverage harder to discover.

### Recommendation

Consolidate genuinely identical fixture infrastructure and introduce descriptive suite names or aliases.

I found insufficient evidence to justify deleting entire stage-based suites. Several protect distinct integration paths even when their names suggest overlap.

---

## 3.6 Behavioural coverage gaps

**Priority — P2**

### Directory enumeration and monitor consistency

The new [directory session tests](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/directory_session_test.cpp#L46) provide useful coverage for:

- Local content sniffing.
- Remote fast content classification.
- Remote filesystem classification.

Production also maintains the distinction through asynchronous enumeration continuations and monitor updates.

See [directory_session.cpp:1146](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/src/filemanager/directory/directory_session.cpp#L1146) and [directory_session.cpp:1670](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/src/filemanager/directory/directory_session.cpp#L1670).

The focused suite does not exercise the full interaction between these paths.

Useful additional regressions would cover:

- A remote directory receiving newly created files through the monitor.
- Changing between remote and local directories.
- Enumeration spanning multiple batches.
- Navigation superseding an outstanding enumeration.
- Stale monitor responses arriving after navigation.

These can use the existing injected filesystem classification and disposable local fixtures.

### Existing coverage worth keeping

The Wastebin isolation tests are particularly valuable.

[test_isolation_test.cpp](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/test_isolation_test.cpp#L113) explicitly covers fail-closed behaviour, environment restoration and isolated filesystem operations.

I would retain these tests even if they overlap with higher-level operation scenarios.

---

# 4. NytheraLib

## 4.1 Overall assessment

NytheraLib has the strongest separation between individual test executables and production compilation.

All 74 test sources are represented in the configured build. I found no repeated production source compilation in its compilation database.

The most significant opportunities concern timing determinism, component-level UI contracts and testing hooks.

---

## 4.2 Fragile timing assumptions

**Priority — P2**

### Network discovery

[network_discovery_service_test.cpp:118](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/network_discovery_service_test.cpp#L118) waits 15 milliseconds before verifying that a second refresh coalesces.

The production implementation already sets `m_scanning = true` synchronously before starting its coordinator thread.

[network_discovery_service.cpp:45](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/src/net/discovery/network_discovery_service.cpp#L45)

The test also holds providers behind an explicit gate.

That particular sleep is unnecessary.

A second fixed delay at [line 179](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/network_discovery_service_test.cpp#L179) attempts to ensure providers are running before destruction. A readiness barrier would prove this more reliably.

### Tooltip manager

[tooltip_manager_test.cpp:55](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/tooltip_manager_test.cpp#L55) contains fixed waits of:

- 120 milliseconds
- 120 milliseconds
- 510 milliseconds

It also asserts timer boundaries against real elapsed time.

This accounts for **750 milliseconds of deliberate waiting** in one test, excluding setup and execution.

### Configuration schema

[declarative_schema_test.cpp:237](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/declarative_schema_test.cpp#L237) uses short delays around file changes.

These are sensitive to filesystem timestamp resolution and scheduling.

### Recommendation

Use the simplest deterministic mechanism appropriate to each test.

| Scenario | Preferred mechanism |
|---|---|
| Worker readiness | Barrier, latch or existing callback |
| Asynchronous completion | Bounded predicate wait |
| Timer progression | Controllable clock where practical |
| File modification | Explicit metadata change or observed event |
| Cancellation | Controlled provider blocked until cancellation |

A global clock abstraction across the library would be disproportionate solely to remove a handful of sleeps. Start with the obvious unnecessary waits and existing controllable boundaries.

---

## 4.3 Production thumbnail testing hooks

**Priority — P2**

[thumbnail_service.cpp:45](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/src/render/core/thumbnail_service.cpp#L45) contains process-wide test hooks and a test-specific mutex.

The associated functions are implemented at [line 1656](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/src/render/core/thumbnail_service.cpp#L1656).

They support cache-write failure simulation and decode observation.

The implementation consults these hooks in ordinary production execution paths, including [line 392](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/src/render/core/thumbnail_service.cpp#L392) and [line 1466](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/src/render/core/thumbnail_service.cpp#L1466).

The tests manually clear callbacks in several places.

[thumbnail_service_test.cpp:1291](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/thumbnail_service_test.cpp#L1291)

### Recommendation

Investigate a scoped, instance-owned dependency for these observations when the thumbnail service is next changed.

The existing failure tests should remain. Cache corruption, memory accounting and failed writes are meaningful regressions.

There is insufficient evidence to claim the existing mutex imposes a significant runtime cost. The architectural concern is stronger than the unmeasured performance concern.

---

## 4.4 UI tests over-specifying structure

**Priority — P2**

The [standard toggle test](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/standard_toggle_test.cpp#L80) checks precise default dimensions and accesses the visual through `children()[1]`.

The [button layout test](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/button_layout_test.cpp#L130) similarly accesses nested children through a particular structure.

There is valuable coverage here:

- Focus visibility.
- Pointer interaction.
- Visual states.
- Layout stability.
- Animation behaviour.

The fragile parts are incidental node arrangement and assumptions about how a control implements those outcomes.

### Recommendation

Retain the visual and behavioural contracts at Lib level, particularly for shared controls. Reduce dependence on specific child positions where equivalent observable properties are available.

This also allows Files and Shell tests to relinquish duplicated checks of Lib-owned geometry.

---

## 4.5 Network discovery coverage gaps

**Priority — P2**

The current service test covers:

- Refresh initiation.
- Overlapping refresh coalescing.
- Progressive update emission.
- Provider result merging.
- Warning aggregation.
- Destruction during an outstanding scan.

[network_discovery_service_test.cpp:115](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/network_discovery_service_test.cpp#L115)

Important additional scenarios include:

- Explicit `cancel()` followed by another refresh.
- A second successful refresh with different results.
- Subscriber removal between successive updates.
- Provider observations arriving after cancellation.
- Partial provider failures followed by recovery.
- Correct completion state when providers return no devices.

The production implementation has distinct cancellation, subscription, observation and completion paths.

[network_discovery_service.cpp:63](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/src/net/discovery/network_discovery_service.cpp#L63)

These scenarios can all be tested with the existing injected providers, without performing network discovery.

Files should separately protect its presentation policy of retaining completed results during refresh and removing missing devices on completion. That policy belongs to the consumer.

---

## 4.6 Apparent duplication worth preserving

**Priority — Retain**

The [resource path tests](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/resource_paths_test.cpp#L43) explicitly check Files, Shell and shared asset arrangements, including obsolete monorepo paths.

Although these references appear historical, they protect asset ownership and prevent incorrect bundle resolution.

Similarly, the network protocol, merger and service tests provide different levels of coverage.

I would retain these boundaries. Removing them simply because related functionality appears elsewhere would weaken useful regression protection.

---

# 5. Nythera Shell

## 5.1 Seventeen unregistered C++ test programs

**Priority — P1**

This is the most significant discovery in the audit.

Shell contains 176 C++ files under `tests/`, but only 157 appear as compiled test sources.

Of the remaining 19:

- 17 contain standalone `main()` functions.
- Two are historical test initialisation helpers.

The current Meson registration list is at [meson.build:967–1141](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/meson.build#L967).

### Unregistered programs

| Area | Test source |
|---|---|
| Annotation | `annotation_view_test.cpp` |
| Calendar | `calendar_cache_test.cpp` |
| Configuration | `config_set_ipc_test.cpp` |
| Configuration | `config_system_layer_test.cpp` |
| Context menus | `context_menu_control_test.cpp` |
| Icon resolution | `icon_resolver_cache_test.cpp` |
| Images | `image_resize_test.cpp` |
| Text input | `input_composition_test.cpp` |
| Text input | `input_paste_test.cpp` |
| Night light | `night_light_temperature_override_test.cpp` |
| Audio | `pipewire_route_cache_test.cpp` |
| Plugins | `plugin_app_icon_path_test.cpp` |
| Plugins | `plugin_file_cache_test.cpp` |
| Authentication | `polkit_agent_test.cpp` |
| Controls | `stepper_input_test.cpp` |
| Text input | `text_input_service_test.cpp` |
| Grid | `virtual_grid_view_contract_test.cpp` |

These files provide no regression protection through the current Meson suite.

They can also cause problems for `just validate-changes` because changed C++ sources without compilation database entries are explicitly rejected.

### Recommendation

Classify each into one of four outcomes:

1. Restore in Shell.
2. Port to NytheraLib because ownership has moved.
3. Merge useful cases into an existing active suite.
4. Retire after confirming the behaviour is obsolete or already sufficiently covered.

Blindly registering all 17 would be inappropriate. Some retain old interfaces, configuration paths and application assumptions.

---

## 5.2 Likely existing `config-set` regression

**Priority — P1**

One of the unregistered programs appears to protect a real defect in the current implementation.

The inactive [config_set_ipc_test.cpp:75](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/config_set_ipc_test.cpp#L75) checks quoted plugin keys such as:

```text
config-set plugin_settings."me/demo".enabled true
```

This is documented functionality in [Shell IPC documentation](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/docs/user/ipc/shell.md#L14).

The current [config_ipc.cpp:31](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/src/shell/config/config_ipc.cpp#L31) performs:

```cpp
auto tokens = StringUtils::splitShellWords(args);
const std::string path = (*tokens)[0];
const std::string value = StringUtils::trim(args.substr(path.size()));
```

NytheraLib's [splitShellWords implementation](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/src/util/string_utils.h#L634) removes the quotes from the token.

The handler then uses the length of the shorter, processed token to slice the original argument string.

For the example above, the resulting reconstructed TOML expression would be:

```text
plugin_settings.me/demo.enabled=ed true
```

That loses the quoted key and incorrectly includes the end of `enabled` in the value.

The active [configuration persistence test](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/shell_config_persistence_test.cpp#L325) covers ordinary dotted keys and invalid settings, but misses this quoted-key scenario.

**Assessment:** Strong source-level evidence of a current defect. Runtime reproduction remains outstanding.

### Recommendation

Prioritise this regression for restoration using a correctly isolated Nythera fixture.

The historical test still sets `NOCTALIA_CONFIG_HOME` and `NOCTALIA_DATA_HOME`, so it should not be executed unchanged.

---

## 5.3 Obsolete assumptions and ownership migration

**Priority — P2**

Several unregistered tests retain historical assumptions.

Examples:

- [config_set_ipc_test.cpp:35](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/config_set_ipc_test.cpp#L35) uses obsolete application configuration paths.
- [plugin_file_cache_test.cpp:33](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/plugin_file_cache_test.cpp#L33) retains historical temporary naming and depends on inherited `HOME`.
- [test_identity.cpp](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/test_identity.cpp#L3) claims it is linked into every test executable.
- [test_shell_library.cpp](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/test_shell_library.cpp#L3) makes a similar claim.

Neither initialisation helper appears in the current compilation database.

The grid, icon, input and menu suites also need review against current NytheraLib ownership.

For example, the unregistered [virtual grid contract test](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/virtual_grid_view_contract_test.cpp#L181) contains potentially useful assertions about bounded tile creation, recycling and unnecessary rebinding.

The active Lib [virtual grid gesture test](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/tests/virtual_grid_view_gesture_test.cpp#L337) exercises related interaction behaviour, but this does not establish equivalent coverage of the old recycling contract.

### Recommendation

Recover the behavioural intent before retiring historical files.

A small automated registration audit could prevent this accumulating again. It should identify standalone test programs missing from the build while allowing explicitly documented conditional tests.

---

## 5.4 Isolation inconsistencies

**Priority — P1**

Shell has a capable shared [test isolation fixture](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/test_isolation.h#L299), but several service-level tests implement partial alternatives.

| Test | Observation |
|---|---|
| [Plugin lifecycle](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/plugin_lifecycle_test.cpp#L277) | Establishes Nythera roots partway through the test, with earlier runtime activity |
| [Workspace map](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/workspace_map_test.cpp#L555) | Sets config and state roots before constructing `ConfigService`, leaving other environment values inherited |
| [Configuration CLI](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/meson.build#L1299) | Sets three Nythera roots under the source tree, leaving HOME, XDG cache, GIO and session bus handling incomplete |
| [Plugin recommendations HTTP](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/plugin_recommendations_http_test.py#L159) | Uses local HTTP fixtures and Nythera roots, but inherits most of the environment |

The Shell [screen recorder test](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/screen_recorder_test.cpp#L241) is a useful counterexample. It separately isolates HOME, Nythera roots, XDG roots, GIO and D-Bus.

I found no evidence that these tests have caused live user-data loss. The finding is that the established safeguards are inconsistently applied.

### Recommendation

Provide a standard disposable environment for filesystem and service tests before the test process begins, with explicit alternatives for private D-Bus and integration scenarios.

Keep the existing specialised protections for private buses, local servers, signal handling and mock services.

---

## 5.5 Overly specific diagnostic assertions

**Priority — P2**

[config_validate_cli_test.sh:28](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/config_validate_cli_test.sh#L28) checks exact diagnostic strings, including spacing, source coordinates and complete English descriptions.

This protects useful behaviour:

- Correct exit status.
- Warning versus error classification.
- Diagnostic source locations.
- Unknown configuration keys.
- Invalid provider settings.

However, a harmless improvement to diagnostic wording can break multiple assertions.

### Recommendation

Keep a focused set of exact source-location and formatting contracts. Prefer checking diagnostic classification, affected setting and meaningful message fragments for the remaining cases.

The export-to-validation round-trip at [line 85](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/config_validate_cli_test.sh#L85) is particularly valuable and should remain.

---

## 5.6 Private access and timing

**Priority — P2**

The active [Wayland toplevel identity test](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/wayland_toplevels_identity_test.cpp#L14) uses:

```cpp
#define private public
```

It then manipulates internal handle maps and ordering counters.

This is a fragile testing technique. Where practical, drive handle creation, identity updates and destruction through simulated protocol events instead.

Shell also includes several fixed waits:

- [Idle manager](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/idle_manager_test.cpp#L419) sleeps 1,100 milliseconds twice.
- [Configuration persistence](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/tests/shell_config_persistence_test.cpp#L484) contains five 170 millisecond sleeps.

Together, these account for **3.05 seconds of deliberate waiting** across the two executables.

The idle debounce and configuration reload contracts are worth keeping. Their real-time dependence should be reduced where possible.

---

# 6. Local testing workflow audit

## 6.1 The existing validation policy is appropriate

The shared [development workflow](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/26fc69b5d252174a5a60c2ed93e78922266a80a59240af7c45f055f36a2d7106/standards/development-workflow.md#L42) already establishes a sensible risk-based approach.

Its main principles are:

- Incremental development builds.
- Focused tests for behavioural changes.
- No routine C++ builds for documentation.
- Maintainer visual acceptance.
- Full suites when impact cannot reasonably be bounded.
- Changed-file validation after implementation acceptance.

The [engineering standards](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/26fc69b5d252174a5a60c2ed93e78922266a80a59240af7c45f055f36a2d7106/standards/engineering.md#L16) also explicitly discourage expensive full-suite routines for ordinary UI changes.

I would retain these principles.

The largest practical inefficiencies arise from test structure, compilation dependencies and validation implementation.

---

## 6.2 What the existing commands actually do

| Command | Effect | Assessment |
|---|---|---|
| `just build` | Builds named production targets incrementally | Appropriate |
| `just test debug` | Runs the configured full test suite | Appropriate for broad validation |
| `just test debug <name>` | Runs selected tests through the repository wrapper | Appropriate |
| `meson test -C build-debug <name>` | Builds required test dependencies and runs selected tests | Appropriate for focused work |
| `just validate-changes` | Formats changed C++, applies fixes, runs strict analysis and diff checks | Appropriate at acceptance |
| `just lint` | Analyses the entire configured project | Excessive for ordinary changes |
| `just format-check` | Checks repository-wide formatting | Usually unnecessary alongside changed-file validation |
| `just install debug` | Installs existing outputs using `--no-rebuild` | Correctly avoids another compilation |
| Bare `meson compile -C build-debug` | Builds default targets, including configured test executables | Potentially very expensive |

Sources:

- [Files justfile](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/justfile#L63)
- [Lib justfile](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/justfile#L43)
- [Shell justfile](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/justfile#L59)

### Important distinction

The current `just build` recipes already avoid compiling the full test suite.

Files explicitly builds its application and two helpers. Shell explicitly builds its application and PAM helper. Lib explicitly builds its shared library.

There is no justification for replacing these recipes simply to avoid building tests.

However, all **296 configured C++ test executables** are default build targets in their respective development configurations.

Consequently, unrestricted compilation can pull in substantially more work.

### Recommendation

Continue using the existing named production targets.

Consider marking test executables `build_by_default: false` if unrestricted Ninja or Meson builds are regularly used, after verifying targeted tests, compilation database coverage and hosted workflows.

That change is lower priority because the recommended development commands already avoid the problem.

---

## 6.3 Compilation cost measurements

I analysed the retained Ninja build logs, using the most recent recorded duration for each configured test object.

| Repository | Test objects measured | Median recorded compile duration | Slowest recorded test object |
|---|---:|---:|---|
| Files | 65 | **11.92 s** | 37.77 s |
| Lib | 74 | **6.04 s** | 27.93 s |
| Shell | 157 | **6.44 s** | 25.84 s |

### Most expensive recorded test sources

| Repository | Test source | Recorded compilation |
|---|---|---:|
| Files | `file_operation_manager_test.cpp` | 37.77 s |
| Lib | `scrollbar_geometry_test.cpp` | 27.93 s |
| Files | `file_manager_search_test.cpp` | 27.79 s |
| Shell | `widget_definition_test.cpp` | 25.84 s |
| Files | `file_manager_tabs_test.cpp` | 23.80 s |
| Files | `file_manager_settings_window_test.cpp` | 22.37 s |
| Shell | `config_schema_roundtrip_test.cpp` | 22.02 s |
| Shell | `plugin_lifecycle_test.cpp` | 18.79 s |
| Lib | `thumbnail_service_test.cpp` | 18.12 s |

These are historical per-object elapsed times under potentially different machine load and parallelism. They cannot be added together to predict clean-build wall time.

Nevertheless, the pattern is clear. **Files' typical test compilation is substantially more expensive than the other two projects.**

The cost of repeatedly compiling large integration fixtures is a more promising optimisation target than shaving a few milliseconds from pure unit tests.

---

## 6.4 Duplicate production compilation

**Priority — P2**

The Files compilation database contains 12 production source paths compiled more than once, accounting for 17 additional compilation entries beyond one per distinct production source.

| Source | Compilation entries |
|---|---:|
| `property_operations.cpp` | 4 |
| `chooser_policy.cpp` | 3 |
| `file_filter.cpp` | 3 |
| `portal.cpp` | 3 |
| `folder_size.cpp` | 2 |
| `admin_helper_session.cpp` | 2 |
| `admin_protocol.cpp` | 2 |
| `polkit_helper_launch.cpp` | 2 |
| `network_device_presentation.cpp` | 2 |
| `network_radial_layout.cpp` | 2 |
| `property_operation_client.cpp` | 2 |
| `file_transfer_payload.cpp` | 2 |

The picker is the clearest low-risk candidate.

[Picker source definitions](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/src/filemanager/picker/meson.build#L1) are included independently in both picker test executables at [meson.build:303](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/meson.build#L303).

The two test compilations of `portal.cpp` have equivalent inspected preprocessor definitions. Their retained compile durations were approximately 7.2 and 7.6 seconds.

The application compilation has additional definitions, so sharing that version would require further compatibility checks.

The properties tests have similar duplication at [meson.build:400–426](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/meson.build#L400).

### Recommendation

Start by compiling the common picker test sources once and sharing the resulting static library or object dependency between the two tests.

Review the other repeated sources individually against their:

- Compile definitions.
- Include paths.
- Dependency requirements.
- Helper security boundaries.
- Linker wrapping.
- Position-independent code requirements.

I would not automatically combine every duplicate. Some separate compilations are justified by differing execution contexts.

Lib and Shell already reuse production compilation effectively.

---

## 6.5 Shared headers and repeated validation

**Priority — P1**

This is probably the most consequential workflow optimisation opportunity across all three repositories.

The three `tools/validate-changes.py` scripts are byte-for-byte identical.

They:

1. Identify changed files.
2. Format changed C++ files in place.
3. Read the compilation database.
4. Read Ninja's transitive dependency records.
5. Run clang-tidy to export potential fixes.
6. Apply replacements when present.
7. Run a second strict clang-tidy pass.
8. Check shell scripts and diff hygiene.

[Validation implementation](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tools/validate-changes.py#L120)

### Measured header dependency fan-out

Using Ninja's recorded dependencies:

| Changed header | Affected translation units | Including tests | Potential clang-tidy invocations across both passes |
|---|---:|---:|---:|
| Lib `render/core/color.h` | 160 | 28 | **320** |
| Files `property_operations.h` | 124 | 41 | **248** |
| Lib `ui/style.h` | 122 | 24 | **244** |
| Files `file_operation_engine.h` | 116 | 38 | **232** |
| Files `directory_session.h` | 77 | 30 | **154** |
| Files `file_manager.h` | 26 | 24 | **52** |

The currently modified Files `directory_session.h` is a practical example. Its small declaration change can select 77 translation units for analysis, including 30 test translation units.

Shell's `widget_gesture.h` has 99 recorded dependants, though four of those dependency records were marked stale, so its count should be treated as historical.

### Why this is expensive

A small source-level change can generate a large amount of analysis through transitive includes.

The validator also performs the second pass when the first pass produced no applicable changes.

The current implementation intentionally performs this verification, as documented in the [Knowledge Base](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/26fc69b5d252174a5a60c2ed93e78922266a80a59240af7c45f055f36a2d7106/standards/development-workflow.md#L71).

### Recommendation

Investigate an equivalent single-pass clean path:

1. Run strict clang-tidy while exporting available fixes.
2. If every invocation succeeds and there are no replacements, finish.
3. If replacements exist, apply them and perform strict verification.
4. Preserve failure reporting for analysis errors and missing dependency records.

For a clean 77-unit validation, this could reduce clang-tidy invocations from 154 to 77.

That is a potential **50% reduction in analysis invocations** for clean changes. Actual elapsed-time improvement requires benchmarking.

The optimisation must preserve diagnostic equivalence. I would not weaken header coverage or exempt affected tests simply to make the numbers smaller.

### Additional improvement

Have the validator report its selected scope before analysis:

```text
Changed C++ files       2
Affected source units  47
Affected test units    30
Total translation units 77
```

This would make expensive validation predictable and reveal excessive dependency fan-out early.

---

## 6.6 Stale dependency metadata

**Priority — P2**

Ninja's current dependency records showed:

| Repository | Stale records associated with current compilation entries |
|---|---:|
| Files | 0 |
| Lib | 0 |
| Shell | **130** |

All 130 Shell records correspond to test sources.

The validator reads recorded dependencies at [validate-changes.py:57–72](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tools/validate-changes.py#L57), but does not distinguish records marked `STALE`.

That means its understanding of header consumers can depend on historical compilation information.

This does not establish that the recorded dependency lists are incorrect. It means they cannot automatically be assumed current.

### Recommendation

Improve diagnostics around stale and missing dependency metadata.

The validator should report the affected scope, identify which records are uncertain and refresh only what is genuinely necessary.

Automatically rebuilding every missing test executable before every validation would defeat much of the targeted workflow's purpose.

---

## 6.7 Unnecessary release and ASan reconfiguration

**Priority — P3**

All three Just recipes exhibit the same sequence.

Their `_ensure-configured` recipe restores `tests=auto`.

Their test recipe subsequently enables tests explicitly for release and ASan builds.

For example:

- [Files justfile:104](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/justfile#L104)
- [Files justfile:120](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/justfile#L120)
- [Lib justfile:61](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/justfile#L61)
- [Shell justfile:87](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/justfile#L87)

Repeated release or ASan test commands can therefore switch the test option back and forth unnecessarily.

### Recommendation

Allow configuration checking to determine the intended test mode once per command.

Normal production builds can retain `auto`. Explicit release and ASan test requests should select `enabled` directly.

This is a straightforward consistency improvement, with relatively little effect on ordinary debug development.

---

# 7. Test execution performance and flakiness

## 7.1 Existing execution measurements

The retained Meson logs contain the most recent targeted runs.

| Repository | Recorded tests | Passed | Slowest recorded execution |
|---|---:|---:|---:|
| Files | 2 | 2 | 369 ms |
| Lib | 6 | 6 | 647 ms |
| Shell | 5 | 5 | 122 ms |

Examples:

| Test | Elapsed |
|---|---:|
| Lib `button_layout` | 647 ms |
| Files `file_manager_paste_selection` | 369 ms |
| Files `directory_session` | 208 ms |
| Shell `app_identity` | 122 ms |
| Shell `context_menu_popup` | 108 ms |
| Lib `file_entry_row_layout` | 52 ms |
| Shell `audio_glyphs` | 3 ms |

These 13 recorded executions are a small sample of the 317 registrations.

They demonstrate that focused test execution can be very fast once the binaries exist.

They also reinforce the importance of distinguishing compilation time from test runtime.

---

## 7.2 Timing risks

The following are the strongest candidates for improvement.

| Test | Existing mechanism | Assessment |
|---|---|---|
| Lib network discovery | Fixed 15 ms delay before coalescing assertion | Unnecessary based on production state transition |
| Lib network discovery destruction | Fixed 15 ms delay | Does not guarantee provider readiness |
| Lib tooltip manager | Fixed real-time boundaries | Scheduling-sensitive |
| Lib declarative schema | Short waits for file changes | Filesystem-sensitive |
| Files settings behaviour | Six 15 ms waits around reload scenarios | Review timestamp assumptions |
| Shell idle manager | Two 1,100 ms waits | Expensive deterministic delay |
| Shell configuration persistence | Five 170 ms waits | Expensive and sensitive to debounce changes |

The Files settings examples are at [stage3b_settings_behaviour_test.cpp:790](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/tests/stage3b_settings_behaviour_test.cpp#L790).

I would distinguish fixed sleeps from bounded polling. Waiting up to a deadline for an observable state is often appropriate for asynchronous integration tests.

### Reliability strategy

When implementation is authorised, establish a baseline using:

- Repeated execution of suspected flaky tests.
- Concurrent and serial runs.
- Warm-build execution times.
- Separate compilation timings.
- Median and 95th-percentile durations.
- Recorded failures and timeouts without automatic retry masking.

A test that passes only after retrying should remain visible as unreliable.

There is insufficient retained history to assign defensible flake rates today.

---

# 8. Recommended testing strategy

## 8.1 Proposed shared test-writing instructions

**Proposed destination:** `nythera-knowledge-base/standards/testing.md`. The following wording is intended for agents implementing features, fixing defects or reviewing existing tests.

### Decide whether coverage needs to change

1. **Identify the behaviour at risk.** Describe a realistic failure a user, caller or dependent component could observe. Check the requirement, relevant decisions and existing tests before choosing an assertion. The implementation alone does not establish the expected result.
2. **Look for existing protection.** Inspect the owning subsystem and relevant integration tests, including their registration and arguments. If they already detect the failure, run them. Adding no new test is a valid outcome. Extend an existing focused case when it can cover the missing behaviour clearly.
3. **Choose the narrowest useful boundary.** Test the component that owns the rule. Add consumer or application coverage when it protects a distinct interaction, such as a setting reaching the correct control or a selection surviving navigation. Keep a separate executable when isolation, dependencies or targeted execution justify it.
4. **Separate stable requirements from evolving choices.** Protect outcomes, error handling, accessibility and safety. For experimental features, protect established invariants and leave unsettled details flexible. Assert exact dimensions, wording, timing or ordering only when the requirement or regression depends on them.

### Write maintainable tests

5. **Preserve production design.** Prefer existing interfaces, injected dependencies and scoped fixtures. Avoid exposing private state, adding global hooks or introducing public test-only mutators for convenience. If access is genuinely necessary, explain why the observable boundary is insufficient and follow repository-specific restrictions.
6. **Isolate before initialisation.** Apply the shared isolation rules before constructing filesystem helpers or services, including in subprocesses. Use disposable data and controlled services. Preserve fail-closed safeguards. Stop and report an isolation gap before running the affected test.
7. **Control asynchronous work.** Use a readiness signal, bounded predicate wait or controllable time source when appropriate. Verify the expected state transition. A fixed delay alone cannot prove a worker has started. Keep real-time checks where elapsed time itself is part of the requirement.
8. **Account for cost.** Reuse suitable fixtures and compiled production dependencies. Avoid pulling an application coordinator into a small component test. Consider the cost of rebuilding the affected target as well as the time the test takes to run.

### Maintain and verify coverage

9. **Investigate failing expectations.** Recover the original failure scenario from the test, history or documented requirement. If the contract still applies, preserve it and investigate the implementation. If an intentional change supersedes it, update only the obsolete expectation and retain unaffected protections. Before deleting or merging a case, identify the surviving coverage or explain why the behaviour was retired.
10. **Verify execution.** Confirm that Meson registers the intended case and the selected invocation reaches it. Check argument dispatch, optional dependencies and skips. Where practical and safe, show that a regression test detects the original defect and passes with the fix. Report what ran and any unverified behaviour.

Use these questions during ordinary engineering review. Avoid quotas for test counts, coverage increases, new executables or full-suite runs. A short explanation is useful when retiring coverage, accepting an exception or leaving a significant risk untested. Routine changes need no separate checklist document.

### Examples of proportionate decisions

| Change | Decision | What to protect |
|---|---|---|
| Adjust toolbar spacing, icon or hover colour | Usually rely on existing checks and maintainer visual review | Preserve any established contrast, accessibility or hit-area requirement. |
| Fix overlapping click targets | Extend a focused interaction test | A click reaches the intended control at the affected boundary, regardless of child order. |
| Change an internal container | Run existing behavioural tests | Preserve observable ordering or selection where required. |
| Fix disappearing selection after paste | Add or extend a Files regression if missing | The pasted item remains selected after the directory refresh. |
| Update a shared toggle | Keep component behaviour in Lib and consumer wiring in Files | Lib verifies focus and interaction. Files verifies the intended option changes. |
| Add a persisted setting | Extend the owning configuration tests | Check parsing, saved value, reload and invalid-input fallback as applicable. |
| Recover Shell quoted-key IPC coverage | Port the useful case into an isolated, registered test | A quoted plugin key and a value containing spaces survive the save and reload. Invalid input leaves state unchanged. |
| Prevent accidental replacement | Add isolated operation coverage for the missing failure path | Existing destination data survives and the operation reports the correct outcome. |

## 8.2 Where agents should find the guidance

Keep the common rules in one place. Add the following short reference to the shared rules in each repository's `AGENTS.md` after approval.

> When adding, changing or retiring tests, follow the shared testing standard in `../nythera-knowledge-base/standards/testing.md`. Identify the regression at risk, inspect existing coverage and verify the selected tests actually exercise it. Reuse sufficient coverage and keep assertions tied to established behaviour.

| Destination | Proposed responsibility |
|---|---|
| `nythera-knowledge-base/standards/testing.md` | Own the decision process, review criteria and examples in §8.1. |
| [Engineering standards](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/26fc69b5d252174a5a60c2ed93e78922266a80a59240af7c45f055f36a2d7106/standards/engineering.md#L26) | Retain mandatory safety, isolation and cleanup rules. Link to the test-writing standard. |
| [Development workflow](https://github.com/Nythera-Dev/NytheraKnowledgeBase/blob/26fc69b5d252174a5a60c2ed93e78922266a80a59240af7c45f055f36a2d7106/standards/development-workflow.md#L42) | Retain the validation matrix and acceptance sequence. Reference the standard when coverage changes. |
| [Files AGENTS.md](https://github.com/Nythera-Dev/Nythera-Files/blob/bc96c22a71d4741f207be87924ede7742ecc32c9/AGENTS.md#L32) | Retain subsystem ownership, friendship justification, Wastebin and Polkit safeguards. |
| [Lib AGENTS.md](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/AGENTS.md#L22) | Keep component contracts independent of consumers. Preserve ABI boundaries when considering test access. |
| [Shell AGENTS.md](https://github.com/Nythera-Dev/Nythera-Shell/blob/4ea5ddc4941f9df58a8a514984e0bf3fa2a99195/AGENTS.md#L9) | Cover controlled service, compositor and private-bus fixtures and distinguish live desktop acceptance. |
| `nythera-validate-change/SKILL.md` | Prompt agents to check the relevant existing coverage, registration, actual execution and gaps when selecting validation. |

Suggested addition to the validation skill:

> When coverage changes, check the owning Meson registration, selected arguments and relevant conditions. Distinguish a passing case from an omitted or skipped one. For a removed test, verify where its active contract is protected or why it no longer applies.

## 8.3 Validation tiers

I recommend retaining the existing Knowledge Base matrix and making its application more explicit.

| Change | Development validation | Additional acceptance validation |
|---|---|---|
| Documentation or comments | Relevant document checks and diff hygiene | Changed-file validation as applicable |
| Colour, spacing, styling | Incremental build when C++ changes | Maintainer visual review |
| Local control geometry | Incremental build and relevant control regression | Maintainer visual review |
| Isolated behavioural fix | Direct owning subsystem tests | Affected integration tests where necessary |
| Parser or configuration change | Parser, round-trip and persistence tests | Relevant migration or invalid-input cases |
| Filesystem operation | Isolated operation tests | Failure, cancellation and recovery coverage |
| Wastebin, Polkit or administrative operations | Relevant isolated safety tests | Broader affected operation family |
| Shared Lib implementation | Focused Lib tests | Affected consumer verification when necessary |
| Shared public header or ABI | Coordinated Lib and consumer builds | Reasoned affected suites |
| Build-system or broad infrastructure change | Appropriate build and suite coverage | Full suite where impact cannot be bounded |
| Accepted C++ change before commit | `just validate-changes` | Review fixes and retest affected behaviour |

A routine visual adjustment should not incur a full test suite and repository-wide lint pass.

A change affecting destructive file operations should receive substantially more validation.

---

## 8.4 Introduce discoverable Meson suites

**Priority — P2, relatively low implementation effort**

The current Meson metadata assigns each repository's tests to its project-level suite. There are no meaningful subsystem suite groups.

This makes targeted execution depend heavily on remembering exact executable names.

Suggested groups:

| Files | Lib | Shell |
|---|---|---|
| `directory` | `controls` | `configuration` |
| `operations` | `layout` | `plugins` |
| `wastebin` | `rendering` | `wayland` |
| `admin` | `input` | `notifications` |
| `search` | `configuration` | `authentication` |
| `network` | `network` | `audio` |
| `picker` | `filesystem` | `power` |
| `settings` | `wayland` | `templates` |
| `navigation` | `services` | `widgets` |

Tests could belong to multiple groups where behaviour legitimately overlaps.

For example, a future command could select the Files network group:

```fish
meson test -C build-debug --suite network --print-errorlogs
```

These proposed groups do not currently exist.

The existing focused commands remain available using exact names:

```fish
meson test -C build-debug directory_session file_manager_paste_selection --print-errorlogs
```

A suite grouping would make automated selection and maintainer use easier without introducing another test runner.

---

## 8.5 Avoid repeated validation during development

A proportionate development cycle should look like this:

```text
Inspect affected behaviour
          ↓
Check existing coverage and identify any gap
          ↓
Implement change
          ↓
Incremental build
          ↓
Directly relevant tests
          ↓
Maintainer acceptance where applicable
          ↓
Changed-file validation
          ↓
Review and verify any resulting fixes
          ↓
Commit when authorised
```

The following should generally be avoided:

- Running full lint immediately before changed-file validation.
- Running full formatting checks after every local edit.
- Rebuilding unchanged binaries after a successful test.
- Running a full suite solely because a header changed.
- Installing Lib for isolated Lib-only changes.
- Rebuilding both consumers for ABI-compatible implementation-only changes.
- Automatically repeating the same focused tests when validation made no relevant changes.
- Running concurrent build or validation jobs against the same build tree.

The existing [Lib coordination instructions](https://github.com/Nythera-Dev/NytheraLib/blob/e17f5735cc5b920557ce3498e13085cdc05e92b7/AGENTS.md#L27) already provide the correct foundation for downstream rebuild decisions.

### One important qualification

`just validate-changes` can rewrite source files.

If its changes affect executable behaviour, the affected build and tests must be refreshed. Pure formatting changes do not automatically justify repeating every previous check.

---

# 9. Tests to retain, relax and retire

Apply the same criteria to existing and newly written tests. When a test fails during a feature update, first determine whether it exposes an unintended regression, an approved change in behaviour or an incidental implementation dependency. For example, a redesigned toggle may legitimately change child order while still needing to support keyboard focus and caption clicks.

| Treatment | Examples |
|---|---|
| **Retain strongly** | Data-loss prevention, operation conflicts, Wastebin isolation, administrative boundaries, persistence rollback, cancellation, asynchronous lifetimes |
| **Retain at component level** | Shared toggle geometry, button layout, focus behaviour, hit areas, animation contracts |
| **Retain at integration level** | Navigation after operations, application composition, cross-subsystem settings changes, shutdown with active work |
| **Relax selectively** | Exact child indexes, incidental widget nesting, nonessential copy, arbitrary internal dimensions, implementation-specific counters |
| **Replace** | Fixed sleeps used as readiness signals, manually reconstructed private state, unnecessary global test hooks |
| **Review for retirement** | Unregistered historical Shell tests, obsolete initialisation helpers, superseded behaviour after verified migration |
| **Consolidate** | Repeated rendering stubs, context-pumping helpers, duplicated fixture setup, identical compilation units |

The guiding principle should be that a test earns its maintenance cost by protecting a meaningful contract.

A valid internal refactor should ordinarily leave behavioural tests intact.

---

# 10. Recommended implementation order

## Phase 1 — Agree shared test-writing instructions

1. Review the proposed standard and examples in §8.1 with the maintainer.
2. After approval, establish the shared standard and add the concise references in §8.2 to all three repositories and the validation skill.
3. Check that the guidance leads to consistent decisions for a styling-only change, an existing regression test that fails after a redesign, and a missing data-safety case.

**Expected benefit:** Agents can apply the same criteria to new work and historical cleanup, including when existing coverage is sufficient.

## Phase 2 — Recover missing protection

1. Review the 17 unregistered Shell programs.
2. Restore the quoted plugin-key IPC regression first.
3. Confirm and address the likely `config-set` defect separately.
4. Correct incomplete service and filesystem fixture isolation.
5. Add a lightweight check for unintentionally unregistered test programs.

**Expected benefit:** Better confidence in the suite's actual coverage and safer execution.

## Phase 3 — Reduce development overhead

1. Optimise the clean path through `validate-changes`.
2. Share compilation between Files picker tests.
3. Review remaining duplicate production compilation.
4. Introduce subsystem Meson suites.
5. Correct release and ASan configuration toggling.

**Expected benefit:** Faster everyday validation without sacrificing existing checks.

## Phase 4 — Improve test architecture

1. Extract appropriate Files behaviour into subsystem tests.
2. Reduce new `FileManagerTestAccess` dependencies.
3. Separate unrelated responsibilities in the tab and settings tests.
4. Consolidate repeated fixture infrastructure.
5. Replace global testing hooks where existing dependencies provide a suitable alternative.
6. Relax incidental UI assertions while preserving interaction and accessibility regressions.

**Expected benefit:** Fewer unrelated failures during refactoring and lower incremental compilation costs.

## Phase 5 — Improve determinism and coverage

1. Remove unnecessary fixed sleeps.
2. Introduce controlled asynchronous readiness where needed.
3. Add directory-monitor and network-refresh regressions.
4. Verify that new cases run under the intended Meson selection and detect the target failure where practical.

**Expected benefit:** More trustworthy failures and clearer evidence of actual regressions.

## Phase 6 — Track performance and reliability

1. Use the baseline captured before each optimisation to compare equivalent incremental builds, analysis invocations and warm test runs.
2. Record repeated failures, timeouts and skipped cases separately from successful runs.
3. Sample subsequent agent-written changes for duplicated coverage, unnecessary production access and missing registrations. Update the guidance only when evidence warrants it and the maintainer approves.

**Expected benefit:** Maintainers can assess whether the changes reduce work while preserving important regressions. Test count alone cannot answer that question.

---

# 11. Overall conclusion

| Area | Files | Lib | Shell |
|---|---|---|---|
| Test-writing guidance | Subsystem rules, shared criteria incomplete | Independent suite, shared criteria incomplete | Isolation rules, shared criteria incomplete |
| Behavioural coverage | Strong | Strong | Substantial, with registration gaps |
| Test independence | Needs attention | Good | Generally good |
| Isolation | Strong | Mixed | Inconsistent |
| Compilation efficiency | Needs attention | Good | Good production reuse |
| UI test flexibility | Needs attention | Moderate | Moderate |
| Targeted test support | Good | Good | Good |
| Targeted test discoverability | Limited | Limited | Limited |
| Validation efficiency | Needs improvement | Needs improvement | Needs improvement |

**Nythera Files would benefit most from architectural improvements to its tests. NytheraLib would benefit most from greater determinism and narrower testing interfaces. Nythera Shell needs a registration and isolation review before expanding the suite further.**

**Start with the shared test-writing standard.** Since agents usually write tests as part of feature work, a consistent decision about what to protect can prevent recurring maintenance costs across all three projects. Use the same criteria to recover valuable Shell cases, reduce Files coupling and improve Lib determinism.

Keep the existing proportionate validation policy. The new guidance should help agents decide when to add coverage, when to reuse it and when an old assertion can safely change. Registration checks and measured build improvements should support those decisions.

---

**Historical status:** The investigation above was read-only. See the [decision summary](#decision-summary) and [technical follow-up](#accepted-technical-follow-up) for implementation, validation and publication status.

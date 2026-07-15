# Work Progress

## 2026-07-15 - MemBridge v2 knowledge reconciliation

### Current progress
MemBridge v2 split-process sources, tests, build helper, and README exist under `tools/membridge/v2/`. The recovered handoff reports static-only validation and explicitly excludes compilation or device operations. Repository inspection confirms the files are present, the worktree contains pre-existing tracked and untracked changes, and no prior progress record exists; prior test claims that cannot be reproduced without compilation remain unverified in this task.

### Objective
Reconcile MemBridge v2 documentation, project rules, and durable agent knowledge with the current source tree so a fresh conversation can resume accurately.

### Scope
Documentation and safe, reversible rule fixes only. Review the root and MemBridge Markdown files, project/global agent rules, and Codex memory references. Excludes source changes, compilation, binary execution, WSL, ADB, USB/NCM mode changes, deployment, and kernel work.

### Acceptance criteria
- Relevant project documentation matches the observed v2 source and clearly labels uncompiled or device-dependent claims.
- Rules are audited against repository practice without creating duplicate or historical rule narratives.
- Codex memory is inspected without editing generated memory files; any durable note follows the supported ad-hoc path.
- Markdown/static hygiene checks pass, and remaining operational gaps are explicit.

### Status
Completed

### Current step
Documentation, rule, memory, artifact, and source consistency reconciliation is complete.

### Next action
After explicit user authorization, compile the v2 user-space binaries and tests without changing USB mode; otherwise no action is pending for this documentation task.

### Changed state
- `docs/work-progress.md` created as the canonical recovery record.
- `README.md` now distinguishes the last evidenced device baseline from unverified current device state and routes to current MemBridge documentation.
- `docs/K80P-内核开发手册.md` and `docs/K80P-性能优化记录.md` now separate current evidence from dated stage4/stage7 snapshots.
- `tools/membridge/README.md`, `tools/membridge/tlsproxy/README.md`, and `tools/membridge/v2/README.md` now agree on diagnostic-build, old-daemon, v2, and test-coverage boundaries.
- `build/boot-images/SHA256SUMS.txt` has the dead relative path corrected and the validated stage9 baseline added.
- Global/project agent rules and Codex generated memory were not changed; no duplicate project rule or ad-hoc memory note was created.

### Checkpoints
- 08:59 - Reconstructed the interrupted task from the handoff, `git status`, file inventory, and v2 timestamps. Confirmed no prior work brief and no compilation/device activity in this recovery; next action is the full documentation and rule audit.
- 08:59 - Initial PowerShell line measurement undercounted blank lines; byte counts remained valid. Next action was to rerun with `System.IO.File.ReadAllLines` before relying on the result.
- 09:03 - Corrected size audit: global Codex `AGENTS.md` is 7 lines/1,096 bytes; generated `MEMORY.md` is 540 lines/54,817 bytes, above the neat-freak reference limit, and must not be edited directly. No v2 memory note will be added because the project README is the authoritative source and a note would duplicate transitional state. Next action is the final source/document cross-check.
- 09:06 - Completed the audit. Confirmed the v2 README mostly matches source, the 2026-07-14 stage9 image and hash match repository evidence, old stage4/stage7 "current" claims are stale, the TLS build chronology contains superseded states, and one checksum path is dead. Next action is a documentation-only reconciliation plus two checksum manifest entries.
- 09:12 - Applied the documentation-only reconciliation and checksum manifest repair; no source, build, WSL, ADB, USB, or device state changed. Next action is static verification and final diff review.
- 09:15 - Static verification passed: relative links, whitespace, stale/relative wording, checksum paths, changed hashes, PowerShell parsing, and v2 protocol-size documentation all matched. Confirmed no v2 output directory and that the NCM script still selects the old daemon. Next action is to close this task with operational gaps explicit.

### Outcome
Current project documentation now distinguishes dated evidence from live device state, records the validated stage9 development baseline, and consistently describes the old daemon, non-flashable session-gate diagnostic build, and uncompiled v2 boundary. The checksum manifest's dead path and key missing baseline entry are repaired. The generated Codex memory remained untouched because it is machine-owned and contains no indexed v2 fact.

### Verification
- `git diff --check`: passed; only Git's existing LF-to-CRLF warning was emitted.
- Relative Markdown link audit across the root, `docs/`, and `tools/membridge/`: passed.
- Trailing-whitespace and stale/relative-time phrase scans: passed.
- Every checksum manifest target resolves; both changed SHA-256 entries match their files.
- `tools/membridge/v2/build.ps1` PowerShell AST parse: passed without executing it.
- V2 README sizes match the 32/80/24-byte source constants; `build/tools/membridge-v2` does not exist.

### Remaining issues
V2 remains uncompiled and undeployed; its process tests do not yet cover the complete successful worker `fork + execveat` path or a child that actually starts with the wrong UID/GID. Dedicated AID/init/ueventd/SELinux integration, a formal flashable session-gate kernel, the real Android NCM interface name, and current device boot state remain unverified. The checksum manifest is intentionally non-exhaustive. Most project docs and `tools/` are still untracked by Git, so they are not protected by repository history until intentionally added and committed.

## 2026-07-15 - MemBridge v2 Windows NDK build

### Current progress
The v2 source and build helper are documented but have never been compiled. Read-only preflight confirms Android NDK r27b Clang 18.0.2 targets `aarch64-unknown-linux-android35`, the LLVM inspection tools exist, and `build/tools/membridge-v2` does not yet exist. The build is sequential and small; no device or Linux runtime is required to produce the artifacts.

### Objective
Cross-compile the production worker/gateway and all v2 test binaries, fix compile-time defects within the v2 boundary if necessary, and verify the resulting artifacts without executing them.

### Scope
`tools/membridge/v2/`, `build/tools/membridge-v2/`, the relevant MemBridge README status, and this work brief. Excludes WSL, ADB, USB/NCM changes, deployment, Android test execution, Go/TLS proxy builds, and all kernel work.

### Acceptance criteria
- `tools/membridge/v2/build.ps1 -BuildTests` exits successfully with warnings treated as errors.
- Six expected AArch64 ELF artifacts exist and have recorded SHA-256 values.
- ELF inspection finds no dynamic interpreter or `NEEDED` library and no executable stack request.
- Documentation states exactly what was compiled and what remains unexecuted.

### Status
Completed

### Current step
The hardened v2 build, host-side verification, and documentation synchronization are complete.

### Next action
After explicit authorization for ADB and Android execution, install only the test artifacts into the trusted test directory and run unit/process tests without changing USB mode.

### Changed state
- `docs/work-progress.md` appended with this build-stage entry.
- `build/tools/membridge-v2/` created with six compiled Android arm64 binaries.
- `tools/membridge/v2/build.ps1` now uses static PIE, a 16 KiB maximum page size, and an explicit non-executable stack linker requirement.
- The build helper now removes only its seven known file outputs before compiling and writes `SHA256SUMS.txt` after a complete successful build.
- `tools/membridge/v2/membridge_v2_common.c` now initializes syscall output buffers, peer credentials, and clock values before use.
- `tools/membridge/v2/membridge_worker.c` and `membridge_gateway.c` explicitly reject missing required paths before string/path operations.
- `tools/membridge/v2/membridge_v2_process_tests.c` initializes gateway process handles before each test launch.
- `README.md`, `tools/membridge/README.md`, `tools/membridge/tlsproxy/README.md`, and `tools/membridge/v2/README.md` now state compiled-but-unexecuted status and the production allowlist.

### Checkpoints
- 16:29 - Confirmed NDK r27b Clang 18.0.2/API 35 and LLVM inspection tools, about 234 GiB free on D:, about 1.83 GiB free physical memory, and no pre-existing v2 output directory. Next action is the sequential six-binary build.
- 16:30 - `tools/membridge/v2/build.ps1 -BuildTests` exited `0` under `-Wall -Wextra -Werror` and produced six binaries. SHA-256: worker `986A708E...8988D`, gateway `CB2308CF...52D31`, worker_test `AF714D03...0FEE0`, gateway_test `BBCEFC15...58102`, unit tests `67791A68...3846`, process tests `C00A28D7...776B`. No source fix was required; next action is non-executing ELF inspection.
- 16:34 - LLVM inspection confirmed AArch64, no interpreter/needed libraries, RELRO, non-executable stack, no W+E LOAD, and no strong undefined symbols, but found `ET_EXEC` without PIE ASLR and mixed 4/16 KiB LOAD alignment. Updated linker flags to `-static-pie`, 16 KiB max page size, and `noexecstack`; next action is a full replacement rebuild and repeated inspection.
- 16:45 - Hardened rebuild exited `0`; all six outputs are AArch64 `ET_DYN/PIE`, all LOAD alignments are at least `0x4000`, and checks passed for interpreter/dependencies, RELRO, BIND_NOW, stack/LOAD permissions, executable entry, expected static-PIE boundary symbols, objdump recognition, and production/test CLI separation. Found that a failed or production-only rebuild could leave stale known outputs, so the helper now clears only its allowlisted files and writes a manifest; next action is to exercise both build modes.
- 16:48 - Production-only mode removed every test artifact and wrote a valid two-entry manifest; two consecutive full builds then produced identical six-entry manifests. Clang analyzer reported five uninitialized-value paths because it cannot prove that successful `recvmsg`, `read`, `getsockopt`, and `clock_gettime` calls populate outputs. Added deterministic zero initialization at those syscall boundaries; next action is rebuild plus full analyzer rerun.
- 16:54 - Full Clang analyzer passed all eight production/testing translation-unit cases with zero warnings. Two final full builds produced identical manifests. Final ELF checks passed for AArch64 PIE identity, 16 KiB LOAD alignment, interpreter/dependency absence, RELRO/BIND_NOW, stack/LOAD permissions, executable entry, expected static-PIE boundary symbols, objdump recognition, manifest integrity, and production/test CLI separation. Next action is documentation synchronization and final hygiene checks.
- 16:57 - Updated all current MemBridge status documents, repaired the final ambiguous NCM/v2 wording, and passed PowerShell AST, Markdown link, whitespace, stale-status, manifest-hash, and six-file ELF identity checks. No ARM64 binary, WSL, ADB, USB, or device operation was executed; this build task is complete.

### Outcome
Android NDK r27b/API 35 now builds two production and four test artifacts as reproducible AArch64 static PIE executables. The build helper prevents known stale outputs and emits a verified manifest. Host analysis led to deterministic initialization at syscall boundaries and explicit required-path checks; all analyzer cases are clean. Documentation accurately separates successful compilation from pending Android runtime tests.

Superseded later on 2026-07-15: Android execution proved these static PIE artifacts crash before `main` because the NDK does not support this runtime form. The runtime-test entry below records their replacement with reproducible dynamic PIE artifacts; this paragraph and the static hashes remain only as stage history.

### Verification
- `build.ps1 -BuildTests`: repeated exit `0` with `-Wall -Wextra -Werror`; two final manifests were byte-identical.
- Final SHA-256: worker `21c81dc28b5648a2051ea58c8ef4498fa4a8e3562fc574f68ecc020f49ed9e0b`; gateway `537f0438a20230c548efda767df347ce6edf7c781026b2b0cf78e043be786adc`; worker test `a7ee4e9d12e8683f96f9c18017d9c11dec35528175109977a555ed0feeb0a1d1`; gateway test `47e04a22076811d99457a2a4d1c37bbf0a4ff70fcf2c4f29b646e813757a8d9e`; unit tests `871422c15a366da78528283ca9184b8f097daa580c6948e3c4f446d539820f90`; process tests `1d47ee80f2c1762ea1c439fd81eefed41406cd76e24e3d512d410bdffc1cbd8e`.
- ELF: all six are AArch64 `ET_DYN/PIE`, minimum LOAD alignment `0x4000`, no interpreter/needed library, RELRO+BIND_NOW, NX stack, no W+E LOAD, and executable entry in an R+E segment.
- Clang static analyzer: zero warnings across eight production/testing translation-unit cases.
- Production-only mode removed test outputs; test-only CLI literals are absent from production and present in testing binaries.
- `SHA256SUMS.txt`, PowerShell AST, Markdown links, trailing whitespace, status wording, and `git diff --check`: passed.

### Remaining issues
Unit/process tests have not run because these are Android arm64 binaries and this task did not authorize ADB or deployment. The existing process-test source still lacks the full successful worker `fork + execveat` path and a child that truly starts with the wrong UID/GID. Artifacts retain debug sections for test diagnosis; a formal deployment package must strip or split debug data and allowlist only `membridge_worker` and `membridge_gateway`. Dedicated AID/init/ueventd/SELinux integration and v2 TLS/NCM wiring remain unfinished.

## 2026-07-15 - MemBridge v2 Android runtime tests

### Current progress
This task resumes from the completed Windows NDK build. Read-only recovery checks confirm device `479dd1a7` is online, Android reports `arm64-v8a`, both the ADB shell and `su -c id` are root in `u:r:ksu:s0`, SELinux is enforcing, and `sys.usb.config` remains `adb`. `/data/adb/membridge` does not exist. All six local artifact hashes match `SHA256SUMS.txt`.

### Objective
Install only the four v2 test artifacts into a root-managed device directory, run the common and process isolation tests, preserve complete output and exit codes, and remove the device-side test files afterward.

### Scope
Device `479dd1a7`, `/data/adb/membridge/tests`, `/data/adb/membridge/test-runtime`, a temporary upload-only staging directory under `/data/local/tmp`, the local v2 build artifacts, relevant status documentation, and this work brief. Excludes USB mode changes, NCM startup, production worker/gateway deployment, `/dev/mem_rw`, kernel changes, WSL, and rebooting.

### Acceptance criteria
- Device-installed files match the local SHA-256 values and are root-owned in non-writable-by-group/other directories.
- `membridge_v2_tests` and `membridge_v2_process_tests` run with captured output and exact exit codes using distinct temporary UIDs.
- USB configuration remains `adb`, no v2 process remains, and all uploaded/installed test files are removed.
- Documentation distinguishes observed passes, failures, and untested production paths.

### Status
Completed

### Current step
Android runtime verification, device cleanup, static audit, and documentation reconciliation are complete.

### Next action
Design the formal Android integration: dedicated AIDs, init services, ueventd/device labels, separate SELinux domains, and an init-created `/dev/socket` runtime path before any production worker/gateway or NCM deployment.

### Changed state
- `membridge_v2_common.[ch]`, worker, gateway, and both test sources implement verified `/dev/null` stdio, exact `{0,1,2,control}` inheritance, shared `execveat` preparation, distinct credential errors, and mandatory socket cleanup checks.
- `tools/membridge/v2/build.ps1` builds supported dynamic PIE, enforces the ELF boundary, and emits an LF-only UTF-8 checksum manifest; `run-process-tests-android.sh` provides test-only ancestor-mode restoration.
- `build/tools/membridge-v2/` contains six reproducible final artifacts and `SHA256SUMS.txt`; `build/diagnostics/membridge-v2-android-runtime-20260715/` preserves failed static-PIE diagnosis and final passing outputs.
- Current README files document the tested boundary, production exclusions, and the blocked `/data/adb` runtime-socket design.
- Device-side test binaries, wrappers, traces, sockets, tokens, processes, staging paths, and `/data/adb/membridge` were removed. USB remains `adb`, SELinux remains `Enforcing`, and `/data/adb` remains mode `0700`.

### Checkpoints
- 21:37 - Recovered from the prior build record and reconciled it with Git status, the v2 README, local artifacts, and live device state. Confirmed root, arm64, enforcing SELinux, unchanged `adb` USB mode, absent target directories, and matching local hashes. Next action is controlled test deployment.
- 21:42 - Uploaded four test artifacts to a unique staging directory, verified their hashes, installed them under the root-managed test directory, and verified root ownership, modes, SELinux label `adb_data_file`, and matching installed hashes. Removed the staging files and directory; USB remains `adb`. Next action is the common unit test.
- 21:43 - The common test emitted no test text and exited `139` immediately. Crash logcat and tombstones contain no corresponding native crash, and broad kernel logs provided no focused record; Android is release 16/API 36 and device `strace` is available. Process tests remain unexecuted. Next action is one evidence-driven rerun under `strace`.
- 21:49 - `strace` confirmed `execve` succeeds, the runtime makes only its early `getpid()` call, then dies with `SIGSEGV/SEGV_MAPERR` at a null address before `main`. Clang `-###` proves `-static-pie` selects `crtbegin_dynamic.o`, whereas `-static` selects Android's `crtbegin_static.o`; ELF inspection also shows the crashing image uses the dynamic CRT entry shape. Next action is a narrow corrected-CRT diagnostic build outside the production output set.
- 21:52 - A host-only `-static -fPIE -Wl,-pie` diagnostic selected the static CRT but still produced ET_DYN with 448 `R_AARCH64_RELATIVE` relocations and no loader or self-relocator, so it was not deployed. NDK r27b's own `android.toolchain.cmake` explicitly states PIE is unsupported with static executables. The six official static PIE outputs share the same fatal class. Next action is a single static ET_EXEC common-test diagnostic.
- 21:55 - Built a static ET_EXEC common-test diagnostic with no interpreter, dynamic section, or relocations; installed hash `8febf569...99cce6` matched the host. It ran to completion with exit `0`: all common tests passed and only high-FD cleanup was skipped because the device limit is too low. This proves the v2 test logic reaches and passes `main`; next action is a supported dynamic PIE comparison to retain ASLR in the final build mode.
- 21:57 - Built and installed a supported dynamic PIE diagnostic with `/system/bin/linker64`, `libc.so`/`libdl.so`, RELRO+BIND_NOW, NX stack, and 16 KiB LOAD alignment. Installed hash `7c70d67b...106282` matched the host; the same common suite again exited `0` with only the expected high-FD skip. Dynamic PIE is selected over static ET_EXEC to retain ASLR. Next action is to harden the build helper against unsupported static PIE and rebuild all outputs.
- 22:00 - Replaced `-static-pie` with `-fPIE -pie`, added post-link ELF regression checks, and completed two full `-BuildTests` runs. Both manifests were byte-identical. New hashes: worker `e70e0568...adf61b`, gateway `d9da093a...d8cb00`, worker test `1a2ed3a0...a6d6c4`, gateway test `f025ea99...d8874d`, common tests `7c70d67b...106282`, process tests `4e839ea5...322af2`. Next action is verified device replacement.
- 22:04 - Replaced all four device test files through a verified staging path, matched all installed hashes, removed staging, and reran the official common suite: exit `0`, all tests passed, one expected high-FD skip. Process preflight found no UID 61001/61002 process, full root permitted/effective/bounding capabilities, USB still `adb`, and ancestor modes `/data/adb=0700`, `/data/adb/membridge=0700`. Removed the device-side trace so runtime is empty. Next action is the process suite under a restoration trap.
- 22:05 - Ran the process suite with UIDs 61001/61002 under a restoration trap. It exited `1`: the inherited-extra-FD and wrong-UID negatives behaved as expected, while both paths that require a successful `EXEC_READY` failed. The trap restored `/data/adb` and `/data/adb/membridge` to `0700`; no process, socket, or token remained. Next action is root-cause analysis at the pre-bootstrap FD boundary.
- 22:14 - Recovery inspection reconciled the work record with diagnostics, source, live ADB state, and two independent read-only reviews. Root cause: both launchers close descriptors 0/1/2, Android bionic recreates them as `/dev/null` during startup, and the gateway's exact-FD check then returns `-EBUSY`; the extra-FD negative therefore passed for the wrong reason. Device `479dd1a7` remains online, enforcing, USB=`adb`, with no MemBridge residue. Next action is shared null-stdio preparation/verification, launcher parity via `execveat`, and focused negative tests before rebuilding.
- 22:21 - Implemented shared preparation that unconditionally replaces stdio with a validated character device `1:3`, plus gateway verification of device identity, `O_RDWR`, non-CLOEXEC state, and an exact four-FD allowlist before and after privilege drop. Production and process-test launchers now share the `execveat` boundary; unit/process negatives cover missing, CLOEXEC, wrong-device, and extra descriptors. Source whitespace checks pass; two independent reviews are running. Next action is the full warnings-as-errors build and ELF assertions.
- 22:27 - The first rebuild, all eight Clang analyzer cases, and a byte-identical second rebuild passed. Independent review then found a process-child error-return false positive, duplicated launcher preparation, and failure-fixture cleanup weakness. Fixed all three by sharing `membridge_v2_prepare_gateway_exec_fds()` between production and tests, preserving helper return values, and removing failed fixtures; also aligned the implementation with the design by setting verified gateway stdio CLOEXEC and checking that state after privilege drop. Next action is repeat build/analyzer/reproducibility verification before any device write.
- 22:30 - Post-review build passed for all six artifacts, all eight analyzer cases passed, and a second complete build produced a byte-identical manifest. Final test hashes are worker-test `c97f6c8e...0a300`, gateway-test `a594961e...d4aa8`, common `9a40119e...af12a`, process `e6996d04...ea70a`. Device preflight found only the prior four tests under root-owned mode-0700 storage, an empty mode-0711 runtime, no MemBridge process, restored ancestor modes `0700`, enforcing SELinux, and USB=`adb`. Next action is verified test-only replacement via staging.
- 22:32 - The first staging attempt stopped before root installation because the host hash-output regex was mis-escaped; its `finally` cleanup removed the unique staging directory, and a read-back proved all device files retained their prior hashes. Repeated with a new staging path and fixed-width hash parsing: all four final artifacts matched before and after installation, are root:root mode `0700` with `adb_data_file`, and staging/temporary install names were removed. Next action is the common runtime suite with captured output and exit code.
- 22:34 - Final common suite exited `0`: all v2 common tests passed, including the new closed/wrong-device/CLOEXEC/missing/hardened stdio cases; only the pre-existing high-FD cleanup case skipped because the device rlimit is too low. Output is captured in `common-tests-stdio-fix.txt`, and USB remains `adb`. Next action is the process suite under an exit/signal restoration trap.
- 22:35 - The process binary itself exited `0` with all boundary tests passed, but nested ADB/`su -c` expansion emptied one trap variable: `/data/adb/membridge` restored to `0700` while `/data/adb` remained `0711`. Immediately restored both explicitly to their preflight value and independently confirmed `0700/0700`; no process or runtime file remained and USB stayed `adb`. Captured the wrapper failure in `process-tests-stdio-fix.txt` and created a file-based replay wrapper that refuses a non-`0700/0700` baseline and reports restored modes. Next action is one clean replay through that wrapper.
- 22:36 - Uploaded the file-based wrapper to a unique temporary path, verified its hash and Android `sh -n`, and replayed from a confirmed `0700/0700` baseline. The process suite exited `0`, including extra-FD, poisoned-stdio, wrong-UID, missing-capability, valid bootstrap/proxy INFO, and worker exec-failure paths. The wrapper reported `restored_modes=700,700`; an independent host read-back matched, runtime was empty, no process remained, USB stayed `adb`, and the wrapper was removed. Next action is allowlisted device test cleanup.
- 22:38 - Enumerated the device tree and confirmed it contained only the four allowlisted tests plus empty `tests`/`test-runtime` directories. Removed the files and directories without recursive deletion; `/data/adb/membridge` is absent, `/data/adb` remains `0700`, SELinux is enforcing, USB remains `adb`, and no staging/process residue exists. Next action was final documentation synchronization.
- 22:44 - Final independent code review found two test-quality gaps despite the clean runtime result: wrong-UID accepted a generic `-EPROTO` that could also represent a malformed packet, and ignored `unlink` errors could allow a green suite with a leftover socket. Production FD/stdio logic had no finding. Reopened implementation verification; next action is distinct credential errors and mandatory socket cleanup followed by the full build/analyzer/device cycle.
- 22:54 - Split status validation so malformed wire/nonce remains `-EPROTO` while kernel credential mismatch is `-EACCES`; updated common/process wrong-UID assertions. Added mandatory remove-plus-`lstat` absence checks for all process socket/worker-failure fixtures. Full `-Werror` build, all eight analyzer cases, and a byte-identical second build passed. Final hashes: worker `6b7527ee...d0419`, gateway `b1bd4dad...ab939`, worker-test `3f907992...65dc5`, gateway-test `99a8d27a...523c8`, common `b830192d...a711d`, process `eb488701...1f085`. Device remains at the clean post-removal baseline; next action is final test-only deployment and replay.
- 22:57 - Recreated only the root-owned test directories, installed the final four artifacts through a unique verified staging path, and matched all hashes/metadata. Final common suite exited `0` with one expected high-FD rlimit skip. Final file-wrapper process suite exited `0`, including the now-distinct wrong-credential assertion and mandatory socket absence checks; wrapper and independent read-back both reported `0700/0700`, runtime/process checks were empty, USB remained `adb`, and the temporary wrapper/staging files were removed. Next action is fixed-name test cleanup and final documentation.
- 23:02 - Recovered the interrupted closeout from this record, final diagnostics, local artifacts, and live device state. Confirmed the six-entry manifest has the final `6b7527ee...` through `eb488701...` hashes; device `479dd1a7` is online with USB=`adb`, SELinux=`Enforcing`, `/data/adb=0700`, absent `/data/adb/membridge`, and no matching process or staging residue. Next action is a non-executing Android `sh -n` check of the canonical runner followed by immediate removal and baseline recheck.
- 23:04 - Uploaded only `run-process-tests-android.sh` to a unique `/data/local/tmp` path, matched SHA-256 `83469a67...4662`, and passed Android `sh -n` without executing the script. Removed the exact temporary path and confirmed it absent; USB remains `adb`, SELinux remains `Enforcing`, `/data/adb` remains `0700`, and `/data/adb/membridge` remains absent. Next action is the final host-side static/documentation audit and record closeout.
- 23:12 - Final audit found only CRLF line endings in the generated six-line `SHA256SUMS.txt`. Changed `build.ps1` to write UTF-8 without BOM using explicit LF, normalized the existing manifest to 6 LF/0 CRLF, and revalidated all six artifact hashes without recompiling. Added a supersession note to the earlier static-PIE build entry so historical results cannot be mistaken for the current runtime form. Next action is final post-edit verification and clean device read-back.
- 23:14 - Final post-edit audit passed: 5 PowerShell AST parses, 5 Shell `sh -n` checks, 13 gofmt checks, 6 artifact hashes, 43 LF/final-newline/trailing-whitespace checks, 15 local Markdown links, and `git diff --check`. Live read-back confirmed device online, USB=`adb`, SELinux=`Enforcing`, `/data/adb=0700`, absent `/data/adb/membridge`, zero MemBridge processes, and zero matching staging paths. The runtime-test task is complete.

### Outcome
MemBridge v2 now has a reproducible Android dynamic-PIE build and an executed process-isolation test boundary. The unsupported NDK static-PIE form was diagnosed as a pre-`main` crash and removed. Gateway startup now begins with validated `/dev/null` stdio and exactly one control descriptor, rechecks the boundary after privilege drop, distinguishes malformed status packets from kernel credential mismatches, and treats socket cleanup failures as test failures. Both Android suites pass, all test-only device state is removed, and no production binary, token, `/dev/mem_rw` access, USB switch, or NCM startup occurred.

### Verification
- Two final `build.ps1 -BuildTests` runs were byte-identical under `-Wall -Wextra -Werror`; all eight Clang analyzer cases passed.
- Final manifest hashes match all six files: worker `6b7527ee...d0419`, gateway `b1bd4dad...ab939`, worker test `3f907992...65dc5`, gateway test `99a8d27a...523c8`, common `b830192d...a711d`, process `eb488701...1f085`.
- ELF inspection passed for AArch64 `ET_DYN/PIE`, `/system/bin/linker64`, `libc.so`, RELRO/BIND_NOW, NX stack, no W+E LOAD, executable entry, and at least 16 KiB LOAD alignment.
- `common-tests-final-review.txt`: exit `0`; all common tests passed, with only the device-limit high-FD case skipped.
- `process-tests-final-review.txt`: exit `0`; all process-boundary tests passed and the wrapper reported `restored_modes=700,700`.
- The canonical Android runner matched SHA-256 `83469a67...4662`, passed Android `sh -n` without execution, and was removed.
- Final static audit passed PowerShell AST, Shell syntax, gofmt, Markdown links, LF/final-newline/trailing-whitespace checks, manifest integrity, and `git diff --check`.
- Final device read-back: online, USB=`adb`, SELinux=`Enforcing`, `/data/adb=0700`, no `/data/adb/membridge`, no MemBridge process, and no matching staging path.

### Remaining issues
The process suite still does not exercise a complete successful production worker path that opens real `/dev/mem_rw`, negotiates session gate, reads the production token, and launches a gateway through a real SELinux domain transition; it also does not start a real child under the wrong UID/GID. Formal AID/init/ueventd/SELinux sources and an init-created `/dev/socket` runtime path remain absent. TLS/NCM is still blocked, the latest Go proxy was not rebuilt in this task, the real NCM interface name remains unconfirmed, and the session-gate kernel is not yet a flashable/tested build. The underlying write ioctl also remains. Most new MemBridge sources, documentation, diagnostics, and build artifacts are untracked by Git and are not protected by repository history until intentionally added and committed.

## 2026-07-15 - MemBridge v2 Android system integration v1

### Current progress
The v2 dynamic-PIE worker/gateway boundary and Android test suites pass, but production still accepts arbitrary paths under `/data/adb/membridge` and creates its own Unix socket there. Read-only recovery confirms the current device reserves vendor AIDs 2901-2917, labels `/dev/mem_rw` as generic `device`, and uses standard vendor init `socket` directives. The repository has no Android platform/vendor build tree or policy compiler.

### Objective
Make the v2 production contract compatible with a formal vendor integration: fixed immutable binaries, root-only token storage under `/data/vendor`, an init-owned `/dev/socket` listener, dedicated gateway/proxy AIDs, separate worker/gateway SELinux domains, and a narrowly labeled `/dev/mem_rw` device.

### Scope
`tools/membridge/v2/`, a new `tools/membridge/android/system/` integration package, relevant README files, build/test artifacts, test-only ADB execution, and this record. Excludes installing production files, modifying live SELinux/init/ueventd, opening `/dev/mem_rw`, starting TLS/NCM, changing USB mode, kernel work, WSL, and claiming policy compilation without an Android build tree.

### Acceptance criteria
- Production binaries require the fixed vendor/token/socket contract; legacy `/data/adb` paths remain test-only.
- Init-socket adoption validates the environment FD, Unix path, owner/mode/type/listening state, and closes or rejects malformed inputs.
- The integration package supplies internally consistent Soong, init, AID, ueventd, file-context, and least-privilege policy fragments with a static validator.
- Warnings-as-errors builds, analyzer checks, reproducibility checks, and Android common/process tests pass; device cleanup restores the prior `adb`/`Enforcing`/`0700` baseline.

### Status
Completed

### Current step
Source, integration inputs, host verification, Android test-only execution, cleanup, and documentation reconciliation are complete.

### Next action
Import the integration inputs into the matching Android device/vendor tree, resolve any Soong/init/sepolicy compile differences, build a flashable system plus session-gate kernel, and verify the real worker-to-gateway domain transition before adding the TLS proxy domain or NCM.

### Changed state
- `membridge_v2_common.[ch]` now defines the fixed vendor contract, generic listener metadata checks, init-socket adoption/activation, and worker capability reduction.
- Production worker/gateway arguments are fixed; test builds retain the trusted-root fixture CLI.
- Worker preserves the init FD only in the parent, activates it late, opens `/dev/mem_rw` read-only, and retains only `CAP_KILL | CAP_SYS_PTRACE` after gateway verification.
- Common tests now cover malformed init-socket environment/metadata/listening state, successful late activation, and real capability reduction in a forked child.
- `v2/Android.bp`, `init.membridge.rc`, and `android/system/` now provide Soong, AID, ueventd, SELinux, make-fragment, documentation, and static-validator inputs.
- Root, MemBridge, TLS proxy, and v2 README files now distinguish provided integration inputs from uncompiled/undeployed Android platform policy.

### Checkpoints
- 23:23 - Recovered from the completed runtime entry and inspected v2 argument/path/listener code, the session-gate driver, current vendor passwd/init/socket examples, `/dev/mem_rw`, and SELinux file-context layout. Confirmed production path validation and self-created socket are the immediate blockers; AIDs 2918/2919 are unused on this device but still require target-tree collision validation. Next action is the fixed-path/init-FD design and independent contract review.
- 23:38 - Finalized the design: production uses vendor AIDs 2918/2919, fixed `/vendor/bin` executables, `/data/vendor/membridge/membridge.token`, and init socket `membridge_v2`; no production path/UID CLI remains. Worker adopts a bound non-listening init FD, preserves it across sanitization but not gateway exec, and activates it only after gateway/domain, session-gate, and token checks. After fork/exec verification the root worker retains only the lifecycle/device capabilities documented by the integration package; test builds retain the legacy trusted-root fixture interface. Next action is source and negative-test implementation.
- 23:46 - Implemented the first common/worker/gateway/test pass. Production now has fixed identities/paths, init-FD ownership semantics, late `listen`, read-only device open, and post-exec capability reduction. Added negative fixtures for missing/invalid FD, wrong socket mode/path, pre-listening sockets, cleanup, and the exact retained capability set. Next action is compile/analyzer verification before integration-file work.
- 23:57 - Warnings-as-errors builds passed after the fixed-contract changes. Added the vendor integration package and its validator; the validator and production-string audit pass, proving production binaries contain the fixed vendor/data/socket/domain literals and no `/data/adb` or test-bypass strings. Security review corrected the retained worker set to exactly `CAP_KILL | CAP_SYS_PTRACE`, because cross-UID gateway termination requires `CAP_KILL` while SELinux restricts the target. ADB briefly went offline and recovered through transport reconnect without reboot or USB change. Next action is final analyzer/reproducibility verification before any test deployment.
- 23:59 - All eight production/testing Clang analyzer cases passed, and a second full build reproduced the six-entry manifest byte-for-byte. Final pre-deployment read-back: device online, USB=`adb`, SELinux=`Enforcing`, `/data/adb=0700`, no `/data/adb/membridge`, zero MemBridge processes, and zero matching staging paths. Next action is verified installation of only the four test artifacts and guarded suite execution.
- 00:04 - Installed only the four final test artifacts through a unique SHA-256-verified staging directory, then removed staging. Common suite exited `0`; init-socket adoption/activation and real `CAP_KILL | CAP_SYS_PTRACE` reduction passed, with only the existing high-FD rlimit case skipped. Process suite exited `0`; its wrapper reported `restored_modes=700,700`, independent read-back matched, runtime was empty, no MemBridge process remained, and USB stayed `adb`. Next action is fixed-name artifact/directory cleanup and final audit.
- 00:07 - Enumerated the device test tree, removed only the four allowlisted binaries and empty test directories, and confirmed `/data/adb/membridge` absent, `/data/adb=0700`, USB=`adb`, SELinux=`Enforcing`, zero MemBridge processes, and zero staging paths. Updated current documentation for the fixed production contract, new final hashes/tests, and the uncompiled vendor-policy boundary. Next action is the final static/device audit and task closeout.
- 00:11 - Final audit passed: six manifest hashes, 53 LF/final-newline/trailing-whitespace checks, six PowerShell AST parses, five Shell syntax checks, 13 gofmt checks, 19 local Markdown links, integration-validator checks, production-string exclusions, current-device AID collision scan, and `git diff --check`. Device remained at the clean baseline. No Android platform validators or matching device tree are available locally, so policy/init/Soong compilation remains an explicit external integration gate. This task is complete.

### Outcome
MemBridge v2 production now has a fixed vendor contract instead of mutable `/data/adb` paths: immutable `/vendor/bin` binaries, a root-only `/data/vendor` token, dedicated AIDs 2918/2919, vendor-prefixed worker/gateway domains, and an init-owned `/dev/socket/membridge_v2`. The worker adopts the bound socket without listening, excludes it from gateway exec inheritance, verifies the gateway transition, reduces itself to `CAP_KILL | CAP_SYS_PTRACE`, opens `/dev/mem_rw` read-only, checks session gate/token, and only then activates and passes the listener. A vendor integration package supplies Soong, disabled init service, AID, ueventd, file-context, ioctl-xperm policy, make fragments, documentation, and a static consistency validator. Test-only Android regressions passed and all device files were removed; no production binary or system policy was installed.

### Verification
- Final warnings-as-errors artifacts: worker `f2fdbfc0...0e6f56`, gateway `2d456bb5...5f7d7`, worker test `8a7796ce...d24a26`, gateway test `a5d3cd2b...1c90dd8`, common `8f344388...f77975`, process `befb1ed2...efead5`; two complete manifests were byte-identical.
- All eight production/testing Clang analyzer cases passed; ELF checks retained AArch64 dynamic PIE, linker64/libc, BIND_NOW/RELRO, NX stack, no W+E LOAD, and 16 KiB LOAD alignment.
- `common-tests-system-integration-v1.txt`: exit `0`; init-socket and exact worker-capability tests passed, with one expected high-FD rlimit skip.
- `process-tests-system-integration-v1.txt`: exit `0`; all boundary tests passed and the wrapper reported `restored_modes=700,700`.
- Static integration validator passed; production binaries contain fixed vendor/data/socket/domain literals and exclude `/data/adb` plus test-bypass strings. Current `/vendor/etc/passwd` has no UID 2918/2919 collision.
- Final hygiene passed for PowerShell AST, Shell `sh -n`, gofmt, Markdown links, LF/final newline/trailing whitespace, manifest integrity, and `git diff --check`.
- Final device state: USB=`adb`, SELinux=`Enforcing`, `/data/adb=0700`, no `/data/adb/membridge`, no MemBridge process, and no staging path.

### Remaining issues
The local environment has no matching Android device/vendor tree and no `host_init_verifier`, `checkpolicy`, `secilc`, or `bpfmt`, so the new Soong/init/SELinux fragments are internally validated inputs, not compiled policy. The real init-socket SID/FD inheritance, neverallow compatibility, executable domain transition, `/dev/mem_rw` xperm enforcement, token provisioning, session-gate startup, and production worker path remain untested. AIDs 2918/2919 are free on the current installed image but must be rechecked against target source configs. TLS proxy still lacks its vendor build/domain, the NCM script still starts the old daemon, the session-gate kernel is not flashable/tested, and the underlying write ioctl remains. Most new sources, documentation, diagnostics, and artifacts are untracked by Git until intentionally added and committed.

## 2026-07-16 - Commit MemBridge integration work

### Current progress
The MemBridge v2 Android system integration v1 task is complete and documented. Recovery inspection confirms branch `main`, no staged files, and many unrelated untracked build outputs, kernel source trees, diagnostics, and historical patches that must remain outside this commit.

### Objective
Create one local Git commit containing the completed MemBridge source, tests, Android integration inputs, associated project documentation, ignore rules, and the session-gate source patch.

### Scope
`.gitignore`, `README.md`, `docs/`, `tools/membridge/`, `build/boot-images/SHA256SUMS.txt`, and the prerequisite `patches/memrw-batch-read-20260711.patch` plus `patches/memrw-session-gate-20260715.patch`. Excludes all other `build/` content, `src/`, `common/`, `common-test/`, `pbt-test/`, other patches/packages, device changes, USB changes, compilation, pushing, and remote repository operations.

### Acceptance criteria
- Intended files pass secret/generated-artifact review and Git whitespace checks.
- The staged file list contains only the declared scope and no build binaries, tokens, private keys, logs, or unrelated source trees.
- A local commit is created with the completed work and this record is finalized in the same commit.

### Status
Completed

### Current step
The local commit, content verification, and durable record finalization are complete.

### Next action
Push the commit to `origin` only after an explicit user request; otherwise continue with the documented Android tree integration work in a separate task.

### Changed state
- `docs/work-progress.md` records the recovered Git submission task.
- NCM `up` now refuses before validation, firewall setup, or USB switching; the Android integration validator enforces the guard ordering.
- TLS documentation now records the batch-read prerequisite for the incremental session-gate patch.
- One local `main` commit with subject `feat: harden MemBridge Android integration` contains the 58 allowlisted files; unrelated untracked state remains untouched.

### Checkpoints
- 00:38 - Recovered from the completed integration record, current Git status, repository documentation, and project rules. Confirmed no staged files and identified unrelated untracked state that must not enter the commit. Next action is secret/generated-artifact and documentation consistency review of the allowlisted scope.
- 00:47 - Secret/binary, Markdown-link, formatting, rule, and scope audits completed. No real credential or binary was found, but review identified three completeness blockers: the referenced boot checksum manifest was omitted, the session-gate patch requires the batch-read patch, and NCM `up` was not actually fail-closed despite the documentation. Expanded the allowlist only for the manifest and prerequisite patch, added the patch-order note, and placed an unconditional NCM refusal before its first validation/state-changing step. Next action is focused static verification before staging.
- 00:48 - Focused verification passed: the Android integration validator, PowerShell AST parse, Android shell `sh -n`, and explicit NCM guard-order check all succeeded. The guard precedes config validation, firewall installation, and USB function switching. Next action is exact allowlist staging and cached diff inspection.
- 00:51 - Staged 58 allowlisted files. Cached review confirmed no unrelated path, binary, private key, token, or high-confidence credential; non-patch whitespace checks passed, and the real added source lines in both incremental patch files are whitespace-clean. Python client tests (5), gofmt, Android integration validation, shell syntax, and all local Markdown links passed. Next action is the local commit followed by commit-content verification and record finalization.
- 00:54 - Created and verified the local commit. Git's automatic maintenance repack exceeded the command wrapper timeout after the commit was written, but HEAD, author/subject, the 58-file tree, branch-ahead state, process list, and pack directory were all checked afterward; no maintenance process or temporary pack remained. Next action is to amend this completed record into the same commit with automatic maintenance disabled.

### Outcome
The completed MemBridge implementation and its supporting project documentation are now protected by one local Git commit. The commit also closes the pre-commit NCM safety mismatch, includes the required batch-read prerequisite before the incremental session-gate patch, and tracks the referenced boot-image checksum manifest. No remote operation, device operation, USB change, kernel build, Go build, or C compilation occurred during this submission task.

### Verification
- Cached allowlist: 58 files, limited to the declared source, documentation, checksum manifest, and two patch files.
- Secret/binary review: no real token, private key, certificate payload, high-confidence credential, NUL-containing file, or generated executable was committed.
- Whitespace: `git diff --cached --check` passed outside nested `.patch` content; both patches parsed with `git apply --numstat`, and their actual added source lines have no trailing whitespace or space-before-tab defects.
- Tests/checks: five Python client tests passed; gofmt reported no file; Android integration validation, PowerShell AST parsing, shell syntax, NCM guard ordering, and all local Markdown links passed.
- Commit verification: HEAD has the expected subject and 58-file tree, `main` is one commit ahead of `origin/main`, and no staged or unstaged change remains in the commit scope.

### Remaining issues
The commit has not been pushed. Numerous unrelated build outputs, source trees, diagnostics, packages, legacy tools, and historical patches remain untracked exactly as found. Production Android policy compilation, real domain transition, session-gate kernel/boot testing, TLS proxy domain integration, NCM hardware validation, and removal of the underlying write ioctl remain separate engineering work.

## 2026-07-16 - Publish MemBridge integration branch

### Current progress
Local commit `723c13913e65fd3ad1f50cd326f52aeeef032949` is verified on `main`, which is one commit ahead of `origin/main`. The remote has no `codex/membridge-android-integration` branch, and unrelated untracked workspace state remains outside Git.

### Objective
Publish the completed MemBridge integration commit to `origin` without pushing directly to `main`.

### Scope
Create local branch `codex/membridge-android-integration`, push it to `origin`, verify the remote branch resolves to the expected commit, and record the result. Excludes pushing `main`, creating a pull request, modifying device/USB state, builds, and staging unrelated files.

### Acceptance criteria
- The feature branch is created from the verified MemBridge commit.
- The remote branch is published and tracks `origin/codex/membridge-android-integration`.
- Remote commit verification succeeds and unrelated untracked files remain untouched.

### Status
Completed

### Current step
The feature branch publication, upstream configuration, and durable record closeout are complete.

### Next action
Create a pull request only after an explicit user request; otherwise continue Android platform integration in a separate task.

### Changed state
- Local branch `codex/membridge-android-integration` was created from the verified MemBridge commit.
- Remote branch `origin/codex/membridge-android-integration` was created and configured as the local upstream.
- `origin/main` was not modified; unrelated untracked files remain untouched.

### Checkpoints
- 01:05 - Confirmed HEAD `723c139`, `main` ahead of `origin/main` by one commit, clean tracked state, configured GitHub origin, and no local or remote branch named `codex/membridge-android-integration`. Next action is feature-branch creation followed by the first push.
- 01:06 - Created `codex/membridge-android-integration`, pushed it with upstream tracking, and verified `git ls-remote` resolved the new branch to feature commit `723c13913e65fd3ad1f50cd326f52aeeef032949`. GitHub reported the branch is available for a pull request. Next action is a documentation-only completion commit and normal fast-forward push.
- 01:07 - Committed the completion record as `f134dc6`, pushed it by fast-forward, and verified local HEAD, configured upstream, and `git ls-remote` all resolved to the same object. Next action is the final stable-status wording commit and remote equality check.

### Outcome
The MemBridge integration is published on a dedicated remote feature branch without changing `origin/main`. The existing feature commit was transferred intact and independently verified by its remote object ID. No pull request, force push, device action, build, or unrelated file staging occurred.

### Verification
- Local branch name and HEAD were checked after creation.
- `git push -u` succeeded and configured `origin/codex/membridge-android-integration` as upstream.
- `git ls-remote --heads` returned the expected feature commit ID for the new branch before this record-only follow-up.
- Tracked changes remain limited to this completion record; unrelated untracked workspace state is unchanged.

### Remaining issues
No pull request was created. The local `main` branch still contains the feature commit while `origin/main` remains unchanged; future integration should use the published feature branch or an explicitly requested pull request.

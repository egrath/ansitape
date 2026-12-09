# PROGRESS.md — ANSITAPE engineering work order

Spec: `WORKORDER.md`.  Project notes: `AGENTS.md` (decisions), `.opencode/session.txt`
(conversation log).  This file tracks work-order execution so any new session can resume.

Ground rules: strict ISO C90; POSIX allowed; no runtime deps; architecture
(`ansitape.c` / `tapedio.c` split) preserved; public-domain notice preserved;
`HAVE_MTIO`/`EBCDIC` compile-combos preserved; all work local; **never push**;
commits per logically independent change; regression + sanitizer tests after
each significant change.

## Environment facts

- macOS/clang; `/usr/bin/gcc` is clang.  No Linux, no docker, no VMS, no tape
  hardware.  Python 3 available.
- Git: master, one `initial` commit, remote `github.com/egrath/ansitape` (do not push).
- Sandbox verification of the work-order findings was done pre-implementation
  with an ASAN/UBSAN build (see Verification log below).

## Phase status

| Phase | Scope | Status |
|-------|-------|--------|
| Phase | Scope | Status |
|-------|-------|--------|
| 0  | Regression infra: tests/simhtape.py (independent parser), tests/run_tests.py, `make test`, `make test-sanitize`, expected-fail registry | DONE |
| 1  | Memory safety: 5.1 empty input, 5.2 ansi_write overflow, 5.3 allocations, 5.4 CLI validation, 5.5 secure extraction | DONE (commits 479d1e3, c285a7d, 4715b4f, 7e7b697) |
| 2  | tapedio: 6.1 result states, 6.2 metadata validation, 6.3 truncation, 6.4 error records, 6.5 spacing, 6.6 append truncation, 6.7 32-bit words, 6.8 short writes, 6.9 close status | DONE (commit d105636) |
| 3  | Records: 7.1 binary transparency, 7.2 fixed padding, 7.3 size calc, 7.4 D-format decoding, 7.5 empty records, 7.6 newlines, 7.7 EBCDIC/IBM | DONE (commit 1c85bce) |
| 4  | Labels: 8.1 asserts + identifiers, 8.2 validation, 8.3 dates, 8.4 block offset, 8.5 filenames, 8.6 HDR3 | DONE (this commit) |
| 5  | Positioning/state: 9.1 skip, 9.2 state machine, 9.3 interactive, 9.4 final marks, 9.5 multi-volume | DONE (skip via FSF, decline fix, two marks, EOV tests) |
| 6  | Error handling everywhere, exit statuses | DONE (tape_errors + status checks; tests b20/b21) |
| 7  | Physical backend (mocked/source analysis only) | DONE (MTIOCGET validation, ioctl status, shim tests; EOT/variable-block documented as limitations) |
| 8  | Raw cloning `-b mt=src dst` (only after correctness green) | DONE (commit 2316590) |
| 9  | Portability matrix + documentation | DONE (4 combos × clang; gcc-on-macOS = clang, noted) |
| —  | REPORT.md | DONE |

## Decisions (work-order specific)

- D14: extraction refuses to overwrite existing files by default; new key
  letter `-w` re-enables; documented in man page (txt regenerates via make).
- D15: raw clone syntax (as originally implemented): `-b mt=<source> <destination>`;
  superseded by D24.  destination `-` =
  stdout; physical destination requires `-w`; same dev+ino rejected.
- D16: pre-existing failures tracked as EXPECTED_FAILS in the harness; each
  fix flips to must-pass; stale entries are treated as failures so the list
  gets cleaned; empty registry at completion.
- D17 (Phase 2): tape read results: >0 = data length, 0 = tape mark,
  negative = documented enum (EOM, I/O, invalid, truncated, too-long,
  error-flagged); hard errors are diagnosed and failed explicitly.
- D18 (Phase 3): fixed format never pads the final block (ANSI/DEC practice:
  padding is a variable-format rule); blk_size must be a multiple of rec_size
  for fixed; reader serves a short final block as a short final record
  (lossless).  This supersedes the earlier tail-padding decision 10 for fixed.
- D19 (Phase 4): dates use standard "bYYDDD" with 1-based day-of-year, two-
  digit year (no invented century extension); unspecified expiration written
  as blanks; file mtime (not ctime) used; gmtime failure = explicit error.
- D20 (Phase 5): logical end-of-volume = exactly two tape marks (ISO 1001);
  superseding the preserved 1986 three-mark quirk.
- D21 (Phase 5): declined interactive extraction must still advance the tape;
  when stdin carries the tape or file data and no terminal exists, query
  fails explicitly rather than reading answers from the tape stream
  (supersedes the stdin fallback in decision 13).
- D24 (post-work-order, user request): clone syntax changed to
  `-b mt1=<source> mt2=<destination>`; `mt1=` is an alias for `mt=`;
  `mt2=` is the REQUIRED destination and only valid with `-b`;
  filename arguments with `-b` are rejected (supersedes the
  first-filename-argument form in D15).

## Verification log (independent, pre-implementation)

Reproduced with sandbox ASAN/UBSAN + plain builds (details in session.txt):
- WO 5.1 empty input: 184 MB image in 10 s (infinite `0004` records);
  rec_size stays 0 when the scan finds no newline; fgets(buf,1) succeeds
  without consuming.
- WO 5.2 heap overflow: ASAN `WRITE of size 2045 … 0 bytes after 2048-byte
  region` in ansi_write's memcpy (2044×A+LF, cc=e).
- WO 7.2: 2560-byte file, rs=512 bs=2048 cc=e → extracted 4096 bytes
  (tail padding read back as fake fixed records).
- WO 7.5: valid synthetic image with `0004`+`0009HELLO`: cc=i → 7 bytes OK;
  cc=e → 0 bytes (empty record treated as EOF, HELLO lost).
- WO 8.3: pre-2000 mtime → created field garbage (`342 00`), neighbouring
  fields corrupted.
- WO 6.6: append leaves stale bytes beyond new EOM (18 bytes in test).
- WO 5.5: tape filename `../evil.txt` written outside extraction dir, exit 0.
- WO 8.2 (stale TCB): malformed HDR2 → blk_size 0 → silent empty extraction.
- WO 9.3: decline first of two files with -xq → one.txt extracted anyway
  containing label garbage, two.txt lost, exit 0.

Verified by inspection (code paths known): WO 6.1–6.5, 6.7–6.9, 7.1, 7.3,
7.4, 7.6, 7.7 (IBM V-format is relabelling only), 8.1, 8.4 (offset never
skipped), 8.5 (code correct: HDR1 = FIRST 17 chars; comment wrong),
9.1, 9.2, 9.5, 10 (tape_space void; exit status 0 on corrupting runs),
11.1–11.4.

## Test results

- Phase 0 baseline (`make test`): 10 passed, 15 expected failures (registered
  defects), 0 unexpected failures, 0 stale registry entries.
- Phase 0 (`make test-sanitize`, ASAN+UBSAN): same result; the WO 5.2 overflow
  aborts the sanitizer build exactly as registered; no additional sanitizer
  findings.
- Expected-fail registry (tests/run_tests.py): t_wo51_empty_input,
  t_wo52_record_overflow, t_wo72_fixed_exact_multiple, t_wo72_fixed_partial,
  t_wo75_empty_record_cc_e, t_wo75_empty_record_cc_f, t_wo83_historical_date,
  t_wo66_append_truncates_stale, t_wo55_no_path_traversal,
  t_wo55_no_overwrite, t_wo82_no_stale_label_values, t_wo93_decline_advances,
  t_wo94_two_closing_marks, t_wo54_option_validation,
  t_b04_append_list_extract (append re-encodes stale encoded dates as
  timestamps → HDR1 fields shift; found BY the new harness).
- Note: `t_wo94_append_validates_seekable` passes already (BSF on a pipe
  errors before any output); the "fail before consuming input" refinement
  lands with Phase 2.
- After the 5.1/7.3 fix (`make test` and `make test-sanitize`): 13 passed,
  14 expected failures, 0 failed, 0 stale.  New baseline tests:
  t_b08b_variable_no_newline_at_all (3-byte file without any newline used
  to loop forever too — 104 MB in 5 s), t_b08c_empty_file_is_empty_tapefile
  (empty file = valid zero-block file section).
- After 5.4 (CLI validation) and 5.2 (overflow validation): 15 passed,
  12 expected failures, 0 failed, 0 stale (both flavors).  The 5.2 fix
  validates the encoded record size (prefix + data + offset) against an
  empty block in ansi_write and rejects it there; the pre-scan now counts
  newlines per carriage-control mode (cc=i strips, cc=e/f keep), so
  cc=e lines exactly filling a block are correctly rejected as too big,
  and write_file marks tape_errors for the exit status.
- After 5.5 (secure extraction): 16 passed, 11 expected failures, 0 failed,
  0 stale (both flavors).  safe_output_file() rejects absolute paths, ".."
  components, embedded control characters, trailing '/', existing files
  (O_EXCL) and symlinks (O_NOFOLLOW) on extraction; -w re-enables
  overwriting.  Baseline tests extract into a fresh out/ subdirectory
  (Case.outdir()); the path-traversal test was removed from the registry
  (passes).
- After Phase 2 (explicit result states, framing validation, error
  propagation, two-mark EOV, append truncation, skip via FSF): 20 passed,
  7 expected failures, 0 failed, 0 stale (both flavors).  Fixed along the
  way: t_wo66_append_truncates_stale (tape_truncate after append),
  t_wo82_no_stale_label_values (long/invalid record now diagnosed),
  t_wo94_two_closing_marks (ISO 1001 double mark), t_b04_append_list_extract
  (write_file resets stale expires instead of re-encoding a parsed date).
  The WO's three Phase 2 commits were collapsed into one because the
  result protocol, metadata validation and error propagation are mutually
  dependent.  tape_open grew a needs_seek argument (append refuses
  non-seekable media at open time, before any input is consumed).
- After Phase 3 (block-aware D-format parser, fixed short-tail blocks,
  binary transparency, empty records, decline fix, IBM V rejection):
  28 passed, 1 expected failure (dates), 0 failed, 0 stale across normal,
  ASAN/UBSAN and EBCDIC builds (`make test`, `make test-sanitize`,
  `make test-ebcdic`).  Flipped: t_wo72_fixed_exact_multiple,
  t_wo72_fixed_partial, t_wo75_empty_record_cc_e, t_wo75_empty_record_cc_f,
  t_wo93_decline_advances.  New baseline tests: b11 (all 256 byte values),
  b12 (record endings: NUL/LF/CR/ESC/'^'), b13 (circumflex-only text
  records), b14 (512/513/2048/2560 fixed round trips), b15 (cc=i strips
  only LF), b16 (IBM variable rejected explicitly).
- After Phase 4 (dates, label validation, block offset, filenames): the
  expected-fail registry is EMPTY.  31 passed, 0 failed, 0 stale across
  normal/ASAN/EBCDIC builds.  Fixes: ansi_date_field (bYYDDD, 1-based
  day, blank unspecified, time_t, gmtime failure handled), scan_labels
  full validation (HDR1/HDR2 required for headers; trailers parse the
  block count; all numeric fields digit-validated before assignment;
  density parsed as a digit — the append label shift), mount_tape
  direct-field parsing, 80-byte label enforcement, block offset skip on
  read, >80-char filenames rejected, header comments corrected (HDR1 =
  first 17 chars per ISO 1001).  New tests: b17 (80-char filename round
  trip), b18 (81-char name rejected).
- Note on the append path: re-encoding scanned dates into labels was a
  latent defect class; write_file now always sets fresh mtime-based
  values and scan_labels no longer stores encoded dates.
- After Phases 5+6+7 (next_volume scriptable/explicit-failure, EOV
  synthetic continuation tests, full write/close error propagation,
  MTIOCGET device validation, mtio shim for mocked device tests):
  35 passed, 0 expected failures, 0 failed across FOUR build flavors
  (normal, ASAN+UBSAN, EBCDIC, mocked-mtio via `make test-mtio`).
  New tests: b19 (EOV continuation reassembled), b19b (missing
  continuation fails), b20 (unwritable output dir), b21 (broken pipe
  fails).  Device tests: b05 now also covers the shim build where
  /dev/null must fail MTIOCGET validation.
- After Phase 8 (raw cloning, `-b mt=src dst`): 41 passed, 0 expected
  failures, 0 failed, 0 stale across all four flavors.  Tests: c01
  (image→image byte-identical), c02 (stream in and out), c03 (non-ANSI
  image with binary payload, consecutive marks, error-flagged record and
  EOM preserved verbatim), c04 (same-file rejection), c05 (malformed
  source fails, partial destination removed), c06 (physical destination
  requires -w).
- After the §14.3 SIMH container tests (b23 mismatched metadata, b24
  explicit EOM, b25 error-flagged record, b26 truncated framing, b27
  invalid zero-length error record): 46 passed, 0 expected failures,
  0 failed, 0 stale across all four build flavors.
- After the clone-syntax change (`-b mt1=src mt2=dst`, destination
  required, filenames rejected): 47 passed, 0 expected failures,
  0 failed, 0 stale across all four build flavors.  New test c07
  covers the alias, the mt2 requirement, and every rejection case.

## Git commits

- `23e35fd initial` (pre-existing)
- `f9c86af Add regression tests and sanitizer build targets`
- `479d1e3 Fix empty input handling and record size calculation`
- `c285a7d Validate command-line record and block sizes`
- `4715b4f Prevent record encoding buffer overflows`
- `7e7b697 Secure extracted filenames and output files`
- `d105636 Introduce explicit tape I/O result states and error propagation`
- `1c85bce Correct fixed-length binary record handling and variable record parsing`
- `0a6b216 Validate ANSI labels and date fields`
- `dd3e9e7 Correct ANSI file state transitions and propagate write errors`
- `2316590 Implement raw tape cloning`
- `f5e18f1 Document supported tape formats and limitations`
- `64eaa96 Add SIMH container edge case regression tests`
- (final) `Produce engineering report` — REPORT.md + bookkeeping
- `8f693dc Untrack build artifacts and add README`
- `2936e17 Document clone directions in manual and examples`
- Pushed: `23e35fd..2936e17 master -> master` on origin (user instruction;
  the work order's no-push rule was explicitly overridden for this step)

## Unresolved questions / limitations

- Linux/gcc validation still impossible on this machine — record honestly.
- Physical tape behavior: source analysis + mocked tests only; no hardware claims.
- ISO 1001 century representation: standard YYDDD has no century; do not invent one.

# REPORT.md — ANSITAPE Engineering Work Order Results

Specification: `WORKORDER.md` · Progress log: `PROGRESS.md` · Decisions:
`AGENTS.md` · Session log: `.opencode/session.txt`

## 1. Defects identified and independently verified

Every finding below was reproduced on this host (macOS, clang) before it
was corrected, using sandbox builds — an ASAN/UBSAN build for memory
defects and plain builds for behavior.

| # | Work order | Defect | Evidence |
|---|-----------|--------|----------|
| 1 | 5.1 | Empty input file → infinite loop, unbounded image growth | `touch EMPTY.TXT` → 184 MB image in 10 s |
| 2 | 5.1/7.3 | File without any newline → same infinite loop | 3-byte file → 104 MB in 5 s |
| 3 | 5.2 | Heap buffer overflow encoding an oversized record | ASAN: `WRITE of size 2045 … 0 bytes after 2048-byte region` in `ansi_write` |
| 4 | 5.4 | Malformed numeric options silently accepted (`rs=abc` etc.) | exit 0, values ignored |
| 5 | 5.4 | Conflicting function letters (`-tx`) silently resolved | last letter won, exit 0 |
| 6 | 5.5 | Path traversal: tape filename `../evil.txt` written outside the extraction directory | file appeared outside cwd, exit 0 |
| 7 | 5.5 | Existing files silently overwritten on extraction | clobber without confirmation, exit 0 |
| 8 | 6.1–6.4 | SIMH marks, EOM, truncated images and I/O errors all conflated to a single zero result | code inspection + synthetic images |
| 9 | 6.2 | Trailing metadata word skipped without validation | craft: mismatched trailing word accepted |
| 10 | 6.4 | SIMH error-flag (`0x80000000`) silently stripped; damaged data returned as valid | code inspection + synthetic record |
| 11 | 6.6 | Append leaves obsolete bytes beyond the new logical EOM (no truncation) | 18 stale bytes after append |
| 12 | 6.8 | Zero-byte write could spin the write loop forever | code inspection (now `ENOSPC`) |
| 13 | 6.9 | `tape_close()` returned nothing; the tape was never explicitly closed | code inspection |
| 14 | 7.1/7.6 | `iscntrl()` stripped any trailing control byte (not just LF); extraction inserted newlines into binary data | record ending in `\r`/`\x07` damaged |
| 15 | 7.2 | Fixed-format tail blocks padded with `^`; padding read back as fake records | 2560-byte file extracted as 4096 bytes |
| 16 | 7.2 | Fixed-format files with size not a multiple of the record size lost the final record (original) or carried padding (modernized) | 2563-byte file wrong both ways |
| 17 | 7.4 | D-format length prefix accepted non-digit garbage; records could span blocks; arbitrary digit rescans | malformed images accepted |
| 18 | 7.5 | An empty logical record (`0004`) ended extraction under cc=e/cc=f; remaining data silently lost | synthetic image: 0-byte NAME |
| 19 | 8.2 | Malformed HDR2 left `blk_size = 0` in the control block → silent empty extraction, exit 0 | synthetic malformed HDR2 |
| 20 | 8.3 | Dates: day-of-year 0-based (off by one), pre-2000 mtimes produced negative values, century hardcoded, `gmtime()` unchecked, `time_t`/`long` conflated, unspecified expiration replaced with today | `created = '342 00'` garbage for a 1990 mtime |
| 21 | 8.3 | Append re-encoded *parsed* label dates as UNIX timestamps → 7-char field → HDR1 shifted | `b04` regression: blockcount shifted |
| 22 | 8.4 | HDR2 block offset parsed but never skipped on read | offset bytes delivered as data |
| 23 | 8.5 | Header comment contradicted implementation (HDR1 = first 17 per ISO 1001; comment claimed rightmost 17) | comment wrong; code right |
| 24 | 9.3 | Declining a file in interactive extraction skipped `ansi_close()` → subsequent files read at wrong positions | `one.txt` extracted containing label garbage, second file lost, exit 0 |
| 25 | 9.3 | Query answers read from stdin even when stdin carried the tape | `-xq` with piped tape consumed tape bytes as answers |
| 26 | 9.4 | Three closing tape marks (logical EOV is exactly two) | parser output `… EOF4 MARK MARK MARK` |
| 27 | 7.7 | IBM variable (V) records only relabelled, never implemented → mislabelled tapes | code inspection |
| 28 | 6.7 | `unsigned int` assumed 32-bit for SIMH words | code inspection (now `unsigned long` + mask + compile-time width check) |
| 29 | 10 | `tape_space()` returned no status; label writes, final marks and positioning failures were unchecked; exit status 0 even for corrupting runs | traversal/date-corrupt runs exited 0 |
| 30 | 11.1 | Any character/block device accepted as a tape drive | `/dev/zero` accepted |

## 2. Corrections implemented

- **Record-size scan rewritten** (5.1/7.3): `getc`-based, `ferror`-checked,
  newline counted per carriage-control mode, unterminated final lines
  counted, empty files produce a valid zero-block file section.
- **`ansi_write()` validates before encoding** (5.2): prefix + data +
  block offset must fit an empty block; oversized records are rejected
  with a diagnostic; write results checked; counters increment only on
  success.
- **CLI validation** (5.4): `strtol`-based strict parsing for `rs=`/`bs=`
  (ranges 1–99999 / 18–99999), validated `rf=`/`cc=`/`vo=`/`mt=`,
  conflicting operations rejected, unknown keys are errors, cross-rules
  (rs ≤ bs; fixed requires blocksize % recordsize == 0) enforced before
  any tape is opened (create opens with `O_TRUNC` only after validation).
- **Secure extraction** (5.5): `safe_output_file()` rejects absolute
  paths, `..` components, trailing `/`, empty components, control
  characters; `O_EXCL` + `O_NOFOLLOW`; existing files refuse unless the
  new `-w` key letter is given; overwrite uses `O_TRUNC` (atomic).
- **Explicit tape result states** (6.1/6.3): `tape_read_block()` returns
  length / 0 = mark / `T_READ_EOM|IOERR|INVALID|TRUNC|LONG|FLAGGED`;
  every truncation class and mismatch diagnosed; `skip_bytes()` reports
  failure.
- **Framing validation** (6.2/6.4): trailing metadata word must equal the
  leading word; error-flagged records are diagnosed and fail the run by
  default; zero-length error records rejected; `0xFFFFFFFF` handled as
  EOM.
- **Positioning** (6.5/9.1): `skip_past_marks()` replaced by backend
  `T_FSF`; FSF stops after, BSF before the spaced-over mark (mtio
  convention, documented); invalid offsets, premature EOM and
  over-counting reported.
- **Append correctness** (6.6): seekability validated at open time
  (`needs_seek`) before any input is consumed; `tape_truncate()`
  (ftruncate) removes obsolete data beyond the new logical EOM;
  failures reported.
- **Portability** (6.7): 32-bit words assembled into `unsigned long`
  with masking and a compile-time width assertion.
- **Write robustness** (6.8): zero-byte writes map to `ENOSPC`; device
  writes retry only `EINTR` (never duplicate tape records).
- **Close discipline** (6.9): `tape_close()` reports status; the
  application closes the medium explicitly and folds the result into
  the exit status.
- **Binary transparency** (7.1/7.6): only `'\n'` is stripped, and only
  under `cc=i`; extraction appends newlines only under `cc=i`; all
  256 byte values round-trip losslessly under `rf=f cc=e`.
- **Fixed-format padding policy** (7.2/D18): final blocks written short;
  short final blocks served as the file's last underpadded record;
  blocksize must divide recordsize.
- **Block-aware D-format parser** (7.4/7.5): strict 4-digit prefix,
  length ≥ 4, ≤ block size and ≤ HDR2 record size, records must not
  cross block boundaries, `^` recognized only as inter-record padding
  (circumflex-only text records verified safe); empty records are valid
  in all carriage-control modes.
- **IBM variable (V) format rejected explicitly** (7.7) on read and
  write instead of silently mislabelling tapes.
- **Labels** (8.1/8.2): compile-time 80-byte assertions for all five
  label structs; `__ignored*` renamed to `ign*`; label records must be
  exactly 80 bytes; HDR1+HDR2 required (trailers validate the block
  count); every numeric field digit-validated before assignment; no
  stale control-block values.
- **Dates** (8.3/D19): standard `bYYDDD`, 1-based day, leap years via
  `gmtime`, blank unspecified expiration, `time_t` used throughout,
  `gmtime()` failure handled, mtime (not ctime) used, append no longer
  re-encodes parsed dates.
- **Block offset** (8.4): skipped at the start of every data block,
  validated against the block length.
- **Filenames** (8.5): >80-character names rejected (no silent
  truncation/collisions); comments corrected to ISO 1001 semantics.
- **Two-mark logical EOV** (9.4/D20); empty volumes get the double mark
  themselves.
- **Error handling** (10): all writes/positions/closes checked;
  `tape_errors` drives a nonzero exit status; diagnostics on stderr
  only.
- **Physical backend** (11): `MTIOCGET` validation at open (refuses
  non-tape character devices), all ioctl results checked; variable-block
  prerequisite and EOT behavior documented, not hardware-verified.
- **Raw cloning** (Phase 8/D15/D24): `-b mt1=<source> mt2=<destination>`
  (`mt1=` is an alias for `mt=`; `mt2=` is the required destination);
  verbatim
  logical record transfer; byte-identical image copies; same-inode
  rejection; `-w` required for physical destinations; failed clones
  remove self-created partial destinations.

## 3. Findings that could not be reproduced

- Work order 5.1's original mechanism description ("`fgets()` invoked
  with a buffer bound of one") required the modernized bound guard
  (`max(1, rec_size-2)`); in the 1986 original the loop manifested
  through the unguarded scan path.  The observable behavior (infinite
  growth) matched exactly.
- No other work-order finding failed reproduction.

## 4. Files modified / added

- `src/ansitape.c` — record parsing, validation, state machine, CLI,
  error propagation.
- `src/tapedio.c` / `src/tapedio.h` — result protocol, framing
  validation, truncate, clone, seek validation, MTIOCGET.
- `src/ansitape.h` — identifier fixes, corrected comments, size
  assertions, IBM V marked unsupported.
- `src/ansitape.1` — new key letters, records/newline policy, exit
  status, limitations.
- `docs/examples.txt` — updated for `-w`, `-b`, strict options.
- `Makefile` — `test`, `test-sanitize`, `test-ebcdic`, `test-mtio`
  targets.
- `tests/simhtape.py`, `tests/run_tests.py`, `tests/mtio_shim/sys/mtio.h`
  — regression infrastructure.
- `PROGRESS.md`, `REPORT.md`, `AGENTS.md`, `.opencode/session.txt` —
  bookkeeping.

## 5. Architecture

The ANSI-processing / tape-medium separation was preserved.  The byte-
stream record reader (`ansi_getc`) was replaced by a block-aware parser
(`ansi_read` + `ansi_next_block` + `record_error`), which centralizes
data-end/tape-mark/EOV handling in one place.  Raw cloning lives in
`tapedio.c` and bypasses the ANSI layer entirely.

## 6. Command-line changes

- New key letter `-w` (allow overwrite on extraction; required for raw
  cloning to a physical destination).
- New key letter `-b` (raw tape cloning): source via `mt1=` (an alias
  for `mt=`), destination REQUIRED via `mt2=`; filename arguments are
  rejected with `-b`.  `mt2=` outside `-b` is an error.
- Invalid options and conflicting operations are now errors (previously
  ignored/warned); `rs` > block size is now an error (previously silently
  adjusted); fixed format requires blocksize % recordsize == 0.
- Files longer than 80 characters on tape are rejected on extraction;
  >80-character host filenames are rejected on archive (previously
  silently truncated).
- IBM variable (V) record selection now fails explicitly.

## 7. Regression tests

46 tests in `tests/run_tests.py`, organized per work order §14:
text files (round trips, CRLF, missing newlines, empty files, oversized
rejection), binary files (all 256 byte values, record endings incl. NUL/
LF/CR/ESC/`^`, circumflex-only records, 512/513/2048/2560 sizes),
SIMH container (framing, mismatch, truncation classes, EOM, error
flags, invalid lengths), ANSI structure (labels, block counts, dates,
long filenames, double-mark EOV), file operations (create/list/extract/
wildcards/append/decline), streaming (pipes both directions,
stdout≡file, broken pipe, unwritable output, non-seekable append), and
cloning (image/stream/non-ANSI/self/malformed/device).  The independent
Python parser validates every generated image; ansitape never validates
its own output.

## 8. Test results

- `make test`: 46 passed, 0 expected failures, 0 failed, 0 stale.
- `make test-sanitize` (ASAN+UBSAN): identical result, no findings.
- `make test-ebcdic`: identical result.
- `make test-mtio` (mocked physical backend): identical result.
- Fourth compile combo (HAVE_MTIO+EBCDIC): builds clean, 46/46.

## 9. Compiler compatibility

- clang (Apple): all four flag combinations build with **zero warnings**
  under `-std=c89 -pedantic -O2 -g -Wall -Wextra`.
- GCC on Linux: not available on this host (no Linux/docker); the code
  is strict ISO C90 with no GNU extensions, so risk is assessed as low
  but **not claimed as verified**.
- `/usr/bin/gcc` on macOS is clang; it exercises no additional codegen.

## 10. Git commits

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
- (final: SIMH edge-case tests + report)

Nothing was pushed; no remotes were modified.

## 11. Remaining limitations (documented, not hidden)

- No automatic multi-volume WRITING (no end-of-medium detection for
  images; 1986 `eot()` policy unchanged for devices).  EOV sets are read
  transparently.
- HDR3 written as spaces; OpenVMS RMS attributes are not reconstructed.
- IBM variable (V) records unsupported (rejected, not mislabelled).
- Physical tape devices must be configured for variable-block operation
  externally; the drive must answer `MTIOCGET`.  Physical support is
  source-analysis + mock verified only.
- Raw cloning from a physical device counts two consecutive zero reads
  as logical end of tape (the ANSI convention); images are copied
  exactly.  Logical, not bit-level, preservation.
- Extraction through a symlinked *parent directory* is not prevented
  (only the final component is protected by `O_NOFOLLOW`).
- Linux/GCC builds are expected to work (strict C90, POSIX only) but
  could not be executed on this host.

## 12. Unverified assumptions

- The ANSI label date field follows ISO 1001 `bYYDDD` with a 1-based
  day; no century extension was invented (standard has none).
- The two-consecutive-tape-mark logical end-of-volume is per ISO 1001.
- Fixed-format short final blocks follow DEC/RMS practice (block size a
  multiple of record size; no `^` padding for F-format).

## 13. Deliberately deferred

- Compressed-pipeline integration tests beyond the harness scope
  (trivially covered by the streaming tests).
- A permissive recovery mode for error-flagged records (the default
  fails explicitly; recovery belongs with archiving tools, not this
  transporter).
- Bit-level physical media preservation.

## 14. Format documentation consulted

- SIMH magnetic tape representation documentation
  (opensimh.org/simdocs/simh_magtape.html) and `sim_tape.c` conventions:
  framing, marks, EOM, error flags.
- ANSI X3.27 / ISO 1001 label structure: VOL1/HDR1–4 fields, `bYYDDD`
  dates, block/record rules, logical EOV double mark.
- DEC/VMS tape practice (Guide to OpenVMS File Applications): F-format
  blocking rules, D-format `^` padding, HDR3/RMS semantics.
- Linux `st(4)` (docs.kernel.org/scsi/st.html): read/mark semantics,
  `MTIOCTOP`/`MTIOCGET`, variable-block mode.
- Original ANSITAPE man pages and source (public domain notice preserved).

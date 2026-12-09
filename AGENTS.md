# AGENTS.md — ansitape

This file is the authoritative project notes for AI agents (and humans) working
on `ansitape`.  It must be kept up to date at all times: whenever a decision is
made, a task is completed, or a relevant fact is learned, record it here.
The full conversation log lives in `.opencode/session.txt`.

**ACTIVE WORK ORDER:** `WORKORDER.md` is the engineering specification for the
current correctness/reliability effort (phases 0–9, see `PROGRESS.md` for
live status).  Where the work order conflicts with older decisions below, the
work order and the newest decision number win.

## What this is

`ansitape` is a 1986 public-domain Unix program (HQDA Army AI Center, David S.
Hayes) that creates, reads, writes, and lists **ANSI-standard labelled
magnetic tapes** (the format VAX/VMS writes by default), including an optional
IBM standard-label / EBCDIC mode.

Original source layout is preserved under `src/`:

| File             | Purpose                                              |
|------------------|------------------------------------------------------|
| `src/ansitape.c` | main program: options, ANSI label logic, file I/O    |
| `src/ansitape.h` | on-tape label record structs (VOL1, HDR1–4; all 80 bytes) |
| `src/tables.c`   | EBCDIC ⇔ ASCII tables (compiled only meaningfully with `-DEBCDIC`) |
| `src/tapedio.c`  | tape medium abstraction (added 2026, see below)      |
| `src/tapedio.h`  | its interface                                        |
| `src/ansitape.1` | man page, section 1                                  |
| `src/ansitape.5.tbl` | man page, section 5 (format description, tbl source) |
| `docs/examples.txt`  | user-facing usage examples (kept in step with behavior) |
| `Makefile`       | plain POSIX make; all artifacts go into `build/`     |

## Build

- `make` → builds `build/ansitape` plus the formatted manual-page texts
  `build/ansitape.1.txt` and `build/ansitape.5.txt` (see decision 12).
- `make docs` → rebuilds just the manual-page texts.
- `make clean` → removes `build/`.
- `make install` → installs binary + roff man pages under `PREFIX`
  (default `/usr/local`); the generated `.txt` files are not installed.
- Toolchain flags: `-std=c89 -pedantic -O2 -g -Wall -Wextra`.
- Platform: `Makefile` runs `uname -s`. On Darwin the mtio (physical tape)
  backend is **not** compiled; on other systems `-DHAVE_MTIO` enables it.
- The code itself is strict ISO C90; POSIX visibility (`fileno`, `getlogin`, …)
  is restored via feature macros (`_POSIX_C_SOURCE`) in `Makefile`, because
  `-std=c89` defines `__STRICT_ANSI__` and would otherwise hide them.
- EBCDIC support is optional: `make EBCDIC=-DEBCDIC`.

## Testing

Round-trip suite (all passing on macOS/clang, 2026-12-09; run in a scratch
dir, arguments in the order the parser expects — modifier options like
`mt=` BEFORE filenames):

    printf 'hello\nworld\nthird line\n' > a.txt
    head -200 /etc/hosts > b.txt;  printf 'appended\nfile\n' > c.txt
    head -c 10000 /dev/urandom > bin.dat
    B=build/ansitape
    $B -cv a.txt b.txt > t.tap                    # create (variable)
    $B -x mt=t.tap && cmp a.txt a.txt             # extract + compare
    $B -cv rf=f rs=512 cc=e bin.dat > f.tap       # fixed binary: cc=e!
    $B -x mt=f.tap
    $B -c mt=- a.txt b.txt | cat > p.tap          # tape to stdout
    cat p.tap | $B -t mt=-                        # tape from stdin
    cmp t.tap p.tap                               # stdout == file
    cp t.tap a3.tap; $B -rv mt=a3.tap c.txt       # append
    $B -t mt=a3.tap                               # lists 3 files
    $B -t mt=/dev/zero                            # device: clean error on macOS
    : > e0.tap; $B -t mt=e0.tap                   # "no VOL1 header record"

Notes on expectations:
- Variable format round-trips byte-exactly through image files and pipes.
- Fixed format: data bytes are always intact; if the file size is not a
  multiple of the record size, the final record comes back padded with
  the ANSI-standard `^` fill character (see decision 10).
- Binary data in fixed format requires `cc=e`; with the default `cc=i`
  (implied carriage control) the reader appends a newline to every
  record — original 1986 format semantics, preserved.
- `.tap` structure: `<len32-le> <data> [pad] <len32-le>` per record;
  `0` length words are tape marks; the image ends with the single mark
  written after the last trailer plus the closing double mark (three
  total — the 1986 program did the same).
- The modifier options (`mt=`, `rs=`, `bs=`, `vo=`, `rf=`, `cc=`) stop
  option parsing at the first non-option argument, so they must precede
  all filenames (original behavior, unchanged).

Status of Linux validation: pending — no Linux environment (or docker)
available on the 2026-12-09 machine.  The code is strict C90 with no
platform ifdefs outside tapedio.c, so risk is low; run the same suite
there.  The mtio path is unchanged 1986 logic behind `#ifdef HAVE_MTIO`.

## Coding rules

- **Strict ISO C90 everywhere** (decision below). Prototyped functions,
  declarations at block top, `/* */` comments, no C99 features
  (no `snprintf`, no `//`, no mixed declarations).
- Keep the original program's structure, function names, and label logic;
  do not gratuitously reformat.
- All tape medium access goes through `tapedio.*` — never `read`/`write`/`ioctl`
  on `tcb.fd` directly in `ansitape.c`.

## Decisions (chronological)

1. **Tape source auto-detection.** `mt=<path>`: if the opened path is a
   character/block device, use the physical (mtio) backend; otherwise treat it
   as a SIMH tape image file. No new option syntax.
2. **Physical tape support survives on Linux only**, behind `#ifdef HAVE_MTIO`
   (set by the Makefile). Never compiled on macOS (no `<sys/mtio.h>`).
3. **Default tape is stdin/stdout, tar-style.** With no `mt=`, `-t`/`-x` read
   the tape image from stdin and `-c`/`-r` write it to stdout. `mt=-` selects
   this explicitly. This composes with `-f` (data files on stdin/stdout):
   e.g. `-c -f` = data from stdin, tape to stdout; `-x -f` = tape from stdin,
   data to stdout. Append (`-r`) to a non-seekable stream (pipe) is an error,
   because it needs a backward space.
4. **Multi-volume sets with images:** `next_volume()` prompts for the pathname
   of the next tape image (read from `/dev/tty` when available, so stdin can
   carry tape data). Physical devices keep the original "mount tape and press
   return" behavior.
5. **Build system:** plain POSIX Makefile at the repo root; sources stay in
   `src/`; *all* build products go into `build/`; targets `all`, `clean`,
   `install`, plus man-page install.
6. **Strict ANSI C90 conversion.** All K&R definitions converted to ANSI
   prototypes; strict `-std=c89 -pedantic`; no C99 constructs anywhere,
   including new code.
7. **SIMH tape image format** is the file format for "tape" on disk: each
   record = 4-byte little-endian length `n`, `n` data bytes (odd lengths get
   one uncounted pad byte), then the same `n` again. `n == 0` = tape mark,
   `n == 0xFFFFFFFF` = end of medium, high bit set = error-flagged record
   (read as data, best effort). One SIMH record = one tape block.
8. **Bug fixes kept minimal but real** (all logged in session.txt): K&R→C90,
   `alloca.h`/`bcopy`/`bzero` removal, `%d`-into-`long` `sscanf` fix,
   `unix_filename` 81-into-80 overflow fix, `%17c` into 13-byte `tapesys` fix,
   HDR2 block-offset scan (`%*15c` → `%*13c`) fix, removed stray
   `block_count` debug print, `NULL` `getlogin()` fallback, safe variable-
   record `fgets` bound (`rec_size - 2`), the negative file-count guard in
   `main`.  Tape output bytes are otherwise unchanged from the 1986 program
   (including the uninitialized density field written as `0` on create and
   the triple closing tape mark — known quirks, preserved on purpose).
9. **`ansi_getc` contract fixed:** data bytes are returned as 0..255
   (unsigned) and end of file as -1.  The 1986 code signalled EOF with the
   constant 3, which collided with a legitimate data byte 0x03 and leaked
   it into extracted data.
10. **Tail blocks are padded to full blocksize on close.**  The 1986
   program wrote a short final block, which its own reader then discarded
   (silently losing the last record of fixed-format files).  With full
   blocks, extraction never loses data; the final partial fixed-format
   record is returned with standard `^` padding, variable format stays
   byte-exact.  Standards-valid, and old readers handle padded blocks.
11. **EBCDIC read conversion guarded** to positive read lengths (a read
    error used to be fed to the byte-count loop as a negative count).
12. **The default build formats the manual pages to plain text:**
    `build/ansitape.1.txt` (`GROFF_NO_SGR=1 nroff -Tascii -man | col -b`)
    and `build/ansitape.5.txt` (`GROFF_NO_SGR=1 tbl | nroff -Tascii -man |
    col -b`; the section-5 source needs tbl for its .TS tables).
    GROFF_NO_SGR=1 is required because modern groff emits ANSI SGR
    escapes for bold/italic, which `col -b` does not strip; with it,
    bold becomes backspace overstrikes that `col -b` removes, leaving
    pure ASCII.  If tbl/nroff/col are missing or fail, the raw roff
    source is copied into the .txt with a warning instead of failing
    the build — documentation tooling must never break `make` (note:
    after such a fallback the target counts as up to date until the
    roff source changes).  `make docs` rebuilds just the texts;
    `make install` does NOT install them (binary + roff man pages
    only, per user decision).
    Formatting exposed three 1986 roff-source defects, fixed:
    the SYNOPSIS used `\[`/`\]` (old troff tolerated them; modern groff
    parses them as special-character escapes and mangles the synopsis),
    `[\mt=` contained a troff colour escape `\m` swallowing the literal
    `mt`, and a dangling `.TP 6` before `.SH FILES` triggered
    "cannot call .SH while an input trap is pending".
13. **Query input source fixed while writing examples:** `yes_or_no()`
    reads answers from stdin unless stdin carries the tape (no `mt=`/`mt=-`
    with `-t`/`-x`) or file data (`-f` with `-c`/`-r`); in those cases it
    takes answers from `/dev/tty`, falling back to stdin (1986 behavior)
    when no terminal is available.  Previously, `-xq` with a piped tape
    consumed tape bytes as answers.  `docs/examples.txt` documents the
    interactive requirement.
22. **`build/` is not tracked in git** (user decision): `.gitignore`
    excludes it; the repository ships sources + docs only, artifacts are
    built locally.  The initial commit had tracked them; they were
    untracked with `git rm -r --cached build`.
23. **Concise README.md** at the repository root (user decision): what
    the tool is, quick start, build/test targets, usage summary, format
    overview, and pointers to the detailed docs — no duplication of the
    man pages.
24. **Clone syntax:** `-b mt1=<source> mt2=<destination>` (user request).
    `mt1=` is an alias for `mt=` (usable in every operation); `mt2=` is
    the REQUIRED clone destination and only valid with `-b`; filename
    arguments with `-b` are rejected with a usage error.  Supersedes the
    first-filename-argument destination form of decision 15/D15.

## Current status / task list

- [x] AGENTS.md + session log created
- [x] Strict C90 modernization of `src/` (compiles clean: `-Wall -Wextra` on clang/macOS)
- [x] `tapedio` abstraction: SIMH image backend + mtio backend behind `HAVE_MTIO`
- [x] Auto-detect, stdin/stdout default, multi-volume prompt
- [x] Makefile rework (`build/`, platform detection, `install` verified into a scratch PREFIX)
- [x] Man pages updated (`ansitape.1`, `ansitape.5.tbl` — SIMH image format documented)
- [x] Manual-page texts built by default (`build/ansitape.1.txt`, `build/ansitape.5.txt`)
- [x] `docs/examples.txt` written and every command in it verified
- [x] WORKORDER.md executed: Phases 0–9 complete, REPORT.md written;
      46/46 tests green in all four build flavors; expected-fail registry
      empty; nothing pushed
- [x] build/ untracked (.gitignore), README.md added, docs sweep, committed
      and pushed to origin (user instruction overrides the work order's
      no-push rule for this final step); origin/master = 2936e17
- [x] Full round-trip suite passing on macOS (files, pipes, append, listing, error paths)
- [ ] Validation on Linux (build + round trip) — pending, no Linux/docker on this machine

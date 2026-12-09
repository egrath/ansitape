# ansitape

`ansitape` creates, reads, lists, appends to, and clones **ANSI-labelled
magnetic tapes** — the format VAX/VMS writes by default.  It started life
in 1986 at the US Army Artificial Intelligence Center (public domain) and
has been modernized to strict ISO C90 while keeping its original
command-line interface.

Tapes live on three kinds of media, auto-detected:

- **SIMH tape image files** (`.tap`): 4-byte little-endian length framing,
  one record per tape block; byte-exact handling including tape marks,
  end-of-medium markers and error-flagged records.
- **Standard input/output**, tar style: read from stdin (`-t`/`-x`) or
  written to stdout (`-c`/`-r`) when no tape is named.
- **Physical tape devices** (mtio): compiled where `<sys/mtio.h>` exists
  (Linux/BSD; not macOS), validated via `MTIOCGET`.

## Quick start

```sh
make                    # build build/ansitape + formatted manual pages
make test               # regression suite (needs python3, test-only)
make test-sanitize      # ASAN+UBSAN build + suite
make test-ebcdic        # EBCDIC-enabled build + suite
make test-mtio          # mocked physical-tape backend + suite
make install PREFIX=/usr/local
```

## Usage

```sh
ansitape <function letters> [modifiers...] [filenames...]
```

Function letters (combined in the first argument):

- `-c` create a new tape from the named files
- `-r` append files to an existing tape
- `-x` extract files (never overwrites; `-w` allows it)
- `-t` list contents
- `-b` raw clone: `ansitape -b mt1=src.tap mt2=dst.tap` — verbatim logical
  record transfer in any direction (image, stream, device); `mt1=` is an
  alias for `mt=`; the destination is required via `mt2=`
- modifiers: `-v` verbose, `-q` query, `-f` data on stdin/stdout,
  `-w` allow overwrite, `-3` no HDR3/HDR4, `-a`/`-e`/`-i` (EBCDIC builds)

Tape modifiers as separate arguments, before filenames:
`mt=medium vo=name rs=recordsize bs=blocksize rf=f|v cc=i|f|e`.

```sh
ansitape -cv mt=backup.tap src/*.c    # create a .tap image
ansitape -t mt=backup.tap             # list
ansitape -xv mt=backup.tap            # extract here
ansitape -rv mt=backup.tap more.txt   # append
ansitape -c src/*.c | ssh host 'cat > backup.tap'   # tar-style
```

## Formats

An ANSI-labelled volume is `VOL1`, then per file `HDR1`–`HDR4` labels, a
tape mark, data blocks, a tape mark, `EOF1`–`EOF4` trailers, a tape
mark; the volume ends with two tape marks (ISO 1001).  Variable-format
(D) records are text lines with a 4-digit length prefix; fixed-format
(F) records are verbatim (use `cc=e` for binary).  The SIMH container is
described in `ansitape(5)`.

## Documentation

- `build/ansitape.1.txt`, `build/ansitape.5.txt` — formatted man pages
  (roff sources in `src/`)
- `docs/examples.txt` — worked examples
- `AGENTS.md` — engineering notes and decision log
- `PROGRESS.md` / `REPORT.md` — work-order execution record
- `.opencode/session.txt` — session log

## License

Public domain (original 1986 notice preserved in the sources).

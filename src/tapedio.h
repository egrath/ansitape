/*
 * TAPEDIO.H
 *
 * Tape medium abstraction for ansitape.
 *
 * A "tape" is one of:
 *
 *   - a physical tape device (Unix mtio interface).  This backend is
 *     compiled only where <sys/mtio.h> exists (no longer on macOS).
 *   - a SIMH-format tape image file.  Each record is stored as a 4-byte
 *     little-endian length n, the n data bytes (odd lengths are padded
 *     with one uncounted byte), and the same length n again.  A zero
 *     length word is a tape mark, 0xFFFFFFFF marks end of medium, and a
 *     length with the high bit set flags a record with a read error.
 *   - standard input or standard output (tar style, mt=- or no mt=).
 *
 * The medium type is auto-detected when the tape is opened: character
 * and block devices use the physical backend, everything else is a
 * SIMH image (or a stream, if it is standard input/output or a pipe).
 *
 * READ SEMANTICS (tape_read_block):
 *
 *   > 0   number of payload bytes placed in buf; a complete, validated
 *         record was consumed (exactly one record per call).
 *     0   tape mark; the mark was crossed, the next call reads the
 *         record after it.
 *   < 0   one of the T_READ_* result codes below.  Errors are
 *         diagnosed on stderr and counted by the caller; they are
 *         never silently mapped to data or marks.
 *
 * POSITIONING SEMANTICS (tape_space):
 *
 *   T_FSF   forward space over count tape marks, stopping on the
 *           end-of-tape side of the last mark crossed.
 *   T_BSF   backward space over count tape marks, stopping on the
 *           beginning-of-tape side of the last mark crossed (this is
 *           the mtio MTBSF convention).  Requires a seekable image.
 *   T_WEOF  write count tape marks.
 *   T_OFFL  rewind/offline (no-op for image files).
 *
 * Forward/backward spacing validate record framing while skipping and
 * report failures through the tape_space return status.
 */

/* tape_read_block result codes (negative). */
#define T_READ_EOM	(-1)	/* end of medium: explicit marker or
				 * clean end of image at a record
				 * boundary */
#define T_READ_IOERR	(-2)	/* host i/o error (errno is set) */
#define T_READ_INVALID	(-3)	/* malformed image: bad metadata word,
				 * mismatched framing, invalid length */
#define T_READ_TRUNC	(-4)	/* truncated image: EOF inside a record */
#define T_READ_LONG	(-5)	/* record longer than the buffer; the
				 * first buflen bytes are in buf */
#define T_READ_FLAGGED	(-6)	/* error-flagged record; payload is in
				 * buf but the data is unreliable */

/* Operations for tape_space(). */
#define T_WEOF		1	/* write count file marks */
#define T_FSF		2	/* forward space over count file marks */
#define T_BSF		3	/* backspace over count file marks */
#define T_OFFL		4	/* rewind/offline */

/*
 * If tape_open() fails, tape_open_err is NULL for a plain open(2)
 * failure (consult errno), or points at an explanatory message
 * otherwise.
 */
extern const char *tape_open_err;

int  tape_open(const char *path, int flags, int needs_seek);
int  tape_close(void);
int  tape_read_block(char buf[], int buflen);
int  tape_write_block(char buf[], int buflen);
int  tape_space(int op, int count);
int  tape_truncate(void);
int  tape_is_device(void);
int  tape_clone(const char *srcpath, const char *dstpath, int allow_overwrite);

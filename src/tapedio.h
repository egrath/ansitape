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
 * Read semantics follow the classic Unix tape driver: each call
 * consumes exactly one record (one tape block) and returns at most the
 * requested number of bytes, discarding any excess; crossing a tape
 * mark returns 0 once.
 */

/* Operations for tape_space(), equivalent to the mtio ioctls. */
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

int  tape_open(const char *path, int flags);
int  tape_close(void);
int  tape_read_block(char buf[], int buflen);
int  tape_write_block(char buf[], int buflen);
void tape_space(int op, int count);
int  tape_is_device(void);

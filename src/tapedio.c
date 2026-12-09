/*
 * TAPEDIO.C
 *
 * Tape medium abstraction for ansitape.  See tapedio.h for the
 * format description and semantics.
 *
 * The physical-device code path is the original 1986 logic (plain
 * read/write plus MTIOCTOP ioctls).  The SIMH image code path emulates
 * those same semantics on a plain file, so the ANSI label layer above
 * needs to know nothing about the medium.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>

#ifdef HAVE_MTIO
#include <sys/ioctl.h>
#include <sys/mtio.h>
#endif

#include "tapedio.h"

/* Which backend the open file descriptor is served by. */
#define TK_NONE		0
#define TK_STREAM	1	/* standard input/output or pipe */
#define TK_IMAGE	2	/* seekable SIMH tape image file */
#define TK_DEVICE	3	/* physical tape device (mtio) */

static int tfd = -1;		/* the open medium */
static int tkind = TK_NONE;

const char *tape_open_err = NULL;

/* ---------------------------------------------------------------- */
/* Internal helpers.						 */
/* ---------------------------------------------------------------- */

/*
 * Read exactly n bytes, retrying short reads (pipes) unless end of
 * file or error intervenes.  Returns the number of bytes read, or -1.
 */
static int read_full(char buf[], int n)
{
    int got, r;

    got = 0;
    while (got < n) {
	r = read(tfd, buf + got, n - got);
	if (r < 0) {
	    if (errno == EINTR)
		continue;
	    return -1;
	}
	if (r == 0)
	    break;
	got += r;
    }
    return got;
}

/* Write exactly n bytes, retrying short writes.  Returns n or -1. */
static int write_full(char buf[], int n)
{
    int put, r;

    put = 0;
    while (put < n) {
	r = write(tfd, buf + put, n - put);
	if (r < 0) {
	    if (errno == EINTR)
		continue;
	    return -1;
	}
	put += r;
    }
    return put;
}

/* Fetch a 4-byte little-endian length word. */
static unsigned int get_le32(unsigned char w[])
{
    return  (unsigned int) w[0] |
	   ((unsigned int) w[1] << 8) |
	   ((unsigned int) w[2] << 16) |
	   ((unsigned int) w[3] << 24);
}

/* Store a 4-byte little-endian length word. */
static void put_le32(unsigned char w[], unsigned int n)
{
    w[0] = (unsigned char) (n & 0xffu);
    w[1] = (unsigned char) ((n >> 8) & 0xffu);
    w[2] = (unsigned char) ((n >> 16) & 0xffu);
    w[3] = (unsigned char) ((n >> 24) & 0xffu);
}

/*
 * Consume n bytes of an image without keeping them.  Uses lseek when
 * the medium allows it, plain reads otherwise.
 */
static void skip_bytes(unsigned int n)
{
    char scratch[512];
    unsigned int chunk;
    int got;

    while (n > 0) {
	chunk = (n < (unsigned int) sizeof(scratch)) ? n
		     : (unsigned int) sizeof(scratch);
	got = read_full(scratch, (int) chunk);
	if (got <= 0)
	    return;
	n -= (unsigned int) got;
    }
}

/* ---------------------------------------------------------------- */
/* Physical device backend (mtio).					 */
/* ---------------------------------------------------------------- */

#ifdef HAVE_MTIO
static void device_space(int op, int count)
{
    struct mtop mt;

    switch (op) {
      case T_WEOF:
	mt.mt_op = MTWEOF;
	break;
      case T_FSF:
	mt.mt_op = MTFSF;
	break;
      case T_BSF:
	mt.mt_op = MTBSF;
	break;
      default:
	mt.mt_op = MTOFFL;
	break;
    }
    mt.mt_count = count;
    ioctl(tfd, MTIOCTOP, &mt);
}
#endif

/* ---------------------------------------------------------------- */
/* SIMH image backend.						 */
/* ---------------------------------------------------------------- */

/* Write count tape marks (zero length words). */
static void image_write_marks(int count)
{
    unsigned char w[4];
    int i;

    put_le32(w, 0u);
    for (i = 0; i < count; i++) {
	if (write_full((char *) w, 4) < 0)
	    return;
    }
}

/* Forward space over count tape marks, ending after the last one. */
static void image_forward(int count)
{
    unsigned char w[4];
    unsigned int n;
    int crossed;
    int got;

    crossed = 0;
    while (crossed < count) {
	got = read_full((char *) w, 4);
	if (got < 4)
	    return;		/* end of medium */
	n = get_le32(w);
	if (n == 0xFFFFFFFFu)
	    return;		/* end of medium marker */
	if (n == 0) {
	    crossed++;		/* now positioned after this mark */
	    continue;
	}
	if (n & 0x80000000u)
	    n &= 0x7fffffffu;
	skip_bytes(n + (n & 1u) + 4u);
    }
}

/*
 * Backspace over count tape marks, ending before the last one (the
 * beginning-of-tape side, as the mtio MTBSF ioctl does).  Only
 * possible on seekable images; the only caller is the append (-r)
 * code, which needs to reposition onto the closing double tape mark.
 */
static void image_backward(int count)
{
    unsigned char w[4];
    unsigned int n;
    off_t pos;
    int crossed;

    if (lseek(tfd, 0, SEEK_CUR) < 0) {
	fprintf(stderr,
		"ansitape: cannot backspace on a pipe; append (-r) needs a seekable SIMH tape image file\n");
	exit(EXIT_FAILURE);
    }

    crossed = 0;
    pos = lseek(tfd, 0, SEEK_CUR);
    while (crossed < count && pos > 0) {
	/* Look at the trailing length word of the previous element. */
	if (lseek(tfd, pos - 4, SEEK_SET) < 0)
	    break;
	if (read_full((char *) w, 4) < 4) {
	    pos = 0;
	    break;
	}
	n = get_le32(w);
	if (n == 0) {
	    /* The previous element is a tape mark; stop in front of it. */
	    crossed++;
	    pos -= 4;
	} else {
	    if (n & 0x80000000u)
		n &= 0x7fffffffu;
	    /* Skip back over the whole record. */
	    pos -= (off_t) (8u + n + (n & 1u));
	    if (pos < 0)
		pos = 0;
	}
    }
    lseek(tfd, pos, SEEK_SET);
}

static void image_space(int op, int count)
{
    switch (op) {
      case T_WEOF:
	image_write_marks(count);
	break;
      case T_FSF:
	image_forward(count);
	break;
      case T_BSF:
	image_backward(count);
	break;
      default:
	/* T_OFFL: rewinding an image file is a no-op. */
	break;
    }
}

/* ---------------------------------------------------------------- */
/* Interface.							      */
/* ---------------------------------------------------------------- */

/*
 * Open the tape.  path may be a physical device, a SIMH tape image
 * file, or "-" (or NULL) for standard input/output, tar style.  flags
 * are open(2) flags; O_CREAT/O_TRUNC (used when creating a new tape
 * with -c) are ignored for standard streams and never applied to
 * device nodes.
 */
int tape_open(const char *path, int flags)
{
    struct stat sb;
    int wr;

    tape_open_err = NULL;
    if (tfd >= 0)
	tape_close();

    wr = (flags & (O_WRONLY | O_RDWR)) != 0;

    if (path == NULL || strcmp(path, "-") == 0) {
	tfd = wr ? 1 : 0;	/* standard output : standard input */
	tkind = TK_STREAM;
	return tfd;
    }

    /* Decide the medium up front, so device nodes are never opened
       with O_CREAT/O_TRUNC. */
    if (stat(path, &sb) == 0 &&
	(S_ISCHR(sb.st_mode) || S_ISBLK(sb.st_mode))) {
#ifndef HAVE_MTIO
	errno = ENODEV;
	tape_open_err = "physical tape devices are not supported on this platform; use a SIMH tape image file, or mt=- for standard input/output";
	tfd = -1;
	return -1;
#else
	tkind = TK_DEVICE;
	tfd = open(path, flags & (O_RDONLY | O_WRONLY | O_RDWR));
	return tfd;
#endif
    }

    tfd = open(path, flags, 0666);
    if (tfd < 0)
	return -1;

    if (fstat(tfd, &sb) == 0 && S_ISFIFO(sb.st_mode))
	tkind = TK_STREAM;	/* e.g. a named pipe: no seeking */
    else
	tkind = TK_IMAGE;
    return tfd;
}

int tape_close(void)
{
    int 	    r = 0;

    if (tfd > 2) {		/* never close standard streams */
	if (close(tfd) != 0)
	    r = -1;
    };
    tfd = -1;
    tkind = TK_NONE;
    return r;
}

/*
 * Read one record (one tape block).  Returns the number of bytes
 * placed in buf (at most buflen, the rest of the record is discarded
 * as a real tape driver does), 0 at a tape mark or end of medium, -1
 * on error.
 */
int tape_read_block(char buf[], int buflen)
{
    unsigned char w[4];
    unsigned int n, left;
    int got;

    if (tfd < 0)
	return -1;

    if (tkind == TK_DEVICE)
	return (int) read(tfd, buf, buflen);

    got = read_full((char *) w, 4);
    if (got < 4)
	return 0;		/* end of medium (or truncated image) */

    n = get_le32(w);
    if (n == 0)
	return 0;		/* tape mark: crossed it */
    if (n == 0xFFFFFFFFu)
	return 0;		/* end of medium marker */
    if (n & 0x80000000u)
	n &= 0x7fffffffu;	/* error-flagged record: read as data */

    left = n;
    got = read_full(buf, (left < (unsigned int) buflen) ? (int) left
							: buflen);
    if (got < 0)
	return -1;
    left -= (unsigned int) got;

    /* Consume the rest of the record (if our buffer was smaller), the
       odd-length pad byte and the trailing length word. */
    skip_bytes(left + (n & 1u) + 4u);
    return got;
}

/* Write one record (one tape block).  Returns buflen or -1. */
int tape_write_block(char buf[], int buflen)
{
    unsigned char w[4];

    if (tfd < 0)
	return -1;

    if (tkind == TK_DEVICE)
	return (int) write(tfd, buf, buflen);

    put_le32(w, (unsigned int) buflen);
    if (write_full((char *) w, 4) < 0)
	return -1;
    if (write_full(buf, buflen) < 0)
	return -1;
    if (buflen & 1) {
	char pad = '\0';	/* odd-length records get one pad byte */
	if (write_full(&pad, 1) < 0)
	    return -1;
    }
    put_le32(w, (unsigned int) buflen);
    if (write_full((char *) w, 4) < 0)
	return -1;
    return buflen;
}

/* Perform a tape space operation (see the T_* definitions). */
void tape_space(int op, int count)
{
    if (tfd < 0 || count <= 0)
	return;

    switch (tkind) {
      case TK_DEVICE:
#ifdef HAVE_MTIO
	device_space(op, count);
#endif
	break;
      case TK_IMAGE:
      case TK_STREAM:
	image_space(op, count);
	break;
      default:
	break;
    }
}

/* Nonzero if the medium is a physical tape device. */
int tape_is_device(void)
{
    return tkind == TK_DEVICE;
}

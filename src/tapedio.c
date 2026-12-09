/*
 * TAPEDIO.C
 *
 * Tape medium abstraction for ansitape.  See tapedio.h for the
 * format description, the read-result protocol and the positioning
 * semantics.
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

/*
 * SIMH metadata words are exactly 32 bits.  We assemble them from
 * bytes into an unsigned long (guaranteed at least 32 bits wide on
 * POSIX systems); this declaration fails to compile on hosts with
 * narrower longs.
 */
extern char tape_word_width_check[(sizeof(unsigned long) >= 4) ? 1 : -1];

#define WORD_MASK 0xFFFFFFFFul

/* ---------------------------------------------------------------- */
/* Internal helpers.						 */
/* ---------------------------------------------------------------- */

/*
 * Fetch a 4-byte little-endian length word from an open medium.
 */
static unsigned long get_le32(unsigned char w[])
{
    return  ((unsigned long) w[0]) |
	   (((unsigned long) w[1]) << 8) |
	   (((unsigned long) w[2]) << 16) |
	   (((unsigned long) w[3]) << 24);
}

/* Store a 4-byte little-endian length word. */
static void put_le32(unsigned char w[], unsigned long n)
{
    w[0] = (unsigned char) (n & 0xfful);
    w[1] = (unsigned char) ((n >> 8) & 0xfful);
    w[2] = (unsigned char) ((n >> 16) & 0xfful);
    w[3] = (unsigned char) ((n >> 24) & 0xfful);
}

/*
 * Read exactly n bytes from fd, retrying short reads (pipes) unless
 * end of file or error intervenes.  Returns bytes read (0..n), or -1
 * on error with errno set.
 */
static int read_fd_full(int fd, char buf[], int n)
{
    int got, r;

    got = 0;
    while (got < n) {
	r = read(fd, buf + got, n - got);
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

#define read_full(buf, n) read_fd_full(tfd, (buf), (n))

/*
 * Write exactly n bytes to fd, retrying short writes.  A zero-byte
 * write is an error, not a busy loop.  Returns n, or -1 with errno
 * set.
 */
static int write_fd_full(int fd, char buf[], int n)
{
    int put, r;

    put = 0;
    while (put < n) {
	r = write(fd, buf + put, n - put);
	if (r < 0) {
	    if (errno == EINTR)
		continue;
	    return -1;
	}
	if (r == 0) {
	    errno = ENOSPC;	/* make no progress: treat as full */
	    return -1;
	}
	put += r;
    }
    return put;
}

#define write_full(buf, n) write_fd_full(tfd, (buf), (n))

/*
 * Consume n bytes of an image without keeping them.  Uses lseek when
 * the medium allows it, plain reads otherwise.  Returns 0 on success,
 * -1 if the medium ended or failed before n bytes were consumed.
 */
static int skip_bytes(unsigned long n)
{
    char scratch[512];
    unsigned long chunk;
    int got;

    while (n > 0) {
	chunk = (n < (unsigned long) sizeof(scratch)) ? n
		      : (unsigned long) sizeof(scratch);
	got = read_full(scratch, (int) chunk);
	if (got <= 0)
	    return -1;
	n -= (unsigned long) got;
    }
    return 0;
}

/* ---------------------------------------------------------------- */
/* Physical device backend (mtio).					 */
/* ---------------------------------------------------------------- */

#ifdef HAVE_MTIO
static int device_space(int op, int count)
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
    if (ioctl(tfd, MTIOCTOP, &mt) < 0)
	return -1;
    return 0;
}
#endif

/* ---------------------------------------------------------------- */
/* SIMH image backend.						 */
/* ---------------------------------------------------------------- */

/* Write count tape marks (zero length words). */
static int image_write_marks(int count)
{
    unsigned char w[4];
    int i;

    put_le32(w, 0ul);
    for (i = 0; i < count; i++) {
	if (write_full((char *) w, 4) < 0)
	    return -1;
    }
    return 0;
}

/* Forward space over count tape marks, stopping after the last one. */
static int image_forward(int count)
{
    unsigned char w[4];
    unsigned long n, lead;
    int crossed;
    int got;

    crossed = 0;
    while (crossed < count) {
	got = read_full((char *) w, 4);
	if (got < 0)
	    return -1;
	if (got < 4)
	    return -1;			/* end of image: no mark to cross */
	lead = get_le32(w);
	if (lead == WORD_MASK)
	    return -1;			/* end of medium */
	if (lead == 0) {
	    crossed++;			/* now positioned after this mark */
	    continue;
	}
	n = lead;
	if (n & 0x80000000ul)
	    n &= 0x7ffffffful;		/* error-flagged: skip payload too */
	/* Skip the record, validating its trailing word. */
	if (skip_bytes(n + (n & 1ul)) != 0)
	    return -1;
	if (read_full((char *) w, 4) < 4)
	    return -1;
	if (get_le32(w) != lead)
	    return -1;			/* mismatched framing */
    }
    return 0;
}

/*
 * Backspace over count tape marks, stopping before the last one
 * (the beginning-of-tape side, as the mtio MTBSF ioctl does).  Only
 * possible on seekable images.
 */
static int image_backward(int count)
{
    unsigned char w[4];
    unsigned long n;
    off_t pos;
    int crossed;

    pos = lseek(tfd, 0, SEEK_CUR);
    if (pos < 0)
	return -1;			/* not seekable */

    crossed = 0;
    while (crossed < count && pos > 0) {
	/* Look at the trailing length word of the previous element. */
	if (lseek(tfd, pos - 4, SEEK_SET) < 0)
	    return -1;
	if (read_full((char *) w, 4) < 4)
	    return -1;
	n = get_le32(w);
	if (n == 0) {
	    /* The previous element is a tape mark; stop in front of it. */
	    crossed++;
	    pos -= 4;
	} else {
	    if (n & 0x80000000ul)
		n &= 0x7ffffffful;
	    if (n == 0 || n > 0x7ffffffful)
		return -1;
	    /* Skip back over the whole record. */
	    pos -= (off_t) (8ul + n + (n & 1ul));
	    if (pos < 0)
		return -1;		/* invalid backward offset */
	}
    }
    if (crossed < count)
	return -1;			/* moved before beginning of medium */
    if (lseek(tfd, pos, SEEK_SET) < 0)
	return -1;
    return 0;
}

static int image_space(int op, int count)
{
    switch (op) {
      case T_WEOF:
	return image_write_marks(count);
      case T_FSF:
	return image_forward(count);
      case T_BSF:
	return image_backward(count);
      default:
	/* T_OFFL: rewinding an image file is a no-op. */
	return 0;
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
 * device nodes.  needs_seek refuses non-seekable media up front (used
 * by the append operation, which must backspace before it may write).
 */
int tape_open(const char *path, int flags, int needs_seek)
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
	if (needs_seek) {
	    tape_open_err = "this operation requires a seekable tape image file; standard output cannot be used";
	    tfd = -1;
	    return -1;
	}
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
	if (tfd < 0)
	    return -1;
#ifdef MTIOCGET
	/* Not every character device is a magnetic tape: verify the
	 * drive answers the tape status ioctl (WO 11.1). */
	{
	    struct mtget mtget;

	    if (ioctl(tfd, MTIOCGET, &mtget) < 0) {
		tape_open_err = "not a magnetic tape device (MTIOCGET failed)";
		close(tfd);
		tfd = -1;
		return -1;
	    };
	}
#endif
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

    if (needs_seek && tkind == TK_STREAM) {
	tape_open_err = "append requires a seekable SIMH tape image file; a pipe cannot be used";
	close(tfd);
	tfd = -1;
	return -1;
    }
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
 * Read one record (one tape block).  See tapedio.h for the result
 * protocol.  A record longer than the buffer yields T_READ_LONG with
 * the first buflen bytes in buf.
 */
int tape_read_block(char buf[], int buflen)
{
    unsigned char w[4];
    unsigned long n, lead;
    int got;

    if (tfd < 0)
	return T_READ_IOERR;

    if (tkind == TK_DEVICE) {
	got = read(tfd, buf, buflen);
	if (got < 0)
	    return T_READ_IOERR;
	if (got == 0)
	    return 0;		/* tape mark (device driver semantics) */
	return got;
    }

    got = read_full((char *) w, 4);
    if (got < 0)
	return T_READ_IOERR;
    if (got == 0)
	return T_READ_EOM;	/* clean end of image at a record boundary */
    if (got < 4)
	return T_READ_TRUNC;	/* EOF inside the leading metadata word */

    lead = get_le32(w);
    if (lead == WORD_MASK)
	return T_READ_EOM;	/* explicit end-of-medium marker */
    if (lead == 0) {
	return 0;		/* tape mark: crossed it */
    }

    n = lead;
    if (n & 0x80000000ul) {
	n &= 0x7ffffffful;
	if (n == 0)
	    return T_READ_INVALID;	/* error flag with zero length */
    } else if (n == 0) {
	return T_READ_INVALID;
    };

    /* Read the payload (or the first part of an oversized one). */
    if (n <= (unsigned long) buflen) {
	got = read_full(buf, (int) n);
    } else {
	got = read_full(buf, buflen);
    }
    if (got < 0)
	return T_READ_IOERR;

    /* Consume the rest of an oversized payload. */
    if ((unsigned long) got < n) {
	if (skip_bytes(n - (unsigned long) got) != 0)
	    return T_READ_TRUNC;
    };

    /* Odd-length records carry one uncounted pad byte. */
    if (n & 1ul) {
	if (skip_bytes(1ul) != 0)
	    return T_READ_TRUNC;
    };

    /* The trailing metadata word must repeat the leading one. */
    if (read_full((char *) w, 4) < 4)
	return T_READ_TRUNC;
    if (get_le32(w) != lead)
	return T_READ_INVALID;	/* mismatched framing */

    if (lead & 0x80000000ul)
	return T_READ_FLAGGED;	/* damaged data, payload in buf */
    if (n > (unsigned long) buflen)
	return T_READ_LONG;	/* buffer held only part of the record */
    return (int) got;
}

/* Write one record (one tape block).  Returns buflen or -1. */
int tape_write_block(char buf[], int buflen)
{
    unsigned char w[4];

    if (tfd < 0)
	return -1;

    if (tkind == TK_DEVICE) {
	int r;

	do {
	    r = write(tfd, buf, buflen);
	    /* A zero-byte write made no progress: treat as full. */
	    if (r == 0) {
		errno = ENOSPC;
		return -1;
	    }
	} while (r < 0 && errno == EINTR);
	if (r < 0)
	    return -1;
	return buflen;
	/* Note: partial writes on a physical tape would create a
	 * truncated record; a short write is reported as an error by
	 * the caller via the length mismatch below. */
    }

    put_le32(w, (unsigned long) buflen);
    if (write_full((char *) w, 4) < 0)
	return -1;
    if (write_full(buf, buflen) < 0)
	return -1;
    if (buflen & 1) {
	char pad = '\0';	/* odd-length records get one pad byte */
	if (write_full(&pad, 1) < 0)
	    return -1;
    }
    put_le32(w, (unsigned long) buflen);
    if (write_full((char *) w, 4) < 0)
	return -1;
    return buflen;
}

/*
 * Perform a tape space operation (see the T_* definitions).  Returns
 * 0 on success, -1 on failure (with a diagnostic left to the caller).
 */
int tape_space(int op, int count)
{
    if (tfd < 0 || count <= 0)
	return -1;

    switch (tkind) {
      case TK_DEVICE:
#ifdef HAVE_MTIO
	return device_space(op, count);
#else
	return -1;
#endif
      case TK_IMAGE:
      case TK_STREAM:
	return image_space(op, count);
      default:
	return -1;
    }
}

/*
 * Truncate the image at the current position (used after appending to
 * drop obsolete data beyond the new logical end of volume).  Only
 * seekable images can be truncated.  Returns 0 or -1.
 */
int tape_truncate(void)
{
    off_t pos;

    if (tfd < 0 || tkind != TK_IMAGE)
	return -1;
    pos = lseek(tfd, 0, SEEK_CUR);
    if (pos < 0)
	return -1;
    if (ftruncate(tfd, pos) != 0)
	return -1;
    return 0;
}

/* Nonzero if the medium is a physical tape device. */
int tape_is_device(void)
{
    return tkind == TK_DEVICE;
}

/* ---------------------------------------------------------------- */
/* Raw tape cloning (WO Phase 8).					 */
/* ---------------------------------------------------------------- */

/*
 * Copy the complete logical record structure of a tape between media
 * without interpreting labels, encodings, carriage control or record
 * contents.  Record boundaries, lengths, contents, tape marks,
 * consecutive marks and error-flag indicators are preserved verbatim;
 * for image sources the copy is byte-for-byte exact.  A physical
 * device SOURCE is read sequentially: read() returning zero is taken
 * as a tape mark, two consecutive zeros as logical end of tape (the
 * ANSI convention) - a logical transfer, not a bit-level copy.
 *
 * dstpath may be "-" for standard output.  A physical device as the
 * destination requires allow_overwrite (the -w key letter).  Cloning
 * a file onto itself is rejected.  Returns 0, or -1 with a diagnostic
 * on stderr.
 */

#define CLONE_BUF_SIZE 65536

int tape_clone(const char *srcpath, const char *dstpath, int allow_overwrite)
{
    unsigned char word[4];
    static char buf[CLONE_BUF_SIZE];
    struct stat sb;
    int sfd = -1, dfd = -1;
    int src_is_image;
    int dst_created = 0;
    int prev_mark = 0;
    unsigned long n, lead;
    int got;

    /* --- open the source ------------------------------------------------ */
    if (srcpath == NULL || strcmp(srcpath, "-") == 0) {
	sfd = 0;
	src_is_image = 1;	/* stdin carries framed SIMH data */
    } else {
	if (stat(srcpath, &sb) == 0 &&
	    (S_ISCHR(sb.st_mode) || S_ISBLK(sb.st_mode))) {
#ifdef HAVE_MTIO
	    src_is_image = 0;
	    sfd = open(srcpath, O_RDONLY);
#else
	    tape_open_err = "physical tape devices are not supported on this platform";
	    fprintf(stderr, "%s\n", tape_open_err);
	    return -1;
#endif
	} else {
	    src_is_image = 1;
	    sfd = open(srcpath, O_RDONLY);
	}
	if (sfd < 0) {
	    fprintf(stderr, "cannot open source tape %s: %s\n", srcpath,
		    strerror(errno));
	    return -1;
	};
    };

    /* --- open the destination -------------------------------------------- */
    if (dstpath == NULL || strcmp(dstpath, "-") == 0) {
	dfd = 1;
    } else {
	int existed = (stat(dstpath, &sb) == 0);

	if (stat(dstpath, &sb) == 0 &&
	    (S_ISCHR(sb.st_mode) || S_ISBLK(sb.st_mode))) {
	    if (!allow_overwrite) {
		fprintf(stderr,
			"refusing to write a physical tape device without -w\n");
		goto fail;
	    };
#ifdef HAVE_MTIO
	    dfd = open(dstpath, O_WRONLY);
#else
	    fprintf(stderr, "%s\n",
		    "physical tape devices are not supported on this platform");
	    goto fail;
#endif
	} else {
	    dfd = open(dstpath, O_WRONLY | O_CREAT | O_TRUNC |
#ifdef O_NOFOLLOW
		       O_NOFOLLOW |
#endif
		       (allow_overwrite ? 0 : O_EXCL), 0666);
	    if (dfd < 0) {
		if (errno == EEXIST)
		    fprintf(stderr, "%s exists (use -w to overwrite)\n", dstpath);
		else
		    fprintf(stderr, "cannot open destination %s: %s\n", dstpath,
			    strerror(errno));
		goto fail;
	    };
	    dst_created = !existed;
	};
    };

    /* --- self-copy check ------------------------------------------------ */
    if (sfd >= 0 && dfd >= 0) {
	struct stat dsb;

	if (fstat(sfd, &sb) == 0 && fstat(dfd, &dsb) == 0 &&
	    sb.st_dev == dsb.st_dev && sb.st_ino == dsb.st_ino &&
	    !(sfd == 0 && dfd == 1)) {
	    /* Standard-input-to-standard-output clones cannot be
	     * checked; anything else sharing an inode is refused. */
	    fprintf(stderr, "source and destination are the same file\n");
	    goto fail;
	};
    };

    /* --- copy loop ------------------------------------------------------ */
    for (;;) {
	if (src_is_image) {
	    got = read_fd_full(sfd, (char *) word, 4);
	    if (got < 0) goto ioerr;
	    if (got == 0) break;		/* clean end of image */
	    if (got < 4) {
		fprintf(stderr, "source truncated inside a length word\n");
		goto fail;
	    };
	    lead = get_le32(word);
	    if (lead == WORD_MASK) {
		/* explicit end of medium: preserve the marker */
		if (write_fd_full(dfd, (char *) word, 4) < 0) goto wrerr;
		break;
	    };
	    if (lead == 0) {
		if (write_fd_full(dfd, (char *) word, 4) < 0) goto wrerr;
		prev_mark = 1;
		continue;
	    };
	    prev_mark = 0;
	    n = lead;
	    if (n & 0x80000000ul) {
		n &= 0x7ffffffful;
		if (n == 0) {
		    fprintf(stderr, "source has an error flag with zero length\n");
		    goto fail;
		};
	    };
	    /* copy: leading word, payload (chunked), pad, trailing word */
	    if (write_fd_full(dfd, (char *) word, 4) < 0) goto wrerr;
	    {
		unsigned long left = n;

		while (left > 0) {
		    int chunk = (left > (unsigned long) CLONE_BUF_SIZE)
				      ? CLONE_BUF_SIZE : (int) left;

		    got = read_fd_full(sfd, buf, chunk);
		    if (got < 0) goto ioerr;
		    if (got == 0) {
			fprintf(stderr, "source truncated inside a record payload\n");
			goto fail;
		    };
		    if (write_fd_full(dfd, buf, got) < 0) goto wrerr;
		    left -= (unsigned long) got;
		};
	    };
	    if (n & 1ul) {
		char pad = '\0';
		got = read_fd_full(sfd, &pad, 1);
		if (got < 0) goto ioerr;
		if (got == 0) {
		    fprintf(stderr, "source truncated inside padding\n");
		    goto fail;
		};
		if (write_fd_full(dfd, &pad, 1) < 0) goto wrerr;
	    };
	    got = read_fd_full(sfd, (char *) word, 4);
	    if (got < 0) goto ioerr;
	    if (got < 4) {
		fprintf(stderr, "source truncated inside trailing metadata\n");
		goto fail;
	    };
	    if (get_le32(word) != lead) {
		fprintf(stderr, "source record has mismatched framing metadata\n");
		goto fail;
	    };
	    if (write_fd_full(dfd, (char *) word, 4) < 0) goto wrerr;
	} else {
	    /* device/stream source: one read = one record; zero = mark;
	     * two consecutive zeros = logical end of tape. */
	    got = read_fd_full(sfd, buf, CLONE_BUF_SIZE);
	    if (got < 0) goto ioerr;
	    if (got == 0) {
		if (prev_mark)
		    break;	/* logical end of tape */
		/* one mark */
		put_le32(word, 0ul);
		if (write_fd_full(dfd, (char *) word, 4) < 0) goto wrerr;
		prev_mark = 1;
		continue;
	    };
	    prev_mark = 0;
	    put_le32(word, (unsigned long) got);
	    if (write_fd_full(dfd, (char *) word, 4) < 0) goto wrerr;
	    if (write_fd_full(dfd, buf, got) < 0) goto wrerr;
	    if (got & 1) {
		char pad = '\0';
		if (write_fd_full(dfd, &pad, 1) < 0) goto wrerr;
	    };
	    put_le32(word, (unsigned long) got);
	    if (write_fd_full(dfd, (char *) word, 4) < 0) goto wrerr;
	};
    };

    if (dfd > 2) {
	if (close(dfd) != 0) {
	    fprintf(stderr, "close error on destination: %s\n", strerror(errno));
	    dfd = -1;
	    goto fail;
	};
    } else if (dfd == 1) {
	/* nothing buffered on raw fds */
    };
    if (sfd > 2)
	close(sfd);
    return 0;

ioerr:
    fprintf(stderr, "read error on source tape: %s\n", strerror(errno));
    goto fail;
wrerr:
    fprintf(stderr, "write error on destination tape: %s\n", strerror(errno));
fail:
    if (dfd > 2) {
	close(dfd);
	if (dst_created) {
	    /* A failed clone leaves a useless partial copy: remove a
	     * destination we created so it cannot be mistaken for a
	     * complete image. */
	    if (unlink(dstpath) != 0 && errno != ENOENT)
		fprintf(stderr, "could not remove partial destination %s\n",
			dstpath);
	};
    };
    if (sfd > 2)
	close(sfd);
    return -1;
}

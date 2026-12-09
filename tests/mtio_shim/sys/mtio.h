/*
 * tests/mtio_shim/sys/mtio.h
 *
 * Minimal mtio stand-in used to compile the physical-tape backend on
 * hosts that have no real <sys/mtio.h> (e.g. macOS) so its code paths
 * can be exercised with mocked device operations.  The ioctl(2) calls
 * remain REAL: against regular files and non-tape character devices
 * they fail, which is exactly the behavior the mocked tests assert.
 *
 * This shim is a TEST-ONLY artifact; it is never compiled into the
 * production binary.
 */

#ifndef MTIO_SHIM_H
#define MTIO_SHIM_H

struct mtop {
    short           mt_op;	/* operations defined below */
    int             mt_count;	/* how many of them */
};

struct mtget {
    long            mt_data;	/* opaque status (unused by ansitape) */
};

#define MTWEOF		1	/* write count file marks */
#define MTFSF		2	/* forward space over count file marks */
#define MTBSF		3	/* backspace over count file marks */
#define MTOFFL		4	/* rewind and take the drive offline */

#define MTIOCTOP	0x8841	/* arbitrary request codes; a real */
#define MTIOCGET	0x8842	/* ioctl on a non-tape fd fails */

#endif /* MTIO_SHIM_H */

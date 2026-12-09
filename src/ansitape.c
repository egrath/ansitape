/*
 * ANSITAPE.C
 *
 * This program creates, reads, writes, and takes directory listings of
 * ANSI-formatted tapes.
 *
 * This program was developed at
 *
 * HQDA Army Artificial Intelligence Center
 * Pentagon Attn: DACS-DMA
 * Washington, DC  20310-0200
 *
 * Phone: (202) 694-6900
 *
 ********************************************
 *
 * THIS PROGRAM IS IN THE PUBLIC DOMAIN
 *
 ********************************************
 *
 * Modification History:
 *
 * 28 January 1987	David S. Hayes Cleaned up for Usenet,
	and changed switch formats.

 * 6 August 1986	David S. Hayes Added -st I/O switch.

 * 28 July 1986 	David S. Hayes Changed to stream-style tape
	access, added IBM labels and EBCDIC code conversion.

 * 18 July 1986 	David S. Hayes Changed to correct problem with
	files spanning more than one block.

 * 17 June 1986 	David S. Hayes Original version.
 *
 * December 2026	Modernized: converted to strict ISO C90
	(prototypes everywhere); tape medium access moved to
	tapedio.c, which talks either to physical tape devices
	(mtio, where available) or to SIMH-format tape image files;
	the default tape is now standard input (reading) or standard
	output (writing), tar style.  See AGENTS.md for details.
 */

#define SYSID "UNIXTAPEV2.1"    /* version 2.1 patch level 0 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>

#include "ansitape.h"
#include "tapedio.h"

#define IGN ' '                 /* empty constant for hdr space fill */

#ifndef FREAD
#define FREAD  1
#define FWRITE 2
#endif

/*
 * The largest file that we will try to determine recordsize for.
 * Anything larger than this, we just use recordsize = blocksize.
 */
#define READMAX 100000


#define LIST		1
#define EXTRACT 	2
#define WRITE		3
#define CREATE		4
#define CLONE		5


#define makelower(c)	( isupper(c) ? tolower(c) : c)
#define makeupper(c)	( islower(c) ? toupper(c) : c)
#define max(a,b)	( a >= b ? a : b )
#define min(a,b)	( a < b ? a : b )

#define SAME 0


typedef unsigned char FLAG;	/* boolean values only */
#define TRUE            '\001'
#define FALSE           '\000'


#ifdef EBCDIC
void		to_ebcdic(char source[], char dest[], int count);
void		to_ascii(char source[], char dest[], int count);
#endif

char           *labels[] = {"", "HDR", "EOV", "EOF", ""};
#define TOP_OF_FILE	1
#define END_OF_TAPE	2
#define END_OF_FILE	3
#define END_OF_SET	4
#define UNKNOWN_LABEL	-1


struct ansi_vol1 vol1;
struct ansi_hdr1 hdr1;
struct ansi_hdr2 hdr2;
struct ansi_hdr3 hdr3;
struct ansi_hdr4 hdr4;

/*
 * Note: the tape filename/set/owner strings below carry one extra byte
 * for the terminator that the on-tape label fields don't have.
 */
struct tape_control_block {
    /* Stuff pertaining to the tape set. */
    FLAG	    ebcdic;
    FLAG	    ibm_format;
    int 	    reel_switch;
    char	    set_name[7];
    char	    tapesys[14];
    char	    owner[15];
    char	    vol_access;
    int 	    ansi_level;
    int 	    reel_count;

    /* Stuff pertaining to an individual volume. */
    char	    vol_name[7];
    FLAG	    mounted;
    int 	    file_count;

    /* Stuff for an individual file. */
    char	    tape_filename1[18];
    char	    tape_filename2[64];
    char	    unix_filename[82];
    int 	    blk_size;
    int 	    rec_size;
    char	    rec_format;
    char	    car_control;
    int 	    generation;
    int 	    genversion;
    char	    file_access;
    time_t	    created;
    time_t	    expires;
    int 	    density;
    int 	    blk_count;
    int 	    blk_offset;

    /* Stuff to be able to read/write on the tape. */
    int 	    fd;
    char	   *buffer;
    int 	    char_count;
    int 	    next;
    FLAG	    eof;
    FLAG	    open;
    int 	    rw_mode;
}		tcb;


int             func;           /* What we're supposed to do */
char	       *tapename = NULL;   /* "-", device, or SIMH image file */
char	       *tapename2 = NULL;  /* -b: the clone destination (mt2=) */
FLAG		verbose = FALSE,/* be wordy */
		query = FALSE,	/* ask before doing */
                no_hdr3 = FALSE,/* don't write HDR3 or HDR4 */
		ibm_format = FALSE,	/* use IBM standard label
						 * format */
		ebcdic = FALSE, /* tape should be EBCDIC */
		flag_bs = FALSE,/* blocksize was given */
		flag_rs = FALSE,/* recordsize was given */
		flag_stdio = FALSE,	/* do file i/o using stdin/out */
		flag_overwrite = FALSE;	/* -w: allow overwriting files */

char            main_set_name[6] = "UNIX";      /* file set id */
char            main_vol_name[6] = "UNIX";      /* currently-mounted
						 * volume */
char	       *username,
	       *progname;
int		main_blk_size = 2048,
		main_rec_size;
char		main_rec_format = REC_VARIABLE; /* fixed or variable */
char		main_car_control = CC_IMPLIED;	/* carriage control */

char	      **main_file_list;
int		main_file_count;
int		tape_errors = 0;	/* failed operations, for exit status */

/* One 80-byte label record, used while scanning. */
static struct {
    char		header[3];
    char		seq;
    char		data[76];
} label_record;


/*
 * Here's the code.
 */

int main(int argc, char *argv[]);
void list_volume_set(void);
void list_file(void);
void write_volume_set(void);
int write_file(char *fn);
int write_record(FILE *fp);
void read_volume_set(void);
void read_file(void);
int safe_output_file(const char *name, int overwrite, FILE **fpp);
int ansi_open(int mode);
int ansi_read(char bufp[], int bufl);
int ansi_write(char rec[], int len);
int ansi_close(void);
void next_volume(void);
void init_tape(void);
void mount_tape(void);
int scan_labels(void);
void make_labels(int type);
int write_labels(void);
int read_labels(void);
void ansi_date_field(char out[], time_t mtime);
int write_tape(char buffer[], int buflen);
int read_tape(char buffer[], int buflen);
void skip_past_marks(int count);
char *tape_display_name(void);
char *tail(char path[]);
FLAG match(char s[], char key[]);
FLAG eot(void);
int yes_or_no(void);
char *upstring(char from[], char to[], int len);
char *downstring(char from[], char to[], int len);
void fill(char area[], int size, char c);
void fillnull(char area[], char padchar, int len);
void output(char label[], char buf[], int num);
void dump_label(char label[]);


/* Parse a decimal number strictly: entire string, in range. C90 strtol. */

static int parse_number(const char *str, long lo, long hi, long *out)
{
    char 	   *end;
    long 	    v;

    errno = 0;
    v = strtol(str, &end, 10);
    if (errno != 0 || end == str || *end != '\0' || v < lo || v > hi)
	return -1;
    *out = v;
    return 0;
}


int main(int argc, char *argv[])
{
    int 	    i;
    int 	    tflags;
    int 	    func_seen = FALSE;
    int 	    opt_errors = 0;

    setbuf(stderr, NULL);	/* unbuffer error output */

    username = getlogin();
    progname = argv[0];
    if (username) {
	downstring(username, main_vol_name, 6);
	downstring(username, main_set_name, 6);
    } else {
	username = "unknown";
    }

    if (argc >= 2) {
	/* Now 1-character option names. */
	for (i = 0; argv[1][i]; i++) {
            if (argv[1][i] == '-')
		continue;	/* minus is optional on first keylist */
	    switch (argv[1][i]) {
              case 't':
		if (func_seen && func != LIST) {
		    fprintf(stderr, "conflicting operations\n");
		    opt_errors++;
		};
		func = LIST;
		func_seen = TRUE;
		break;

              case 'x':
		if (func_seen && func != EXTRACT) {
		    fprintf(stderr, "conflicting operations\n");
		    opt_errors++;
		};
		func = EXTRACT;
		func_seen = TRUE;
		break;

              case 'c':
		if (func_seen && func != CREATE) {
		    fprintf(stderr, "conflicting operations\n");
		    opt_errors++;
		};
		func = CREATE;
		func_seen = TRUE;
		break;

		/* Raw tape cloning (no label interpretation). */
              case 'b':
		if (func_seen && func != CLONE) {
		    fprintf(stderr, "conflicting operations\n");
		    opt_errors++;
		};
		func = CLONE;
		func_seen = TRUE;
		break;

              case 'r':
		if (func_seen && func != CREATE && func != WRITE) {
		    fprintf(stderr, "conflicting operations\n");
		    opt_errors++;
		};
		if (func != CREATE)
		    func = WRITE;
		func_seen = TRUE;
		break;

              case 'v':
		verbose++;
		break;

              case 'q':
		query = TRUE;
		break;

		/* Allow overwriting existing files on extraction. */
              case 'w':
		flag_overwrite = TRUE;
		break;

		/* Do file I/O to stdio instead. */
              case 'f':
		flag_stdio = TRUE;
		break;

		/*
                 * Suppress HDR3 headers for systems that can't handle
		 * them.
		 */
              case '3':
		no_hdr3 = TRUE;
		break;

		/* Tape is to be written in ASCII. */
              case 'a':
		ebcdic = FALSE;
		break;

#ifdef EBCDIC
              case 'e':
		ebcdic = TRUE;
		break;

              case 'i':
		ibm_format = TRUE;
		ebcdic = TRUE;
		break;
#endif

	      default:
                fprintf(stderr, "unknown key %c\n", argv[1][i]);
		opt_errors++;
	    };
	};
    };

    for (i = 2; i < argc; i++) {
	/* Do 2-character options */

        if (strncmp(argv[i], "cc=", 3) == SAME) {
	    if (argv[i][4] != '\0' ||
		(argv[i][3] != 'i' && argv[i][3] != 'f' && argv[i][3] != 'e')) {
		fprintf(stderr, "unknown carriage control option %s\n", argv[i]);
		opt_errors++;
	    } else {
		switch (argv[i][3]) {
		  case 'f':
		    main_car_control = CC_FORTRAN;
		    break;
		  case 'i':
		    main_car_control = CC_IMPLIED;
		    break;
		  case 'e':
		    main_car_control = CC_EMBEDDED;
		    break;
		};
	    };
	    continue;
	};

        if (strncmp(argv[i], "rs=", 3) == SAME) {
            if (strcmp(argv[i], "rs=r") == SAME) {
		main_rec_size = 0;
		main_rec_format = REC_VARIABLE;
	    } else {
		long 	    v;

		if (parse_number(&argv[i][3], 1, 99999, &v) != 0) {
		    fprintf(stderr, "invalid record size: %s\n", argv[i]);
		    opt_errors++;
		} else {
		    main_rec_size = (int) v;
		    flag_rs = TRUE;
		    main_rec_format = REC_FIXED;
		};
	    };
	    continue;
	};

        if (strncmp(argv[i], "bs=", 3) == SAME) {
	    long 	    v;

	    if (parse_number(&argv[i][3], 18, 99999, &v) != 0) {
		fprintf(stderr, "invalid block size: %s (18..99999)\n", argv[i]);
		opt_errors++;
	    } else {
		main_blk_size = (int) v;
		flag_bs = TRUE;
	    };
	    continue;
	};

        if (strncmp(argv[i], "vo=", 3) == SAME) {
	    if (argv[i][3] == '\0' || strlen(&argv[i][3]) > 6) {
		fprintf(stderr, "invalid volume name: %s (1..6 characters)\n",
			argv[i]);
		opt_errors++;
	    } else {
		downstring(&argv[i][3], main_set_name, 6);
		downstring(&argv[i][3], main_vol_name, 6);
	    };
	    continue;
	};

        if (strncmp(argv[i], "rf=", 3) == SAME) {
	    if (argv[i][4] != '\0' ||
		(argv[i][3] != 'v' && argv[i][3] != 'f')) {
		fprintf(stderr, "unknown record format %s (use rf=v or rf=f)\n",
			argv[i]);
		opt_errors++;
	    } else {
		switch (argv[i][3]) {
		  case 'f':
		    main_rec_format = REC_FIXED;
		    break;
		  case 'v':
		    main_rec_format = REC_VARIABLE;
		    break;
		};
	    };
	    continue;
	};

        if (strncmp(argv[i], "mt1=", 4) == SAME) {
	    /* mt1 is an alias for mt (the first tape). */
	    if (argv[i][4] == '\0') {
		fprintf(stderr, "empty tape name: %s\n", argv[i]);
		opt_errors++;
	    } else {
		tapename = &argv[i][4];
	    };
	    continue;
	};

        if (strncmp(argv[i], "mt2=", 4) == SAME) {
	    /* mt2 names the second tape: the -b clone destination. */
	    if (argv[i][4] == '\0') {
		fprintf(stderr, "empty tape name: %s\n", argv[i]);
		opt_errors++;
	    } else {
		tapename2 = &argv[i][4];
	    };
	    continue;
	};

        if (strncmp(argv[i], "mt=", 3) == SAME) {
	    if (argv[i][3] == '\0') {
		fprintf(stderr, "empty tape name: %s\n", argv[i]);
		opt_errors++;
	    } else {
		tapename = &argv[i][3];
	    };
	    continue;
	};

        /* That's not an option, assume it's a file name. */
	break;
    };

    /* Figure out where and how many file names we have. */
    main_file_count = argc - i;
    if (main_file_count < 0)
	main_file_count = 0;
    main_file_list = &argv[i];

    /* Cross-validate sizes (before opening any tape: the create path
     * opens with O_TRUNC). */
    if (func != CLONE && main_rec_size > main_blk_size) {
	fprintf(stderr,
		"record size (%d) exceeds block size (%d)\n",
		main_rec_size, main_blk_size);
	opt_errors++;
    };
    if (main_rec_format == REC_FIXED && flag_rs &&
	main_blk_size % main_rec_size != 0) {
	fprintf(stderr,
		"block size (%d) must be a multiple of the fixed record size (%d)\n",
		main_blk_size, main_rec_size);
	opt_errors++;
    };
    if (tapename2 != NULL && func != CLONE) {
	fprintf(stderr, "mt2 is only valid with -b\n");
	opt_errors++;
    };
    if (opt_errors > 0) {
	fprintf(stderr, "usage errors - nothing done\n");
	exit(EXIT_FAILURE);
    };

    switch (func) {
      case WRITE:
      case CREATE:
	tflags = O_RDWR;
	break;

      default:
	tflags = O_RDONLY;
    }
    if (func == CREATE)
	tflags |= O_CREAT | O_TRUNC;

    /*
     * With no tape named, we read the tape from standard input or
     * write it to standard output, tar style.
     */
    if (tapename == NULL)
	tapename = "-";

    if (func == CLONE) {
	/* Raw cloning manages its own media.  The destination is
	 * REQUIRED and named with mt2=; filename arguments are not
	 * used. */
	if (tapename2 == NULL) {
	    fprintf(stderr,
		    "usage: ansitape -b [mt1=|mt=]<source> mt2=<destination>\n");
	    exit(EXIT_FAILURE);
	};
	if (main_file_count > 0) {
	    fprintf(stderr,
		    "unexpected filename arguments with -b (the destination is mt2=)\n");
	    exit(EXIT_FAILURE);
	};
	if (flag_stdio) {
	    fprintf(stderr, "-b cannot be combined with -f\n");
	    exit(EXIT_FAILURE);
	};
	if (tape_clone(tapename, tapename2, flag_overwrite) != 0)
	    exit(EXIT_FAILURE);
	exit(EXIT_SUCCESS);
    };

    tcb.fd = tape_open(tapename, tflags, func == WRITE);
    if (tcb.fd < 0) {
        fprintf(stderr, "tape=%s\n", tape_display_name());
	if (tape_open_err != NULL)
            fprintf(stderr, "%s\n", tape_open_err);
	else
	    perror("can't open tape");
	exit(EXIT_FAILURE);
    };

    switch (func) {
      case LIST:
	list_volume_set();
	break;

      case CREATE:
      case WRITE:
	write_volume_set();
	break;

      case EXTRACT:
	read_volume_set();
	break;

      default:
        fprintf(stderr, "specify one of -t, -x, -c, -r, -b\n");
	exit(EXIT_FAILURE);
    };
    if (tape_close() != 0)
	tape_errors++;
    exit(tape_errors > 0 ? EXIT_FAILURE : EXIT_SUCCESS);
}


/* List contents of a full volume set. */

void list_volume_set(void)
{
    mount_tape();
    for (; ansi_open(FREAD) == TOP_OF_FILE;) {
	ansi_close();
	list_file();
    };
}


/* List one file, possibly with maximized verbosity. */

void list_file(void)
{
    printf("%-22s", tcb.unix_filename);

    if (verbose) {
        printf(" %5d blocks", tcb.blk_count);
        printf(", rec fmt %s %d bytes",
               tcb.rec_format == REC_FIXED ? "fixed" : "var max",
	       tcb.rec_size);
	switch (tcb.car_control) {
	  case CC_IMPLIED:
            printf(", cc implied");
	    break;
	  case CC_EMBEDDED:
            printf(", cc embedded");
	    break;
	  case CC_FORTRAN:
            printf(", cc fortran");
	    break;
	  default:
            printf(", cc code '%c'", tcb.car_control);
	};
    };
    putchar('\n');
}



/*
 * Write files to a volume set.  Uses the ansi_write buffered output
 * function, which automatically chains to new tapes if it has to.
 */

void write_volume_set(void)
{
    int 	    j;

    /*
     * First, make ready to write the tape.  If this is create, then we
     * must init the tape.  If not, mount the tape, and advance to the
     * logical end-of-volume-set.
     */

    if (func == CREATE) {
	tcb.reel_count = 0;
	strncpy(tcb.vol_name, main_vol_name, 6);
	tcb.vol_name[6] = '\0';
	strncpy(tcb.set_name, main_set_name, 6);
	tcb.set_name[6] = '\0';
	strncpy(tcb.owner, username, 14);
	tcb.owner[14] = '\0';
	init_tape();
    } else {
	mount_tape();

	do {
	    j = ansi_open(FREAD);
	    ansi_close();
	} while (j != END_OF_SET);

	if (tape_space(T_BSF, 1) != 0) {
	    fprintf(stderr, "cannot backspace over the closing tape mark - append rejected\n");
	    exit(EXIT_FAILURE);
	};
    };

    for (j = 0; j < main_file_count; j++)
	write_file(main_file_list[j]);
    /* Logical end of volume: the trailer labels' tape mark plus one
     * more (ISO 1001 double mark).  A volume with no file sections
     * gets both closing marks itself. */
    if (tape_space(T_WEOF, tcb.file_count > 0 ? 1 : 2) != 0) {
	fprintf(stderr, "error writing the closing tape mark(s)\n");
	tape_errors++;
    };
    if (func == WRITE && tape_truncate() != 0) {
	fprintf(stderr, "could not truncate obsolete data beyond end of volume\n");
	tape_errors++;
    };
}

/*
 * Write from a stream to a tape.  Lots of special stuff, like record
 * and block sizes, are imported implicitly from static variables that
 * were initialized by command-line options.
 */

int write_file(char *fn)
{
    int 	    rlen;
    int 	    rc;
    FILE	   *fp;
    struct stat     sb; 	/* check on our input file */
    FLAG	    disk_file;	/* our input is from a rewind-able
				 * source */

    if (query) {
        fprintf(stderr, "r %s ? ", fn);
	if (!yes_or_no())
	    return END_OF_FILE;
    };

    if (flag_stdio)
	fp = stdin;
    else
        fp = fopen(fn, "r");
    if (fp == NULL) {
        fprintf(stderr, "can't read %s", fn);
        perror(" - ignored");
	return END_OF_FILE;
    };

    if (ibm_format && main_rec_format == REC_VARIABLE) {
	fprintf(stderr,
		"IBM variable-length records are not supported (use rf=f) - %s skipped\n",
		fn);
	tape_errors++;
	fclose(fp);
	return END_OF_FILE;
    };

    strncpy(tcb.unix_filename, tail(fn), 80);
    tcb.unix_filename[80] = '\0';
    if (strlen(tail(fn)) > 80) {
	fprintf(stderr,
		"%s: filename longer than 80 characters - file skipped\n",
		fn);
	tape_errors++;
	fclose(fp);
	return END_OF_FILE;
    };
    if (verbose)
        fprintf(stderr, "r %-17s", tcb.unix_filename);

    tcb.ibm_format = ibm_format;
    tcb.ebcdic = ebcdic;
    tcb.rec_format = main_rec_format;
    tcb.car_control = main_car_control;
    tcb.generation = 1;
    tcb.genversion = 0;
    tcb.file_access = NOPROTECT;
    tcb.blk_offset = 0;
    tcb.blk_size = main_blk_size;
    tcb.rec_size = flag_rs ? main_rec_size : main_blk_size;

    errno = 0;
    fstat(fileno(fp), &sb);
    disk_file = (errno == 0) && (sb.st_mode & S_IFMT) == S_IFREG;
    tcb.created = sb.st_mtime;
    tcb.expires = 0;		/* don't re-encode a stale parsed date */

    if (!flag_rs && disk_file && main_rec_format == REC_VARIABLE) {
	if (sb.st_size < READMAX || main_rec_size == 0) {
	    /* Scan the file to find the longest line.  The record size
	     * includes the 4-digit length prefix.  A file with no
	     * newline at all is ONE record containing the whole file.
	     * An empty file has no records at all (rec_size stays 0). */
	    int cch;
	    int saw_nl = FALSE;

	    tcb.rec_size = 0;
	    rlen = 4;		/* line length field */
	    while ((cch = getc(fp)) != EOF) {
		if (cch == '\n') {
		    /* implied carriage control strips the newline;
		     * other modes keep it as part of the record. */
		    if (main_car_control != CC_IMPLIED)
			rlen++;
		    tcb.rec_size = max(tcb.rec_size, rlen);
		    rlen = 4;	/* line length field */
		    saw_nl = TRUE;
		} else {
		    rlen++;
		};
	    };
	    if (ferror(fp)) {
		fprintf(stderr, "read error on %s - file skipped\n", fn);
		clearerr(fp);
		fclose(fp);
		return END_OF_FILE;
	    };
	    if (rlen > 4) {
		/* final line without terminating newline */
		tcb.rec_size = max(tcb.rec_size, rlen);
	    } else if (!saw_nl) {
		/* empty file: no records to write */
		tcb.rec_size = 0;
	    };
	    rewind(fp);
	};
    };

    if (tcb.rec_size > tcb.blk_size) {
        fprintf(stderr, "%s recordsize (%d) is too big for blocksize - file skipped\n", fn, tcb.rec_size);
	tape_errors++;
	return END_OF_FILE;
    };

    ansi_open(FWRITE);
    do {
	rc = write_record(fp);
    } while (rc != END_OF_FILE && rc >= 0);
    if (rc < 0)
	tape_errors++;

    ansi_close();
    if (!flag_stdio)
	fclose(fp);
    if (verbose)
        fprintf(stderr, "  %8d blocks\n", tcb.blk_count);
    return END_OF_FILE;
}


/* Write a block of data */

int write_record(FILE *fp)
{
    char	   *linebuf;
    int 	    rl;
    int 	    bound;

    linebuf = malloc(tcb.blk_size);	/* goes away when we free it */
    if (linebuf == NULL) {
	fprintf(stderr, "out of memory\n");
	return END_OF_FILE;
    };

    if (tcb.rec_format == REC_FIXED) {
	rl = fread(linebuf, sizeof(char), tcb.rec_size, fp);
	if (rl == 0) {
	    if (ferror(fp)) {
		fprintf(stderr, "read error on input - file may be incomplete\n");
		clearerr(fp);
	    };
	    free(linebuf);
	    return END_OF_FILE;
	};
    } else {
	/* format is variable-length records.  rec_size < 4 means the
	 * scan found no records (empty file): write nothing rather
	 * than looping on zero-length reads. */
	if (tcb.rec_size < 4) {
	    free(linebuf);
	    return END_OF_FILE;
	};
	/* the longest possible line is rec_size - 4 data characters
	 * (the 4-digit prefix counts towards rec_size) plus its
	 * newline, which ansi_write() strips again. */
	bound = tcb.rec_size - 2;
	if (fgets(linebuf, bound, fp) == NULL) {
	    if (ferror(fp)) {
		fprintf(stderr, "read error on input - file may be incomplete\n");
		clearerr(fp);
	    };
	    free(linebuf);
	    return END_OF_FILE;
	};
	rl = strlen(linebuf);
    };

    if (ansi_write(linebuf, rl) != 0) {
	free(linebuf);
	tape_errors++;
	return -1;
    };
    free(linebuf);
    return 0;
}



/*
 * Read from a tape.  The var main_file_list is a list of files that we
 * should extract.  We apply filename wildcarding using ? and * to the
 * names.  (These must be quoted to prevent shell interpretation.)  If
 * no filenames are supplied, then we extract everything.
 */

void read_volume_set(void)
{
    int 	    i;
    FLAG	    extract;

    for (; ansi_open(FREAD) != END_OF_SET;) {
	extract = main_file_count == 0;
	for (i = 0; i < main_file_count && !extract; i++) {
	    extract = (match(tcb.unix_filename, main_file_list[i]));
	}

	if (extract) {
	    if (query) {
                fprintf(stderr, "x  %s ? ", tcb.unix_filename);
		if (!yes_or_no()) {
		    /* Declining must still advance to the next file:
		     * skip this file's data and read its trailers. */
		    ansi_close();
		    continue;
		};
	    };
	    if (verbose)
                fprintf(stderr, "x  %-17s", tcb.unix_filename);
	    read_file();
	}

	ansi_close();
	scan_labels();
	if (extract && verbose)
            fprintf(stderr, "  %8d blocks\n", tcb.blk_count);
    }
}


/*
 * Open a tape filename as an output file safely.  Tape filenames are
 * untrusted input: reject absolute paths, ".." components, embedded
 * control characters, and (unless overwriting was requested) existing
 * files.  O_NOFOLLOW prevents extraction through a symbolic link.
 * Returns 0 and sets *fpp on success, -1 (with a diagnostic on stderr)
 * on failure.
 */

int safe_output_file(const char *name, int overwrite, FILE **fpp)
{
    const char 	   *p;
    int 	    fd;
    int 	    flags;
    FILE 	   *fp;

    if (name == NULL || name[0] == '\0') {
	fprintf(stderr, "empty filename on tape - skipped\n");
	return -1;
    };
    if (name[0] == '/') {
	fprintf(stderr, "absolute filename on tape: %s - skipped\n", name);
	return -1;
    };
    p = name;
    while (*p != '\0') {
	const char 	   *seg = p;
	const char 	   *slash = strchr(p, '/');
	size_t 		    len;

	if (slash == NULL) {
	    len = strlen(seg);
	    p = seg + len;
	} else {
	    len = (size_t) (slash - seg);
	    p = slash + 1;
	    if (*p == '\0') {
		fprintf(stderr, "filename ends in '/': %s - skipped\n", name);
		return -1;
	    };
	};
	if (len == 0) {
	    fprintf(stderr, "empty path component in: %s - skipped\n", name);
	    return -1;
	};
	if (len == 2 && seg[0] == '.' && seg[1] == '.') {
	    fprintf(stderr, "filename leaves extraction directory: %s - skipped\n",
		    name);
	    return -1;
	};
    };
    for (p = name; *p != '\0'; p++) {
	if (iscntrl((unsigned char) *p)) {
	    fprintf(stderr, "control character in filename: %s - skipped\n", name);
	    return -1;
	};
    };

    flags = O_WRONLY | O_CREAT | O_TRUNC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;	/* do not extract through symlinks */
#endif
    if (!overwrite)
	flags |= O_EXCL;	/* refuse to clobber existing files */

    fd = open(name, flags, 0666);
    if (fd < 0) {
	if (errno == EEXIST) {
	    fprintf(stderr, "%s exists (use -w to overwrite) - skipped\n", name);
	} else if (errno == ELOOP) {
	    fprintf(stderr, "%s is a symbolic link (use -w to replace) - skipped\n",
		    name);
	} else {
	    fprintf(stderr, "cannot create %s: %s - skipped\n", name,
		    strerror(errno));
	};
	return -1;
    };

    fp = fdopen(fd, "w");
    if (fp == NULL) {
	fprintf(stderr, "cannot stream %s: %s - skipped\n", name, strerror(errno));
	close(fd);
	return -1;
    };
    *fpp = fp;
    return 0;
}


void read_file(void)
{
    int 	    max_reclen,
		    reclen;
    char	   *record;
    FILE	   *fp = NULL;
    int skip = 0;

    record = malloc(max_reclen = tcb.rec_size + 20);
    /* a little extra room */
    if (record == NULL) {
	fprintf(stderr, "File %s could not be extracted - out of memory\n",
		tcb.unix_filename);
	tape_errors++;
	return;
    };

    if (!flag_stdio) {
	if (safe_output_file(tcb.unix_filename, flag_overwrite, &fp) != 0) {
	   skip = 1;
	   tape_errors++;
	}
    } else {
	fp = stdout;
    }

    while ((reclen = ansi_read(record, max_reclen)) >= 0) {
	if (!skip && reclen > 0) {
	   if (fwrite(record, sizeof(char), reclen, fp) != (size_t) reclen) {
	      fprintf(stderr, "write error on %s: %s\n",
		      tcb.unix_filename, strerror(errno));
	      tape_errors++;
	      skip = 1;		/* keep reading the tape, stop writing */
	   };
	};
    };
    if (!flag_stdio && fp != NULL) {
	if (fflush(fp) != 0 || ferror(fp)) {
	    fprintf(stderr, "write error on %s: %s\n",
		    tcb.unix_filename, strerror(errno));
	    tape_errors++;
	};
	if (fclose(fp) != 0) {
	    fprintf(stderr, "close error on %s: %s\n",
		    tcb.unix_filename, strerror(errno));
	    tape_errors++;
	};
    };
    free(record);
}



/***************************************************
 *						   *
 *   A N S I   S U P P O R T   R O U T I N E S	   *
 *						   *
 ***************************************************/


/* ANSI_OPEN.  Open up a tape file, and prepare to read it. */

int ansi_open(int mode)
{
    int 	    err;

    err = 0;
    if (!tcb.mounted) {
	if (mode == FREAD)
	    mount_tape();
	else
	    init_tape();
    };

    if (mode == FREAD) {
	/* We are going to read a tape. */
	err = read_labels();
	if (err != TOP_OF_FILE)
	    return err;
	if (scan_labels() != 0)
	    return END_OF_SET;  /* diagnosed: unsupported/malformed labels */
    } else {
	/* We are writing a tape. */
	tcb.reel_switch = FALSE;
	tcb.file_count++;
	tcb.blk_count = 0;

	make_labels(TOP_OF_FILE);
	write_labels();
	err = TOP_OF_FILE;
    };

    if (err != UNKNOWN_LABEL) {
	tcb.open = TRUE;
	tcb.eof = FALSE;
	tcb.rw_mode = mode;
	tcb.blk_count = 0;
	tcb.next = 0;
	tcb.char_count = 0;
    };

    return err;
}


/*
 * ANSI_READ.  Read one logical record from the buffered, open tape
 * file.  Returns: > 0 the number of bytes placed in bufp (including
 * the newline appended for implied carriage control); 0 = a valid
 * empty logical record; -1 = logical end of file.  Malformed records
 * are diagnosed and fail the run; they are never silently skipped.
 * Automatic reel switching happens for EOV-continued files.
 *
 * The parser is block-aware: ANSI D-format records never span
 * physical blocks, '^' is recognized only as inter-record block
 * padding, and the four-digit length prefix must be entirely decimal
 * and within the block and the HDR2 record size.
 */

static int ansi_next_block(void);	/* refill, handle marks/EOV */
static int record_error(char *msg);	/* diagnose malformed input */

int ansi_read(char bufp[], int bufl)
{
    int read_min, read_count;
    int cch, i, n, blkpos;

    if (tcb.eof || !tcb.open)
	return -1;

    if (tcb.rec_format == REC_FIXED) {
	read_min = tcb.rec_size;
	if (tcb.next >= tcb.char_count) {
	    /* refill below via the data loop's first access */
	} else if (tcb.next + read_min > tcb.char_count) {
	    /* short final block: serve the remainder as the file's
	     * last, underpadded record instead of discarding it */
	    read_min = tcb.char_count - tcb.next;
	};
    } else {
	/* ANSI D format: skip '^' block padding, then a strict
	 * four-digit decimal length prefix. */
	for (;;) {
	    if (tcb.eof || !tcb.open)
		return -1;
	    if (tcb.next >= tcb.char_count) {
		if (ansi_next_block() < 0)
		    return -1;
		continue;
	    };
	    cch = (unsigned char) tcb.buffer[tcb.next];
	    if (cch == '^') {
		tcb.next++;		/* block padding */
		continue;
	    };
	    break;
	};

	blkpos = tcb.next;
	n = 0;
	for (i = 0; i < 4; i++) {
	    if (tcb.next >= tcb.char_count)
		return record_error("length prefix crosses block boundary");
	    cch = (unsigned char) tcb.buffer[tcb.next++];
	    if (!isdigit(cch))
		return record_error("length prefix is not decimal");
	    n = n * 10 + (cch - '0');
	};
	if (n < 4)
	    return record_error("record length below the 4-digit prefix");
	if (n > tcb.blk_size)
	    return record_error("record length exceeds the block size");
	if (tcb.rec_size >= 4 && n > tcb.rec_size)
	    return record_error("record longer than the HDR2 record size");
	if (n > tcb.char_count - blkpos)
	    return record_error("record crosses the block boundary");
	read_min = n - 4;
	/* the payload is contiguous in the block: copy it wholesale */
	read_count = read_min;
	if (read_count > bufl)
	    read_count = bufl;
	memcpy(bufp, &tcb.buffer[tcb.next], read_count);
	tcb.next += read_min;
	bufp += read_count;
	bufl -= read_count;
	if (bufl > 0 && tcb.car_control == CC_IMPLIED) {
	    *(bufp++) = '\n';
	    bufl--;
	    read_count++;
	};
	if (bufl > 0)
	    *bufp = '\0';
	return read_count;
    };

    /* fixed format: copy the record (which never spans blocks) */
    read_count = 0;
    for (; bufl > 0 && read_count < read_min;) {
	int avail;

	if (tcb.next >= tcb.char_count) {
	    if (ansi_next_block() < 0)
		break;		/* eof: short final record served */
	};
	avail = tcb.char_count - tcb.next;
	if (avail > read_min - read_count)
	    avail = read_min - read_count;
	if (avail > bufl)
	    avail = bufl;
	memcpy(bufp, &tcb.buffer[tcb.next], avail);
	tcb.next += avail;
	bufp += avail;
	read_count += avail;
	bufl -= avail;
    };

    if (bufl > 0 && tcb.car_control == CC_IMPLIED) {
	*(bufp++) = '\n';
	bufl--;
	read_count++;
    };
    if (bufl > 0)
	*bufp = '\0';

    return read_count;
}


/*
 * Refill the block buffer.  A tape mark or end of medium after the
 * data ends the file; an EOV label set switches to the continuation
 * volume transparently.  Returns the block length or -1 at end of
 * file / after a diagnosed error.
 */

static int ansi_next_block(void)
{
    int r;
    int err;

    for (;;) {
	if (tcb.buffer == NULL) {
	    tcb.buffer = malloc(tcb.blk_size);
	    if (tcb.buffer == NULL) {
		fprintf(stderr, "out of memory for tape block\n");
		tape_errors++;
		tcb.eof = TRUE;
		tcb.open = FALSE;
		return -1;
	    };
	    tcb.next = 0;
	    tcb.char_count = 0;
	};
	r = read_tape(tcb.buffer, tcb.blk_size);
	if (r > 0) {
	    tcb.next = 0;
	    tcb.char_count = r;
	    if (tcb.blk_offset > 0) {
		/* HDR2 block offset: skip the first n bytes of every
		 * data block (WO 8.4). */
		if (tcb.blk_offset >= r)
		    return record_error("block offset exceeds block length");
		tcb.next = tcb.blk_offset;
	    };
	    return r;
	};
	if (r == 0 || r == T_READ_EOM) {
	    /* Data ended: the trailer labels belong to whoever ends
	     * the file - consume them here, exactly once. */
	    tcb.eof = TRUE;
	    tcb.open = FALSE;
	    err = read_labels();
	    if (err == END_OF_TAPE) {
		next_volume();
		tcb.eof = FALSE;
		tcb.open = TRUE;
		continue;	/* first data block of the next volume */
	    };
	    return -1;
	};
	/* read_tape has diagnosed and counted the medium/format error */
	tcb.eof = TRUE;
	tcb.open = FALSE;
	return -1;
    };
}


/* Diagnose a malformed logical record and end the file. */

static int record_error(char *msg)
{
    fprintf(stderr, "malformed ANSI record: %s\n", msg);
    tape_errors++;
    tcb.eof = TRUE;
    tcb.open = FALSE;
    return -1;
}


/*
 * ANSI_WRITE.	Write a record, given a pointer and a length. We do all
 * the formatting necessary.  Flush the tape buffer if we run off the
 * end, and start a new one.
 */

int ansi_write(char rec[], int len)
{
    int 	    overhead = 0;
    char	    scratch[10];

    if (!tcb.buffer) {
	tcb.buffer = malloc(tcb.blk_size);
	if (tcb.buffer == NULL) {
	    fprintf(stderr, "out of memory for tape block\n");
	    return -1;
	};
	tcb.next = 0;
	tcb.char_count = tcb.blk_size;
        fill(tcb.buffer, tcb.blk_size, '^');
    };

    if (tcb.car_control == CC_IMPLIED && len > 0 && rec[len - 1] == '\n')
        rec[--len] = '\0';

    /* The record must fit into an EMPTY block: prefix, data and the
     * block offset have to leave the physical block boundary intact.
     * Records that cannot fit are rejected instead of being split or
     * silently overrunning the buffer. */
    overhead = (tcb.rec_format == REC_VARIABLE) ? 4 : 0;
    if (len + overhead + tcb.blk_offset > tcb.blk_size) {
	fprintf(stderr,
		"record of %d bytes (+%d overhead) does not fit in a %d byte block - rejected\n",
		len, overhead, tcb.blk_size);
	return -1;
    };

    if (len + overhead + tcb.next > tcb.blk_size) {

	/* Write the old tape block. */
	if (write_tape(tcb.buffer, tcb.blk_size) < 0) {
	    fprintf(stderr, "write error on tape medium\n");
	    return -1;
	};
	tcb.blk_count++;

	/* Check for physical end of tape. */
	if (eot()) {
	    make_labels(END_OF_TAPE);
	    write_labels();
	    next_volume();
	};

	/* Initialize a new tape block. */
        fill(tcb.buffer, tcb.blk_size, '^');
	tcb.next = tcb.blk_offset;
    };

    if (tcb.rec_format == REC_VARIABLE) {
        sprintf(scratch, "%04d", len + 4);
	strncpy(&tcb.buffer[tcb.next], scratch, 4);
	tcb.next += 4;
    };

    memcpy(&tcb.buffer[tcb.next], rec, len);
    tcb.next += len;

    return 0;
}


/*
 * ANSI_CLOSE.	Close out a file.  We may not have read all the data in
 * the file yet.  If that's so, we skip over the intervening data.
 * Remember that we may have to switch reels.
 */

int ansi_close(void)
{
    int 	    err;

    if (!tcb.open)
	return 0;

    if (tcb.rw_mode == FWRITE) {
	if (tcb.next > tcb.blk_offset) {
	    /* Variable-format blocks are padded to full size with '^'
	     * (the standard filler readers skip by record length).
	     * Fixed-format files end with a short final block: fixed
	     * records carry no length prefix, so padding would be
	     * indistinguishable from data (and would corrupt binary
	     * round trips). */
	    int wlen = (tcb.rec_format == REC_FIXED) ? tcb.next
			     : tcb.blk_size;
	    if (write_tape(tcb.buffer, wlen) < 0) {
		fprintf(stderr, "error writing final tape block\n");
		tape_errors++;
	    } else {
		tcb.blk_count++;
	    };
	    tcb.next = tcb.blk_offset;
	};
	if (tape_space(T_WEOF, 1) != 0) {
	    fprintf(stderr, "error writing tape mark after data\n");
	    tape_errors++;
	};
	make_labels(END_OF_FILE);
	write_labels();
	goto closed;
    };

    for (;;) {
	if (!tcb.eof)
	    skip_past_marks(1);
	err = read_labels();
	if (err == END_OF_FILE)
	    break;
	next_volume();
	tcb.eof = 0;
    };
    scan_labels();

closed:
    tcb.eof = tcb.open = FALSE;
    if (tcb.buffer)
	free(tcb.buffer);
    tcb.buffer = 0;
    tcb.char_count = tcb.next = 0;
    return 0;
}



/*
 * Support routines.
 */


void next_volume(void)
{
    FILE 	   *tty;
    char	    buf[256];
    char	   *newname;
    char	   *p;
    int 	    n;
    int 	    stdin_busy;

    if (tape_is_device()) {
	tape_space(T_OFFL, 1);
	fprintf(stderr, "Mount continuation tape and push return.  ");
	yes_or_no();
    } else {
	/* For tape images (or standard i/o), ask for the pathname of
	 * the next image.  If standard input carries the tape itself,
	 * the answer must come from the terminal; fail explicitly if
	 * there is none (WO 9.3).  Otherwise standard input can
	 * provide the path, which keeps continuation volumes
	 * scriptable for tests. */
	stdin_busy = (tapename == NULL || strcmp(tapename, "-") == 0);
	tape_close();
	fprintf(stderr, "Enter pathname of the next tape image and press return: ");
	p = NULL;
	if (stdin_busy) {
	    tty = fopen("/dev/tty", "r");
	    if (tty != NULL) {
		p = fgets(buf, sizeof(buf), tty);
		fclose(tty);
	    };
	} else {
	    p = fgets(buf, sizeof(buf), stdin);
	};
	if (p == NULL) {
	    fprintf(stderr, "\nno continuation tape given\n");
	    exit(EXIT_FAILURE);
	};
	n = strlen(buf);
	if (n > 0 && buf[n - 1] == '\n')
	    buf[n - 1] = '\0';
	newname = malloc(strlen(buf) + 1);
	if (newname == NULL) {
	    fprintf(stderr, "out of memory\n");
	    exit(EXIT_FAILURE);
	};
	strcpy(newname, buf);
	tapename = newname;
	tcb.fd = tape_open(tapename, (tcb.rw_mode == FWRITE) ? O_RDWR
							     : O_RDONLY,
			   tcb.rw_mode == FWRITE);
	if (tcb.fd < 0) {
	    fprintf(stderr, "tape=%s\n", tape_display_name());
	    perror("can't open tape");
	    exit(EXIT_FAILURE);
	};
    };

    if (func == LIST || func == EXTRACT) {
	mount_tape();
	read_labels();		/* skip the file continuation HDRn
				 * records */
    } else {
	init_tape();
	ansi_open(tcb.rw_mode);
    };
}


/*
 * Write a volume header record.  We only write VOL1, since VAX/VMS
 * does not use the VOL2 record.
 */

void init_tape(void)
{
    char	    scratch[90];

    tcb.ebcdic = ebcdic;
    tcb.ibm_format = ibm_format;
    tcb.ansi_level = 3;
    strncpy(tcb.tapesys, SYSID, 13);
    tcb.tapesys[13] = '\0';

    fill(scratch, 90, ' ');
    sprintf(scratch, "VOL1%-6.6s%c",
	    tcb.vol_name,	/* volume name */
	    NOPROTECT		/* access protection */
	);

    if (tcb.ibm_format)
        sprintf(&scratch[41], "%-10.10s%29c",
		tcb.owner,	/* owner of volume set */
		IGN		/* ignored 3 and ansi_level */
	    );
    else
        sprintf(&scratch[37], "%-14.14s%28c%1d",
		tcb.owner,	/* owner of volume set */
		IGN,		/* ignored 3 */
		tcb.ansi_level	/* ansi label standard level */
	    );

    fillnull(scratch, ' ', sizeof(vol1));
    upstring(scratch, (char *) &vol1, sizeof(vol1));
    if (write_tape((char *) &vol1, sizeof(vol1)) < 0) {
	fprintf(stderr, "error writing volume label\n");
	tape_errors++;
    };

    tcb.reel_count++;
    tcb.file_count = 0;
    tcb.mounted = TRUE;

    if (verbose)
        fprintf(stderr, "volume %-6s initialized\n", tcb.vol_name);
}


/* Read a volume header.  Save the volume name for later. */

void mount_tape(void)
{
    tcb.ebcdic = ebcdic;
    tcb.ibm_format = ibm_format;

    read_tape((char *) &vol1, sizeof(vol1));
    dump_label((char *)&vol1);
    downstring((char *) &vol1, (char *) &vol1, sizeof(vol1));
    if (strncmp(vol1.header, "vol1", 4) != 0) {
        fprintf(stderr, "no VOL1 header record\n");
	exit(EXIT_FAILURE);
    }

    tcb.mounted = TRUE;
    memcpy(tcb.vol_name, vol1.label, 6);
    tcb.vol_name[6] = '\0';
    tcb.vol_access = vol1.access;

    if (tcb.ibm_format) {
	memcpy(tcb.owner, &vol1.owner[4], 10);
	tcb.owner[10] = '\0';
    } else {
	memcpy(tcb.owner, vol1.owner, 14);
	tcb.owner[14] = '\0';
	if (vol1.ansi_level >= '0' && vol1.ansi_level <= '9')
	    tcb.ansi_level = vol1.ansi_level - '0';
	else
	    tcb.ansi_level = 0;
    };

    if (verbose)
        fprintf(stderr, "volume %-6s mounted\n", tcb.vol_name);
}


/*
 * Parse a fixed-width numeric label field.  Returns -1 when any
 * character is not a decimal digit.
 */

static int field_num(const char p[], int width)
{
    int v = 0;
    int i;

    for (i = 0; i < width; i++) {
	if (p[i] < '0' || p[i] > '9')
	    return -1;
	v = v * 10 + (p[i] - '0');
    };
    return v;
}


/*
 * Extract the information from a set of headers fetched by
 * read_labels().  Every field is parsed into a local, validated, and
 * only then stored, so malformed labels never leave stale values in
 * the tape control block.  Returns 0, or -1 with a diagnostic when
 * the label set is unusable.
 */

int scan_labels(void)
{
    int blklen, reclen, offset, fmt, n;
    char tmp[82];
    int is_hdr, is_trailer;

    is_hdr = (strncmp(hdr1.header, "hdr", 3) == 0 && hdr1.header[3] == '1');
    is_trailer = !is_hdr &&
		 (strncmp(hdr1.header, "eof", 3) == 0 ||
		  strncmp(hdr1.header, "eov", 3) == 0) &&
		 hdr1.header[3] == '1';

    if (!is_hdr && !is_trailer) {
	fprintf(stderr, "missing or malformed HDR1/EOF1 label\n");
	tape_errors++;
	return -1;
    };

    if (is_trailer) {
	/* After the data the interesting field is the real block
	 * count; the other trailer fields repeat the headers. */
	if ((n = field_num(hdr1.blockcount, 6)) < 0) {
	    fprintf(stderr, "invalid block count in EOF1/EOV1\n");
	    tape_errors++;
	    return -1;
	};
	tcb.blk_count = n;
	return 0;
    };

    /* HDR2 is required in a header label set. */
    if (strncmp(hdr2.header, "hdr", 3) != 0 || hdr2.header[3] != '2') {
	fprintf(stderr, "missing or malformed HDR2 label\n");
	tape_errors++;
	return -1;
    };

    memcpy(tcb.tape_filename1, hdr1.name, 17);
    tcb.tape_filename1[17] = '\0';
    memcpy(tcb.tape_filename2, hdr4.name2, 63);
    tcb.tape_filename2[63] = '\0';
    memcpy(tcb.set_name, hdr1.fileset, 6);
    tcb.set_name[6] = '\0';

    if ((n = field_num(hdr1.volume_num, 4)) < 0) {
	fprintf(stderr, "invalid volume sequence number in HDR1\n");
	tape_errors++;
	return -1;
    };
    tcb.reel_count = n;
    if ((n = field_num(hdr1.file_num, 4)) < 0) {
	fprintf(stderr, "invalid file sequence number in HDR1\n");
	tape_errors++;
	return -1;
    };
    tcb.file_count = n;
    if ((n = field_num(hdr1.gen, 4)) < 0) {
	fprintf(stderr, "invalid generation number in HDR1\n");
	tape_errors++;
	return -1;
    };
    tcb.generation = n;
    if ((n = field_num(hdr1.genver, 2)) < 0) {
	fprintf(stderr, "invalid generation version in HDR1\n");
	tape_errors++;
	return -1;
    };
    tcb.genversion = n;
    if (field_num(hdr1.blockcount, 6) < 0) {
	fprintf(stderr, "invalid block count in HDR1\n");
	tape_errors++;
	return -1;
    };

    fmt = hdr2.recfmt;
    if (fmt != REC_FIXED && fmt != REC_VARIABLE) {
	fprintf(stderr, "unsupported record format '%c' in HDR2\n", fmt);
	tape_errors++;
	return -1;
    };
    if ((blklen = field_num(hdr2.blocklen, 5)) < 1) {
	fprintf(stderr, "invalid block length in HDR2\n");
	tape_errors++;
	return -1;
    };
    if ((reclen = field_num(hdr2.reclen, 5)) < 0 || reclen > blklen) {
	fprintf(stderr, "invalid record length in HDR2\n");
	tape_errors++;
	return -1;
    };
    if ((offset = field_num(hdr2.block_offset, 2)) < 0 || offset > blklen) {
	fprintf(stderr, "invalid block offset in HDR2\n");
	tape_errors++;
	return -1;
    };

    tcb.rec_format = fmt;
    tcb.blk_size = blklen;
    tcb.rec_size = reclen;
    tcb.blk_offset = offset;
    tcb.density = (hdr2.density >= '0' && hdr2.density <= '9')
			? hdr2.density - '0' : 0;
    tcb.reel_switch = (hdr2.vol_switch == '1');
    tcb.car_control = hdr2.carriage_control;
    tcb.file_access = hdr1.access;

    memset(tcb.unix_filename, 0, sizeof(tcb.unix_filename));
    sprintf(tmp, "%.17s%.63s", tcb.tape_filename1, tcb.tape_filename2);
    sscanf(tmp, "%80s", tcb.unix_filename);
    tcb.unix_filename[80] = '\0';

    return 0;
}


/*
 * Write the header for a file whose particulars are in our global
 * static variables.
 */

void make_labels(int type)
{
    char	    scratch[90];
    char	    cdate[7], edate[7];
    int 	    namelen;

    /*
     * Split up unix_filename into two parts: the FIRST 17 characters
     * go into HDR1 (tape_filename1), the rest into HDR4
     * (tape_filename2), per ISO 1001.
     */

    namelen = strlen(tcb.unix_filename);
    namelen = min(17, namelen);
    strncpy(tcb.tape_filename1, tcb.unix_filename, 17);
    tcb.tape_filename1[17] = '\0';
    strncpy(tcb.tape_filename2, &tcb.unix_filename[namelen], 63);
    tcb.tape_filename2[63] = '\0';

    sprintf(scratch, "%3s1%-17.17s%-6.6s%04d%04d%04d%02d",
	    labels[type],
	    tcb.tape_filename1,
	    tcb.set_name,
	    tcb.reel_count,
	    tcb.file_count,
	    tcb.generation,
	    tcb.genversion);
    ansi_date_field(cdate, tcb.created);
    ansi_date_field(edate, tcb.expires);
    sprintf(&scratch[41], "%.6s%.6s%1c%06d%-13.13s%7c",
	    cdate,
	    edate,
	    tcb.file_access,
	    tcb.blk_count,
	    tcb.tapesys,
	    IGN);
    upstring(scratch, (char *) &hdr1, sizeof(hdr1));

    sprintf(scratch, "%3s2%c%05d%05d%1d%1d%-8.8s/%-8.8s  %1c B%11c%02d%28c",
	    labels[type],
	    tcb.rec_format,
	    tcb.blk_size,
	    tcb.rec_size,
	    tcb.density,
	    tcb.reel_switch,
	    username, progname, /* job name & job step */
	    tcb.car_control,
	    IGN,
	    tcb.blk_offset,
	    IGN);
    upstring(scratch, (char *) &hdr2, sizeof(hdr2));

    if (!tcb.ibm_format && !no_hdr3) {
        sprintf(scratch, "%3s3%76c",
		labels[type],
		IGN);
	upstring(scratch, (char *) &hdr3, sizeof(hdr3));
        sprintf(scratch, "%3s4%-63.63s00%11c",
		labels[type],
		tcb.tape_filename2,
		IGN);
	upstring(scratch, (char *) &hdr4, sizeof(hdr4));
    };
}


/*
 * Write out tape headers that have already been made by make_labels().
 */

int write_labels(void)
{
    upstring((char *) &hdr1, (char *) &hdr1, sizeof(hdr1));
    upstring((char *) &hdr2, (char *) &hdr2, sizeof(hdr2));
    upstring((char *) &hdr3, (char *) &hdr3, sizeof(hdr3));
    upstring((char *) &hdr4, (char *) &hdr4, sizeof(hdr4));

    if (write_tape((char *) &hdr1, sizeof(hdr1)) < 0 ||
	write_tape((char *) &hdr2, sizeof(hdr2)) < 0) {
	fprintf(stderr, "error writing file header labels\n");
	tape_errors++;
	return -1;
    };

    if (!tcb.ibm_format && tcb.ansi_level >= 3 && !no_hdr3) {
	if (write_tape((char *) &hdr3, sizeof(hdr3)) < 0 ||
	    write_tape((char *) &hdr4, sizeof(hdr4)) < 0) {
	    fprintf(stderr, "error writing file header labels\n");
	    tape_errors++;
	    return -1;
	};
    };

    if (tape_space(T_WEOF, 1) != 0) {
	fprintf(stderr, "error writing tape mark after labels\n");
	tape_errors++;
	return -1;
    };
    return 0;
}


/* Read a tape header.	Set it up for scan_labels(). */

int read_labels(void)
{
    int 	    l;
    int 	    label_type;

    fill((char *) &hdr1, sizeof(hdr1), ' ');
    fill((char *) &hdr2, sizeof(hdr2), ' ');
    fill((char *) &hdr3, sizeof(hdr3), ' ');
    fill((char *) &hdr4, sizeof(hdr4), ' ');

    memset(&label_record, 0, sizeof(label_record));
    l = read_tape((char *) &label_record, sizeof(label_record));
    if (l <= 0)
	/* tape mark, end of medium, or an error already diagnosed by
	 * read_tape: no more labels here. */
	return END_OF_SET;

    for (label_type = 1; label_type <= 4; label_type++)
	if (strncmp(label_record.header, labels[label_type], 3) == 0)
	    break;

    if (label_type > 4)
	label_type = UNKNOWN_LABEL;

    for (; l > 0; memset(&label_record, 0, sizeof(label_record)),
		 l = read_tape((char *) &label_record,
			       sizeof(label_record))) {
	if (l != sizeof(label_record)) {
	    fprintf(stderr, "label record is %d bytes, not 80\n", l);
	    tape_errors++;
	    return END_OF_SET;
	};
	if (label_type == UNKNOWN_LABEL ||
	    strncmp(label_record.header, labels[label_type], 3) != 0)
	    continue;
	if (verbose > 1) {
	   dump_label((char *)&label_record);
	}

	switch (label_record.seq) {
          case '1':
	    downstring((char *) &label_record, (char *) &hdr1, sizeof(hdr1));
	    break;
          case '2':
	    downstring((char *) &label_record, (char *) &hdr2, sizeof(hdr2));
	    break;
          case '3':
	    downstring((char *) &label_record, (char *) &hdr3, sizeof(hdr3));
	    break;
          case '4':
	    downstring((char *) &label_record, (char *) &hdr4, sizeof(hdr4));
	    break;
	}
    }

    return label_type;
}


/*
 * Encode a UNIX timestamp into the ANSI "bYYDDD" label date field
 * (6 characters): space, two-digit year, three-digit 1-BASED day of
 * the year.  The standard has no century encoding; years are modulo
 * 100 (the classic Y2K ambiguity, documented).  A zero time means
 * "unspecified" and is written as a blank field.
 */

void ansi_date_field(char out[], time_t mtime)
{
    struct tm	   *tm;
    int 	    yy;

    out[6] = '\0';
    if (mtime == 0) {
	memset(out, ' ', 6);	/* unspecified date */
	return;
    };
    tm = gmtime(&mtime);
    if (tm == NULL) {
	fprintf(stderr, "cannot convert file timestamp - blank date used\n");
	tape_errors++;
	memset(out, ' ', 6);
	return;
    };
    yy = tm->tm_year % 100;
    if (yy < 0)
	yy += 100;
    sprintf(out, " %02d%03d", yy, tm->tm_yday + 1);
}

/*
 * Write a block of data to the tape drive.  If the tape should be
 * operated as an EBCDIC device, do the conversion.
 */

int write_tape(char buffer[], int buflen)
{
    int 	    err;

#ifdef EBCDIC
    if (tcb.ebcdic)
	to_ebcdic(buffer, buffer, buflen);
#endif

    err = tape_write_block(buffer, buflen);
    return err;
}


/*
 * Read a block from the tape medium.  Returns the tape_read_block
 * result: positive = data length, 0 = tape mark, negative = T_READ_*
 * condition.  Every error condition is diagnosed here exactly once
 * and counted, so callers only branch on the result.  If the tape
 * should be operated as an EBCDIC device, do the conversion.
 */

int read_tape(char buffer[], int buflen)
{
    int 	    inlen;

    inlen = tape_read_block(buffer, buflen);
    switch (inlen) {
      case 0:
	if (verbose > 1)
	    fprintf(stderr, "Read tape mark\n");
	break;
      case T_READ_EOM:
	if (verbose > 1)
	    fprintf(stderr, "Read end of medium\n");
	break;
      case T_READ_IOERR:
	fprintf(stderr, "I/O error reading tape: %s\n", strerror(errno));
	tape_errors++;
	break;
      case T_READ_INVALID:
	fprintf(stderr, "malformed tape image (bad record metadata)\n");
	tape_errors++;
	break;
      case T_READ_TRUNC:
	fprintf(stderr, "truncated tape image (EOF inside a record)\n");
	tape_errors++;
	break;
      case T_READ_LONG:
	fprintf(stderr, "tape record longer than %d byte buffer\n", buflen);
	tape_errors++;
	break;
      case T_READ_FLAGGED:
	fprintf(stderr, "error-flagged tape record (damaged data)\n");
	tape_errors++;
	break;
      default:
	if (verbose > 1)
	    fprintf(stderr, "Read %d bytes.\n", inlen);
	break;
    }
#ifdef EBCDIC
    if (tcb.ebcdic && inlen > 0)
	to_ascii(buffer, buffer, inlen);
#endif

    return inlen;
}


/*
 * Skip past some number of files on the tape.  The backend positions
 * us on the end-of-tape side of the file mark following the data we
 * want to skip.
 */

void skip_past_marks(int count)
{
    if (tape_space(T_FSF, count) != 0) {
	fprintf(stderr, "could not forward space over %d file mark(s)\n", count);
	tape_errors++;
    };
}


/* Find the last pathname component of a pathname. */

char *tail(char path[])
{
    int 	    ix = strlen(path);

    ix = strlen(path) - 1;
    for (; ix >= 0; --ix) {
        if (path[ix] == '/')
	    return &path[++ix];
    };

    return path;
}


/* Describe the tape for error messages. */

char *tape_display_name(void)
{
    if (tapename == NULL || strcmp(tapename, "-") == 0)
	return (func == LIST || func == EXTRACT)
			? "standard input" : "standard output";
    return tapename;
}


/*
 * Match a string (s) against a wildcard key.  Returns 1 if they match,
 * or 0 if they don't.
 */

FLAG match(char s[], char key[])
{
    if (*s == '\0') {
	switch (*key) {
          case '\0':
	    return TRUE;

          case '*':
	    return match(s, ++key);

	  default:
	    return FALSE;
	};
    };

    if (*key == '?')
	return match(++s, ++key);

    if (*key == '*')
	return match(s, (key + 1)) || match((s + 1), key);

    if (*s == *key)
	return match(++s, ++key);

    return FALSE;
}


/*
 * Determine if we are off the physical end of the tape.  For now, just
 * say we haven't got there yet.  There is no device-independent way to
 * know when we hit EOT, so if we do this for real, we have a program
 * that requires a pre-programmed knowledge of the tape controller in
 * use.
 */

FLAG eot(void)
{
    return FALSE;
}


/*
 * Ask the user something, and return ok if we get anything starting
 * with the letter 'y'.
 */

int yes_or_no(void)
{
    char	    buf[256];
    static FILE    *user = NULL;

    if (user == NULL) {
	/* Standard input is not always ours to read: with -f it may
	 * carry file data, and with the tape on standard input it
	 * carries the tape image itself.  In those cases answers must
	 * come from the terminal; if none exists, fail explicitly
	 * rather than reading confirmation responses from the tape
	 * data stream. */
	int 	    stdin_busy = FALSE;

	if (flag_stdio)
	    stdin_busy = (func == WRITE || func == CREATE);
	else if (tapename != NULL && strcmp(tapename, "-") == 0)
	    stdin_busy = (func == LIST || func == EXTRACT);

	if (stdin_busy) {
	    user = fopen("/dev/tty", "r");
	    if (user == NULL) {
		fprintf(stderr,
			"no terminal available for confirmation - aborting\n");
		exit(EXIT_FAILURE);
	    };
	} else {
	    user = stdin;
	};
    };

    buf[0] = '\0';
    if (fgets(buf, sizeof(buf), user) == NULL)
	return FALSE;
    return makelower((unsigned char) buf[0]) == 'y' ? TRUE : FALSE;
}


/* Convert a string to upper-case, for at most n characters */

char *upstring(char from[], char to[], int len)
{
    char	   *to1;

    to1 = to;
    for (; len--;) {
	*to = makeupper((unsigned char) *from);
        if (*from == '\0')
	    break;
	to++, from++;
    };

    return to1;
}

char *downstring(char from[], char to[], int len)
{
    char	   *to1;

    to1 = to;
    for (; len--;) {
	*to = makelower((unsigned char) *from);
        if (*from == '\0')
	    break;
	to++, from++;
    };

    return to1;
}


/* Fill an area with some character. */

void fill(char area[], int size, char c)
{
    for (; size--;)
	*(area++) = c;
}


/* Fill in nulls left by sprintf. */

void fillnull(char area[], char padchar, int len)
{
    for (; len--; area++)
        if (*area == '\0')
	    *area = padchar;
}

void output(char label[], char buf[], int num)
{
   int out = 0;
   fprintf(stderr, "%s", label);
   while (num--) {
      if (out && *buf == ' ') {
	 buf++;
	 continue;
      }
      fprintf(stderr, "%c", *buf++);
      out = 1;
   }
   fprintf(stderr, " ");
}

void dump_label(char label[])
{
   if (verbose < 2) {
      return;
   }
   if (strncmp(label, "VOL1", 4) == 0) {
      struct ansi_vol1 *vol1 = (struct ansi_vol1 *)label;
      fprintf(stderr, "hdr=VOL1 ");
      output("label=", vol1->label, 6);
      output("access=", &vol1->access, 1);
      output("owner=", vol1->owner, 14);
      output("level=", &vol1->ansi_level, 1);
      fprintf(stderr, "\n");
   } else if (strncmp(label, "HDR1", 4) == 0) {
      struct ansi_hdr1 *hdr1 = (struct ansi_hdr1 *)label;
      fprintf(stderr, "hdr=HDR1 ");
      output("name=", hdr1->name, 17);
      output("fileset=", hdr1->fileset, 6);
      output("volnum=", hdr1->volume_num, 4);
      output("filnum=", hdr1->file_num, 4);
      output("gen=", hdr1->gen, 4);
      output("genver=", hdr1->genver, 2);
      fprintf(stderr, "\n    ");
      output("created=", hdr1->created, 6);
      output("expires=", hdr1->expires, 6);
      output("access=", &hdr1->access, 1);
      output("blockcnt=", hdr1->blockcount, 6);
      output("sys=", hdr1->tapesys, 13);
      fprintf(stderr, "\n");
   } else if (strncmp(label, "HDR2", 4) == 0) {
      struct ansi_hdr2 *hdr2 = (struct ansi_hdr2 *)label;
      fprintf(stderr, "hdr=HDR2 ");
      output("recfmt=", &hdr2->recfmt, 1);
      output("blocklen=", hdr2->blocklen, 5);
      output("reclen=", hdr2->reclen, 5);
      output("density=", &hdr2->density, 1);
      output("volswitch=", &hdr2->vol_switch,1);
      fprintf(stderr, "\n    ");
      output("job=", hdr2->job, 17);
      output("recording=", hdr2->recording, 2);
      output("cc=", &hdr2->carriage_control, 1);
      output("blocked=", &hdr2->blocked_records, 1);
      output("blockoffset=", hdr2->block_offset, 2);
      fprintf(stderr, "\n");
   } else if (strncmp(label, "EOF1", 4) == 0) {
      struct ansi_hdr1 *hdr1 = (struct ansi_hdr1 *)label;
      fprintf(stderr, "hdr=EOF1 ");
      output("name=", hdr1->name, 17);
      output("fileset=", hdr1->fileset, 6);
      output("volnum=", hdr1->volume_num, 4);
      output("filnum=", hdr1->file_num, 4);
      output("gen=", hdr1->gen, 4);
      output("genver=", hdr1->genver, 2);
      fprintf(stderr, "\n    ");
      output("created=", hdr1->created, 6);
      output("expires=", hdr1->expires, 6);
      output("access=", &hdr1->access, 1);
      output("blockcnt=", hdr1->blockcount, 6);
      output("sys=", hdr1->tapesys, 13);
      fprintf(stderr, "\n");
   } else if (strncmp(label, "EOF2", 4) == 0) {
      struct ansi_hdr2 *hdr2 = (struct ansi_hdr2 *)label;
      fprintf(stderr, "hdr=EOF2 ");
      output("recfmt=", &hdr2->recfmt, 1);
      output("blocklen=", hdr2->blocklen, 5);
      output("reclen=", hdr2->reclen, 5);
      output("density=", &hdr2->density, 1);
      output("volswitch=", &hdr2->vol_switch,1);
      fprintf(stderr, "\n    ");
      output("job=", hdr2->job, 17);
      output("recording=", hdr2->recording, 2);
      output("cc=", &hdr2->carriage_control, 1);
      output("blocked=", &hdr2->blocked_records, 1);
      output("blockoffset=", hdr2->block_offset, 2);
      fprintf(stderr, "\n");
   } else if (strncmp(label, "EOV1", 4) == 0) {
      struct ansi_hdr1 *hdr1 = (struct ansi_hdr1 *)label;
      fprintf(stderr, "hdr=EOV1 ");
      output("name=", hdr1->name, 17);
      output("fileset=", hdr1->fileset, 6);
      output("volnum=", hdr1->volume_num, 4);
      output("filnum=", hdr1->file_num, 4);
      output("gen=", hdr1->gen, 4);
      output("genver=", hdr1->genver, 2);
      fprintf(stderr, "\n    ");
      output("created=", hdr1->created, 6);
      output("expires=", hdr1->expires, 6);
      output("access=", &hdr1->access, 1);
      output("blockcnt=", hdr1->blockcount, 6);
      output("sys=", hdr1->tapesys, 13);
      fprintf(stderr, "\n");
   } else if (strncmp(label, "EOV2", 4) == 0) {
      struct ansi_hdr2 *hdr2 = (struct ansi_hdr2 *)label;
      fprintf(stderr, "hdr=EOF2 ");
      output("recfmt=", &hdr2->recfmt, 1);
      output("blocklen=", hdr2->blocklen, 5);
      output("reclen=", hdr2->reclen, 5);
      output("density=", &hdr2->density, 1);
      output("volswitch=", &hdr2->vol_switch,1);
      fprintf(stderr, "\n    ");
      output("job=", hdr2->job, 17);
      output("recording=", hdr2->recording, 2);
      output("cc=", &hdr2->carriage_control, 1);
      output("blocked=", &hdr2->blocked_records, 1);
      output("blockoffset=", hdr2->block_offset, 2);
      fprintf(stderr, "\n");
   } else if (strncmp(label, "HDR3", 4) == 0) {
      fprintf(stderr, "hdr=HDR3 ");
      fprintf(stderr, "\n");
   } else if (strncmp(label, "HDR4", 4) == 0) {
      struct ansi_hdr4 *hdr4 = (struct ansi_hdr4 *)label;
      fprintf(stderr, "hdr=HDR4 ");
      output("name2=", hdr4->name2, 63);
      fprintf(stderr, "\n");
   }
}

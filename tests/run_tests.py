#!/usr/bin/env python3
"""Regression test harness for ansitape.

Usage: run_tests.py <path-to-ansitape-binary>

Each test runs in its own temporary directory with a subprocess
timeout.  Confirmed pre-existing defects are registered in
EXPECTED_FAILS; a registered test that fails is reported as
"expected failure", a registered test that passes is reported as
"FIXED - remove from registry" and counts as an error so the
registry gets cleaned up.  The suite passes when every test either
passes or is a registered expected failure.
"""

import os
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import simhtape  # noqa: E402

TIMEOUT = 30
OUTPUT_CAP = 200_000


class Fail(Exception):
    pass


def expect(cond, msg):
    if not cond:
        raise Fail(msg)


# Registry of confirmed, not-yet-fixed defects from the engineering
# work order (the section numbers live on in the test names).
# Empty since the Phase 4 date fixes: every registered defect is corrected.
EXPECTED_FAILS = {
}


class Case:
    """One test: fresh working directory, helper methods."""

    def __init__(self, binary, root, name):
        self.binary = binary
        self.name = name
        self.dir = os.path.join(root, name)
        os.makedirs(self.dir)

    def path(self, name):
        return os.path.join(self.dir, name)

    def write(self, name, data):
        mode = "wb" if isinstance(data, bytes) else "w"
        with open(self.path(name), mode) as fh:
            fh.write(data)

    def read(self, name):
        with open(self.path(name), "rb") as fh:
            return fh.read()

    def size(self, name):
        try:
            return os.path.getsize(self.path(name))
        except OSError:
            return None

    def run(self, args, stdin=None, timeout=TIMEOUT, cap=OUTPUT_CAP, cwd=None):
        try:
            proc = subprocess.run(
                [self.binary] + args,
                input=stdin,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                cwd=cwd if cwd is not None else self.dir,
                timeout=timeout,
            )
        except subprocess.TimeoutExpired:
            raise Fail("TIMEOUT after %ds (possible infinite loop): %s"
                       % (timeout, " ".join(args)))
        out = proc.stdout[:cap]
        err = proc.stderr[:cap]
        return proc.returncode, out, err

    def outdir(self):
        """Fresh extraction directory (extraction must not clobber inputs)."""
        path = os.path.join(self.dir, "out")
        if os.path.isdir(path):
            shutil.rmtree(path)
        os.makedirs(path)
        return path

    def parse_tap(self, name):
        with open(self.path(name), "rb") as fh:
            return simhtape.parse(fh.read())


# ---------------------------------------------------------------------
# Baseline behaviour (expected to pass today).
# ---------------------------------------------------------------------

def t_b01_text_roundtrip(c):
    c.write("a.txt", "hello\nworld\nthird line\n")
    rc, _, err = c.run(["-cv", "mt=t.tap", "a.txt"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    els, _ = c.parse_tap("t.tap")
    groups = simhtape.check_ansi_volume(els)
    expect(len(groups) == 1, "want 1 file, got %d" % len(groups))
    expect(groups[0][0]["name"].strip().lower() == "a.txt", "label name")
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract rc=%d" % rc)
    expect(c.read(os.path.join("out", "a.txt")) == b"hello\nworld\nthird line\n",
           "round trip differs")


def t_b02_create_stdout_equals_file(c):
    c.write("a.txt", "hello\nworld\n")
    rc, out, err = c.run(["-c", "a.txt"])
    expect(rc == 0, "stdout create rc=%d %s" % (rc, err))
    rc, _, _ = c.run(["-c", "mt=file.tap", "a.txt"])
    expect(rc == 0, "file create rc=%d" % rc)
    with open(c.path("file.tap"), "rb") as fh:
        expect(fh.read() == out, "stdout image differs from file image")


def t_b03_piped_list_extract(c):
    c.write("a.txt", "one\ntwo\n")
    rc, _, _ = c.run(["-cv", "mt=t.tap", "a.txt"])
    expect(rc == 0, "create")
    with open(c.path("t.tap"), "rb") as fh:
        image = fh.read()
    rc, out, err = c.run(["-tv"], stdin=image)
    expect(rc == 0, "piped list rc=%d %s" % (rc, err))
    expect(b"a.txt" in out, "listing lacks filename")
    out = c.outdir()
    rc, _, _ = c.run(["-x"], stdin=image, cwd=out)
    expect(rc == 0, "piped extract rc=%d" % rc)
    expect(c.read(os.path.join("out", "a.txt")) == b"one\ntwo\n", "piped round trip")


def t_b04_append_list_extract(c):
    c.write("a.txt", "first\n")
    c.write("b.txt", "second\n")
    rc, _, _ = c.run(["-cv", "mt=t.tap", "a.txt"])
    expect(rc == 0, "create")
    rc, _, err = c.run(["-rv", "mt=t.tap", "b.txt"])
    expect(rc == 0, "append rc=%d %s" % (rc, err))
    els, _ = c.parse_tap("t.tap")
    groups = simhtape.check_ansi_volume(els)
    expect(len(groups) == 2, "want 2 files after append")
    rc, out, _ = c.run(["-t", "mt=t.tap"])
    expect(rc == 0 and b"a.txt" in out and b"b.txt" in out, "list after append")
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "a.txt")) == b"first\n"
           and c.read(os.path.join("out", "b.txt")) == b"second\n", "append round trip")


def t_b05_char_device_rejected(c):
    # /dev/null is a character device everywhere: on mtio platforms it is
    # treated as a (useless) tape, on macOS the build refuses it outright.
    # Either way the operation must fail with a nonzero status.
    rc, _, err = c.run(["-t", "mt=/dev/null"])
    expect(rc != 0, "char device accepted as tape (exit 0)")
    expect(err, "no diagnostic on stderr")


def t_b06_empty_image_rejected(c):
    c.write("e.tap", b"")
    rc, _, err = c.run(["-t", "mt=e.tap"])
    expect(rc != 0, "empty image accepted")
    expect(b"VOL1" in err, "diagnostic should mention VOL1")


def t_b07_variable_crlf_roundtrip(c):
    c.write("crlf.txt", b"alpha\r\nbeta\r\n")
    rc, _, err = c.run(["-cv", "mt=t.tap", "crlf.txt"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "crlf.txt")) == b"alpha\r\nbeta\r\n", "CRLF round trip")


def t_b08_variable_no_final_newline(c):
    c.write("nn.txt", b"one\ntwo")     # final record without newline
    rc, _, err = c.run(["-cv", "mt=t.tap", "nn.txt"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    got = c.read(os.path.join("out", "nn.txt"))
    expect(got in (b"one\ntwo", b"one\ntwo\n"),
           "final record lost; got %r" % got)


def t_b08b_variable_no_newline_at_all(c):
    # A file with no newline anywhere is one record; must terminate and
    # round-trip (WO 5.1/7.3: this used to loop forever).
    c.write("nn2.txt", b"abc")
    rc, _, err = c.run(["-cv", "mt=t.tap", "nn2.txt"], timeout=15)
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    els, _ = c.parse_tap("t.tap")
    groups = simhtape.check_ansi_volume(els)
    expect(len(groups) == 1 and len(groups[0][2]) == 1, "want one file, one block")
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "nn2.txt")) in (b"abc", b"abc\n"),
           "record lost; got %r" % c.read(os.path.join("out", "nn2.txt")))


def t_b08c_empty_file_is_empty_tapefile(c):
    # An empty input file must produce a valid, structurally correct
    # file section with zero data blocks (and terminate!).
    c.write("EMPTY.TXT", b"")
    rc, _, err = c.run(["-cv", "mt=t.tap", "EMPTY.TXT"], timeout=15)
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    expect(c.size("t.tap") < 10000, "image unreasonably large: %s" % c.size("t.tap"))
    els, _ = c.parse_tap("t.tap")
    groups = simhtape.check_ansi_volume(els)
    expect(len(groups) == 1 and len(groups[0][2]) == 0, "want one empty file section")
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "EMPTY.TXT")) == b"", "empty round trip")


def t_b09_fixed_exact_full_blocks(c):
    c.write("f.bin", bytes(range(256)) * 8)   # 2048 bytes = 4 x 512
    rc, _, err = c.run(["-cv", "rf=f", "rs=512", "cc=e", "mt=t.tap", "f.bin"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "f.bin")) == bytes(range(256)) * 8,
           "fixed round trip")


def t_b10_sanitizer_clean_basic(c):
    # exercised only under test-sanitize; under a normal build this is a
    # plain round trip.
    c.write("a.txt", "x\n")
    rc, _, err = c.run(["-cv", "mt=t.tap", "a.txt"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, err = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract rc=%d %s" % (rc, err))
    expect(b"AddressSanitizer" not in err and b"runtime error" not in err,
           "sanitizer noise: %s" % err)


# ---------------------------------------------------------------------
# Registered defects (expected failures until fixed).
# ---------------------------------------------------------------------

def t_wo51_empty_input(c):
    c.write("EMPTY.TXT", b"")
    rc, _, err = c.run(["-c", "mt=t.tap", "EMPTY.TXT"])
    expect(rc == 0, "empty create rc=%d %s" % (rc, err))
    expect(c.size("t.tap") is not None and c.size("t.tap") < 10000,
           "image unreasonably large: %s" % c.size("t.tap"))
    els, _ = c.parse_tap("t.tap")             # must be structurally valid
    simhtape.check_ansi_volume(els)


def t_wo52_record_overflow(c):
    c.write("LONG.TXT", "A" * 2044 + "\n")
    rc, _, err = c.run(["-c", "mt=t.tap", "cc=e", "LONG.TXT"])
    expect(rc != 0, "oversized record silently accepted")
    expect(err, "no diagnostic")
    if c.size("t.tap"):
        els, _ = c.parse_tap("t.tap")
        simhtape.check_ansi_volume(els)


def t_wo72_fixed_exact_multiple(c):
    data = (bytes(range(256)) * 10)          # 2560 bytes = 5 x 512
    c.write("f.bin", data)
    rc, _, err = c.run(["-cv", "rf=f", "rs=512", "cc=e", "mt=t.tap", "f.bin"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "f.bin")) == data,
           "2560-byte fixed file extracted as %d bytes" % c.size(os.path.join("out", "f.bin")))


def t_wo72_fixed_partial(c):
    data = bytes(range(256)) * 10 + b"XYZ"    # 2563 bytes: short final record
    c.write("f.bin", data)
    rc, _, err = c.run(["-cv", "rf=f", "rs=512", "cc=e", "mt=t.tap", "f.bin"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "f.bin")) == data,
           "2563-byte fixed file extracted as %d bytes" % c.size(os.path.join("out", "f.bin")))


def _empty_record_tap(c, cc):
    def rec(payload):
        n = len(payload)
        return struct.pack("<I", n) + payload + (b"\0" if n % 2 else b"") + struct.pack("<I", n)

    def lbl(text):
        return rec(text.ljust(80).encode())

    mark = b"\0" * 4
    h1 = lbl("HDR1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
             + " 00001" + " 00001" + " " + "000000" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
    h2 = lbl("HDR2" + "D" + "02048" + "00020" + "0" + "0" + " " * 17 + " " * 2 + cc
             + " " + "B" + " " * 11 + "00" + " " * 28)
    e1 = lbl("EOF1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
             + " 00001" + " 00001" + " " + "000001" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
    block = rec(b"0004" + b"0009HELLO")
    return lbl("VOL1" + "VOL100" + " " * 70) + h1 + h2 + mark + block + mark + e1 + mark + mark


def t_wo75_empty_record_cc_e(c):
    c.write("t.tap", _empty_record_tap(c, "e"))
    out = c.outdir()
    rc, _, err = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract rc=%d %s" % (rc, err))
    expect(c.read(os.path.join("out", "NAME")) == b"HELLO",
           "empty record lost data: %r" % c.read(os.path.join("out", "NAME")))


def t_wo75_empty_record_cc_f(c):
    c.write("t.tap", _empty_record_tap(c, "f"))
    out = c.outdir()
    rc, _, err = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract rc=%d %s" % (rc, err))
    expect(c.read(os.path.join("out", "NAME")) == b"HELLO",
           "empty record lost data: %r" % c.read(os.path.join("out", "NAME")))


def t_b11_binary_all_256_bytes(c):
    # every byte value 0x00..0xFF, fixed records, cc=e: lossless
    data = bytes(range(256)) * 4
    c.write("b.bin", data)
    rc, _, err = c.run(["-cv", "rf=f", "rs=256", "cc=e", "mt=t.tap", "b.bin"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "b.bin")) == data, "all-256 round trip")


def t_b12_binary_record_endings(c):
    # fixed records ending in NUL, LF and other control characters
    recs = [b"A" * 5 + b"\x00", b"B" * 5 + b"\n", b"C" * 5 + b"\r",
            b"D" * 5 + b"\x1b", b"E" * 5, b"^^^^^"]
    data = b"".join(recs)
    c.write("e.bin", data)
    rc, _, err = c.run(["-cv", "rf=f", "rs=6", "cc=e", "mt=t.tap", "e.bin"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "e.bin")) == data, "record endings lost")


def t_b13_variable_circumflex_record(c):
    # a text line of only circumflex characters must survive the
    # variable-format padding rules
    c.write("cf.txt", b"^^^^\nplain\n^^^^^^^^\n")
    rc, _, err = c.run(["-cv", "mt=t.tap", "cf.txt"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "cf.txt")) == b"^^^^\nplain\n^^^^^^^^\n",
           "circumflex record mangled: %r" % c.read(os.path.join("out", "cf.txt")))


def t_b14_binary_sizes(c):
    # 512, 513, 2048, 2560 byte fixed binary files round-trip byte-exact
    import hashlib
    for size in (512, 513, 2048, 2560):
        data = bytes((i * 37 + 11) % 256 for i in range(size))
        name = "s%d.bin" % size
        c.write(name, data)
        rc, _, err = c.run(["-cv", "rf=f", "rs=512", "cc=e", "mt=t.tap", name])
        expect(rc == 0, "%d: create rc=%d %s" % (size, rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    for size in (512, 513, 2048, 2560):
        name = "s%d.bin" % size
        expect(c.read(os.path.join("out", name)) ==
               bytes((i * 37 + 11) % 256 for i in range(size)),
               "%d-byte round trip differs" % size)


def t_b15_variable_control_char_line(c):
    # cc=i strips only the trailing newline; other control bytes and
    # CRLF stay intact
    c.write("ctl.txt", b"line1\r\nline2\x07\nline3\n")
    rc, _, err = c.run(["-cv", "mt=t.tap", "ctl.txt"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", "ctl.txt")) == b"line1\r\nline2\x07\nline3\n",
           "control bytes modified: %r" % c.read(os.path.join("out", "ctl.txt")))


def t_b16_ibm_variable_rejected(c):
    # IBM variable (V) records were only relabelled, never implemented:
    # selecting them must fail explicitly.  On a build without EBCDIC
    # support the -i key itself does not exist; either way the run must
    # fail loudly instead of writing a mislabelled tape.
    c.write("a.txt", "x\n")
    rc, _, err = c.run(["-civ", "mt=t.tap", "a.txt"])
    expect(rc != 0, "IBM variable records silently written")
    expect(b"unknown key i" in err or b"not supported" in err,
           "no explanation: %s" % err)


def t_wo83_historical_date(c):
    c.write("old.txt", "x\n")
    os.utime(c.path("old.txt"), (662083200, 662083200))   # 1990-12-25 UTC (day 359)
    rc, _, err = c.run(["-cv", "mt=t.tap", "old.txt"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    els, _ = c.parse_tap("t.tap")
    groups = simhtape.check_ansi_volume(els)
    created = groups[0][0]["created"]
    expect(created == " 90359",
           "1990-12-25 should encode as ' 90359' (1-based yday), got %r" % created)
    expect(groups[0][0]["expires"].strip() == "" or
           groups[0][0]["expires"] == " 00000",
           "unspecified expiration should be blank, got %r" % groups[0][0]["expires"])


def t_wo66_append_truncates_stale(c):
    c.write("a.txt", "one\n")
    c.write("b.txt", "two\n")
    rc, _, _ = c.run(["-cv", "mt=t.tap", "a.txt"])
    expect(rc == 0, "create")
    with open(c.path("t.tap"), "ab") as fh:
        fh.write(b"GARBAGE-BEYOND-EOM")
    rc, _, err = c.run(["-rv", "mt=t.tap", "b.txt"])
    expect(rc == 0, "append rc=%d %s" % (rc, err))
    els, _ = c.parse_tap("t.tap")     # parser rejects data after EOM
    simhtape.check_ansi_volume(els)
    expect(c.size("t.tap") % 1 == 0, "size")


def t_wo55_no_path_traversal(c):
    c.write("evil.tap", _traversal_tap())
    rc, _, err = c.run(["-x", "mt=evil.tap"])
    expect(rc != 0, "traversal name accepted (exit 0)")
    expect(err, "no diagnostic")
    expect(not os.path.exists(c.path("../evil.txt")), "file escaped extraction dir")


def _traversal_tap():
    def rec(t):
        n = len(t)
        return struct.pack("<I", n) + t + (b"\0" if n % 2 else b"") + struct.pack("<I", n)

    def lbl(x):
        return rec(x.ljust(80).encode())

    mark = b"\0" * 4
    name = "../evil.txt"
    return (lbl("VOL1" + "VOL100" + " " * 70)
            + lbl("HDR1" + name.ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                  + " 00001" + " 00001" + " " + "000000" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + lbl("HDR2" + "D" + "02048" + "00020" + "0" + "0" + " " * 17 + " " * 2 + " "
                  + " " + "B" + " " * 11 + "00" + " " * 28)
            + mark + rec(b"0009PWNED") + mark
            + lbl("EOF1" + name.ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                  + " 00001" + " 00001" + " " + "000001" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + mark + mark)


def t_wo55_no_overwrite(c):
    os.makedirs(c.path("src"))
    os.makedirs(c.path("dst"))
    c.write(os.path.join("src", "victim.txt"), b"from tape\n")
    c.write(os.path.join("dst", "victim.txt"), b"original\n")
    rc, _, err = c.run(["-cv", "mt=" + c.path("t.tap"), "victim.txt"],
                       cwd=c.path("src"))
    expect(rc == 0, "create")
    rc, _, err = c.run(["-x", "mt=" + c.path("t.tap")], cwd=c.path("dst"))
    expect(rc != 0, "existing file silently overwritten")
    expect(b"original\n" == c.read(os.path.join("dst", "victim.txt")),
           "victim clobbered without -w")
    rc, _, err = c.run(["-xw", "mt=" + c.path("t.tap")], cwd=c.path("dst"))
    expect(rc == 0, "explicit -w overwrite refused: rc=%d %s" % (rc, err))
    expect(c.read(os.path.join("dst", "victim.txt")) == b"from tape\n",
           "-w did not overwrite")


def t_wo82_no_stale_label_values(c):
    # HDR2 record format character missing -> garbage block size; the
    # reader must reject the label set instead of reading with blk=0.
    def rec(t):
        n = len(t)
        return struct.pack("<I", n) + t + (b"\0" if n % 2 else b"") + struct.pack("<I", n)

    def lbl(x):
        return rec(x.ljust(80).encode())

    mark = b"\0" * 4
    bad_h2 = lbl("HDR2" + "X" + "!!!!!".ljust(5) + "!!!!!".ljust(5) + " " * 76)
    tape = (lbl("VOL1" + "VOL100" + " " * 70)
            + lbl("HDR1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                  + " 00001" + " 00001" + " " + "000000" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + bad_h2 + mark + rec(b"0005data") + mark
            + lbl("EOF1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                  + " 00001" + " 00001" + " " + "000001" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + mark + mark)
    c.write("t.tap", tape)
    rc, _, err = c.run(["-x", "mt=t.tap"])
    expect(rc != 0, "malformed HDR2 silently accepted (exit 0)")
    expect(err, "no diagnostic")


def t_wo93_decline_advances(c):
    c.write("one.txt", "first file\n")
    c.write("two.txt", "second file\n")
    rc, _, _ = c.run(["-cv", "mt=t.tap", "one.txt", "two.txt"])
    expect(rc == 0, "create")
    out = c.outdir()
    rc, _, err = c.run(["-xq", "mt=" + c.path("t.tap")], stdin=b"n\ny\n", cwd=out)
    expect(rc == 0, "extract rc=%d %s" % (rc, err))
    expect(not os.path.exists(os.path.join(c.dir, "out", "one.txt")),
           "declined file extracted anyway")
    expect(c.read(os.path.join("out", "two.txt")) == b"second file\n",
           "second file wrong: %r" % (c.read(os.path.join("out", "two.txt"))
                                      if os.path.exists(os.path.join(c.dir, "out", "two.txt"))
                                      else "MISSING"))


def t_wo94_two_closing_marks(c):
    c.write("a.txt", "x\n")
    rc, _, _ = c.run(["-cv", "mt=t.tap", "a.txt"])
    expect(rc == 0, "create")
    els, _ = c.parse_tap("t.tap")
    simhtape.check_ansi_volume(els, strict_eov=True)   # enforces exactly two marks


def t_wo54_option_validation(c):
    c.write("a.txt", "x\n")
    for bad in (["rs=abc"], ["rs=-5"], ["rs=0"], ["bs=-1"], ["bs=0"],
                ["rs=999999999999"], ["cc=x"], ["rf=x"], ["cc="], ["vo=toolongname"],
                ["mt="]):
        rc, _, err = c.run(["-cv"] + bad + ["mt=t.tap", "a.txt"])
        expect(rc != 0, "option %s accepted (exit 0)" % bad)
        expect(err, "option %s: no diagnostic" % bad)
    # incompatible sizes: record larger than block; block not a multiple
    rc, _, err = c.run(["-cv", "rs=4096", "mt=t.tap", "a.txt"])
    expect(rc != 0, "rs > bs accepted")
    rc, _, err = c.run(["-cv", "rf=f", "rs=600", "mt=t.tap", "a.txt"])
    expect(rc != 0, "block size not a multiple of fixed record size accepted")
    rc, _, err = c.run(["-tx", "mt=t.tap"])
    expect(rc != 0, "conflicting operations accepted")
    rc, _, err = c.run(["-cZ", "mt=t.tap", "a.txt"])
    expect(rc != 0, "unknown key silently ignored")
    # valid options keep working
    rc, _, err = c.run(["-cv", "rf=f", "rs=512", "cc=e", "mt=t.tap", "a.txt"])
    expect(rc == 0, "valid options rejected: %s" % err)


def t_wo94_append_validates_seekable(c):
    c.write("a.txt", "x\n")
    rc, _, err = c.run(["-cv", "mt=t.tap", "a.txt"])
    expect(rc == 0, "create")
    with open(c.path("t.tap"), "rb") as fh:
        image = fh.read()
    rc, out, err = c.run(["-rv"], stdin=image)
    expect(rc != 0, "append to pipe succeeded (exit 0)")
    expect(out == b"", "append to pipe wrote tape bytes to stdout")


def t_b17_long_filename(c):
    # 80-character filename: HDR1 carries the first 17 chars, HDR4 the
    # rest; round trip must preserve the name exactly
    name = "abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefgh"
    expect(len(name) == 80, "fixture name length")
    c.write(name, "content\n")
    rc, _, err = c.run(["-cv", "mt=t.tap", name])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    els, _ = c.parse_tap("t.tap")
    groups = simhtape.check_ansi_volume(els)
    hdr1name = groups[0][0]["name"]
    expect(hdr1name == name[:17].upper(),
           "HDR1 must hold the first 17 chars (uppercased), got %r" % hdr1name)
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract")
    expect(c.read(os.path.join("out", name)) == b"content\n", "long-name round trip")


def t_b18_filename_too_long_rejected(c):
    name = "x" * 81
    c.write(name, "content\n")
    rc, _, err = c.run(["-cv", "mt=t.tap", name])
    expect(rc != 0, "81-character name silently truncated")
    expect(b"longer than 80" in err, "no explanation: %s" % err)


def t_b19_eov_continuation(c):
    # A file continued onto a second volume (EOV labels) must be
    # reassembled transparently; the continuation image's pathname is
    # answered on stdin (WO 9.5, synthetic continuation volumes).
    def rec(t):
        n = len(t)
        return struct.pack("<I", n) + t + (b"\0" if n % 2 else b"") + struct.pack("<I", n)

    def lbl(x):
        return rec(x.ljust(80).encode())

    mark = b"\0" * 4
    name = "FILE"
    h1 = lambda vol, blk: lbl("HDR1" + name.ljust(17) + "VOL100".ljust(6)
                              + ("%04d" % vol) + "0001" + "0001" + "00"
                              + " 00001" + " 00001" + " " + blk + "UNIXTAPEV2.1".ljust(13) + " " * 7)
    h2 = lambda vs: lbl("HDR2" + "D" + "02048" + "00020" + "0" + vs + " " * 17 + " " * 2
                        + " " + " " + "B" + " " * 11 + "00" + " " * 28)
    vol1 = (lbl("VOL1" + "VOL100" + " " * 70)
            + h1(1, "000000") + h2("0") + mark
            + rec(b"0009HELLO") + mark
            + lbl("EOV1" + name.ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                  + " 00001" + " 00001" + " " + "000001" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + lbl("EOV2" + "D" + "02048" + "00020" + "0" + "0" + " " * 17 + " " * 2
                  + " " + " " + "B" + " " * 11 + "00" + " " * 28)
            + mark)
    vol2 = (lbl("VOL1" + "VOL100" + " " * 70)
            + h1(2, "000000") + h2("1") + mark
            + rec(b"0009WORLD") + mark
            + lbl("EOF1" + name.ljust(17) + "VOL100".ljust(6) + "000200010001" + "00"
                  + " 00001" + " 00001" + " " + "000001" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + lbl("EOF2" + "D" + "02048" + "00020" + "0" + "1" + " " * 17 + " " * 2
                  + " " + " " + "B" + " " * 11 + "00" + " " * 28)
            + mark + mark)
    c.write("vol1.tap", vol1)
    c.write("vol2.tap", vol2)
    out = c.outdir()
    rc, out_b, err = c.run(["-xv", "mt=" + c.path("vol1.tap")],
                           stdin=(c.path("vol2.tap") + "\n").encode(),
                           cwd=out)
    expect(rc == 0, "EOV extract rc=%d err=%s" % (rc, err))
    expect(c.read(os.path.join("out", "FILE")) == b"HELLO\nWORLD\n",
           "continued file wrong: %r" % c.read(os.path.join("out", "FILE")))


def t_b19b_eov_continuation_missing_fails(c):
    c.write("vol1.tap", b"")   # replaced below
    def rec(t):
        n = len(t)
        return struct.pack("<I", n) + t + (b"\0" if n % 2 else b"") + struct.pack("<I", n)

    def lbl(x):
        return rec(x.ljust(80).encode())

    mark = b"\0" * 4
    vol1 = (lbl("VOL1" + "VOL100" + " " * 70)
            + lbl("HDR1" + "FILE".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                  + " 00001" + " 00001" + " " + "000000" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + lbl("HDR2" + "D" + "02048" + "00020" + "0" + "0" + " " * 17 + " " * 2
                  + " " + " " + "B" + " " * 11 + "00" + " " * 28)
            + mark + rec(b"0009HELLO") + mark
            + lbl("EOV1" + "FILE".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                  + " 00001" + " 00001" + " " + "000001" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + mark)
    c.write("vol1.tap", vol1)
    out = c.outdir()
    rc, _, err = c.run(["-x", "mt=" + c.path("vol1.tap")],
                       stdin=b"", cwd=out)   # no continuation available
    expect(rc != 0, "missing continuation volume accepted")
    expect(err, "no diagnostic")


def t_b20_unwritable_output_fails(c):
    c.write("a.txt", "x\n")
    rc, _, _ = c.run(["-cv", "mt=t.tap", "a.txt"])
    expect(rc == 0, "create")
    os.makedirs(c.path("ro"))
    os.chmod(c.path("ro"), 0o555)          # read-only directory
    rc, _, err = c.run(["-x", "mt=" + c.path("t.tap")], cwd=c.path("ro"))
    os.chmod(c.path("ro"), 0o755)          # allow cleanup
    expect(rc != 0, "unwritable output reported as success")
    expect(err, "no diagnostic")


def t_b21_broken_pipe_fails(c):
    c.write("big.bin", bytes((i * 13 + 5) % 256 for i in range(200000)))
    rc, _, _ = c.run(["-cv", "rf=f", "rs=512", "cc=e", "mt=t.tap", "big.bin"])
    expect(rc == 0, "create")
    # pipe the tape to a reader that quits early: the writer must fail
    head = subprocess.Popen(["head", "-c", "100"],
                            stdin=subprocess.PIPE,
                            stdout=subprocess.DEVNULL,
                            cwd=c.dir)
    proc = subprocess.run([c.binary, "-c", "mt=-", "big.bin"],
                          stdout=head.stdin, stderr=subprocess.PIPE, cwd=c.dir)
    head.stdin.close()
    head.wait(timeout=10)
    expect(proc.returncode != 0, "broken pipe reported as success")


def t_c01_clone_image_to_image(c):
    c.write("a.txt", "clone me\n")
    rc, _, err = c.run(["-cv", "mt=src.tap", "a.txt"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    rc, _, err = c.run(["-b", "mt1=src.tap", "mt2=dst.tap"])
    expect(rc == 0, "clone rc=%d %s" % (rc, err))
    expect(c.read("src.tap") == c.read("dst.tap"), "clone not byte-identical")
    els, _ = c.parse_tap("dst.tap")
    simhtape.check_ansi_volume(els)


def t_c02_clone_stream(c):
    data = bytes((i * 91 + 7) % 256 for i in range(5000))
    c.write("raw.bin", data)
    rc, _, err = c.run(["-cv", "rf=f", "rs=512", "cc=e", "mt=src.tap", "raw.bin"])
    expect(rc == 0, "create rc=%d %s" % (rc, err))
    with open(c.path("src.tap"), "rb") as fh:
        image = fh.read()
    rc, _, err = c.run(["-b", "mt2=dst.tap"], stdin=image)
    expect(rc == 0, "stream clone rc=%d %s" % (rc, err))
    expect(c.read("dst.tap") == image, "stream clone differs")
    rc, out, err = c.run(["-b", "mt=src.tap", "mt2=-"])
    expect(rc == 0, "clone to stdout rc=%d %s" % (rc, err))
    expect(out == image, "stdout clone differs")


def t_c03_clone_nonansi(c):
    # arbitrary records, consecutive mid-tape marks, an error-flagged
    # record and an explicit EOM: preserved verbatim
    def rec(b, flag=False):
        n = len(b) | (0x80000000 if flag else 0)
        return struct.pack("<I", n) + b + (b"\0" if len(b) % 2 else b"") + struct.pack("<I", n)

    image = (rec(b"\xff\x00\xde\xad" * 20)     # binary payload
             + rec(b"not an ansi label at all")
             + struct.pack("<I", 0) + struct.pack("<I", 0)  # consecutive marks
             + rec(b"\x01\x02\x03", flag=True)              # error-flagged
             + rec(b"odd length record!")
             + struct.pack("<I", 0xFFFFFFFF))               # EOM
    c.write("nonansi.tap", image)
    rc, _, err = c.run(["-b", "mt1=nonansi.tap", "mt2=copy.tap"])
    expect(rc == 0, "clone rc=%d %s" % (rc, err))
    expect(c.read("copy.tap") == image, "non-ANSI clone not byte-identical")


def t_c04_clone_same_file_rejected(c):
    c.write("a.txt", "x\n")
    rc, _, _ = c.run(["-cv", "mt=src.tap", "a.txt"])
    expect(rc == 0, "create")
    rc, _, err = c.run(["-b", "mt1=src.tap", "mt2=src.tap"])
    expect(rc != 0, "cloning a file onto itself succeeded")
    expect(err, "no diagnostic")


def t_c05_clone_malformed_source(c):
    c.write("bad.tap", b"\x10\x00\x00\x00only-5-bytes")
    rc, _, err = c.run(["-b", "mt1=bad.tap", "mt2=dst.tap"])
    expect(rc != 0, "malformed source accepted")
    expect(err, "no diagnostic")
    expect(not os.path.exists(c.path("dst.tap")),
           "partial clone destination left behind")


def t_c06_clone_device_dest_requires_w(c):
    # On the mocked-mtio build /dev/null is a character device; writing
    # there requires -w.  On builds without mtio the refusal message
    # differs but the failure does not.
    c.write("a.txt", "x\n")
    rc, _, _ = c.run(["-cv", "mt=src.tap", "a.txt"])
    expect(rc == 0, "create")
    rc, _, err = c.run(["-b", "mt1=src.tap", "mt2=/dev/null"])
    expect(rc != 0, "physical destination accepted without -w")
    expect(err, "no diagnostic")


def t_c07_clone_destination_syntax(c):
    # mt2= is REQUIRED for -b; filenames are not destinations; mt2=
    # is invalid without -b; mt1= aliases mt=.
    c.write("a.txt", "x\n")
    rc, _, _ = c.run(["-cv", "mt=src.tap", "a.txt"])
    expect(rc == 0, "create")
    with open(c.path("src.tap"), "rb") as fh:
        image = fh.read()

    rc, _, err = c.run(["-b", "mt1=src.tap"])          # no mt2
    expect(rc != 0, "clone without mt2 succeeded")
    expect(b"usage" in err, "no usage hint: %s" % err)

    rc, _, err = c.run(["-b", "mt1=src.tap", "dst.tap"])  # filename as dest
    expect(rc != 0, "filename destination accepted")
    expect(b"mt2" in err, "no explanation: %s" % err)

    rc, _, err = c.run(["-t", "mt=t.tap", "mt2=x.tap"])   # mt2 without -b
    expect(rc != 0, "mt2 accepted without -b")
    expect(b"only valid with -b" in err, "no explanation: %s" % err)

    rc, _, err = c.run(["-b", "mt1=", "mt2=dst.tap"])     # empty source name
    expect(rc != 0, "empty mt1 accepted")
    rc, _, err = c.run(["-b", "mt1=src.tap", "mt2="])     # empty dest name
    expect(rc != 0, "empty mt2 accepted")

    # alias: mt= as the source works
    rc, _, err = c.run(["-b", "mt=src.tap", "mt2=dst.tap"])
    expect(rc == 0, "alias mt= rejected: rc=%d %s" % (rc, err))
    expect(c.read("dst.tap") == image, "alias clone differs")


# --- WO 14.3: SIMH container edge cases ------------------------------

def _ansi_frame(record_payloads):
    """Wrap a minimal valid ANSI volume around the given data records."""
    def rec(b):
        n = len(b)
        return struct.pack("<I", n) + b + (b"\0" if n % 2 else b"") + struct.pack("<I", n)

    def lbl(x):
        return rec(x.ljust(80).encode())

    mark = b"\0" * 4
    return (lbl("VOL1" + "VOL100" + " " * 70)
            + lbl("HDR1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                  + " 00001" + " 00001" + " " + "000000" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + lbl("HDR2" + "D" + "02048" + "00020" + "0" + "0" + " " * 17 + " " * 2
                  + " " + " " + "B" + " " * 11 + "00" + " " * 28)
            + mark
            + b"".join(rec(p) for p in record_payloads)
            + mark
            + lbl("EOF1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                  + " 00001" + " 00001" + " " + ("%06d" % len(record_payloads))
                  + "UNIXTAPEV2.1".ljust(13) + " " * 7)
            + mark + mark)


def t_b23_simh_mismatched_metadata(c):
    good = _ansi_frame([b"0009HELLO"])
    bad = good[:-4] + struct.pack("<I", 1234)   # corrupt the LAST trailing word
    c.write("t.tap", bad)
    rc, _, err = c.run(["-t", "mt=t.tap"])
    expect(rc != 0, "mismatched metadata silently accepted")
    expect(err, "no diagnostic")


def t_b24_simh_eom_marker(c):
    # data followed by an explicit EOM marker must read cleanly
    good = _ansi_frame([b"0009HELLO"])
    c.write("t.tap", good + struct.pack("<I", 0xFFFFFFFF))
    rc, _, err = c.run(["-t", "mt=t.tap"])
    expect(rc == 0, "EOM marker rejected: rc=%d %s" % (rc, err))
    out = c.outdir()
    rc, _, _ = c.run(["-x", "mt=" + c.path("t.tap")], cwd=out)
    expect(rc == 0, "extract with EOM rc=%d" % rc)
    expect(c.read(os.path.join("out", "NAME")) == b"HELLO\n", "EOM extract wrong")


def t_b25_simh_error_flagged_record(c):
    # an error-flagged data record must be reported, not silently used
    def rec(b, flag=False):
        n = len(b) | (0x80000000 if flag else 0)
        return struct.pack("<I", n) + b + (b"\0" if n % 2 else b"") + struct.pack("<I", n)

    def lbl(x):
        return rec(x.ljust(80).encode())

    mark = b"\0" * 4
    tainted = (lbl("VOL1" + "VOL100" + " " * 70)
               + lbl("HDR1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                     + " 00001" + " 00001" + " " + "000000" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
               + lbl("HDR2" + "D" + "02048" + "00020" + "0" + "0" + " " * 17 + " " * 2
                     + " " + " " + "B" + " " * 11 + "00" + " " * 28)
               + mark + rec(b"0009HELLO", flag=True) + mark
               + lbl("EOF1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
                     + " 00001" + " 00001" + " " + "000001" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
               + mark + mark)
    c.write("t.tap", tainted)
    rc, _, err = c.run(["-x", "mt=t.tap"])
    expect(rc != 0, "error-flagged record silently accepted")
    expect(b"error-flagged" in err, "no explanation: %s" % err)


def lbl_vol1():
    return ("VOL1" + "VOL100" + " " * 70).ljust(80).encode()


def lbl_hdr():
    return ("HDR1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
            + " 00001" + " 00001" + " " + "000000" + "UNIXTAPEV2.1".ljust(13)
            + " " * 7).ljust(80).encode()


def lbl_eof():
    return ("EOF1" + "NAME".ljust(17) + "VOL100".ljust(6) + "000100010001" + "00"
            + " 00001" + " 00001" + " " + "000001" + "UNIXTAPEV2.1".ljust(13)
            + " " * 7).ljust(80).encode()


def t_b26_simh_truncated_leading_word(c):
    good = _ansi_frame([b"0009HELLO"])
    c.write("t.tap", good[:-30])   # cut inside the trailing structures
    rc, _, err = c.run(["-t", "mt=t.tap"])
    expect(rc != 0, "truncated image silently accepted")
    expect(err, "no diagnostic")


def t_b27_simh_invalid_length(c):
    # an error flag with zero length is meaningless: reject (the record
    # must sit inside the volume where it is actually read)
    def rec(b, flag=False):
        n = len(b) | (0x80000000 if flag else 0)
        return struct.pack("<I", n) + b + (b"\0" if n % 2 else b"") + struct.pack("<I", n)

    def lbl(x):
        return rec(x.ljust(80).encode())

    mark = b"\0" * 4
    c.write("t.tap", (lbl("VOL1" + "VOL100" + " " * 70)
                      + lbl("HDR1" + "NAME".ljust(17) + "VOL100".ljust(6)
                            + "000100010001" + "00" + " 00001" + " 00001" + " "
                            + "000000" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
                      + lbl("HDR2" + "D" + "02048" + "00020" + "0" + "0"
                            + " " * 17 + " " * 2 + " " + " " + "B" + " " * 11
                            + "00" + " " * 28)
                      + mark + rec(b"", flag=True) + mark
                      + lbl("EOF1" + "NAME".ljust(17) + "VOL100".ljust(6)
                            + "000100010001" + "00" + " 00001" + " 00001" + " "
                            + "000001" + "UNIXTAPEV2.1".ljust(13) + " " * 7)
                      + mark + mark))
    rc, _, err = c.run(["-x", "mt=t.tap"])
    expect(rc != 0, "invalid zero-length error record accepted")
    expect(err, "no diagnostic")


ALL_TESTS = [
    t_b01_text_roundtrip,
    t_b02_create_stdout_equals_file,
    t_b03_piped_list_extract,
    t_b04_append_list_extract,
    t_b05_char_device_rejected,
    t_b06_empty_image_rejected,
    t_b07_variable_crlf_roundtrip,
    t_b08_variable_no_final_newline,
    t_b08b_variable_no_newline_at_all,
    t_b08c_empty_file_is_empty_tapefile,
    t_b09_fixed_exact_full_blocks,
    t_b10_sanitizer_clean_basic,
    t_wo51_empty_input,
    t_wo52_record_overflow,
    t_wo72_fixed_exact_multiple,
    t_wo72_fixed_partial,
    t_wo75_empty_record_cc_e,
    t_wo75_empty_record_cc_f,
    t_b15_variable_control_char_line,
    t_b16_ibm_variable_rejected,
    t_b17_long_filename,
    t_b18_filename_too_long_rejected,
    t_b19_eov_continuation,
    t_b19b_eov_continuation_missing_fails,
    t_b20_unwritable_output_fails,
    t_b21_broken_pipe_fails,
    t_c01_clone_image_to_image,
    t_c02_clone_stream,
    t_c03_clone_nonansi,
    t_c04_clone_same_file_rejected,
    t_c05_clone_malformed_source,
    t_c06_clone_device_dest_requires_w,
    t_c07_clone_destination_syntax,
    t_b23_simh_mismatched_metadata,
    t_b24_simh_eom_marker,
    t_b25_simh_error_flagged_record,
    t_b26_simh_truncated_leading_word,
    t_b27_simh_invalid_length,
    t_wo83_historical_date,
    t_wo66_append_truncates_stale,
    t_wo55_no_path_traversal,
    t_wo55_no_overwrite,
    t_wo82_no_stale_label_values,
    t_wo93_decline_advances,
    t_wo94_two_closing_marks,
    t_wo54_option_validation,
    t_wo94_append_validates_seekable,
]


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    binary = os.path.abspath(sys.argv[1])
    if not os.path.isfile(binary) or not os.access(binary, os.X_OK):
        print("binary %s missing or not executable" % binary, file=sys.stderr)
        return 2

    root = tempfile.mkdtemp(prefix="ansitape-regression-")
    passed, expected, failed, stale = [], [], [], []
    try:
        for fn in ALL_TESTS:
            case = Case(binary, root, fn.__name__)
            try:
                fn(case)
                if fn.__name__ in EXPECTED_FAILS:
                    stale.append(fn.__name__)
                    print("FIXED (remove from EXPECTED_FAILS): %s" % fn.__name__)
                else:
                    passed.append(fn.__name__)
                    print("pass: %s" % fn.__name__)
            except Exception as exc:  # Fail or any fixture/logic error: both are failures
                if fn.__name__ in EXPECTED_FAILS:
                    expected.append(fn.__name__)
                    print("expected failure: %s [%s]" % (fn.__name__, EXPECTED_FAILS[fn.__name__]))
                else:
                    failed.append((fn.__name__, repr(exc)))
                    print("FAIL: %s: %r" % (fn.__name__, exc))
            if os.path.isdir(case.dir):
                shutil.rmtree(case.dir)   # clean up generated files
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print("\n%d passed, %d expected failures, %d failed, %d stale registry entries"
          % (len(passed), len(expected), len(failed), len(stale)))
    if failed:
        print("FAILURES:")
        for name, msg in failed:
            print("  %s: %s" % (name, msg))
    if stale:
        print("STALE EXPECTED_FAILS (now passing): update EXPECTED_FAILS in run_tests.py")
    return 1 if (failed or stale) else 0


if __name__ == "__main__":
    sys.exit(main())

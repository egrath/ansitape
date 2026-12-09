#!/usr/bin/env python3
"""Independent SIMH tape image parser for ansitape regression tests.

Deliberately implements the SIMH magnetic tape representation from
scratch (no shared code with the C implementation) so that images
produced by ansitape are validated by an independent reader.

Format (per the SIMH magnetic tape documentation):
  - Each record is framed by two 32-bit little-endian length words.
  - Payload length n; one uncounted pad byte when n is odd.
  - Length 0x00000000         -> tape mark.
  - Length 0xFFFFFFFF         -> end of medium.
  - Length | 0x80000000       -> error-flagged record (n = length & mask).
"""

import struct

MARK = 0
EOM = 0xFFFFFFFF
ERROR_FLAG = 0x80000000


class TapeFormatError(Exception):
    """Raised when an image violates the SIMH tape representation."""

    def __init__(self, kind, offset, detail=""):
        self.kind = kind          # machine readable classification
        self.offset = offset
        self.detail = detail
        super().__init__("offset %d: %s%s" % (offset, kind, detail and (": " + detail) or ""))


class Record:
    __slots__ = ("payload", "error_flag")

    def __init__(self, payload, error_flag=False):
        self.payload = payload
        self.error_flag = error_flag

    def __repr__(self):
        return "Record(%d bytes%s)" % (len(self.payload),
                                       ", error-flagged" if self.error_flag else "")


class Mark:
    def __repr__(self):
        return "Mark"


def _le32(data, off):
    if off + 4 > len(data):
        raise TapeFormatError("truncated-metadata", off)
    return struct.unpack_from("<I", data, off)[0]


def parse(data):
    """Parse a complete image.

    Returns (elements, saw_eom) where elements is a list of Record/Mark.
    Raises TapeFormatError on any framing violation, truncation or
    mismatched metadata.  Stops at an explicit EOM marker; any bytes
    beyond it are checked to be absent (nothing may follow EOM).
    """
    elements = []
    off = 0
    saw_eom = False
    while off < len(data):
        leading = _le32(data, off)
        if leading == EOM:
            saw_eom = True
            off += 4
            if off != len(data):
                raise TapeFormatError("data-after-eom", off,
                                      "%d trailing bytes" % (len(data) - off))
            break
        if leading == MARK:
            elements.append(Mark())
            off += 4
            continue
        n = leading
        error_flag = bool(n & ERROR_FLAG)
        if error_flag:
            n &= ~ERROR_FLAG
        if n == 0:
            raise TapeFormatError("invalid-record-length", off,
                                  "error flag with zero length")
        payload = data[off + 4: off + 4 + n]
        if len(payload) < n:
            raise TapeFormatError("truncated-payload", off,
                                  "want %d, got %d" % (n, len(payload)))
        p = off + 4 + n
        pad = n & 1
        if pad:
            if p + 1 > len(data):
                raise TapeFormatError("truncated-padding", p)
            p += 1
        trailing = _le32(data, p)
        if trailing != leading:
            raise TapeFormatError("metadata-mismatch", p,
                                  "leading %08x trailing %08x" % (leading, trailing))
        elements.append(Record(payload, error_flag))
        off = p + 4
    return elements, saw_eom


# ---------------------------------------------------------------------
# ANSI label helpers (ISO 1001 / ANSI X3.27 style 80-byte records).
# ---------------------------------------------------------------------

def label_id(element):
    """Return the 4-character label identifier ('VOL1', 'HDR1', ...)."""
    if not isinstance(element, Record):
        raise AssertionError("label position holds %r" % (element,))
    if len(element.payload) != 80:
        raise AssertionError("label record is %d bytes, not 80" % len(element.payload))
    return element.payload[0:4].decode("ascii", "replace")


def parse_hdr1(element):
    p = element.payload
    assert label_id(element) in ("HDR1", "EOF1", "EOV1")
    return {
        "name": p[4:21].decode("latin1"),
        "fileset": p[21:27].decode("latin1"),
        "volume": p[27:31].decode("latin1"),
        "file": p[31:35].decode("latin1"),
        "generation": p[35:39].decode("latin1"),
        "version": p[39:41].decode("latin1"),
        "created": p[41:47].decode("latin1"),
        "expires": p[47:53].decode("latin1"),
        "access": p[53:54].decode("latin1"),
        "blockcount": p[54:60].decode("latin1"),
        "system": p[60:73].decode("latin1"),
    }


def parse_hdr2(element):
    p = element.payload
    assert label_id(element) in ("HDR2", "EOF2", "EOV2")
    return {
        "recfmt": p[4:5].decode("latin1"),
        "blocklen": p[5:10].decode("latin1"),
        "reclen": p[10:15].decode("latin1"),
        "density": p[15:16].decode("latin1"),
        "volswitch": p[16:17].decode("latin1"),
        "carriage": p[36:37].decode("latin1"),
        "blocked": p[38:39].decode("latin1"),
        "offset": p[49:51].decode("latin1"),
    }


def check_ansi_volume(elements, expect_files=None, strict_eov=False):
    """Validate the logical structure produced by ansitape -c/-r.

    VOL1, then per file: HDR labels, mark, data blocks, mark, trailer
    labels, mark.  Logical end of volume is a double tape mark
    (ISO 1001).  With strict_eov the exact closing mark count is
    enforced; otherwise a historical three-mark tail is tolerated.
    Returns the list of (hdr1, hdr2, [data...]) groups.
    """
    if not elements:
        raise AssertionError("empty tape")
    pos = 0
    if label_id(elements[pos]) != "VOL1":
        raise AssertionError("tape does not start with VOL1")
    pos += 1
    files = []
    while pos < len(elements):
        remaining = elements[pos:]
        if len(remaining) == 1 and isinstance(remaining[0], Mark):
            return files            # trailer mark + one closing mark = logical EOV
        if len(remaining) == 2 and isinstance(remaining[0], Mark) and isinstance(remaining[1], Mark):
            if files and strict_eov:
                # trailer mark already counted: this is a third mark
                raise AssertionError("three closing tape marks (logical EOV is a double mark)")
            if not files:
                return files        # empty volume: VOL1 + double mark is correct
            if strict_eov:
                raise AssertionError("three closing tape marks (logical EOV is a double mark)")
            return files            # historical 3-mark tail tolerated
        if isinstance(remaining[0], Mark):
            raise AssertionError("trailing garbage after closing tape mark")
        hdr1 = parse_hdr1(remaining[0])
        hdr2 = None
        pos += 1
        while pos < len(elements) and isinstance(elements[pos], Record) \
                and label_id(elements[pos]).startswith("HDR"):
            lid = label_id(elements[pos])
            if lid == "HDR2":
                hdr2 = parse_hdr2(elements[pos])
            pos += 1
        if not (isinstance(elements[pos], Mark)):
            raise AssertionError("no tape mark after header labels")
        pos += 1
        data = []
        while pos < len(elements) and isinstance(elements[pos], Record) \
                and not label_id_is_label(elements[pos]):
            data.append(elements[pos])
            pos += 1
        if not isinstance(elements[pos], Mark):
            raise AssertionError("no tape mark after data")
        pos += 1
        if label_id(elements[pos])[:3] not in ("EOF", "EOV"):
            raise AssertionError("no trailer labels after data mark")
        trailers = []
        while pos < len(elements) and isinstance(elements[pos], Record) \
                and label_id(elements[pos]).startswith(("EOF", "EOV")):
            trailers.append(elements[pos])
            pos += 1
        if not isinstance(elements[pos], Mark):
            raise AssertionError("no tape mark after trailer labels")
        pos += 1
        if hdr1["blockcount"] != "000000":
            raise AssertionError("HDR1 blockcount must be zero, got %s" % hdr1["blockcount"])
        if trailers:
            tcount = parse_hdr1(trailers[0])["blockcount"]
            if tcount != "%06d" % len(data):
                raise AssertionError(
                    "trailer blockcount %s != %d data blocks" % (tcount, len(data)))
        files.append((hdr1, hdr2, data, trailers))
    raise AssertionError("volume set not terminated by double tape mark")


def label_id_is_label(element):
    """True if the record looks like one of the 80-byte label records."""
    if len(element.payload) != 80:
        return False
    ident = element.payload[0:3]
    return ident in (b"VOL", b"HDR", b"EOF", b"EOV")


# ---------------------------------------------------------------------

if __name__ == "__main__":
    import sys
    for path in sys.argv[1:]:
        with open(path, "rb") as fh:
            data = fh.read()
        try:
            elements, eom = parse(data)
            print("%s: %d elements, eom=%s" % (path, len(elements), eom))
            for e in elements:
                print("  ", e if isinstance(e, Mark)
                      else "data %d bytes%s" % (len(e.payload),
                                                " [ERROR]" if e.error_flag else ""),
                      repr(e.payload[:40]) if isinstance(e, Record) else "")
        except TapeFormatError as exc:
            print("%s: FORMAT ERROR: %s" % (path, exc))
            sys.exit(1)

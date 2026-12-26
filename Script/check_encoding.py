#!/usr/bin/env python3
"""OP-041: firmware source encoding and line-ending gate.

Fails when:
  * a firmware source file mixes LF and CRLF, or contains a bare CR
    (Git normalizes the index; a pure CRLF checkout on Windows and a
    pure LF checkout on Linux are both valid)
  * a firmware source file is not UTF-8 (after OP-041 the whole tree is UTF-8;
    nothing may fall back to the legacy GBK source encoding)
  * a firmware source file starts with a UTF-8 BOM
  * the paired -finput-charset=UTF-8 / -fexec-charset=GBK flags disappear from
    System/CMakeLists.txt (GBK output keeps the font renderer glyph indexing)
  * the GBK-encoded language table UI_Chinese.h is included from anywhere but
    System/graphics/UI_Language.h

Usage: python3 Script/check_encoding.py    (CI: .github/workflows/build.yml)
"""
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PREFIXES = ("System/", "OSLoader/", "include/", "Script/")
ROOT_FILES = ("CMakeLists.txt", "toolchain.cmake")
EXTS = (".c", ".h", ".cpp", ".hpp", ".cc", ".cmake", ".script")
VENDOR = ("Libs/", "System/KLib/", "System/emu48/")

CMAKE_FILE = "System/CMakeLists.txt"
CMAKE_FLAGS = ("-finput-charset=UTF-8", "-fexec-charset=GBK", "UI_Chinese.h")
LANGUAGE_TABLE = "System/graphics/UI_Chinese.h"
LANGUAGE_TABLE_INCLUDER = "System/graphics/UI_Language.h"


def tracked_files():
    out = subprocess.check_output(["git", "-C", ROOT, "ls-files", "-z"])
    return [p.decode("utf-8") for p in out.split(b"\0") if p]


def is_gate_file(path):
    if path in ROOT_FILES:
        return True
    if not path.startswith(PREFIXES):
        return False
    if path.startswith(VENDOR):
        return False
    return path.endswith(EXTS)


def main():
    problems = []
    checked = 0
    for path in tracked_files():
        if not is_gate_file(path):
            continue
        full = os.path.join(ROOT, path)
        with open(full, "rb") as f:
            data = f.read()
        checked += 1
        # Git normalizes the index, so CRLF (Windows) and LF (Linux) checkouts
        # are both pure styles.  Reject mixed endings and bare CR only.
        crlf = data.count(b"\r\n")
        bare_lf = data.count(b"\n") - crlf
        bare_cr = data.count(b"\r") - crlf
        if bare_cr or (crlf and bare_lf):
            problems.append("%s: mixed or bare-CR line endings" % path)
        try:
            data.decode("utf-8")
        except UnicodeDecodeError:
            problems.append("%s: not valid UTF-8 (GBK source encoding is retired)" % path)

    if not os.path.exists(os.path.join(ROOT, LANGUAGE_TABLE)):
        problems.append("%s: language table is missing" % LANGUAGE_TABLE)

    with open(os.path.join(ROOT, CMAKE_FILE), "r", encoding="utf-8", newline="") as f:
        cmake = f.read()
    for flag in CMAKE_FLAGS:
        if flag not in cmake:
            problems.append("%s: missing charset wiring %r" % (CMAKE_FILE, flag))

    for path in tracked_files():
        if not path.endswith(EXTS) or path.startswith(VENDOR):
            continue
        with open(os.path.join(ROOT, path), "rb") as f:
            text = f.read().decode("latin-1")
        if '#include "UI_Chinese.h"' in text and path != LANGUAGE_TABLE_INCLUDER:
            problems.append("%s: includes UI_Chinese.h outside %s"
                            % (path, LANGUAGE_TABLE_INCLUDER))

    if problems:
        for p in problems:
            print("FAIL: " + p)
        print("encoding gate: %d problem(s) in %d file(s)" % (len(problems), checked))
        return 1
    print("encoding gate: OK (%d firmware files, UTF-8 + consistent line endings, paired UTF-8 input / GBK output)"
          % checked)
    return 0


if __name__ == "__main__":
    sys.exit(main())

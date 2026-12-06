#!/usr/bin/env python3
"""Convert a MIFARE .keys text list into fixed 12-byte records + health check.

Input:  one 12-hex-digit key per line; blank lines and '#' comments skipped.
        Inline '#' comments after a key are allowed and stripped.
Output: pure concatenation of 12-byte ASCII records, no separators, deduped,
        order preserved.

Exit codes: 0 ok, 1 bad input, 2 health check failed.
"""

import argparse
import re
import sys

KEY = re.compile(r"^[0-9A-F]{12}$")


def load(src):
    keys, bad, dupes, seen = [], [], 0, set()
    with open(src, "r", encoding="utf-8", errors="replace") as f:
        for lineno, raw in enumerate(f, 1):
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            tok = line.upper()
            if not KEY.match(tok):
                bad.append((lineno, raw.rstrip("\n")))
                continue
            if tok in seen:
                dupes += 1
                continue
            seen.add(tok)
            keys.append(tok)
    return keys, bad, dupes


def check(path, expect_count=None):
    """Re-read the artifact and verify structure. Returns list of problems."""
    problems = []
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError as e:
        return [f"cannot reopen output: {e}"]

    size = len(data)
    print(f"size            {size} bytes")
    if size == 0:
        return problems + ["file is empty"]

    rem = size % 12
    print(f"size % 12       {rem}")
    if rem:
        problems.append(f"{rem} trailing bytes - tail is misaligned, alignment is broken from byte {size - rem} on")
        data = data[: size - rem]

    try:
        text = data.decode("ascii")
    except UnicodeDecodeError as e:
        return problems + [f"non-ASCII byte at offset {e.start} - a stray BOM or space?"]

    recs = [text[i : i + 12] for i in range(0, len(text), 12)]
    print(f"records         {len(recs)}")

    if expect_count is not None:
        print(f"expected        {expect_count}")
        if len(recs) != expect_count:
            problems.append(f"record count {len(recs)} != {expect_count} written keys")

    offenders = [(i, r) for i, r in enumerate(recs) if not KEY.match(r)]
    for i, r in offenders[:10]:
        problems.append(f"record {i} is not 12 hex digits: {r!r}")
    if len(recs) != len(set(recs)):
        problems.append(f"{len(recs) - len(set(recs))} duplicate record(s) survived")

    # alignment fingerprint: these are the records a shifted file would corrupt
    first, last = recs[0], recs[-1]
    print(f"first           {first}")
    print(f"last            {last}")
    if not KEY.match(first) or not KEY.match(last):
        problems.append("first/last record malformed")

    # seek-by-index works the way the firmware does it
    mid = len(recs) // 2
    with open(path, "rb") as f:
        f.seek(mid * 12)
        if f.read(12).decode("ascii", "replace") != recs[mid]:
            problems.append(f"random access at record {mid} returns the wrong bytes")

    for sentinel in ("FFFFFFFFFFFF", "000000000000"):
        if sentinel in set(recs):
            print(f"sentinel        {sentinel} present")

    return problems


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input")
    ap.add_argument("output", nargs="?", help="default: input with .bin suffix")
    ap.add_argument("--check-only", action="store_true", help="skip writing, only check input as an existing .bin")
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--no-dedupe", action="store_true")
    args = ap.parse_args()

    out = args.output or re.sub(r"\.(keys?|dic|txt)$", "", args.input, flags=re.I) + ".bin"

    if args.check_only:
        problems = check(args.input)
        for p in problems:
            print(f"  FAIL {p}")
        return 2 if problems else 0

    keys, bad, dupes = load(args.input)
    print(f"parsed          {len(keys)} unique keys")
    print(f"duplicates      {dupes} dropped")
    print(f"bad lines       {len(bad)}")
    for lineno, content in bad[:10]:
        print(f"  line {lineno}: {content!r}")

    if bad and not args.force:
        print("-> fix these or pass --force")
        return 1
    if not keys:
        print("-> no valid keys")
        return 1

    with open(out, "wb") as f:
        f.write("".join(keys).encode("ascii"))
    print(f"wrote           {out}")

    problems = check(out, expect_count=len(keys))
    if problems:
        for p in problems:
            print(f"  FAIL {p}")
        return 2
    print("HEALTHY")
    return 0


if __name__ == "__main__":
    sys.exit(main())
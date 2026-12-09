#!/usr/bin/env python3
"""Differential test against installed GNU date in the C locale and UTC."""
import os
import subprocess
import sys

env = dict(os.environ, LC_ALL="C", TZ="UTC0")
if b"GNU coreutils" not in subprocess.check_output(["date", "--version"], env=env):
    sys.exit("GNU date is required")
helper = sys.argv[1]
flags = ["", "-", "_", "0", "^", "#", "1", "12", "-12", "_12",
         "012", "^12", "#12", "^#12", "#^12", "-_12", "_-12"]
specs = "YyCmdeHkIlMSpPaAbBhjuwqUWVGgFTRDcxXrnt%Q"
for name, date in [("normal", "2024-02-05 03:04:05"),
                   ("early", "0001-02-05 03:04:05")]:
    for spec in specs:
        formats = ["%" + flag + spec for flag in flags]
        fmt = "|".join(formats)
        expected = subprocess.check_output(["date", "-d", date, "+" + fmt], env=env)[:-1]
        actual = subprocess.check_output([helper, name, fmt], env=env)
        if actual != expected:
            for form, a, e in zip(formats, actual.split(b"|"), expected.split(b"|")):
                if a != e:
                    print(f"{date} {form}: got {a!r}, expected {e!r}", file=sys.stderr)
            sys.exit(1)
print("GNU date modifier comparison passed")

#!/usr/bin/env python3
"""Copy missing or size-mismatched files from src tree to dst tree."""
import os
import shutil
import sys

src, dst = sys.argv[1], sys.argv[2]
copied = 0
missing = 0
for root, dirs, files in os.walk(src):
    rel = os.path.relpath(root, src)
    droot = dst if rel == "." else os.path.join(dst, rel)
    os.makedirs(droot, exist_ok=True)
    for name in files:
        sp = os.path.join(root, name)
        dp = os.path.join(droot, name)
        try:
            sst = os.lstat(sp)
            dst_st = os.lstat(dp)
        except FileNotFoundError:
            dst_st = None
        need = dst_st is None
        if not need:
            if os.path.islink(sp):
                need = not os.path.islink(dp) or os.readlink(sp) != os.readlink(dp)
            elif os.path.islink(dp) or dst_st.st_size != sst.st_size:
                need = True
        if need:
            if os.path.lexists(dp):
                os.unlink(dp)
            if os.path.islink(sp):
                os.symlink(os.readlink(sp), dp)
            else:
                shutil.copy2(sp, dp)
            copied += 1
            if dst_st is None:
                missing += 1
print(f"copied={copied} missing={missing}")

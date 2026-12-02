#!/usr/bin/env python3
"""Verification suite for FXP V2.1-dev MAIN RX651 V01-13 firmware build & TX/CW-only PA fuse."""

from __future__ import annotations

import hashlib
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FXP_DIR = ROOT / "fxp"
PATCH_DIR = ROOT / "patch"
OUT_SFL = ROOT / "outputs/fxp-v2.1-dev/FTX-1_MAIN_V0113.SFL"
MARS_SFL = ROOT / "outputs/fxp-v2.1-dev/FTX-1_MAIN_V0113-uv-wide-usa-mars.SFL"
TOOLCHAIN = ROOT / "work/tools/ftx1-gnurx/selected/bin"
STOCK_SFL = ROOT / "work/fw/FTX-1_MAIN_V0113.SFL"

sys.path.insert(0, str(FXP_DIR))
sys.path.insert(0, str(PATCH_DIR))
import build_fxp_main  # noqa: E402
from build_ft8_main import (  # noqa: E402
    BASES,
    C2_CODE,
    C2_LIMIT,
    C4_CODE,
    C4_LIMIT,
    MAIN_APP_LIMIT,
    MAIN_CODE,
    apply_sq9pd_main_records,
    read_main,
    sfl_codec,
)


def _records_to_s3_map(records) -> dict[int, int]:
    out: dict[int, int] = {}
    for kind, addr, data, _ in records:
        if kind == "3":
            for i, b in enumerate(data):
                out[addr + i] = b
    return out


def verify_main_compile_and_hooks() -> None:
    print("[1/3] Compiling MAIN RX651 V01-13 C + ASM hooks and checking section bounds...")
    with tempfile.TemporaryDirectory(prefix="fxp_main_test_") as tmp:
        bdir = Path(tmp)
        payload, c2, c4, edits = build_fxp_main.compile_fxp_main(TOOLCHAIN, bdir)
        assert 0 < len(payload) <= (MAIN_APP_LIMIT - MAIN_CODE), f".payload too big: {len(payload)}"
        assert 0 < len(c2) <= (C2_LIMIT - C2_CODE), f".c2 too big: {len(c2)}"
        assert len(edits) >= 16, f"Expected all MAIN hooks + BTN edits, got {len(edits)}"
        assert 0 < len(c4) <= C4_LIMIT - C4_CODE
        for cmd in (b"KY00;\0", b"TX0;\0", b"FT0;\0"):
            assert cmd in c2 + c4, f"Missing CAT safety cleanup {cmd!r}"


        out_sfl = bdir / "TEST_MAIN.SFL"
        build_fxp_main.build_main_sfl(STOCK_SFL, out_sfl, TOOLCHAIN, bdir)
        assert out_sfl.exists() and out_sfl.stat().st_size > STOCK_SFL.stat().st_size
        print(f"      PASS: .payload={len(payload)} B, .c2={len(c2)} B, .c4={len(c4)} B, edits={len(edits)}")


def verify_release_sfl_integrity() -> None:
    print("[2/3] Verifying released MAIN V01-13 SFL checksums, code regions & stock preservation...")
    assert OUT_SFL.exists(), f"Missing {OUT_SFL}; run build_fxp_release.py first"
    stock_raw = STOCK_SFL.read_bytes()
    out_raw = OUT_SFL.read_bytes()
    assert len(out_raw) > len(stock_raw)
    assert hashlib.sha256(stock_raw).hexdigest() in BASES

    sfl = sfl_codec()
    _, stock_recs = read_main(sfl, stock_raw)
    sq9pd_recs = apply_sq9pd_main_records(stock_recs)
    _, out_recs = read_main(sfl, out_raw)

    sq_map = _records_to_s3_map(sq9pd_recs)
    out_map = _records_to_s3_map(out_recs)

    with tempfile.TemporaryDirectory(prefix="fxp_main_chk_") as tmp:
        payload, c2, c4, edits = build_fxp_main.compile_fxp_main(TOOLCHAIN, Path(tmp))

    allowed_edit_addrs = {addr + i for addr, (old, _new) in edits.items() for i in range(len(old))}
    assert sq_map.keys() <= out_map.keys(), "Missing stock S3 bytes"
    for start, expected in ((MAIN_CODE, payload), (C2_CODE, c2), (C4_CODE, c4)):
        assert bytes(out_map[start+i] for i in range(len(expected))) == expected
    diff_outside = []
    for addr, b in out_map.items():
        if sq_map.get(addr) == b:
            continue
        if MAIN_CODE <= addr < MAIN_CODE + len(payload):
            continue
        if C2_CODE <= addr < C2_CODE + len(c2):
            continue
        if C4_CODE <= addr < C4_CODE + len(c4):
            continue
        if addr in allowed_edit_addrs:
            continue
        diff_outside.append(addr)
    assert not diff_outside, f"Unexpected MAIN flash diff outside hooks/payload: {[hex(x) for x in diff_outside[:8]]}"

    if MARS_SFL.exists():
        assert MARS_SFL.stat().st_size > len(stock_raw)
    print("      PASS: Released MAIN V01-13 SFL images verified clean!")


def verify_script_cli() -> None:
    print("[3/3] Testing build_fxp_main.py standalone CLI...")
    with tempfile.TemporaryDirectory(prefix="fxp_main_cli_") as tmp:
        out = Path(tmp) / "MAIN_CLI.SFL"
        subprocess.run(
            [sys.executable, "-B", str(FXP_DIR / "build_fxp_main.py"), "-o", str(out)],
            check=True,
        )
        assert out.exists() and out.read_bytes() == OUT_SFL.read_bytes()
    print("[PASS] test_fxp_main")


if __name__ == "__main__":
    verify_main_compile_and_hooks()
    verify_release_sfl_integrity()
    verify_script_cli()

#!/usr/bin/env python3
"""Keep an update's fall-back armed until the new build has run.

recoveryArmCandidateBoot() marks the build in the other slot as on trial. The
build that armed it keeps running for a few seconds, and its recoveryTick()
took that trial for its own: up for more than 25 s with the web page ready, it
accepted itself as known good and erased the fall-back before the restart, so
a bad update was never undone (WS350, 31 Dec 2026). The build that arms a
trial no longer judges it.

Runs after apply_workshop_os12_rapid_reset.py. The display's own update arms
the fall-back in firmware/platform/update/workshop_update_service.cpp.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

_here = Path(__file__).resolve().parent
if str(_here) not in sys.path:
    sys.path.insert(0, str(_here))
from scripts.smart_home_patch_utils import PatchError  # noqa: E402

EDITS = (
    ("state", "bool sCandidatePending = false;\n",
     "bool sCandidatePending = false;\n"
     "// The trial armed since this start belongs to the build in the other slot: this one must not accept it.\n"
     "volatile bool sArmedThisBoot = false;\n"),
    ("tick", "  if(sCandidatePending && now>=kCandidateHealthyMs", "  if(!sArmedThisBoot && sCandidatePending && now>=kCandidateHealthyMs"),
    ("arm", "void recoveryArmCandidateBoot(){\n",
     "void recoveryArmCandidateBoot(){\n"
     "  sArmedThisBoot=true;  // first: the display's own update calls this from its task while the main loop runs\n"),
)


def apply(repo: Path) -> None:
    path = repo / "src" / "recovery_manager.cpp"
    if not path.is_file():
        raise PatchError(f"missing {path}")
    text = path.read_text(encoding="utf-8")
    if "sArmedThisBoot" in text:
        raise PatchError("the update fall-back fix is already applied")
    for label, old, new in EDITS:
        if text.count(old) != 1:
            raise PatchError(f"{label}: expected exactly one anchor, found {text.count(old)}")
        text = text.replace(old, new, 1)
    path.write_text(text, encoding="utf-8")
    print("Workshop OS keeps an update's fall-back until the new build has run")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True)
    ap.add_argument("--apply", action="store_true")
    args = ap.parse_args()
    if not args.apply:
        raise SystemExit("refusing to modify source without --apply")
    try:
        apply(Path(args.repo).resolve())
    except PatchError as exc:
        raise SystemExit(f"FAIL: {exc}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""The portal's Touchscreen tab shows the display's own picture, never a drawing (apply_workshop_os12_portal_real_screen.py).

Checks that no part of the old drawn preview is left in web/app.js, and runs the new code in node with a small fake
picture: the pixels are the display's, a refused or broken answer says so, and nothing repeats by itself.
"""
from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

START = "/* The Touchscreen tab shows the picture the display sends, not a drawing of it. */"
END = "/* Smart Home v10.4 Portal UX */"
GONE = ("v98ScreenBody", "v99ScreenBody", "v99MaterialSlot", "v98RefreshPreviewData", "PHYSICAL TOUCHSCREEN PREVIEW", "This mirrors the physical")

HARNESS = r"""
const els = {}, el = () => ({hidden: true, disabled: false, textContent: '', classList: {add(){}}, querySelector: () => null, appendChild(){}});
const drawn = [];
let answer, intervals = 0;
const card = el();
Object.defineProperty(card, 'innerHTML', {set(v){ for (const m of v.matchAll(/id="(\w+)"/g)) els[m[1]] = el();
  els.realScreenCanvas.getContext = () => ({putImageData: (d) => drawn.push(d)}); }});
global.v96ById = (id) => els[id] || null;
global.document = {querySelector: (s) => s === '.v96-preview-card' ? card : null};
global.ImageData = class { constructor(d, w, h){ Object.assign(this, {d, w, h}); } };
global.setInterval = () => { ++intervals; };
global.setTimeout = () => 0;
let asked = [];
global.fetch = (u) => { asked.push(u); return Promise.resolve(answer); };
var v96PrinterTab = 'overview', v96OpenPrinterTab = () => 'opened';
const buf = (s, px) => { const b = Buffer.concat([Buffer.from(s), Buffer.from(px)]); return b.buffer.slice(b.byteOffset, b.byteOffset + b.length); };
const ok = (b) => ({ok: true, status: 200, arrayBuffer: () => Promise.resolve(b)});
const must = (c, what) => { if (!c) { console.error('FAIL ' + what); process.exit(1); } };
//CODE//
(async () => {
  must(v96OpenPrinterTab('x') === 'opened', 'opening a tab still works');
  realScreenSetup();
  must(asked.length === 0, 'no picture is fetched before the tab is open');
  answer = ok(buf('P6\n2 1\n255\n', [1, 2, 3, 250, 251, 252]));
  await realScreenLoad();
  must(asked[0] === '/hub/frame.ppm' && drawn.length === 1, 'the display is asked for its picture');
  must(drawn[0].w === 2 && drawn[0].h === 1 && [...drawn[0].d].join() === '1,2,3,255,250,251,252,255', 'the pixels are the display\'s');
  must(!els.realScreenCanvas.hidden && !els.realScreenRefresh.disabled && /^The touchscreen at /.test(els.realScreenNote.textContent), 'the picture is shown with its time');
  for (const [bad, what] of [[{ok: false, status: 503}, 'no picture'], [ok(buf('<!DOCTYPE html>', [])), 'a sign-in page'], [ok(buf('P6\n2 1\n255\n', [1, 2])), 'a cut-off picture']]) {
    answer = bad;
    await realScreenLoad();
    must(els.realScreenCanvas.hidden && /^Couldn/.test(els.realScreenNote.textContent) && !els.realScreenRefresh.disabled, what + ' is said, not shown');
  }
  must(drawn.length === 1 && intervals === 0, 'nothing else is drawn and nothing repeats by itself');
})().catch((e) => { console.error('FAIL ' + e.stack); process.exit(1); });
"""


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", type=Path, required=True)
    js = (ap.parse_args().repo / "web" / "app.js").read_text(encoding="utf-8")
    left = [n for n in GONE if n in js]
    if left:
        print(f"FAIL: the drawn preview is still in web/app.js: {', '.join(left)}", file=sys.stderr)
        return 1
    if js.count(START) != 1 or js.count(END) != 1:
        print("FAIL: the real-screen code is not in web/app.js once", file=sys.stderr)
        return 1
    if len(re.findall(r"^v97FamilyFromName=v98FamilyFromName;$", js, re.M)) != 1 or js.count("function v98FamilyFromName(name){") != 1:
        print("FAIL: the printer-family lookup must stay", file=sys.stderr)
        return 1
    node = shutil.which("node")
    if not node:
        print("FAIL: node is needed to run the portal's code", file=sys.stderr)
        return 1
    code = js.split(START)[1].split(END)[0]
    for args in ([node, "--check", "-"], [node, "-"]):
        text = js if "--check" in args else HARNESS.replace("//CODE//", code)
        run = subprocess.run(args, input=text, capture_output=True, text=True)
        if run.returncode:
            print(run.stderr.strip() or "FAIL: node", file=sys.stderr)
            return 1
    print("PASS: the Touchscreen tab shows the display's own picture")
    return 0


if __name__ == "__main__":
    sys.exit(main())

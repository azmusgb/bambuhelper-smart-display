#!/usr/bin/env python3
"""Show the real touchscreen in the portal's Touchscreen tab.

The tab's "Smart Home display" preview was a drawing in app.js of an older
interface (Home, Printer, Workshop, More, Custom, System) with made-up filament
colours, and it said it mirrored the display. It is replaced by the picture the
display itself sends (GET /hub/frame.ppm, signed in only), read when the tab
opens and when Refresh is pressed. It does not refresh by itself: one picture is
460 KB and the touchscreen waits while it is sent.

The v9.8 and v9.9 preview scripts go; the printer-family lookup that the
printer drawing uses stays.
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

_here = Path(__file__).resolve().parent
if str(_here) not in sys.path:
    sys.path.insert(0, str(_here))

from scripts.smart_home_patch_utils import PatchError

START = "/* Smart Home v9.8 unified physical display preview */\n"
END = "/* Smart Home v10.4 Portal UX */"
FAMILY = "function v98FamilyFromName(name){"
FAMILY_USE = "v97FamilyFromName=v98FamilyFromName;\n"

REAL_SCREEN = r"""/* The Touchscreen tab shows the picture the display sends, not a drawing of it. */
var realScreenBusy = false;
function realScreenDecode(buf){
  var head = String.fromCharCode.apply(null, new Uint8Array(buf, 0, Math.min(40, buf.byteLength)));
  var m = /^P6\n(\d+) (\d+)\n255\n/.exec(head);
  if (!m) return null;
  var w = +m[1], h = +m[2], rgb = new Uint8Array(buf, m[0].length);
  if (!w || !h || rgb.length < w * h * 3) return null;
  var rgba = new Uint8ClampedArray(w * h * 4);
  for (var i = 0, j = 0; j < rgba.length; i += 3, j += 4){
    rgba[j] = rgb[i]; rgba[j + 1] = rgb[i + 1]; rgba[j + 2] = rgb[i + 2]; rgba[j + 3] = 255;
  }
  return {w: w, h: h, rgba: rgba};
}
function realScreenLoad(){
  var canvas = v96ById('realScreenCanvas'), note = v96ById('realScreenNote'), btn = v96ById('realScreenRefresh');
  if (!canvas || realScreenBusy) return Promise.resolve();
  realScreenBusy = true;
  btn.disabled = true;
  note.textContent = 'Reading the screen…';
  return fetch('/hub/frame.ppm', {cache: 'no-store'}).then(function(r){
    if (!r.ok) throw new Error('HTTP ' + r.status);
    return r.arrayBuffer();
  }).then(function(buf){
    var p = realScreenDecode(buf);
    if (!p) throw new Error('not a picture');
    canvas.width = p.w;
    canvas.height = p.h;
    canvas.getContext('2d').putImageData(new ImageData(p.rgba, p.w, p.h), 0, 0);
    canvas.hidden = false;
    note.textContent = 'The touchscreen at ' + new Date().toLocaleTimeString() + '.';
  }).catch(function(){
    canvas.hidden = true;
    note.textContent = 'Couldn’t read the screen. Try Refresh.';
  }).then(function(){ realScreenBusy = false; btn.disabled = false; });
}
function realScreenSetup(){
  var card = document.querySelector('.v96-preview-card');
  if (!card || v96ById('realScreenCanvas')) return;
  card.innerHTML = '<div class="v96-preview-title"><h3>Touchscreen now</h3>' +
    '<button type="button" class="btn btn-ghost btn-sm" id="realScreenRefresh" onclick="realScreenLoad()">Refresh</button></div>' +
    '<canvas id="realScreenCanvas" role="img" aria-label="Picture of the touchscreen" style="max-width:100%;height:auto;border-radius:8px" hidden></canvas>' +
    '<p class="text-dim" id="realScreenNote" role="status">Press Refresh to see the screen.</p>';
  var lib = document.querySelector('.v96-library'), advanced = v96ById('v97LegacyDisplay');
  if (lib && advanced){
    var title = lib.querySelector('h3');
    if (title) title.textContent = 'Legacy gauge widget library';
    advanced.appendChild(lib);
  }
  var shell = document.querySelector('.v96-preview-shell');
  if (shell) shell.classList.add('v98-preview-shell');
  if (v96PrinterTab === 'display') realScreenLoad();
}
var realScreenBaseOpen = v96OpenPrinterTab;
v96OpenPrinterTab = function(name){
  var r = realScreenBaseOpen.apply(this, arguments);
  if (name === 'display') setTimeout(function(){ realScreenSetup(); realScreenLoad(); }, 30);
  return r;
};
setTimeout(realScreenSetup, 900);
setTimeout(realScreenSetup, 1700);

"""


def apply(repo: Path) -> None:
    script = repo / "web" / "app.js"
    if not script.is_file():
        raise PatchError(f"missing reconstructed source: {script}")
    js = script.read_text(encoding="utf-8")
    if REAL_SCREEN in js:
        return
    if js.count(START) != 1 or js.count(END) != 1 or js.find(END) < js.find(START):
        raise PatchError("the v9.8/v9.9 preview block was not found once in web/app.js")
    head, rest = js.split(START)
    old, tail = rest.split(END)
    family = [line + "\n" for line in old.split("\n") if line.startswith(FAMILY)]
    if len(family) != 1 or old.count(FAMILY_USE) != 1:
        raise PatchError("the printer-family lookup was not found once in the preview block")
    js = head + family[0] + FAMILY_USE + REAL_SCREEN + END + tail
    script.write_text(js, encoding="utf-8")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", type=Path, required=True)
    ap.add_argument("--apply", action="store_true", required=True)
    args = ap.parse_args()
    try:
        apply(args.repo.resolve())
    except PatchError as e:
        print(f"FAIL: {e}", file=sys.stderr)
        return 1
    print("PASS: the Touchscreen tab shows the display's own picture")
    return 0


if __name__ == "__main__":
    sys.exit(main())

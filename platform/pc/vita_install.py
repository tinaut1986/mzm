#!/usr/bin/env python3
"""Install the PS Vita build on a console through VSA's web API.

  python platform/pc/vita_install.py <ip> [--vpk mzm-vita.vpk] [--rom mzm_eu.gba] [--launch]

VSA (the owner's Vita app) serves the install: when its web server does not
answer (the game, or another app, is in front), VSA is opened first through
its developer plugin. Its web server takes
the VPK (PUT /api/fs/put into ux0:data/vsa/upload) and installs it
(POST /api/app/install, then /api/app/task until it is done). --rom also
copies a ROM into ux0:data/mzm/ when the console has none there yet (the game
reads mzm_eu.gba, mzm_us.gba or mzm_jp.gba from that folder). --launch opens
the game afterwards. The plugin (TCP 1340) is driven with
Repos/VSA/tools/vsadev.py, next to this repository.
"""
import argparse
import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
TITLE_ID = "MZMV00001"  # VITA_TITLE_ID in platform/pc/Makefile
DATA_DIR = "ux0:data/mzm"  # VITA_DATA_DIR in source/vita_support.h
UPLOAD_DIR = "ux0:data/vsa/upload"
VSA_TITLE_ID = "VSAA00001"
VSADEV = os.path.normpath(os.path.join(HERE, "..", "..", "..", "VSA", "tools", "vsadev.py"))


def vsadev(ip, *args):
    if not os.path.exists(VSADEV):
        raise SystemExit(f"needs {VSADEV}")
    subprocess.run([sys.executable, VSADEV, ip.split(":")[0], *args], check=True, stdout=subprocess.DEVNULL)


class Vsa:
    def __init__(self, ip):
        self.base = "http://" + (ip if ":" in ip else ip + ":80")

    def call(self, method, endpoint, data=None, timeout=60, **params):
        url = self.base + endpoint + ("?" + urllib.parse.urlencode(params) if params else "")
        for attempt in range(40):
            req = urllib.request.Request(url, data=data, method=method)
            if data is not None:
                req.add_header("Content-Type", "application/octet-stream")
            try:
                with urllib.request.urlopen(req, timeout=timeout) as r:
                    body = r.read()
                return json.loads(body) if body[:1] in (b"{", b"[") else body
            except urllib.error.HTTPError as e:
                text = e.read().decode(errors="replace")
                # 409: the previous transfer is still closing on the console.
                if e.code == 409 and "transfer" in text and attempt < 39:
                    time.sleep(0.25)
                    continue
                raise SystemExit(f"{method} {endpoint} {params}: HTTP {e.code} {text}")

    def put(self, local, remote):
        data = open(local, "rb").read()
        t = time.time()
        res = self.call("PUT", "/api/fs/put", data=data, timeout=600, path=remote)
        if int(res.get("bytes", -1)) != len(data):
            raise SystemExit(f"{remote}: the console got {res.get('bytes')} of {len(data)} bytes")
        print(f"  {remote}: {len(data) / 1024:.0f} KiB in {time.time() - t:.1f} s")

    def up(self):
        try:
            with urllib.request.urlopen(self.base + "/api/info", timeout=3):
                return True
        except OSError:
            return False

    def exists(self, remote):
        parent, name = remote.rsplit("/", 1)
        try:
            listing = self.call("GET", "/api/fs/list", path=parent)
        except SystemExit:
            return False
        entries = listing.get("entries", listing) if isinstance(listing, dict) else listing
        return any((e.get("name") if isinstance(e, dict) else e) == name for e in entries)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("ip")
    ap.add_argument("--vpk", default=os.path.join(HERE, "mzm-vita.vpk"))
    ap.add_argument("--rom", help="a ROM to copy to the console if it has none")
    ap.add_argument("--launch", action="store_true")
    args = ap.parse_args()
    v = Vsa(args.ip)
    if not v.up():
        print("VSA: opening it")
        vsadev(args.ip, "launch", VSA_TITLE_ID)
        for _ in range(60):
            time.sleep(1)
            if v.up():
                break
        else:
            raise SystemExit("VSA's web server did not come up")

    if args.rom:
        if any(v.exists(f"{DATA_DIR}/mzm_{r}.gba") for r in ("eu", "us", "jp")):
            print(f"ROM: already in {DATA_DIR}")
        else:
            print("ROM:")
            v.call("POST", "/api/fs/mkdir", path=DATA_DIR)
            v.put(args.rom, f"{DATA_DIR}/mzm_eu.gba")  # the region comes from the header, not the name

    print("VPK:")
    try:
        v.call("POST", "/api/fs/mkdir", path=UPLOAD_DIR)
    except SystemExit:
        pass  # already there
    remote = f"{UPLOAD_DIR}/{os.path.basename(args.vpk)}"
    v.put(args.vpk, remote)
    t = time.time()
    v.call("POST", "/api/app/install", timeout=120, path=remote)
    while True:
        time.sleep(0.7)
        task = v.call("GET", "/api/app/task")
        if not task.get("running"):
            break
    if task.get("done") and int(task.get("result", 0)) < 0:
        raise SystemExit(f"install failed: {task.get('status')}")
    print(f"  installed {TITLE_ID} in {time.time() - t:.1f} s")

    if args.launch:
        vsadev(args.ip, "launch", TITLE_ID)


if __name__ == "__main__":
    main()

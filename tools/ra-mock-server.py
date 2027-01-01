#!/usr/bin/env python3
"""A RetroAchievements server for tests, with made-up achievements and no account.

It answers what rcheevos asks for (login, the set, the session, the unlocks) for any user and ROM, and
prints every request without its password or token. The achievements read the addresses whose bytes
differ between a little-endian and a big-endian build, so they tell whether the port reads the GBA's
bytes (platform/3ds/source/port_ra_memory.c):

    python3 tools/ra-mock-server.py [--port 8534] [--bind 0.0.0.0] [--achievements FILE.json]

FILE.json: a list of [title, trigger]. For the Wii U's debug build, write this server's address in
debug/ra-host.txt, in the game's folder on the SD card.
"""
import argparse
import json
import sys
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# Triggers need a false frame first to become active, hence the frame counter in each. 0xX is 32-bit,
# 0x followed by a space 16-bit, 0xH 8-bit.
DEFAULT = [
    ["Counter: 16-bit read", "0x 000002>=900"],
    ["Counter: low byte", "0xH000002=17_0x 000002>=600"],
    ["Counter: high byte", "0xH000003=4"],
    ["In play", "0xH000c70=4_0x 000002>=300"],
    ["Energy 1299, 16-bit", "0x 001530=1299_0xH000c70=4"],
    ["Energy 1299, by bytes", "0xH001530=19_0xH001531=5_0xH000c70=4"],
]


class Handler(BaseHTTPRequestHandler):
    achievements = DEFAULT

    def reply(self, payload):
        body = json.dumps(payload).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.handle_query(urllib.parse.urlsplit(self.path).query)

    def do_POST(self):
        self.handle_query(self.rfile.read(int(self.headers.get("Content-Length", 0))).decode())

    def handle_query(self, query):
        q = dict(urllib.parse.parse_qsl(query))
        shown = {k: ("(%d characters)" % len(v) if k in ("p", "t") else v) for k, v in q.items()}
        print(self.headers.get("User-Agent"), shown, flush=True)
        r = q.get("r")
        if r in ("login", "login2"):
            self.reply({"Success": True, "User": q.get("u", "test"), "Token": "mocktoken", "Score": 0,
                        "SoftcoreScore": 0, "Messages": 0})
        elif r == "achievementsets":
            image = "https://media.retroachievements.org/Images/000001.png"
            self.reply({"Success": True, "GameId": 1, "Title": "Mock set", "ConsoleId": 5, "ImageIconUrl": image,
                        "RichPresencePatch": "", "Sets": [{
                            "AchievementSetId": 1, "GameId": 1, "Title": "Mock set", "Type": "core",
                            "ImageIconUrl": image, "Leaderboards": [], "Achievements": [
                                {"ID": i + 1, "Title": title, "Description": trigger, "Flags": 3, "Points": 5,
                                 "MemAddr": trigger, "Author": "mock", "BadgeName": "00136",
                                 "Created": 1700000000, "Modified": 1700000000}
                                for i, (title, trigger) in enumerate(self.achievements)]}]})
        elif r == "startsession":
            self.reply({"Success": True, "Unlocks": [], "HardcoreUnlocks": [], "ServerNow": 1700000000})
        elif r == "awardachievement":
            self.reply({"Success": True, "AchievementID": int(q.get("a", 0)), "Score": 5, "SoftcoreScore": 5,
                        "AchievementsRemaining": 0})
        else:
            self.reply({"Success": True})

    def log_message(self, *args):
        pass


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8534)
    ap.add_argument("--bind", default="127.0.0.1", help="0.0.0.0 to let a console reach it")
    ap.add_argument("--achievements")
    args = ap.parse_args()
    if args.achievements:
        with open(args.achievements, encoding="utf-8") as f:
            Handler.achievements = json.load(f)
    print("listening on port %d, %d achievements" % (args.port, len(Handler.achievements)), file=sys.stderr)
    ThreadingHTTPServer((args.bind, args.port), Handler).serve_forever()


if __name__ == "__main__":
    main()

# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
"""What a bad server could try on the SGI's file half, and what a good one needs. usage: files.py PROGRAM"""
import os
import random
import struct
import subprocess
import sys
import tempfile
import unittest

PROGRAM = sys.argv.pop(1)
OK, END, NO_FILE, DENIED, FAILURE, UNSUPPORTED = 0, 1, 2, 3, 4, 8
READ, WRITE, NEW, EMPTY, ONLY_NEW = 1, 2, 8, 16, 32


def text(s):
    s = s if isinstance(s, bytes) else s.encode()
    return struct.pack(">I", len(s)) + s


class Files(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.top = os.path.realpath(self.folder.name)
        self.down, self.data = self.top + "/Downloads", self.top + "/browser"
        os.mkdir(self.down)
        os.mkdir(self.data)
        self.write_file(self.top + "/secret", b"secret")
        self.start()

    def start(self):
        self.p = subprocess.Popen([PROGRAM, self.down, self.data], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, bufsize=0)
        self.id = 0
        self.raw(struct.pack(">IBI", 5, 1, 3))
        kind, body = self.reply()
        self.assertEqual((kind, body[:4]), (2, b"\0\0\0\3"))

    def tearDown(self):
        self.finish()
        self.folder.cleanup()

    def finish(self):
        """Hang up. Return what it said, and how it ended."""
        if self.p.stdin.closed:
            return None
        self.p.stdin.close()
        said = self.p.stderr.read().decode("latin-1")
        code = self.p.wait(10)
        self.p.stdout.close()
        self.p.stderr.close()
        self.assertNotIn("Sanitizer", said)
        self.assertNotIn("runtime error", said)
        return said, code

    @staticmethod
    def write_file(path, data):
        with open(path, "wb") as f:
            f.write(data)

    @staticmethod
    def read_file(path):
        with open(path, "rb") as f:
            return f.read()

    def raw(self, data):
        self.p.stdin.write(data)

    def exactly(self, n):
        out = b""
        while len(out) < n:
            more = self.p.stdout.read(n - len(out))
            if not more:
                raise EOFError
            out += more
        return out

    def reply(self):
        body = self.exactly(struct.unpack(">I", self.exactly(4))[0])
        return body[0], body[1:]

    def ask(self, kind, body):
        self.id += 1
        self.raw(struct.pack(">IBI", len(body) + 5, kind, self.id) + body)
        kind, body = self.reply()
        self.assertEqual(struct.unpack(">I", body[:4])[0], self.id)
        return kind, body[4:]

    def status(self, kind, body):
        kind, body = self.ask(kind, body)
        self.assertEqual(kind, 101)
        n = struct.unpack(">I", body[4:8])[0]
        self.said = body[8:8 + n].decode()
        return struct.unpack(">I", body[:4])[0]

    def open(self, path, flags):
        kind, body = self.ask(3, text(path) + struct.pack(">II", flags, 0))
        if kind == 102:
            return body
        self.assertEqual(kind, 101)
        n = struct.unpack(">I", body[4:8])[0]
        self.said = body[8:8 + n].decode()
        return struct.unpack(">I", body[:4])[0]

    def write(self, handle, at, data):
        return self.status(6, handle + struct.pack(">Q", at) + text(data))

    def close(self, handle):
        return self.status(4, handle)

    def put(self, path, data, flags=WRITE | NEW | EMPTY):
        h = self.open(path, flags)
        self.assertIsInstance(h, bytes, path)
        self.assertEqual(self.write(h, 0, data), OK)
        self.assertEqual(self.close(h), OK)

    def rename(self, a, b, posix=False):
        return self.status(200, text("posix-rename@openssh.com") + text(a) + text(b)) if posix else self.status(18, text(a) + text(b))

    def names(self, path):
        kind, handle = self.ask(11, text(path))
        self.assertEqual(kind, 102)
        out = []
        while True:
            kind, body = self.ask(12, handle)
            if kind == 101:
                self.assertEqual(self.close(handle), OK)
                return sorted(out)
            n, at = struct.unpack(">I", body[:4])[0], 4
            for _ in range(n):
                size = struct.unpack(">I", body[at:at + 4])[0]
                out.append(body[at + 4:at + 4 + size].decode())
                at += 4 + size
                at += 4 + struct.unpack(">I", body[at:at + 4])[0] + 24

    # What a good server needs

    def test_browser_data(self):
        self.assertEqual(self.status(14, text("/browser/IndexedDB") + bytes(4)), OK)
        big = os.urandom(32768)
        self.put("/browser/IndexedDB/a.new", big)
        self.assertEqual(self.rename("/browser/IndexedDB/a.new", "/browser/IndexedDB/a", True), OK)
        self.put("/browser/IndexedDB/a.new", b"second")
        self.assertEqual(self.rename("/browser/IndexedDB/a.new", "/browser/IndexedDB/a"), FAILURE)
        self.assertEqual(self.rename("/browser/IndexedDB/a.new", "/browser/IndexedDB/a", True), OK)
        self.assertEqual(self.read_file(self.data + "/IndexedDB/a"), b"second")
        self.assertEqual(os.stat(self.data + "/IndexedDB/a").st_mode & 0o7777, 0o600)
        self.assertEqual(os.stat(self.data + "/IndexedDB").st_mode & 0o7777, 0o700)
        h = self.open("/browser/IndexedDB/a", READ)
        self.assertEqual(self.ask(5, h + struct.pack(">QI", 3, 99)), (103, text("ond")))
        self.assertEqual(self.status(5, h + struct.pack(">QI", 6, 99)), END)
        self.assertEqual(self.close(h), OK)
        self.assertEqual(self.status(13, text("/browser/IndexedDB/a")), OK)
        self.assertEqual(self.status(15, text("/browser/IndexedDB")), OK)

    def test_many_names(self):
        for i in range(300):
            self.write_file(f"{self.data}/{i:03}" + "x" * 240, b"")
        self.assertEqual(self.names("/browser"), sorted(os.listdir(self.data)))
        self.assertEqual(self.names("/"), ["browser", "downloads"])

    def test_download(self):
        h = self.open("/downloads/film.part", WRITE | NEW | ONLY_NEW)
        for i in range(8):
            self.assertEqual(self.write(h, i * 32768, bytes([i]) * 32768), OK)
        self.assertEqual(self.status(200, text("progress@bttf") + text("film") + struct.pack(">III", 256, 1000, 0)), OK)
        self.assertEqual(self.close(h), OK)
        self.assertEqual(self.rename("/downloads/film.part", "/downloads/film"), OK)
        self.assertEqual(self.read_file(self.down + "/film"), b"".join(bytes([i]) * 32768 for i in range(8)))
        self.assertEqual(os.stat(self.down + "/film").st_mode & 0o111, 0)
        # It is the user's now.
        self.assertEqual(self.open("/downloads/film", READ), NO_FILE)
        self.assertEqual(self.status(13, text("/downloads/film")), NO_FILE)
        self.assertIn("progress film 256 1000 0\n", self.finish()[0])

    def test_unfinished_downloads_go(self):
        self.open("/downloads/a.part", WRITE | NEW)
        self.put("/downloads/b.part", b"b")
        self.assertEqual(sorted(os.listdir(self.down)), ["a.part", "b.part"])
        self.assertEqual(self.finish(), ("end 0\n", 0))
        self.assertEqual(os.listdir(self.down), [])

    def test_free_space(self):
        kind, body = self.ask(200, text("statvfs@openssh.com") + text("/downloads"))
        v = struct.unpack(">11Q", body)
        s = os.statvfs(self.down)
        self.assertEqual((kind, v[1], v[2]), (201, s.f_frsize, s.f_blocks))

    def test_clean(self):
        self.assertEqual(self.status(200, text("clean@bttf")), OK)
        self.assertIn("clean\n", self.finish()[0])

    # What a bad one could try

    def test_downloads_are_only_new(self):
        self.write_file(self.down + "/mine", b"mine")
        self.assertEqual(self.names("/downloads"), [])
        self.assertEqual(self.open("/downloads/mine", READ), NO_FILE)
        self.assertEqual(self.open("/downloads/mine", WRITE | NEW | EMPTY), FAILURE)
        self.assertEqual(self.said, "exists")
        self.assertEqual(self.open("/downloads/mine", WRITE), NO_FILE)
        self.assertEqual(self.status(17, text("/downloads/mine")), NO_FILE)
        self.assertEqual(self.status(13, text("/downloads/mine")), NO_FILE)
        self.assertEqual(self.status(9, text("/downloads/mine") + struct.pack(">IQ", 1, 0)), NO_FILE)
        self.assertEqual(self.rename("/downloads/mine", "/downloads/x"), NO_FILE)
        self.assertEqual(self.rename("/downloads/mine", "/downloads/x", True), NO_FILE)
        self.put("/downloads/new", b"new")
        for posix in (False, True):
            self.assertEqual(self.rename("/downloads/new", "/downloads/mine", posix), FAILURE)
            self.assertEqual(self.said, "exists")
        self.assertEqual(self.status(14, text("/downloads/d") + bytes(4)), DENIED)
        self.assertEqual(self.read_file(self.down + "/mine"), b"mine")

    def test_paths_that_lead_out(self):
        os.symlink(self.top, self.data + "/out")
        os.symlink(self.top + "/secret", self.data + "/link")
        os.symlink(self.top + "/made", self.data + "/nowhere")
        os.symlink(self.top + "/made", self.down + "/nowhere")
        os.mkfifo(self.data + "/pipe")
        for path in ("/secret", "secret", "", "/", "/browser", "/browser/", "/browser/..", "/browser/../secret", "/browser/./x",
                     "/downloads/../secret", "/downloads/x/../../secret", "/browser/out/secret", "/browser/link", "/browser/nowhere",
                     "/downloads/nowhere", "/browser/pipe", "/browser//../secret", self.top + "/secret", "/browserx", "/brows",
                     b"/browser/a\0b", b"/browser/a\nb", b"/browser/a\x1bb", b"/browser/a\x7fb", "/browser/" + "x" * 256,
                     "/browser" + "/x" * 600, "/browser/" + "x" * 5000):
            for flags in (READ, WRITE, WRITE | NEW, WRITE | NEW | EMPTY, WRITE | NEW | ONLY_NEW, READ | WRITE | NEW):
                self.assertIsInstance(self.open(path, flags), int, (path, flags))
            if path not in ("/", "/browser", "/browser/"):
                self.assertEqual(self.ask(17, text(path))[0], 101, path)
                self.assertEqual(self.ask(11, text(path))[0], 101, path)
            for kind, more in ((13, b""), (15, b""), (14, bytes(4)), (9, struct.pack(">IQ", 1, 0))):
                if path == "/browserx" and kind == 14:
                    continue
                self.assertNotEqual(self.status(kind, text(path) + more), OK, (path, kind))
            self.put("/browser/good", b"good")
            for posix in (False, True):
                self.assertNotEqual(self.rename(path, "/browser/y", posix), OK, path)
                self.assertNotEqual(self.rename("/browser/good", path, posix), OK, path)
        self.assertEqual(self.names("/browser"), ["good"])
        self.assertNotEqual(self.rename("/browser/good", "/downloads/good"), OK)
        self.assertEqual(self.read_file(self.top + "/secret"), b"secret")
        self.assertEqual(sorted(os.listdir(self.top)), ["Downloads", "browser", "secret"])

    def test_nothing_runs_or_changes_mode(self):
        self.put("/browser/x", b"#!/bin/sh")
        self.assertEqual(self.status(9, text("/browser/x") + struct.pack(">II", 4, 0o4777)), OK)
        self.assertEqual(os.stat(self.data + "/x").st_mode & 0o7777, 0o600)
        self.assertEqual(self.status(20, text("/x") + text("/browser/l")), UNSUPPORTED)  # a link
        self.assertEqual(self.status(200, text("hardlink@openssh.com") + text("/browser/x") + text("/browser/l")), UNSUPPORTED)

    def test_handles(self):
        for h in (b"", b"\0", b"\0\0\0\1\7", b"\0\0\0\1\377", b"\0\0\0\4\0\0\0\0"):
            try:
                self.assertNotEqual(self.status(4, h), OK)
            except EOFError:
                self.finish()
                self.start()
        handles = [self.open("/browser/f", WRITE | NEW) for _ in range(20)]
        self.assertEqual([isinstance(h, bytes) for h in handles], [True] * 16 + [False] * 4)
        kind, body = self.ask(12, handles[0])  # a file is no folder
        self.assertEqual(kind, 101)

    def test_large_offsets(self):
        h = self.open("/browser/f", READ | WRITE | NEW)
        self.assertNotEqual(self.write(h, 2**64 - 1, b"x"), OK)
        self.assertNotEqual(self.write(h, 2**63, b"x"), OK)
        self.assertNotEqual(self.write(h, 2**63 - 1, b"x"), OK)
        self.assertEqual(self.status(5, h + struct.pack(">QI", 2**63 - 1, 9)), END)
        self.assertEqual(self.ask(5, h + struct.pack(">QI", 0, 2**32 - 1))[0], 101)

    def test_nonsense(self):
        """Random and damaged messages end the connection or get an answer, and change nothing outside."""
        r = random.Random(5)
        for _ in range(400):
            path = text(r.choice(["/browser/a", "/downloads/b", "/browser/../secret", "/", "/browser"]))
            body = r.choice([path, path * 2, bytes(r.randrange(40))]) + r.randbytes(r.randrange(30))
            if r.random() < .5:
                body = body[:r.randrange(len(body) + 1)]
            size = len(body) + 5 + (r.choice([-3, 0, 0, 0, 9, 2**31, 2**32 - 40000]) if r.random() < .3 else 0)
            try:
                self.raw(struct.pack(">IBI", max(0, size) % 2**32, r.choice([*range(1, 22), 200, 0, 255]), 1) + body)
            except BrokenPipeError:
                pass
            if r.random() < .3:
                self.finish()
                self.start()
        self.p.stdout.close()
        said = self.p.stderr
        self.p.stdin.close()
        self.assertNotIn(b"anitizer", said.read())
        said.close()
        self.p.wait(10)
        self.assertEqual(self.read_file(self.top + "/secret"), b"secret")
        self.assertEqual(sorted(os.listdir(self.top)), ["Downloads", "browser", "secret"])


unittest.main()

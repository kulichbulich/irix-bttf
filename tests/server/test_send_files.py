"""send-files with the SGI's real half, client/files.c, and something that writes files as Chromium does."""
import importlib.machinery
import importlib.util
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
root = Path(__file__).parent.parent.parent
loader = importlib.machinery.SourceFileLoader("send_files", str(root / "server/send-files"))
sf = importlib.util.module_from_spec(importlib.util.spec_from_loader("send_files", loader))
loader.exec_module(sf)


class FakeExtension:
    def __init__(self):
        self.said = []
        self.hear = None

    def tell(self, message):
        self.said.append(message)


class Names(unittest.TestCase):
    def test_names(self):
        for name, wanted in (("film.mpg", "film.mpg"), ("Käse é.txt", "Käse é.txt"), ("e\u0301.txt", "é.txt"), ("Žluť.pdf", "Zlut.pdf"),
                             ("日本.pdf", "__.pdf"), (".profile", "_profile"), ("-rf", "_rf"), ("a/b\nc", "abc"), ("", "_"),
                             ("x" * 300 + ".tar", "x" * 196 + ".tar"), ("“q”.txt", "_q_.txt"), ("..", "_.")):
            self.assertEqual(sf.sgi_name(name), wanted, name)

    def test_numbers(self):
        self.assertEqual([sf.numbered("a.b.c", 0), sf.numbered("a.b.c", 2), sf.numbered("a", 1), sf.numbered(".x", 1)],
                         ["a.b.c", "a.b (2).c", "a (1)", ".x (1)"])


@unittest.skipUnless(sys.platform == "linux", "punching holes needs Linux")
class Sending(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory()
        cls.program = cls.build.name + "/files"
        subprocess.run(["cc", "-D_DEFAULT_SOURCE", "-w", "-g", "-I", root / "client", "-o", cls.program,
                        root / "tests/client/files.c", root / "client/files.c"], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.top = Path(self.t.name)
        self.shm = tempfile.TemporaryDirectory(dir="/dev/shm")
        self.here = Path(self.shm.name) / "downloads"
        self.sgi, data = self.top / "Downloads", self.top / "data"
        self.sgi.mkdir()
        data.mkdir()
        ours, theirs = socket.socketpair()
        self.errors = open(self.top / "errors", "w+")
        self.client = subprocess.Popen([self.program, self.sgi, data], stdin=theirs, stdout=theirs, stderr=self.errors)
        theirs.close()
        self.extension = FakeExtension()
        self.link = sf.Link(ours, "1", self.extension, self.here)
        self.thread = threading.Thread(target=self.link.run)
        self.thread.start()
        self.wait(lambda: self.extension.hear and self.here.exists())

    def tearDown(self):
        self.link.end()
        self.thread.join(10)
        self.client.wait(10)
        self.errors.close()
        self.t.cleanup()
        self.shm.cleanup()

    def wait(self, what, seconds=15):
        end = time.monotonic() + seconds
        while not what():
            self.assertLess(time.monotonic(), end, "took too long")
            time.sleep(.01)

    def said(self):
        return (self.top / "errors").read_text("latin-1")

    def files(self):
        return sorted(p.name for p in self.sgi.iterdir())

    def test_small_and_empty(self):
        (self.here / "a.txt").write_bytes(b"hello")
        (self.here / "empty").write_bytes(b"")
        self.wait(lambda: self.files() == ["a.txt", "empty"] and not list(self.here.iterdir()))
        self.assertEqual((self.sgi / "a.txt").read_bytes(), b"hello")
        self.wait(lambda: "progress a.txt 0 0 1\n" in self.said())

    def test_held_name(self):
        """Chromium holds the final name with an empty file, and puts the complete one in its place."""
        self.extension.hear({"id": 3, "name": "", "state": "in_progress", "total": 0})
        self.extension.hear({"id": 4, "name": "film.mpg", "state": "in_progress", "total": 5})
        (self.here / "film.mpg").write_bytes(b"")
        part = self.here / "Unconfirmed 12.crdownload"
        part.write_bytes(b"hello")
        time.sleep(sf.EMPTY_SECONDS + .5)
        self.assertTrue((self.here / "film.mpg").exists())
        self.assertNotIn("film.mpg", self.files())
        part.rename(self.here / "film.mpg")
        for i in (3, 4):
            self.extension.hear({"id": i, "state": "complete"})
        self.wait(lambda: self.files() == ["film.mpg"] and not list(self.here.iterdir()))
        self.assertEqual((self.sgi / "film.mpg").read_bytes(), b"hello")
        self.wait(lambda: self.said().count("progress film.mpg 0 0 1\n") == 1)  # the file, and not the name

    def test_another_file_took_the_name(self):
        """Only the file that was sent is deleted, and not one that the browser has put in its place."""
        folder = self.top / "folder"
        folder.mkdir()
        (folder / "a").write_bytes(b"old")
        downloads = sf.Downloads(None, None, folder)
        downloads.look()
        (folder / "b").write_bytes(b"new")
        (folder / "b").rename(folder / "a")
        downloads.drop(next(iter(downloads.files.values())))
        self.assertEqual((folder / "a").read_bytes(), b"new")

    def test_streams_a_large_one(self):
        """More than the hold limit, in memory only for a while, under Chromium's three names."""
        block, count = os.urandom(1 << 20), 60
        self.extension.hear({"id": 7, "name": "", "state": "in_progress", "total": count << 20})
        path = self.here / ".org.chromium.Chromium.abc"
        most = 0
        with open(path, "wb", buffering=0) as f:
            for i in range(count):
                while self.extension.said[-1] == {"hold": True}:
                    time.sleep(.005)
                f.write(i.to_bytes(4, "big") + block[4:])
                time.sleep(.004)  # 250 MB/s, faster than any network here
                most = max(most, os.fstat(f.fileno()).st_blocks * 512)
                if i == 2:
                    os.rename(path, self.here / "Unconfirmed 12.crdownload")
                    path = self.here / "Unconfirmed 12.crdownload"
                    self.extension.hear({"id": 7, "name": "big film.mpg", "state": "in_progress", "total": count << 20})
        self.wait(lambda: self.files() and self.files()[0].endswith(".part"))
        os.rename(path, self.here / "big film.mpg")
        self.extension.hear({"id": 7, "name": "big film.mpg", "state": "complete", "total": count << 20})
        self.wait(lambda: self.files() == ["big film.mpg"])
        got = (self.sgi / "big film.mpg").read_bytes()
        self.assertEqual(len(got), count << 20)
        self.assertTrue(all(got[i << 20:(i + 1) << 20] == i.to_bytes(4, "big") + block[4:] for i in range(count)))
        self.assertLess(most, 48 << 20)  # At this speed, a tenth of a second is 25 MB.
        self.wait(lambda: f"progress big film.mpg {count << 10} {count << 10} 1\n" in self.said())

    def test_existing_names(self):
        (self.sgi / "a.txt").write_bytes(b"mine")
        (self.sgi / "a.txt.part").write_bytes(b"mine too")
        (self.here / "a.txt").write_bytes(b"new")
        self.wait(lambda: self.files() == ["a (1).txt", "a.txt", "a.txt.part"])
        self.assertEqual((self.sgi / "a.txt").read_bytes() + (self.sgi / "a (1).txt").read_bytes(), b"minenew")

    def test_cancel(self):
        p = self.here / "x.bin.crdownload"
        p.write_bytes(b"x" * 100000)
        self.wait(lambda: self.files() == ["x.bin.part"])
        p.unlink()
        self.wait(lambda: self.files() == [])
        self.wait(lambda: " 3\n" in self.said())

    def test_several(self):
        data = [os.urandom(3 << 20) for _ in range(4)]
        for i, d in enumerate(data):
            (self.here / f"{i}.crdownload").write_bytes(d)
        for i in range(4):
            os.rename(self.here / f"{i}.crdownload", self.here / f"{i}.bin")
        self.wait(lambda: self.files() == [f"{i}.bin" for i in range(4)])
        self.assertEqual([(self.sgi / f"{i}.bin").read_bytes() for i in range(4)], data)

    def test_the_sgi_disappears(self):
        (self.here / "x.crdownload").write_bytes(b"x" * 100000)
        self.wait(lambda: self.files() == ["x.part"])
        self.client.kill()
        self.thread.join(5)
        self.assertFalse(self.thread.is_alive())
        self.assertFalse(self.here.exists())
        self.assertEqual(self.extension.said[-1], {"cancel": True})

    def test_the_sgi_cannot_save(self):
        self.sgi.rmdir()
        (self.here / "x").write_bytes(b"x")
        self.wait(lambda: "progress x 0 0 2\n" in self.said())
        self.assertEqual(list(self.here.iterdir()), [])


if __name__ == "__main__":
    unittest.main()

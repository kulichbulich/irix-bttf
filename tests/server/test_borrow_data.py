# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 littlejackal
"""borrow-data with the SGI's real half, client/files.c."""
import importlib.machinery
import importlib.util
import os
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
root = Path(__file__).parent.parent.parent
loader = importlib.machinery.SourceFileLoader("send_files", str(root / "server/send-files"))
sf = importlib.util.module_from_spec(importlib.util.spec_from_loader("send_files", loader))
loader.exec_module(sf)
bd = sf.borrowed


def database(path, rows, wal=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    db = sqlite3.connect(path)
    if wal:
        db.execute("PRAGMA journal_mode=WAL")
    db.execute("CREATE TABLE IF NOT EXISTS t (x)")
    db.executemany("INSERT INTO t VALUES (?)", [(r,) for r in rows])
    db.commit()
    return db


def rows(path):
    db = sqlite3.connect(path)
    try:
        return [r[0] for r in db.execute("SELECT x FROM t")]
    finally:
        db.close()


class Lists(unittest.TestCase):
    def test_wants(self):
        for name in ("Local State", "Default/Preferences", "Default/Cookies", "Default/Network/Cookies", "Default/Bookmarks",
                     "Default/Local Storage/leveldb/000003.log", "Default/Local Storage/leveldb/CURRENT", "Default/Sessions/Tabs_1",
                     "Default/IndexedDB/https_a.b_0.indexeddb.leveldb/MANIFEST-000001"):
            self.assertTrue(bd.Chromium.wants(name), name)
        for name in ("Default/Cache/x", "Default/Service Worker/CacheStorage/x", "Default/GPUCache/data_0", "Default/Cookies-journal",
                     "Default/Local Storage/leveldb/LOCK", "Default/blob_storage/x/1", "Default/History-wal", "SingletonLock",
                     "Default/Local Storage/leveldb/x/y", "Default/Preferences.new", "Default", "x/Local State", "Default/../Cookies/x"):
            self.assertFalse(bd.Chromium.wants(name), name)

    def test_fits(self):
        for name in ("a/../b", "/a", "a//b", "a/", ".", "a\nb", "", "x" * 256):
            self.assertFalse(bd.fits(name), name)
        self.assertTrue(bd.fits("Default/Local State"))

    def test_order(self):
        names = ["d/CURRENT", "d/MANIFEST-1", "d/2.log", "d/1.ldb"]
        self.assertEqual(sorted(names, key=bd.Chromium.order), names[::-1])


class Borrowing(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory()
        cls.program = cls.build.name + "/files"
        subprocess.run(["cc", "-D_DEFAULT_SOURCE", "-D_DARWIN_C_SOURCE", "-w", "-g", "-I", root / "client", "-o", cls.program,
                        root / "tests/client/files.c", root / "client/files.c"], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.build.cleanup()

    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.top = Path(os.path.realpath(self.t.name))
        self.sgi, self.here = self.top / "sgi", self.top / "here"
        self.sgi.mkdir()
        (self.top / "down").mkdir()
        self.clients = []

    def tearDown(self):
        self.leave()
        self.t.cleanup()

    def leave(self):
        for conn, client in self.clients:
            conn.close()
            client.wait(10)
        self.clients = []

    def data(self):
        """A new session."""
        self.leave()
        ours, theirs = socket.socketpair()
        client = subprocess.Popen([self.program, self.top / "down", self.sgi], stdin=theirs, stdout=theirs, stderr=subprocess.DEVNULL)
        theirs.close()
        self.clients.append((ours, client))
        d = bd.Data(sf.Sftp(ours), sf.Failed, self.here)
        d.load()
        d.begin()
        return d

    def names(self):
        return sorted(str(p.relative_to(self.sgi)) for p in self.sgi.rglob("*") if p.is_file())

    def test_a_session(self):
        d = self.data()
        self.assertFalse(d.interrupted)
        self.assertEqual(self.names(), ["id", "open"])
        store = self.here / "Default/Local Storage/leveldb"
        store.mkdir(parents=True)
        for name, size in (("000001.ldb", 100000), ("CURRENT", 16), ("LOCK", 0)):
            (store / name).write_bytes(os.urandom(size))
        (self.here / "Default/Cache").mkdir()
        (self.here / "Default/Cache/x").write_bytes(b"x")
        database(self.here / "Default/Cookies", range(500)).close()
        d.changes()
        self.assertEqual(self.names(), ["Default/Cookies", "Default/Local Storage/leveldb/000001.ldb",
                                        "Default/Local Storage/leveldb/CURRENT", "id", "open"])
        (store / "000001.ldb").unlink()
        d.finish(True)
        self.assertNotIn("open", self.names())
        self.assertNotIn("Default/Local Storage/leveldb/000001.ldb", self.names())
        user = d.user
        d = self.data()
        self.assertEqual((d.interrupted, d.user), (False, user))
        self.assertEqual(rows(self.here / "Default/Cookies"), list(range(500)))
        self.assertEqual((store / "CURRENT").read_bytes(), (self.sgi / "Default/Local Storage/leveldb/CURRENT").read_bytes())
        self.assertFalse((self.here / "Default/Cache").exists())
        self.assertEqual(os.stat(self.here).st_mode & 0o777, 0o700)
        self.assertEqual(os.stat(self.sgi / "Default/Cookies").st_mode & 0o777, 0o600)

    def test_sends_only_changes(self):
        d = self.data()
        database(self.here / "Default/Cookies", [1]).close()
        (self.here / "Default/Preferences").write_text("{}")
        d.changes()
        written = []
        write, d.write = d.write, lambda name, data: (written.append(name), write(name, data))
        d.changes()
        os.utime(self.here / "Default/Preferences")  # touched, but the same
        d.changes()
        self.assertEqual(written, [])
        database(self.here / "Default/Cookies", [2]).close()
        d.changes()
        self.assertEqual(written, ["Default/Cookies"])

    def test_after_loading_nothing_is_sent_back(self):
        d = self.data()
        (self.here / "Default").mkdir()
        (self.here / "Default/Preferences").write_text("{}")
        database(self.here / "Default/History", [1]).close()
        d.finish(True)
        d = self.data()
        d.write = lambda *a: self.fail("sent " + a[0])
        d.changes()

    def test_a_database_in_use(self):
        d = self.data()
        path = self.here / "Default/History"
        db = database(path, range(10), wal=True)  # Everything is still in the -wal file.
        d.changes()
        self.assertEqual(rows(self.sgi / "Default/History"), list(range(10)))
        db.close()
        path = self.here / "Default/Web Data"
        db = database(path, range(10))
        db.execute("PRAGMA cache_size=1")
        db.execute("BEGIN")
        db.executemany("INSERT INTO t VALUES (?)", [("x" * 3000,)] * 200)  # Half of it is in the file already.
        d.changes()
        db.rollback()
        db.close()
        self.assertEqual(rows(self.sgi / "Default/Web Data"), list(range(10)))

    def test_interrupted(self):
        d = self.data()
        (self.here / "Default").mkdir()
        (self.here / "Default/Preferences").write_text("{}")
        d.changes()
        (self.sgi / "Default/Preferences.new").write_text("{half")
        d = self.data()
        self.assertTrue(d.interrupted)
        self.assertEqual((self.here / "Default/Preferences").read_text(), "{}")
        self.assertNotIn("Default/Preferences.new", self.names())
        d.finish(False)
        self.assertTrue(self.data().interrupted)

    def test_large_sites_are_left_out(self):
        d, before = self.data(), bd.SITES_BYTES
        bd.SITES_BYTES = 1000
        try:
            for site, size in (("https_big_0", 900), ("https_small_0", 300)):
                folder = self.here / f"Default/IndexedDB/{site}.indexeddb.leveldb"
                folder.mkdir(parents=True)
                (folder / "000001.log").write_bytes(b"x" * size)
            d.changes()
        finally:
            bd.SITES_BYTES = before
        self.assertEqual([n for n in self.names() if "_big_" in n or "_small_" in n],
                         ["Default/IndexedDB/https_small_0.indexeddb.leveldb/000001.log"])

    def test_damaged(self):
        d = self.data()
        database(self.here / "Default/Cookies", range(5000)).close()
        d.finish(True)
        good = self.top / "good"
        shutil.copytree(self.sgi, good)
        with open(self.sgi / "Default/Cookies", "r+b") as f:
            f.seek(8192)
            f.write(os.urandom(8192))
        # The test program has no /good, so give it one below /browser.
        ask = sf.Sftp.ask
        shutil.copytree(good, self.sgi / "good")
        sf.Sftp.ask = lambda s, kind, body, then: ask(s, kind, self.redirect(body), then)
        try:
            d = self.data()
            self.assertEqual(rows(self.here / "Default/Cookies"), list(range(5000)))
            d.changes()
        finally:
            sf.Sftp.ask = ask
        self.assertEqual(rows(self.sgi / "Default/Cookies"), list(range(5000)))

    @staticmethod
    def redirect(body):
        if body[4:9] == b"/good":
            size = int.from_bytes(body[:4], "big")
            return bd.text(b"/browser" + body[4:4 + size]) + body[4 + size:]
        return body

    def test_an_unreadable_file_is_not_deleted(self):
        d = self.data()
        (self.here / "Default").mkdir()
        (self.here / "Default/Bookmarks").write_text("{}")
        d.finish(True)
        os.chmod(self.sgi / "Default/Bookmarks", 0)
        if os.access(self.sgi / "Default/Bookmarks", os.R_OK):
            self.skipTest("root can read everything")
        with self.assertRaises(sf.Failed):
            self.data()
        self.assertTrue((self.sgi / "Default/Bookmarks").exists())

    def test_links_and_bad_names_stay_out(self):
        (self.sgi / "Default").mkdir()
        (self.top / "secret").write_text("x")
        os.symlink(self.top / "secret", self.sgi / "Default/Bookmarks")
        (self.sgi / "Default/Service").write_text("x")
        self.data()
        self.assertFalse((self.here / "Default").exists())


if __name__ == "__main__":
    unittest.main()

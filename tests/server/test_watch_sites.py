import importlib.machinery
import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
path = Path(__file__).parent.parent.parent / "server/watch-sites"
loader = importlib.machinery.SourceFileLoader("watch_sites", str(path))
w = importlib.util.module_from_spec(importlib.util.spec_from_loader("watch_sites", loader))
loader.exec_module(w)


class Sites(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.folder, self.time = Path(t.name) / "sites", 0
        w.write_list(["*.example.com"], self.folder)
        self.watch = w.Watch(self.folder, lambda: self.time)

    def now(self):
        return (self.folder / "now").read_text()

    def test_matches(self):
        for pattern, site, wanted in (("*.example.com", "example.com", True), ("*.example.com", "a.b.example.com", True),
                                      ("*.example.com", "badexample.com", False), ("example.com", "www.example.com", False)):
            self.assertEqual(w.matches(pattern, site), wanted)

    def test_bad_patterns(self):
        self.assertEqual(w.good_patterns(["a.com", "*", "a b", "*.*.com", "a..b", "", "[::1]", "x" * 256, "a.com\n"]),
                         ["a.com", "[::1]"])
        self.assertEqual(len(w.good_patterns(["a.com"] * 200)), 100)

    def test_unknown_is_encrypted(self):
        self.assertEqual(self.now(), "1")
        self.watch.look()
        self.assertEqual(self.now(), "1")

    def test_goes_off_a_little_later(self):
        self.watch.look()
        self.watch.hear({"front": "a.org", "open": ["a.org"]})
        self.assertEqual(self.now(), "1")
        self.time = 2
        self.watch.look()
        self.assertEqual(self.now(), "0")
        self.assertEqual((self.folder / "front").read_text(), "a.org")

    def test_on_before_it_is_open(self):
        self.test_goes_off_a_little_later()
        self.watch.hear({"coming": "other.org"})
        self.assertEqual(self.now(), "0")
        self.watch.hear({"coming": "www.example.com"})
        self.assertEqual(self.now(), "1")

    def test_a_tab_behind_counts(self):
        self.watch.hear({"front": "a.org", "open": ["a.org", "www.example.com"]})
        self.time = 5
        self.watch.look()
        self.assertEqual(self.now(), "1")

    def test_a_new_list(self):
        self.test_goes_off_a_little_later()
        w.write_list(["a.org"], self.folder)
        self.assertEqual(self.now(), "1")
        self.time = 9
        self.watch.look()
        self.assertEqual(self.now(), "1")
        w.write_list([], self.folder)
        self.time = 19
        self.watch.look()
        self.assertEqual(self.now(), "0")

    def test_bad_messages(self):
        for m in ({}, {"open": "x"}, {"coming": 3}, {"front": "a\x02b", "open": [1, None]}):
            self.watch.hear(m)
        self.assertEqual((self.folder / "front").read_text(), "")

    def test_the_browser_ends(self):
        self.test_goes_off_a_little_later()
        self.watch.finish()
        self.assertEqual((self.now(), (self.folder / "front").read_text()), ("1", ""))


if __name__ == "__main__":
    unittest.main()

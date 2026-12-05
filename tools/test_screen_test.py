#!/usr/bin/env python3
"""Checks of tools/screen_test.py itself: the live text check, and how
goldens are stored (one file pair per screen, walks.txt, what --update keeps).
Run by `make xpui-screens` before the walks."""
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import screen_test as st  # noqa: E402

SIZE = (480, 800)


def text(x, y, w, label, h=18):
    return st.Op("text %d,%d %dx%d f0 left c4 m1 ink %d,%d %dx%d | %s" % (x, y, w, h, x, y, w, h, label))


def fill(x, y, w, h):
    return st.Op("fill %d,%d %dx%d c1" % (x, y, w, h))


def problems(*ops):
    return st.check_text(st.Frame(list(ops)), SIZE, None, False)


class TextCheck(unittest.TestCase):
    def test_texts_side_by_side_pass(self):
        self.assertEqual(problems(text(10, 10, 100, "Left"), text(110, 10, 100, "Right")), [])

    def test_words_past_the_right_edge_fail(self):
        self.assertIn("past the side", problems(text(400, 10, 81, "Long"))[0])

    def test_words_past_the_left_edge_fail(self):
        self.assertIn("past the side", problems(text(-1, 10, 40, "Left"))[0])

    def test_texts_on_top_of_each_other_fail(self):
        found = problems(text(10, 10, 100, "One"), text(60, 20, 100, "Two"))
        self.assertEqual(len(found), 1)
        self.assertIn("'One' at 10,10 and 'Two' at 60,20", found[0])

    def test_a_fill_between_hides_the_first(self):
        self.assertEqual(problems(text(10, 10, 100, "Under"), fill(0, 0, 480, 100), text(10, 10, 100, "Over")), [])

    def test_a_background_drawn_first_hides_nothing(self):
        self.assertEqual(len(problems(fill(0, 0, 480, 100), text(10, 10, 100, "One"), text(10, 10, 100, "Two"))), 1)

    def test_a_fill_that_does_not_cover_it_hides_nothing(self):
        self.assertEqual(len(problems(text(10, 10, 100, "Under"), fill(0, 0, 50, 100), text(10, 10, 100, "Over"))), 1)


class Run:
    """Just enough of a run for elements_text."""

    def __init__(self, *ops, ending="waiting"):
        self.frames, self._ending = [st.Frame(list(ops))], ending

    def ending(self):
        return self._ending


class GoldenStore(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="golden-")
        self.saved = st.GOLDEN
        st.GOLDEN = self.root

    def tearDown(self):
        st.GOLDEN = self.saved
        shutil.rmtree(self.root)

    def screen(self, png, *labels, ending="waiting"):
        drawn = Run(*(text(10, 30 * i, 50, l) for i, l in enumerate(labels)), ending=ending)
        return png, st.elements_text(drawn), drawn.ending()

    def files(self):
        return sorted(os.listdir(os.path.join(self.root, "app")))

    def test_elements_read_back_as_written(self):
        drawn = Run(text(10, 10, 50, "A | b"), text(10, 40, 50, "A | b"), text(70, 10, 30, "C"))
        written = st.elements_text(drawn)
        self.assertEqual(st.read_elements(written), st.elements(drawn.frames[0]))

    def test_walks_on_the_same_screen_share_one_file_named_after_the_first(self):
        g = st.Goldens("app")
        g.fresh = {"root": self.screen(b"1", "Home"), "back": self.screen(b"1", "Home"), "help": self.screen(b"2", "Help")}
        g.save(["root", "help", "back"], update=False)
        self.assertEqual(self.files(), ["help.elements", "help.png", "root.elements", "root.png", "walks.txt"])
        self.assertEqual(st.Goldens("app").index, {"root": ("root", "waiting"), "help": ("help", "waiting"), "back": ("root", "waiting")})

    def test_a_walk_that_leaves_shares_the_screen_it_left_from(self):
        g = st.Goldens("app")
        g.fresh = {"root": self.screen(b"1", "Home"), "leave": self.screen(b"1", "Home", ending="[launch reader /a b.epub]")}
        g.save(["root", "leave"], update=False)
        self.assertEqual(self.files(), ["root.elements", "root.png", "walks.txt"])
        self.assertEqual(st.Goldens("app").index, {"root": ("root", "waiting"), "leave": ("root", "[launch reader /a b.epub]")})
        self.assertEqual(st.Goldens("app").screen("leave")[2], "[launch reader /a b.epub]")

    def test_without_update_a_recorded_screen_is_kept(self):
        g = st.Goldens("app")
        g.fresh = {"root": self.screen(b"1", "Home")}
        g.save(["root"], update=False)
        g = st.Goldens("app")
        g.fresh = {"root": self.screen(b"changed", "Home")}
        g.save(["root"], update=False)
        self.assertEqual(st.Goldens("app").screen("root")[0], b"1")
        g.save(["root"], update=True)
        self.assertEqual(st.Goldens("app").screen("root")[0], b"changed")

    def test_a_screen_no_walk_ends_on_is_removed_and_old_traces_with_it(self):
        g = st.Goldens("app")
        g.fresh = {"root": self.screen(b"1", "Home"), "help": self.screen(b"2", "Help")}
        g.save(["root", "help"], update=False)
        st.write(os.path.join(self.root, "app", "root@480x800.trace"), "old\n")
        g = st.Goldens("app")
        g.fresh = {"help": self.screen(b"1", "Home")}
        g.save(["root", "help"], update=True)
        self.assertEqual(self.files(), ["root.elements", "root.png", "walks.txt"])
        self.assertEqual(st.Goldens("app").index, {"root": ("root", "waiting"), "help": ("root", "waiting")})

    def test_without_update_nothing_recorded_is_dropped(self):
        g = st.Goldens("app")
        g.fresh = {"root": self.screen(b"1", "Home"), "help": self.screen(b"2", "Help")}
        g.save(["root", "help"], update=False)
        st.write(os.path.join(self.root, "app", "stray.trace"), "kept\n")
        g = st.Goldens("app")  # a scenario file that no longer lists help
        g.fresh = {"root": self.screen(b"1", "Home")}
        g.save(["root"], update=False)
        self.assertEqual(self.files(),
                         ["help.elements", "help.png", "root.elements", "root.png", "stray.trace", "walks.txt"])
        self.assertEqual(st.Goldens("app").index, {"root": ("root", "waiting"), "help": ("help", "waiting")})

    def test_a_run_with_nothing_at_the_golden_size_writes_nothing(self):
        g = st.Goldens("app")
        g.fresh = {"root": self.screen(b"1", "Home")}
        g.save(["root"], update=False)
        before = self.files()
        st.Goldens("app").save([], update=True)
        self.assertEqual(self.files(), before)
        self.assertEqual(st.Goldens("app").index, {"root": ("root", "waiting")})

    def test_a_walk_not_yet_listed_finds_its_screen(self):
        g = st.Goldens("app")
        g.fresh = {"root": self.screen(b"1", "Home")}
        g.save(["root"], update=False)
        g = st.Goldens("app")
        self.assertEqual(g.known(self.screen(b"1", "Home")), "root")
        self.assertIsNone(g.known(self.screen(b"2", "Home")))


if __name__ == "__main__":
    unittest.main()

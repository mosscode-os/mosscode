"""Tests for gen_strings.py: rejected tables."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import gen_strings  # noqa: E402

HEAD = "# owner: os.test\n# table: t_texts\n"


def table(body):
    d = tempfile.mkdtemp()
    p = Path(d) / "strings.tsv"
    p.write_text(HEAD + body, encoding="utf-8")
    return p


class GenStrings(unittest.TestCase):
    def ok(self, body):
        return gen_strings.generate(table(body))

    def bad(self, body):
        with self.assertRaises(gen_strings.Error):
            gen_strings.generate(table(body))

    def test_good(self):
        out = self.ok("a.b\tHallo {1}\tHello {1}\nq\tWas??\tWhat?\n")
        c = [v for k, v in out.items() if k.suffix == ".c"][0]
        self.assertIn('"Was?\\?"', c)  # no trigraph
        self.assertIn("T_A_B", [v for k, v in out.items() if k.suffix == ".h"][0])

    def test_rejected(self):
        self.bad("a\tHallo {1}\tHello\n")           # placeholders differ
        self.bad("a\tHallo\n")                       # column missing
        self.bad("A\tHallo\tHello\n")                # key
        self.bad("a\tHallo\tHello\na\tX\tY\n")        # duplicate
        self.bad("a.b\tX\tY\na_b\tX\tY\n")            # same enum name
        self.bad("a\t\tHello\n")                     # empty
        self.bad("a\tHal\\tlo\tHello\n")             # unknown escape
        with self.assertRaises(gen_strings.Error):
            p = table("a\tX\tY\n")
            p.write_text("a\tX\tY\n", encoding="utf-8")  # no owner/table
            gen_strings.generate(p)


if __name__ == "__main__":
    unittest.main()

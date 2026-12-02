"""Tests for check_layers.py: builds small fake repos and checks the findings."""

import io
import shutil
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import check_layers  # noqa: E402

CONF = """\
[layers]
base = 0
svc = 3
svc2 = 3
gate = 4
app_x = 6
main = boot

[rules]
component_dirs = components apps main
same_layer = 3
app_layer = 6
app_headers = gate.h base.h

[owners]
nvs_open* = svc
"""


class FakeRepo:
    def __init__(self):
        self.root = Path(tempfile.mkdtemp())
        (self.root / "layers.conf").write_text(CONF)
        self.comp("components/base", requires=[], header="base.h")
        self.comp("components/svc", requires=["base", "nvs_flash"], header="svc.h", src='#include "base.h"\n')
        self.comp("components/svc2", requires=["svc"], header="svc2.h", src='#include "svc.h"\n')
        self.comp("components/gate", requires=["base", "svc"], header="gate.h", src='#include "svc.h"\n')
        self.comp("apps/app_x", requires=["gate"], header="app_x.h",
                  src='#include <stdio.h>\n#include "gate.h"\n#include "app_x.h"\n')
        self.comp("main", requires=["gate", "svc", "app_x"], src='#include "svc.h"\n#include "esp_log.h"\n')

    def comp(self, rel, requires, header=None, src=""):
        d = self.root / rel
        (d / "include").mkdir(parents=True, exist_ok=True)
        reqs = " ".join(requires)
        (d / "CMakeLists.txt").write_text(
            f'idf_component_register(SRCS "x.c" INCLUDE_DIRS "include" REQUIRES {reqs})\n')
        if header:
            (d / "include" / header).write_text("#pragma once\n")
        (d / "x.c").write_text(src)

    def write(self, rel, text):
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text)

    def run(self, **kw):
        out = io.StringIO()
        code = check_layers.run(self.root, out=out, **kw)
        return code, out.getvalue()

    def cleanup(self):
        shutil.rmtree(self.root)


class CheckLayersTest(unittest.TestCase):
    def setUp(self):
        self.repo = FakeRepo()

    def tearDown(self):
        self.repo.cleanup()

    def test_clean_repo_passes(self):
        code, out = self.repo.run()
        self.assertEqual(code, 0, out)
        self.assertIn("0 new", out)

    def test_upward_include_is_violation(self):
        self.repo.write("components/svc/y.c", '#include "gate.h"\n')
        code, out = self.repo.run()
        self.assertEqual(code, 1)
        self.assertIn("include:components/svc/y.c:gate.h", out)

    def test_upward_requires_is_violation(self):
        self.repo.comp("components/base", requires=["svc"], header="base.h")
        code, out = self.repo.run()
        self.assertEqual(code, 1)
        self.assertIn("requires:base->svc", out)

    def test_same_layer_allowed_only_where_configured(self):
        code, _ = self.repo.run()
        self.assertEqual(code, 0)  # svc2 -> svc is L3 -> L3
        conf = CONF.replace("same_layer = 3", "same_layer =")
        (self.repo.root / "layers.conf").write_text(conf)
        code, out = self.repo.run()
        self.assertEqual(code, 1)
        self.assertIn("requires:svc2->svc", out)

    def test_app_may_not_include_service_or_platform(self):
        self.repo.write("apps/app_x/y.c", '#include "svc.h"\n#include "esp_log.h"\n#include <string.h>\n')
        code, out = self.repo.run()
        self.assertEqual(code, 1)
        self.assertIn("include:apps/app_x/y.c:svc.h", out)
        self.assertIn("include:apps/app_x/y.c:esp_log.h", out)
        self.assertNotIn("string.h", out)

    def test_app_may_not_require_platform(self):
        self.repo.comp("apps/app_x", requires=["gate", "esp_timer"], header="app_x.h")
        code, out = self.repo.run()
        self.assertEqual(code, 1)
        self.assertIn("requires:app_x->esp_timer", out)

    def test_app_may_use_component_listed_as_app_lib(self):
        self.repo.comp("components/lib", requires=[], header="lib.h")
        conf = CONF.replace("base = 0\n", "base = 0\nlib = 0\n")
        (self.repo.root / "layers.conf").write_text(conf)
        self.repo.comp("apps/app_x", requires=["gate", "lib"], header="app_x.h",
                       src='#include "gate.h"\n#include "lib.h"\n')
        code, out = self.repo.run()
        self.assertEqual(code, 1)
        self.assertIn("requires:app_x->lib", out)
        self.assertIn("include:apps/app_x/x.c:lib.h", out)
        conf = conf.replace("app_headers = gate.h base.h\n",
                            "app_headers = gate.h base.h\napp_libs = lib=components/lib/include\n")
        (self.repo.root / "layers.conf").write_text(conf)
        code, out = self.repo.run()
        self.assertEqual(code, 0, out)

    def test_unlisted_component_is_violation(self):
        self.repo.comp("components/extra", requires=[])
        code, out = self.repo.run()
        self.assertEqual(code, 1)
        self.assertIn("config:extra", out)

    def test_baseline_tolerates_and_must_shrink(self):
        self.repo.write("components/svc/y.c", '#include "gate.h"\n')
        self.repo.write("layers.baseline", "include:components/svc/y.c:gate.h\n")
        code, out = self.repo.run()
        self.assertEqual(code, 0, out)
        self.assertIn("1 in baseline", out)
        (self.repo.root / "components/svc/y.c").unlink()
        code, out = self.repo.run()
        self.assertEqual(code, 1)
        self.assertIn("FIXED", out)

    def test_symbol_owner(self):
        fake_nm = self.repo.root / "fake_nm.py"
        fake_nm.write_text(textwrap.dedent("""\
            import sys
            lib = sys.argv[-1]
            if "libgate.a" in lib:
                print("x.c.obj:")
                print("         U nvs_open")
            if "libsvc.a" in lib:
                print("         U nvs_open")
            """))
        libs = self.repo.root / "build"
        for c in ("gate", "svc"):
            (libs / c).mkdir(parents=True)
            (libs / c / f"lib{c}.a").write_bytes(b"")
        wrapper = self.repo.root / "nm.sh"
        wrapper.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{fake_nm}" "$@"\n')
        wrapper.chmod(0o755)
        code, out = self.repo.run(libs=libs, nm=str(wrapper))
        self.assertEqual(code, 1)
        self.assertIn("symbol:gate:nvs_open", out)
        self.assertNotIn("symbol:svc:", out)

    def test_parse_requires(self):
        text = """
            # comment REQUIRES nope
            if(ESP_PLATFORM)
              idf_component_register(SRCS "a.c" INCLUDE_DIRS "include"
                                     REQUIRES mc_base PRIV_REQUIRES heap)
            else()
              target_link_libraries(mc_mem PUBLIC mc_base PRIVATE extra)
            endif()
        """
        self.assertEqual(check_layers.parse_requires(text, "mc_mem"), {"mc_base", "heap", "extra"})


if __name__ == "__main__":
    unittest.main()

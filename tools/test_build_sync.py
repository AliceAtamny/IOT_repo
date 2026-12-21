#!/usr/bin/env python3
"""Regression tests for tools/build_website.py: sketch-folder sync and the
missing-dependency check (both firmwares must find every quoted #include).
    python3 tools/test_build_sync.py
"""
import importlib.util
import pathlib
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("build_website", HERE / "build_website.py")
bw = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bw)


class BuildSync(unittest.TestCase):
    def test_repository_is_in_sync(self):
        r = subprocess.run([sys.executable, str(HERE / "build_website.py"), "--check"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("no missing dependencies", r.stdout)

    def test_required_headers_are_synced(self):
        for name in ("maze.h", "cloud_panel.h", "hand_pause.h", "cloud_commands.h", "perf_metrics.h", "espnow_perf.h"):
            self.assertIn(name, bw.MODULE_FILES)
        targets = {(t, n) for t, n, _ in bw.EXTRA_FILES}
        for pair in [("HandUnit/HandUnit", "hand_link_protocol.h"), ("HandUnit/HandUnit", "perf_metrics.h"),
                     ("ESP32/EscapeBoxConsole", "HandReceiver.cpp"), ("ESP32/HandReceiverTest", "hand_link_protocol.h")]:
            self.assertIn(pair, targets)
        self.assertIn("HandUnit/HandUnit", bw.CHECKED_SKETCHES)

    def test_missing_include_is_reported(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            sketch = root / "S"
            sketch.mkdir()
            (sketch / "S.ino").write_text('#include "present.h"\n#include "absent.h"\n#include "qrcode.h"\n'
                                          '#if __has_include("optional.h")\n#include "optional.h"\n#endif\n'
                                          '#include <Arduino.h>\n')
            (sketch / "present.h").write_text('#include "secrets_local.h"\n')
            old = bw.ROOT, bw.CHECKED_SKETCHES
            bw.ROOT, bw.CHECKED_SKETCHES = root, ["S"]
            try:
                problems = bw.missing_dependencies()
            finally:
                bw.ROOT, bw.CHECKED_SKETCHES = old
            text = "\n".join(problems)
            self.assertIn('"absent.h"', text)
            self.assertIn('"secrets_local.h"', text)
            self.assertIn("secrets_local.example.h", text)        # tells the developer what to do
            self.assertNotIn("qrcode.h", text)                     # ESP32 core header
            self.assertNotIn("optional.h", text)                   # behind __has_include
            self.assertNotIn('includes "present.h"', text)         # it is in the sketch folder
            self.assertEqual(len(problems), 2)


if __name__ == "__main__":
    unittest.main(verbosity=2)

"""End-to-end and unit tests of the skill itself. Run: bin/j2me-master-selftest  (needs setup.sh)."""
import json, shutil, subprocess, sys, tempfile, unittest, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
from build import build, output_jar                       # noqa: E402
from classfile import ClassFile, replace_string           # noqa: E402
from common import J2Error, open_jar, parse_manifest, sha256  # noqa: E402
from compare_images import compare                        # noqa: E402
from decompile import decompile                           # noqa: E402
from inspect_jar import analyze                           # noqa: E402
from package import manifest_bytes                        # noqa: E402
from report import make_report                            # noqa: E402
from resources import replace, set_string                 # noqa: E402
from test_ui import run_scenario                          # noqa: E402
from unpack_jar import import_jar                         # noqa: E402
from versions_helper import list_versions                 # noqa: E402

class Units(unittest.TestCase):
    def test_manifest_wraps_at_72_bytes_without_splitting_characters(self):
        value = "\u05e9\u05dc\u05d5\u05dd " * 30
        data = manifest_bytes({"MIDlet-Name": value.strip()})
        for line in data.split(b"\r\n"):
            self.assertLessEqual(len(line), 72)
            line.decode("utf-8")
        self.assertEqual(parse_manifest(data)["MIDlet-Name"], value.strip())

    def test_archive_path_traversal_is_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            bad = Path(tmp) / "bad.jar"
            with zipfile.ZipFile(bad, "w") as z:
                z.writestr("../escape.txt", "x")
            with self.assertRaises(J2Error):
                open_jar(bad)

class Pipeline(unittest.TestCase):
    """Ordered: each step uses what the previous one produced."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix="j2me-selftest-"))
        cls.demo = cls.tmp / "demo"
        shutil.copytree(ROOT / "fixtures" / "demo", cls.demo)
        cls.scenario = cls.demo / "tests" / "navigation.yaml"

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def run_demo(self, jar, project, **kw):
        return run_scenario(self.scenario, jar, project / "screenshots", **kw)

    def test_1_build_preverify_package(self):
        result = build(self.demo)
        self.assertTrue(result["ok"])
        self.assertEqual(result["stages"]["preverification"]["status"], "PASS")
        with zipfile.ZipFile(output_jar(self.demo)) as z:
            self.assertEqual(z.namelist()[0], "META-INF/MANIFEST.MF")
            classes = [ClassFile(z.read(n)) for n in z.namelist() if n.endswith(".class")]
        self.assertTrue(all(c.major == 47 for c in classes))
        branching = [m for c in classes for m in c.methods if m["branches"]]
        self.assertTrue(branching and all(m["stackmap"] for m in branching))
        jad = parse_manifest(output_jar(self.demo).with_suffix(".jad").read_bytes())
        self.assertEqual(int(jad["MIDlet-Jar-Size"]), output_jar(self.demo).stat().st_size)

    def test_2_inspect_and_decompile(self):
        a = analyze(output_jar(self.demo))
        self.assertEqual(a["entry_classes"], ["DemoMIDlet"])
        self.assertTrue(a["features"]["Canvas"] and a["features"]["RMS"])
        self.assertFalse([c for c in a["manifest_checks"] if c["level"] == "ERROR"])
        report = decompile(output_jar(self.demo), self.tmp / "decompiled")
        for engine, summary in report["summary"].items():
            self.assertEqual(summary["compiles"], 2, engine)

    def test_3_navigation_screenshots_and_stable_baseline(self):
        jar = output_jar(self.demo)
        first = self.run_demo(jar, self.demo, update_baseline=True)
        self.assertEqual(first["navigation"], "PASS", first["checks"])
        second = self.run_demo(jar, self.demo)
        self.assertEqual((second["status"], second["visual"]), ("PASS", "PASS"), second["comparisons"])

    def test_4_edit_imported_jar_and_detect_the_change(self):
        project = self.tmp / "imported"
        import_jar(output_jar(self.demo), project)
        original = project / "original" / "DemoApp.jar"
        before = sha256(original)
        self.run_demo(original, project, update_baseline=True)
        set_string(project, "Demo menu", "Changed title")
        self.assertTrue(build(project)["ok"])
        result = self.run_demo(output_jar(project), project)
        self.assertEqual(result["comparisons"]["menu"]["status"], "WARNING")
        self.assertEqual(result["comparisons"]["canvas"]["status"], "PASS")
        self.assertEqual(sha256(original), before)
        status, out = make_report(project)
        self.assertEqual(status["Device Compatibility"], "NOT VERIFIED")
        self.assertEqual(status["Visual Regression"], "WARNING")
        self.assertIn("<img", (out / "report.html").read_text(encoding="utf-8"))

        # recompile one class from the decompiler output, then swap a resource and keep versions
        source = self.tmp / "decompiled" / "best" / "BoardCanvas.java"
        shutil.copy(source, project / "src" / source.name)
        from PIL import Image
        icon = self.tmp / "icon.png"
        Image.new("RGBA", (16, 16), (255, 0, 0, 255)).save(icon)
        replace(project, "icon.png", icon)
        built = build(project)
        self.assertIn("BoardCanvas.class", built["changes"]["replaced"])
        result = self.run_demo(output_jar(project), project)
        self.assertEqual(result["navigation"], "PASS", result["checks"])
        self.assertNotEqual(result["comparisons"]["canvas"]["status"], "PASS")
        self.assertGreaterEqual(len(list_versions(project)), 1)

    def test_5_faults_are_detected(self):
        faults = self.tmp / "faults"
        shutil.copytree(ROOT / "fixtures" / "faults", faults)
        build(faults)
        for key, expected in (("1", "exceptions in the emulator log"), ("2", "hang")):
            scenario = faults / f"key{key}.yaml"
            scenario.write_text(f'settings: {{step_timeout_ms: 8000}}\nsteps:\n  - launch:\n  - key: "{key}"\n  - key: "3"\n')
            result = run_scenario(scenario, output_jar(faults), faults / "screenshots")
            self.assertEqual(result["status"], "FAIL", result["checks"])
            self.assertIn(expected, json.dumps(result["checks"]))

    def test_6_command_line(self):
        cli = [str(ROOT / "bin" / "j2me-master")]
        script = "launch\nwait 1000\nkey DOWN\nkey OK\nwait 500\nscreenshot text\nstop\n"
        p = subprocess.run(cli + ["run", str(output_jar(self.demo)), "--out", str(self.tmp / "run")],
                           input=script, capture_output=True, text=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertTrue((self.tmp / "run" / "text.png").exists())
        a, b = self.tmp / "run" / "text.png", self.tmp / "run" / "text.png"
        self.assertEqual(compare(a, b)["status"], "PASS")
        missing = subprocess.run(cli + ["inspect", str(self.tmp / "nope.jar")], capture_output=True, text=True)
        self.assertEqual(missing.returncode, 2)
        self.assertIn("error:", missing.stderr)
        self.assertEqual(subprocess.run(cli + ["doctor"], capture_output=True).returncode, 0)

if __name__ == "__main__":
    unittest.main(verbosity=2)

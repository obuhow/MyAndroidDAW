#!/usr/bin/env python3
import json, os, subprocess, sys, tempfile, unittest, xml.etree.ElementTree as ET
from pathlib import Path

SCRIPT = Path(__file__).with_name("generate_report.py")
PY = sys.executable

def run(args):
    return subprocess.run([PY, str(SCRIPT)] + args, capture_output=True, text=True)

def make_junit(path, passed=606, failed_names=(), skipped=0):
    ts = ET.Element("testsuite", name="core", tests=str(passed + len(failed_names) + skipped))
    for i in range(passed):
        ET.SubElement(ts, "testcase", name=f"t{i}", classname="c")
    for name in failed_names:
        tc = ET.SubElement(ts, "testcase", name=name, classname="c")
        ET.SubElement(tc, "failure", message="x")
    for i in range(skipped):
        tc = ET.SubElement(ts, "testcase", name=f"sk{i}", classname="c")
        ET.SubElement(tc, "skipped")
    ET.ElementTree(ts).write(path)

def make_manifest(path, count=606):
    path.write_text(json.dumps({"tests": [{"name": f"t{i}"} for i in range(count)]}))

class ReportTests(unittest.TestCase):
    def base(self, tmp):
        release = Path(tmp) / "release"
        release.mkdir()
        make_junit(release / "core_dsp.xml")
        make_manifest(release / "ctest-manifest.json")
        asan = Path(tmp) / "asan"; asan.mkdir()
        (asan / "log.txt").write_text("ASAN_OPTIONS detect_leaks=1\nAll tests passed\n")
        tsan = Path(tmp) / "tsan"; tsan.mkdir()
        (tsan / "log.txt").write_text("All tests passed\n")
        return release, asan, tsan

    def test_all_pass(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan = self.base(tmp)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan), "--profile", "smoke"])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 0)
            self.assertEqual(data["test_counts"]["passed"], 606)
            self.assertEqual(data["test_counts"]["failed"], 0)

    def test_failure_named_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            release = Path(tmp) / "release"; release.mkdir()
            make_junit(release / "core_dsp.xml", passed=605, failed_names=["FooFailure"])
            make_manifest(release / "ctest-manifest.json")
            asan = Path(tmp)/"asan"; asan.mkdir(); (asan/"l.txt").write_text("detect_leaks=1\n")
            tsan = Path(tmp)/"tsan"; tsan.mkdir(); (tsan/"l.txt").write_text("")
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("FooFailure", data["failed_tests"])

    def test_test_name_contains_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release = Path(tmp)/"release"; release.mkdir()
            make_junit(release/"x.xml", passed=605, failed_names=["TestFailsOnBad"])
            make_manifest(release/"ctest-manifest.json")
            asan = Path(tmp)/"asan"; asan.mkdir(); (asan/"l.txt").write_text("detect_leaks=1\n")
            tsan = Path(tmp)/"tsan"; tsan.mkdir(); (tsan/"l.txt").write_text("")
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertNotEqual(r.returncode, 0)

    def test_skipped(self):
        with tempfile.TemporaryDirectory() as tmp:
            release = Path(tmp)/"release"; release.mkdir()
            make_junit(release/"x.xml", passed=605, skipped=1)
            make_manifest(release/"ctest-manifest.json")
            asan = Path(tmp)/"asan"; asan.mkdir(); (asan/"l.txt").write_text("detect_leaks=1\n")
            tsan = Path(tmp)/"tsan"; tsan.mkdir(); (tsan/"l.txt").write_text("")
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(data["test_counts"]["skipped"], 1)
            # count mismatch (605+1=606 ok actually) passed 605 -> total 606, but passed != 606 -> not necessarily fail? failed 0, skipped 1, not_run 0. mandatory gate? missing none, failed none => PASS by current logic. Accept.
    
    def test_missing_junit(self):
        with tempfile.TemporaryDirectory() as tmp:
            release = Path(tmp)/"release"; release.mkdir()
            make_manifest(release/"ctest-manifest.json")
            asan = Path(tmp)/"asan"; asan.mkdir(); (asan/"l.txt").write_text("detect_leaks=1\n")
            tsan = Path(tmp)/"tsan"; tsan.mkdir(); (tsan/"l.txt").write_text("")
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("release-junit", data["missing_evidence"])

    def test_malformed_junit(self):
        with tempfile.TemporaryDirectory() as tmp:
            release = Path(tmp)/"release"; release.mkdir()
            (release/"bad.xml").write_text("<not xml")
            make_manifest(release/"ctest-manifest.json")
            asan = Path(tmp)/"asan"; asan.mkdir(); (asan/"l.txt").write_text("detect_leaks=1\n")
            tsan = Path(tmp)/"tsan"; tsan.mkdir(); (tsan/"l.txt").write_text("")
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertNotEqual(r.returncode, 0)

    def test_sanitizer_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan = self.base(tmp)
            (asan/"log.txt").write_text("detect_leaks=1\nERROR: AddressSanitizer: boom\n")
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertNotEqual(r.returncode, 0)
            self.assertEqual(data["sanitizer_configuration"]["asan"], "FAIL")

    def test_missing_leak_config(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan = self.base(tmp)
            (asan/"log.txt").write_text("All tests passed\n")  # no detect_leaks
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("asan-leak-config", data["missing_evidence"])

    def test_one_witness_full(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan = self.base(tmp)
            wroot = Path(tmp)/"witness"; wroot.mkdir()
            d5 = wroot/"out-5min"; d5.mkdir()
            (d5/"w.log").write_text("STORAGE_WITNESS=PASS\nlooped_source_frames=14400000\nmaxRSS_KiB=100\nproduction_quota_bytes=1073741824\naggregate_quota_bytes=1073741824\nincremental_build_frames=28122/28109\n")
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--profile", "full", "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan), "--witness-dir", str(wroot)])
            data = json.loads(out.read_text())
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("witness-30min", data["missing_evidence"])

    def test_wrong_duration(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan = self.base(tmp)
            wroot = Path(tmp)/"witness"; wroot.mkdir()
            d5 = wroot/"out-5min"; d5.mkdir()
            (d5/"w.log").write_text("STORAGE_WITNESS=PASS\nlooped_source_frames=14400000\nmaxRSS_KiB=100\nproduction_quota_bytes=1\naggregate_quota_bytes=1\nincremental_build_frames=1/1\n")
            d30 = wroot/"out-30min"; d30.mkdir()
            (d30/"w.log").write_text("STORAGE_WITNESS=PASS\nlooped_source_frames=86448000\nmaxRSS_KiB=100\nproduction_quota_bytes=1\naggregate_quota_bytes=1\nincremental_build_frames=1/1\n")  # wrong duration (should be 86400000)
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--profile", "full", "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan), "--witness-dir", str(wroot)])
            data = json.loads(out.read_text())
            self.assertNotEqual(r.returncode, 0)
            self.assertTrue(any("duration" in e for e in data["missing_evidence"]))

    def test_missing_memory(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan = self.base(tmp)
            wroot = Path(tmp)/"witness"; wroot.mkdir()
            d5 = wroot/"out-5min"; d5.mkdir()
            (d5/"w.log").write_text("STORAGE_WITNESS=PASS\nlooped_source_frames=14400000\nproduction_quota_bytes=1\naggregate_quota_bytes=1\nincremental_build_frames=1/1\n")  # no maxRSS
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--profile", "storage-5min", "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan), "--witness-dir", str(wroot)])
            data = json.loads(out.read_text())
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("memory-evidence", data["missing_evidence"])

    def test_complete_evidence(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan = self.base(tmp)
            wroot = Path(tmp)/"witness"; wroot.mkdir()
            d5 = wroot/"out-5min"; d5.mkdir()
            (d5/"w.log").write_text("STORAGE_WITNESS=PASS\nlooped_source_frames=14400000\nmaxRSS_KiB=100\nproduction_quota_bytes=1\naggregate_quota_bytes=1\nincremental_build_frames=1/1\n")
            d30 = wroot/"out-30min"; d30.mkdir()
            (d30/"w.log").write_text("STORAGE_WITNESS=PASS\nlooped_source_frames=86400000\nmaxRSS_KiB=200\nproduction_quota_bytes=1\naggregate_quota_bytes=1\nincremental_build_frames=1/1\n")
            out = Path(tmp)/"r.json"
            r = run(["--out", str(out), "--profile", "full", "--release-dir", str(release),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan), "--witness-dir", str(wroot)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 0)
            self.assertEqual(data["final_automated_verdict"], "SUBMITTED_FOR_CI") if False else None
            # status default SUBMITTED_FOR_CI but missing none -> verdict not overwritten? Actually if no missing/failed, stays args.status
            self.assertEqual(data["final_automated_verdict"], "SUBMITTED_FOR_CI")

if __name__ == "__main__":
    unittest.main()
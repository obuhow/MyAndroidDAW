#!/usr/bin/env python3
import json, os, subprocess, sys, tempfile, unittest, xml.etree.ElementTree as ET
from pathlib import Path

SCRIPT = Path(__file__).with_name("generate_report.py")
PY = sys.executable

def run(args, env=None):
    return subprocess.run([PY, str(SCRIPT)] + args, capture_output=True, text=True, env=env)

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

NUMERICAL = [
    ("AudioEngineM5ProductionParity", "AuthoredGlueMixChangesLiveAndExport"),
    ("AudioEngineM5ProductionParity", "AuthoredConfigurationRejectsWithoutLosingReadyOrExport"),
    ("AudioEngineM5ProductionParity", "IndependentlyExcitedHarmonicReturn"),
    ("AudioEngineM5ProductionParity", "ExportPinReleasesPreparationOnlyDisk"),
    ("AudioEngineM5ProductionParity", "FullBundleAndNonzeroStoppedSeek"),
    ("AudioEngineM5ProductionParity", "StoppedSeekMatchesPreparedDiskPcmAndColdDsp"),
    ("AudioEngineM5ProductionParity", "DisabledAndCacheFailureMatchCompleteM4"),
    ("AudioEngineM5Transition", "CapturedM5SnapshotExportsFloatPcmWithLiveParity"),
]

def make_numerical(path, count=8, failed=()):
    ts = ET.Element("testsuite", name="numerical", tests=str(count))
    for suite, name in NUMERICAL[:count]:
        tc = ET.SubElement(ts, "testcase", name=name, classname=suite)
        if (suite, name) in failed:
            ET.SubElement(tc, "failure", message="x")
    ET.ElementTree(ts).write(path)

def make_role_release(tmp, primary=788, primary_failed=(), manifest=788,
                      numerical=None, numerical_failed=()):
    release = Path(tmp) / "release"
    (release / "junit").mkdir(parents=True)
    (release / "qa-out").mkdir()
    make_junit(release / "junit" / "core_dsp.xml",
               passed=primary - len(primary_failed), failed_names=primary_failed)
    make_manifest(release / "ctest-manifest.json", manifest)
    numerical_path = release / "qa-out" / "t8.1a-numerical.xml"
    if numerical is not None:
        make_numerical(numerical_path, numerical, numerical_failed)
    asan = Path(tmp) / "asan"; asan.mkdir()
    (asan / "log.txt").write_text("ASAN_OPTIONS detect_leaks=1\nAll tests passed\n")
    tsan = Path(tmp) / "tsan"; tsan.mkdir()
    (tsan / "log.txt").write_text("All tests passed\n")
    return release, asan, tsan, numerical_path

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
            self.assertEqual(data["final_automated_verdict"], "PASS")
            self.assertEqual(data["test_counts"]["passed"], 606)
            self.assertEqual(data["test_counts"]["failed"], 0)

    def test_sanitizer_test_failure_without_diagnostics(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan = self.base(tmp)
            out = Path(tmp) / "report.json"
            result = run(["--out", str(out), "--release-dir", str(release),
                          "--asan-dir", str(asan), "--tsan-dir", str(tsan)],
                         env=dict(os.environ, ASAN_JOB_RESULT="failure", TSAN_JOB_RESULT="success"))
            report = json.loads(out.read_text())
            self.assertEqual(result.returncode, 1)
            self.assertEqual(report["sanitizer_configuration"]["asan"], "PASS")
            self.assertEqual(report["sanitizer_job_results"]["asan"], "failure")
            self.assertEqual(report["sanitizer_execution_status"], "FAIL")
            self.assertEqual(report["final_automated_verdict"], "FAIL")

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

    def test_primary_and_numerical_roles(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(tmp, numerical=8)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 0, data)
            comparison = data["test_manifest_comparison"]
            self.assertEqual(comparison["expected"], 788)
            self.assertEqual(comparison["executed"], 788)
            self.assertEqual(comparison["not_run"], 0)
            self.assertEqual(data["numerical_execution"]["executed"], 8)
            self.assertEqual(data["numerical_execution"]["failed"], 0)
            self.assertEqual(data["final_automated_verdict"], "PASS")

    def test_missing_primary_test_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp, primary=787, manifest=788)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertEqual(data["test_manifest_comparison"]["not_run"], 1)
            self.assertIn("test-count-mismatch", data["missing_evidence"])

    def test_failed_primary_test_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(
                tmp, primary=788, primary_failed=("PrimaryFailure",))
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertIn("PrimaryFailure", data["failed_tests"])
            self.assertEqual(data["test_manifest_comparison"]["not_run"], 0)

    def test_failed_numerical_test_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            failed = NUMERICAL[2]
            release, asan, tsan, numerical = make_role_release(
                tmp, numerical=8, numerical_failed=(failed,))
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertEqual(data["numerical_execution"]["failed"], 1)
            self.assertIn(failed[1], data["numerical_execution"]["failed_tests"])
            self.assertEqual(data["test_manifest_comparison"]["not_run"], 0)

    def test_missing_numerical_artifact_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(tmp, numerical=None)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertIn("numerical-junit", data["missing_evidence"])

    def test_empty_numerical_artifact_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(tmp, numerical=0)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertIn("empty-numerical-junit", data["missing_evidence"])

    def test_ambiguous_primary_evidence_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp, numerical=8)
            duplicate = release / "junit" / "duplicate.xml"
            make_junit(duplicate, passed=788)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--primary-junit", str(duplicate),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertIn("ambiguous-primary-junit", data["missing_evidence"])

    def test_witness_integrity(self):
        from witness_metrics import document

        sha = "a" * 40
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan = self.base(tmp)
            root = Path(tmp) / "witness"
            out = Path(tmp) / "report.json"

            def add(kind, duration, text):
                folder = root / str(duration)
                (folder / "logs").mkdir(parents=True)
                (folder / "metrics").mkdir()
                storage = kind == "storage"
                log = folder / "logs" / ("witness.log" if storage else "preparation-memory-witness.log")
                metrics = folder / "metrics" / ("witness.json" if storage else "preparation.json")
                log.write_text(text)
                metrics.write_text(json.dumps(document(kind, text, sha, "b" * 64 if storage else "full-2s", duration)))
                return log, metrics

            def check(expected=None, candidate=sha):
                result = run(["--out", str(out), "--profile", "full", "--candidate-sha", candidate,
                              "--release-dir", str(release), "--asan-dir", str(asan),
                              "--tsan-dir", str(tsan), "--witness-dir", str(root)])
                data = json.loads(out.read_text())
                self.assertEqual(result.returncode, int(expected is not None), data)
                if expected:
                    self.assertIn(expected, data["missing_evidence"])
                return data

            for duration, quota in ((300, 1073741824), (1800, 34359738368)):
                log, metrics = add("storage", duration,
                    f"STORAGE_WITNESS=PASS\nlooped_source_frames={duration * 48000}\n"
                    "recorded_wav_frames=720000 production_quota_bytes=1073741824 "
                    "requested_bytes=450 admission=1 wet_admitted=1 peak_reserved_disk_bytes=900 "
                    "dry_reserved_bytes=450 wet_requested_bytes=450 "
                    f"aggregate_quota_bytes={quota} measured_pcm_payload_capacity_bytes=32 "
                    "analysis_page_capacity_bytes=16 control_capacity_bytes=8 maxRSS_KiB=100 "
                    "valid_pitch_frames=8 incremental_build_frames=16/12\n")
            check("memory-evidence")
            prep_log, _ = add("preparation", None,
                "preparation_memory_witness=PASS maxrss_kib=200\n"
                "preparation_metrics sample_rate=48000 frames=96000 streams=15 generations=2 "
                "worker_non_pool_peak_bytes=40 pcm_resident_peak_bytes=32 timeline_resident_peak_bytes=16 "
                "aggregate_owned_peak_bytes=80 reserved_bytes=100 retained_after_bytes=0 "
                "reserved_worker_bytes=45 reserved_pcm_bytes=35 reserved_timeline_bytes=20\n"
                "production_metrics sample_rate=48000 frames=16384 streams=15 "
                "worker_owned_peak_bytes=40 pcm_owned_peak_bytes=35 timeline_owned_peak_bytes=24 "
                "aggregate_owned_peak_bytes=90 worker_reserved_bytes=45 pcm_reserved_bytes=34 "
                "timeline_reserved_bytes=21 metadata_reserved_bytes=5 aggregate_reserved_bytes=105 "
                "disk_peak_bytes=200 "
                "export_pinned_disk_bytes=100 export_metadata_owned_bytes=6 snapshot_inline_bytes=40 "
                "capture_owned_peak_bytes=16 borrowed_source_owned_bytes=192 retained_after_bytes=0 "
                "maxrss_kib=200 lifecycle_pass=1 cleanup_retry_pass=1\n")
            self.assertEqual(check()["memory_budget_measurements"]["verdict"], "PASS")
            prep_original = prep_log.read_text()
            invalid = prep_original.replace("cleanup_retry_pass=1", "cleanup_retry_pass=0")
            with self.assertRaises(ValueError):
                document("preparation", invalid, sha, "full-2s", None)
            prep_log.write_text(invalid)
            check("memory-evidence")
            prep_log.write_text(prep_original)
            check("witness-30min-metrics", "c" * 40)
            original = log.read_text()
            log.write_text(original.replace("86400000", "86448000"))
            check("witness-30min-metrics")
            log.write_text(original)
            data = json.loads(metrics.read_text())
            data["measurements"]["production_quota_bytes"] = 1
            metrics.write_text(json.dumps(data))
            check("witness-30min-metrics")
            metrics.unlink()
            check("witness-30min-metrics")

if __name__ == "__main__":
    unittest.main()

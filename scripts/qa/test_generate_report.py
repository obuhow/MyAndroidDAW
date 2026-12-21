#!/usr/bin/env python3
import hashlib, json, os, subprocess, sys, tempfile, unittest, xml.etree.ElementTree as ET
from pathlib import Path

SCRIPT = Path(__file__).with_name("generate_report.py")
PY = sys.executable
CONTRACT_SHA256 = "49753c1874b8c37112b8177a22c3cac6fdccb6b4c19fd75fc1b4406fd5a6a0ad"

def run(args, env=None):
    return subprocess.run([PY, str(SCRIPT)] + args, capture_output=True, text=True, env=env)

def make_junit(path, passed=606, failed_names=(), skipped=0, names=None):
    ts = ET.Element("testsuite", name="core", tests=str(passed + len(failed_names) + skipped))
    for i in range(passed):
        ET.SubElement(ts, "testcase", name=names[i] if names else f"t{i}", classname="c")
    for name in failed_names:
        tc = ET.SubElement(ts, "testcase", name=name, classname="c")
        ET.SubElement(tc, "failure", message="x")
    for i in range(skipped):
        tc = ET.SubElement(ts, "testcase", name=f"sk{i}", classname="c")
        ET.SubElement(tc, "skipped")
    ET.ElementTree(ts).write(path)

def make_manifest(path, count=606, names=None):
    names = names if names is not None else [f"t{i}" for i in range(count)]
    path.write_text(json.dumps({"tests": [{"name": name} for name in names]}))

NUMERICAL = [
    ("AudioEngineM5ProductionParity", "AuthoredGlueMixChangesLiveAndExport"),
    ("AudioEngineM5ProductionParity", "AuthoredConfigurationRejectsWithoutLosingReadyOrExport"),
    ("AudioEngineM5ProductionParity", "IndependentlyExcitedHarmonicReturn"),
    ("AudioEngineM5ProductionParity", "ExportPinReleasesPreparationOnlyDisk"),
    ("AudioEngineM5ProductionParity", "FullBundleAndNonzeroStoppedSeek"),
    ("AudioEngineM5ProductionParity", "StoppedSeekMatchesPreparedDiskPcmAndColdDsp"),
    ("AudioEngineM5ProductionParity", "DisabledAndCacheFailureMatchCompleteM4"),
    ("AudioEngineM5Transition", "CapturedM5SnapshotExportsFloatPcmWithLiveParity"),
    ("AudioEngineM5ProductionParity", "AuthoredReplacementAcknowledgesCommittedContext"),
    ("AudioEngineM5ProductionParity", "ReplacementClearsRetiredSoloAndAllowsTrackReuse"),
    ("AudioEngineM5ProductionParity", "AuthoredEditReusesOnlyUnchangedBackingStores"),
    ("OfflineMixdownTest", "M5PdcKeepsBothRangeBoundaryImpulses"),
    ("M5RenderPreparationTest", "RestartReconcilesStaleDirectoriesBeforeDiskAdmission"),
    ("M5RenderCoordinatorTest", "StoppedValidationScratchRollsBackOnReleaseAndRejection"),
    ("AudioEngineM5Transition", "SplitSourceIsChargedOnceAfterLastSlotRetires"),
    ("HandleRegistryTest", "ExportJobRetainsChargedSnapshotAfterTokenRelease"),
    ("AudioEngineRecording", "M5CaptureRejectsStaleIdentityGenerationAndSettings"),
]
NUMERICAL_COUNT = len(NUMERICAL)

def make_numerical(path, count=NUMERICAL_COUNT, failed=(), skipped=(), errored=()):
    ts = ET.Element("testsuite", name="numerical", tests=str(count))
    for suite, name in NUMERICAL[:count]:
        tc = ET.SubElement(ts, "testcase", name=name, classname=suite)
        if (suite, name) in failed:
            ET.SubElement(tc, "failure", message="x")
        elif (suite, name) in errored:
            ET.SubElement(tc, "error", message="x")
        elif (suite, name) in skipped:
            ET.SubElement(tc, "skipped")
    ET.ElementTree(ts).write(path)

def make_role_release(tmp, primary=788, primary_failed=(), manifest=788,
                      numerical=None, numerical_failed=()):
    release = Path(tmp) / "release"
    (release / "junit").mkdir(parents=True)
    (release / "qa-out").mkdir()
    manifest_names = [f"t{i}" for i in range(manifest - len(NUMERICAL))]
    manifest_names.extend(f"{suite}.{name}" for suite, name in NUMERICAL)
    make_junit(release / "junit" / "core_dsp.xml",
               passed=primary - len(primary_failed), failed_names=primary_failed,
               names=manifest_names[:primary - len(primary_failed)])
    make_manifest(release / "ctest-manifest.json", names=manifest_names)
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
            self.assertEqual(r.returncode, 1)
            self.assertIn("skipped-primary-tests", data["missing_evidence"])
    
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
            release, asan, tsan, numerical = make_role_release(
                tmp, primary=796, manifest=796, numerical=NUMERICAL_COUNT)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical), "--require-numerical",
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 0, data)
            comparison = data["test_manifest_comparison"]
            self.assertEqual(comparison["expected"], 796)
            self.assertEqual(comparison["executed"], 796)
            self.assertEqual(comparison["not_run"], 0)
            self.assertEqual(comparison["passed"], 796)
            self.assertEqual(comparison["failed"], 0)
            self.assertEqual(comparison["skipped"], 0)
            self.assertEqual(data["numerical_execution"]["expected"], 17)
            self.assertEqual(data["numerical_execution"]["executed"], 17)
            self.assertEqual(data["numerical_execution"]["passed"], 17)
            self.assertEqual(data["numerical_execution"]["failed"], 0)
            self.assertEqual(data["numerical_acceptance_contract"],
                             {"name": "m5-t8.1a-full-v2", "version": 2,
                              "sha256": CONTRACT_SHA256})
            contract = json.loads(
                (SCRIPT.parent / "acceptance_contract.json").read_text())
            self.assertEqual(contract["schema_version"], 1)
            self.assertEqual(
                 sorted(contract["numerical_contracts"]["m5-t8.1a-full-v2"]["mandatory_tests"]),
                sorted(f"{suite}.{name}" for suite, name in NUMERICAL))
            self.assertEqual(data["final_automated_verdict"], "PASS")

    def test_primary_total_is_manifest_driven_not_hardcoded(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(
                tmp, primary=789, manifest=789, numerical=NUMERICAL_COUNT)
            out = Path(tmp) / "report.json"
            result = run(["--out", str(out), "--release-dir", str(release),
                          "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                          "--numerical-junit", str(numerical), "--require-numerical",
                          "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            report = json.loads(out.read_text())
            self.assertEqual(result.returncode, 0, report)
            self.assertEqual(report["test_manifest_comparison"]["expected"], 789)
            self.assertEqual(report["test_manifest_comparison"]["executed"], 789)
            self.assertEqual(report["numerical_execution"]["expected"], NUMERICAL_COUNT)
            self.assertEqual(report["numerical_execution"]["passed"], NUMERICAL_COUNT)

    def test_full_profile_requires_the_normative_contract(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp, numerical=None)
            out = Path(tmp) / "report.json"
            result = run(["--out", str(out), "--profile", "full",
                          "--release-dir", str(release),
                          "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                          "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            report = json.loads(out.read_text())
            self.assertEqual(result.returncode, 1)
            self.assertTrue(report["numerical_required"])
            self.assertEqual(report["numerical_execution"]["expected"], NUMERICAL_COUNT)
            self.assertIn("required-numerical-junit", report["missing_evidence"])

    def test_unknown_profile_fails_explicitly(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "report.json"
            result = run(["--out", str(out), "--profile", "unknown-historical-profile"])
            self.assertEqual(result.returncode, 2)
            self.assertIn("unsupported verification profile", result.stderr)
            self.assertFalse(out.exists())

    def test_incompatible_candidate_profile_contract_fails_explicitly(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "report.json"
            result = run(["--out", str(out), "--profile", "full",
                           "--acceptance-contract", "m5-t8.1a-full-v1",
                          "--acceptance-contract-version", "1",
                          "--acceptance-contract-sha256", CONTRACT_SHA256])
            self.assertEqual(result.returncode, 2)
            self.assertIn("incompatible with profile full", result.stderr)
            self.assertFalse(out.exists())

    def test_pinned_acceptance_contract_version_must_match(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "report.json"
            result = run(["--out", str(out), "--profile", "full",
                           "--acceptance-contract", "m5-t8.1a-full-v2",
                           "--acceptance-contract-version", "1",
                          "--acceptance-contract-sha256", CONTRACT_SHA256])
            self.assertEqual(result.returncode, 2)
            self.assertIn("does not match pinned version 1", result.stderr)
            self.assertFalse(out.exists())

    def test_correctly_pinned_full_contract_is_loaded(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(tmp, numerical=NUMERICAL_COUNT)
            out = Path(tmp) / "report.json"
            result = run(["--out", str(out), "--profile", "full",
                          "--policy-sha", "b" * 40,
                           "--acceptance-contract", "m5-t8.1a-full-v2",
                           "--acceptance-contract-version", "2",
                          "--acceptance-contract-sha256", CONTRACT_SHA256,
                          "--release-dir", str(release),
                          "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                          "--numerical-junit", str(numerical),
                          "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            report = json.loads(out.read_text())
            self.assertEqual(result.returncode, 1)
            self.assertEqual(report["numerical_acceptance_contract"],
                             {"name": "m5-t8.1a-full-v2", "version": 2,
                              "sha256": CONTRACT_SHA256})
            self.assertEqual(report["policy_commit_sha"], "b" * 40)
            self.assertEqual(report["numerical_execution"]["passed"], NUMERICAL_COUNT)
            self.assertNotIn("required-numerical-junit", report["missing_evidence"])
            self.assertIn("witness-5min-metrics", report["missing_evidence"])

    def test_pinned_acceptance_contract_digest_must_match(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "report.json"
            result = run(["--out", str(out), "--profile", "full",
                           "--acceptance-contract", "m5-t8.1a-full-v2",
                           "--acceptance-contract-version", "2",
                          "--acceptance-contract-sha256", "0" * 64])
            self.assertEqual(result.returncode, 2)
            self.assertIn("acceptance contract digest mismatch", result.stderr)
            self.assertFalse(out.exists())

    def test_coordinated_omission_cannot_shrink_the_contract(self):
        for omitted in (NUMERICAL[7], NUMERICAL[-1]):
            with self.subTest(omitted=omitted):
                self.assert_coordinated_omission_rejected(omitted)

    def assert_coordinated_omission_rejected(self, omitted):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(
                tmp, primary=796, manifest=796, numerical=NUMERICAL_COUNT)
            omitted_identity = f"{omitted[0]}.{omitted[1]}"

            manifest_path = release / "ctest-manifest.json"
            manifest = json.loads(manifest_path.read_text())
            manifest["tests"] = [
                entry for entry in manifest["tests"] if entry["name"] != omitted_identity
            ]
            manifest_path.write_text(json.dumps(manifest))

            primary_path = release / "junit" / "core_dsp.xml"
            tree = ET.parse(primary_path)
            for parent in tree.getroot().iter():
                for case in list(parent):
                    if case.tag == "testcase" and case.get("name") == omitted_identity:
                        parent.remove(case)
            tree.write(primary_path)

            tree = ET.parse(numerical)
            for parent in tree.getroot().iter():
                for case in list(parent):
                    if (case.tag == "testcase"
                            and case.get("classname") == omitted[0]
                            and case.get("name") == omitted[1]):
                        parent.remove(case)
            tree.write(numerical)

            out = Path(tmp) / "report.json"
            result = run(["--out", str(out), "--profile", "full",
                          "--release-dir", str(release),
                          "--primary-junit", str(primary_path),
                          "--numerical-junit", str(numerical),
                          "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            report = json.loads(out.read_text())
            self.assertEqual(result.returncode, 1)
            self.assertEqual(report["test_manifest_comparison"]["expected"], 795)
            self.assertEqual(report["test_manifest_comparison"]["executed"], 795)
            self.assertEqual(report["numerical_execution"]["expected"], NUMERICAL_COUNT)
            self.assertEqual(report["numerical_execution"]["executed"], NUMERICAL_COUNT - 1)
            self.assertIn("missing-mandatory-numerical-manifest-test",
                          report["missing_evidence"])
            self.assertIn("missing-mandatory-numerical-primary-testcase",
                          report["missing_evidence"])
            self.assertIn("missing-numerical-testcase", report["missing_evidence"])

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

    def test_duplicate_primary_identity_cannot_hide_missing_test(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp)
            primary = release / "junit" / "core_dsp.xml"
            tree = ET.parse(primary)
            cases = tree.findall(".//testcase")
            cases[-1].set("name", cases[0].get("name"))
            tree.write(primary)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(primary),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertIn("duplicate-primary-testcase", data["missing_evidence"])
            self.assertIn("missing-primary-testcase", data["missing_evidence"])

    def test_unexpected_primary_identity_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp)
            primary = release / "junit" / "core_dsp.xml"
            tree = ET.parse(primary)
            tree.findall(".//testcase")[-1].set("name", "UnexpectedTest")
            tree.write(primary)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(primary),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertIn("unexpected-primary-testcase", data["missing_evidence"])
            self.assertIn("missing-primary-testcase", data["missing_evidence"])

    def test_ambiguous_primary_identity_mapping_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp)
            manifest = release / "ctest-manifest.json"
            make_manifest(manifest, names=["t0", "c.t0"])
            primary = release / "junit" / "core_dsp.xml"
            make_junit(primary, passed=1, names=["t0"])
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(primary),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertIn("ambiguous-primary-testcase", data["missing_evidence"])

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
                tmp, numerical=NUMERICAL_COUNT, numerical_failed=(failed,))
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical), "--require-numerical",
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertEqual(data["numerical_execution"]["failed"], 1)
            self.assertIn(failed[1], data["numerical_execution"]["failed_tests"])
            self.assertEqual(data["test_manifest_comparison"]["not_run"], 0)

    def test_errored_numerical_test_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            errored = NUMERICAL[2]
            release, asan, tsan, numerical = make_role_release(tmp, numerical=NUMERICAL_COUNT)
            make_numerical(numerical, errored=(errored,))
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical), "--require-numerical",
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertEqual(data["numerical_execution"]["failed"], 1)
            self.assertIn(errored[1], data["numerical_execution"]["failed_tests"])

    def test_partial_numerical_evidence_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(tmp, numerical=1)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical), "--require-numerical",
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertEqual(data["numerical_execution"]["executed"], 1)
            self.assertIn("missing-numerical-testcase", data["missing_evidence"])

    def test_skipped_numerical_evidence_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(tmp, numerical=NUMERICAL_COUNT)
            make_numerical(numerical, skipped=NUMERICAL)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical), "--require-numerical",
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertEqual(data["numerical_execution"]["skipped"], NUMERICAL_COUNT)
            self.assertIn("skipped-numerical-testcase", data["missing_evidence"])

    def test_unexpected_and_duplicate_numerical_identities_fail(self):
        for replacement in ("UnexpectedTest", NUMERICAL[0][1]):
            with self.subTest(replacement=replacement), tempfile.TemporaryDirectory() as tmp:
                release, asan, tsan, numerical = make_role_release(tmp, numerical=NUMERICAL_COUNT)
                tree = ET.parse(numerical)
                last = tree.findall(".//testcase")[-1]
                last.set("name", replacement)
                if replacement == NUMERICAL[0][1]:
                    last.set("classname", NUMERICAL[0][0])
                tree.write(numerical)
                out = Path(tmp) / "report.json"
                r = run(["--out", str(out), "--release-dir", str(release),
                         "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                         "--numerical-junit", str(numerical), "--require-numerical",
                         "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
                data = json.loads(out.read_text())
                self.assertEqual(r.returncode, 1)
                if replacement == "UnexpectedTest":
                    self.assertIn("unexpected-numerical-testcase", data["missing_evidence"])
                else:
                    self.assertIn("duplicate-numerical-testcase", data["missing_evidence"])

    def test_required_numerical_argument_cannot_be_omitted(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp, numerical=None)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--require-numerical", "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            self.assertEqual(r.returncode, 1)
            data = json.loads(out.read_text())
            self.assertIn("required-numerical-junit", data["missing_evidence"])

    def test_required_numerical_artifact_missing_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(tmp, numerical=None)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical), "--require-numerical",
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertIn("numerical-junit", data["missing_evidence"])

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

    def test_primary_and_numerical_roles_cannot_overlap(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp)
            primary = release / "junit" / "core_dsp.xml"
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(primary), "--numerical-junit", str(primary),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertIn("overlapping-junit-roles", data["missing_evidence"])

    def test_symlink_alias_cannot_reuse_numerical_artifact(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(tmp, numerical=NUMERICAL_COUNT)
            alias = Path(tmp) / "numerical-alias.xml"
            os.symlink(numerical, alias)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical), "--numerical-junit", str(alias),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertEqual(data["numerical_execution"]["executed"], NUMERICAL_COUNT)
            self.assertIn("duplicate-junit-artifact", data["missing_evidence"])

    def test_repeated_numerical_file_is_rejected_not_double_counted(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, numerical = make_role_release(tmp, numerical=NUMERICAL_COUNT)
            out = Path(tmp) / "report.json"
            r = run(["--out", str(out), "--release-dir", str(release),
                     "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                     "--numerical-junit", str(numerical), "--numerical-junit", str(numerical),
                     "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            data = json.loads(out.read_text())
            self.assertEqual(r.returncode, 1)
            self.assertEqual(data["numerical_execution"]["executed"], NUMERICAL_COUNT)
            self.assertIn("duplicate-junit-artifact", data["missing_evidence"])

    def test_workflow_numerical_policy_uses_profile_and_trusted_policy_checkout(self):
        workflow = SCRIPT.parents[2] / ".github" / "workflows" / "dsp-extended.yml"
        text = workflow.read_text()
        self.assertIn(
            "numerical_required: ${{ steps.profile.outputs.numerical_required }}", text)
        profile_step = text.split("- id: profile", maxsplit=1)[1].split(
            "- id: sanitizer", maxsplit=1)[0]
        self.assertIn('if [ "$profile" = "full" ]; then numerical_required=true; fi',
                      profile_step)
        self.assertIn('profile="${{ inputs.profile }}"', profile_step)
        self.assertIn('profile="smoke"', profile_step)
        self.assertNotIn("github.event.head_commit.message", profile_step)
        self.assertNotIn("GITHUB_REF_NAME", profile_step)
        self.assertNotIn("head_commit.message", text)
        self.assertNotIn("[full-ci]", text)
        self.assertNotIn("[verify-no-storage]", text)
        self.assertNotIn("awk", text)
        self.assertNotIn(".github/workflows/dsp-extended.yml", text)
        self.assertIn("needs.resolve.outputs.numerical_required == 'true'", text)
        self.assertIn("numerical_args+=(--require-numerical", text)
        self.assertIn("--acceptance-contract m5-t8.1a-full-v2", text)
        self.assertIn("--acceptance-contract-version 2", text)
        self.assertIn(f"--acceptance-contract-sha256 {CONTRACT_SHA256}", text)
        self.assertIn("POLICY_SHA: ${{ github.workflow_sha }}", text)
        filter_lines = text.split("NUMERICAL_FILTER: >-", 1)[1].split("        run: |", 1)[0]
        self.assertCountEqual("".join(filter_lines.split()).split(":"),
                              [f"{suite}.{name}" for suite, name in NUMERICAL])
        self.assertIn('--gtest_filter="${NUMERICAL_FILTER//[[:space:]]/}"', text)
        contract = SCRIPT.parent / "acceptance_contract.json"
        self.assertEqual(hashlib.sha256(contract.read_bytes()).hexdigest(), CONTRACT_SHA256)

    def test_candidate_yaml_formatting_or_removal_cannot_replace_trusted_policy(self):
        workflow = SCRIPT.parents[2] / ".github" / "workflows" / "dsp-extended.yml"
        trusted_policy = workflow.read_text()
        candidate_variants = (
            trusted_policy.replace("--gtest_filter=", "--gtest_filter ="),
            trusted_policy.replace(
                '--gtest_filter="${NUMERICAL_FILTER//[[:space:]]/}"',
                ""),
            "",
        )
        self.assertEqual(len(candidate_variants), 3)
        self.assertTrue(all(candidate != trusted_policy for candidate in candidate_variants))
        self.assertTrue(all("--gtest_filter=" not in candidate
                            for candidate in candidate_variants))
        resolve_job = trusted_policy.split("  resolve:", maxsplit=1)[1].split(
            "  release:", maxsplit=1)[0]
        report_job = trusted_policy.split("  report:", maxsplit=1)[1]
        self.assertIn("ref: ${{ inputs.candidate_sha || github.sha }}", resolve_job)
        self.assertIn("ref: ${{ github.workflow_sha }}", report_job)
        self.assertIn("path: trusted-policy", report_job)
        self.assertIn("python3 trusted-policy/scripts/qa/generate_report.py", report_job)
        self.assertNotIn("inputs.candidate_sha", report_job)
        self.assertNotIn("feat/m5-spec021-signal-path-integration", trusted_policy)

    def test_dispatch_candidate_sha_cannot_downgrade_full_profile(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp, numerical=None)
            out = Path(tmp) / "report.json"
            # This historical candidate previously lost the requirement when
            # candidate-side workflow inspection returned false.
            candidate_sha = "a86d9507521bf00ff091d98221dcab35cb5265c4"
            result = run(["--out", str(out), "--profile", "full",
                          "--candidate-sha", candidate_sha,
                          "--release-dir", str(release),
                          "--primary-junit", str(release / "junit" / "core_dsp.xml"),
                          "--asan-dir", str(asan), "--tsan-dir", str(tsan)])
            report = json.loads(out.read_text())
            self.assertEqual(result.returncode, 1)
            self.assertEqual(report["candidate_commit_sha"], candidate_sha)
            self.assertTrue(report["numerical_required"])
            self.assertIn("required-numerical-junit", report["missing_evidence"])

    def test_ambiguous_primary_evidence_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            release, asan, tsan, _ = make_role_release(tmp, numerical=NUMERICAL_COUNT)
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
                result = run(["--out", str(out), "--profile", "storage-30min",
                              "--candidate-sha", candidate,
                              "--release-dir", str(release), "--asan-dir", str(asan),
                              "--tsan-dir", str(tsan), "--witness-dir", str(root)])
                data = json.loads(out.read_text())
                self.assertEqual(result.returncode, int(expected is not None), data)
                if expected:
                    self.assertIn(expected, data["missing_evidence"])
                return data

            for duration, quota in ((300, 1073741824), (1800, 34359738368)):
                log, metrics = add("storage", duration,
                    "STORAGE_WITNESS=PASS\n"
                    "production_quota_bytes=1073741824 requested_bytes=450 admission=1\n"
                    f"recorded_wav_frames=720000 looped_source_frames={duration * 48000}\n"
                    "incremental_build_frames=16/12 builder_scratch_bytes=4 maxRSS_KiB=90\n"
                    "valid_pitch_frames=8\n"
                    f"aggregate_quota_bytes={quota} dry_reserved_bytes=450 "
                    "wet_requested_bytes=450 wet_admitted=1\n"
                    "measured_pcm_payload_capacity_bytes=32 analysis_page_capacity_bytes=16 "
                    "control_capacity_bytes=8 peak_reserved_disk_bytes=900 maxRSS_KiB=100\n")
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

#!/usr/bin/env python3
import argparse, json, os, platform, re, subprocess, sys, xml.etree.ElementTree as ET
from pathlib import Path

from witness_metrics import document

def git(cmd):
    try:
        return subprocess.check_output(cmd, text=True).strip()
    except Exception:
        return None

def find_files(root, suffix):
    if not root or not os.path.isdir(root):
        return []
    out = []
    for dp, _, files in os.walk(root):
        for f in files:
            if f.endswith(suffix):
                out.append(os.path.join(dp, f))
    return out

def read_text(path):
    try:
        return Path(path).read_text(errors="replace")
    except Exception:
        return ""

def parse_junit(path):
    # returns (passed, failed, skipped, failures, names)
    passed = 0
    failed = 0
    skipped = 0
    failures = []
    names = []
    try:
        tree = ET.parse(path)
        for tc in tree.iter("testcase"):
            name = tc.get("name", "")
            names.append(name)
            if tc.find("failure") is not None or tc.find("error") is not None:
                failed += 1
                failures.append(name)
            elif tc.find("skipped") is not None:
                skipped += 1
            else:
                passed += 1
    except Exception:
        return None  # malformed
    return passed, failed, skipped, failures, names

def parse_manifest(path):
    try:
        data = json.loads(Path(path).read_text())
    except Exception:
        return None
    tests = data.get("tests", []) if isinstance(data, dict) else []
    names = []
    for t in tests:
        if isinstance(t, dict):
            names.append(t.get("name", ""))
        else:
            names.append(str(t))
    return len(tests), names

def verified_witness(root, metrics_name, log_name, kind, seconds, sha):
    matches = []
    for name in find_files(root, metrics_name):
        path = Path(name)
        try:
            data = json.loads(path.read_text())
            if not isinstance(data, dict) or data.get("seconds") != seconds:
                continue
            log = path.parent.parent / "logs" / log_name
            expected = document(kind, log.read_text(), sha, data["fixture"], seconds,
                                data.get("schema_version"))
            if json.dumps(data, sort_keys=True) != json.dumps(expected, sort_keys=True):
                return None
            matches.append(data)
        except (OSError, KeyError, IndexError, TypeError, ValueError):
            return None
    return matches[0] if len(matches) == 1 else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--profile", default="smoke")
    ap.add_argument("--candidate-sha", default=os.environ.get("CANDIDATE_SHA", ""))
    ap.add_argument("--tree-sha", default=os.environ.get("TREE_SHA", ""))
    ap.add_argument("--run-id", default=os.environ.get("GITHUB_RUN_ID", ""))
    ap.add_argument("--status", default="PASS")
    ap.add_argument("--release-dir", default="")
    # Explicit artifact roles. The primary JUnit execution is matched against
    # the CTest manifest; numerical executions are reported independently.
    ap.add_argument("--primary-junit", action="append", default=[])
    ap.add_argument("--numerical-junit", action="append", default=[])
    ap.add_argument("--asan-dir", default="")
    ap.add_argument("--tsan-dir", default="")
    ap.add_argument("--witness-dir", default="")
    args = ap.parse_args()

    missing_evidence = []
    failed_tests = []
    passed_tests = 0
    sanitizer_status = {}
    leak_status = "NOT_RUN"
    leak_config_ok = False
    manifest_expected = None
    manifest_names = []

    # Release JUnit + manifest. Exactly one primary execution is accepted; a
    # numerical artifact is never counted as part of it.
    primary_paths = list(args.primary_junit)
    if not primary_paths:
        numerical_paths = {os.path.abspath(path) for path in args.numerical_junit}
        primary_paths = [path for path in find_files(args.release_dir, ".xml")
                         if os.path.abspath(path) not in numerical_paths]
    skipped_count = 0
    primary_total = None
    primary_failed = []
    if len(primary_paths) == 1:
        primary = parse_junit(primary_paths[0]) if os.path.isfile(primary_paths[0]) else None
        if primary is None:
            missing_evidence.append("release-junit" if not os.path.isfile(primary_paths[0])
                                    else "malformed-junit")
        else:
            passed_tests, _, skipped_count, primary_failed, _ = primary
            failed_tests.extend(primary_failed)
            primary_total = passed_tests + len(primary_failed) + skipped_count
    elif not primary_paths:
        missing_evidence.append("release-junit")
    else:
        missing_evidence.append("ambiguous-primary-junit")

    manifest_files = find_files(args.release_dir, "ctest-manifest.json")
    if len(manifest_files) == 1:
        manifest = parse_manifest(manifest_files[0])
        if manifest is None:
            missing_evidence.append("malformed-release-manifest")
        else:
            manifest_expected, manifest_names = manifest
    elif len(manifest_files) > 1:
        missing_evidence.append("ambiguous-release-manifest")
    elif args.release_dir:
        missing_evidence.append("release-manifest")

    # Match only the primary execution against the CTest manifest.
    test_manifest_comparison = None
    if manifest_expected is not None and primary_total is not None:
        test_manifest_comparison = {
            "expected": manifest_expected,
            "executed": primary_total,
            "junit_total": primary_total,
            "passed": passed_tests,
            "failed": len(primary_failed),
            "skipped": skipped_count,
            "not_run": manifest_expected - primary_total,
        }
        if primary_total != manifest_expected:
            missing_evidence.append("test-count-mismatch")

    # Auxiliary numerical executions: separate identity, separate gate.
    numerical_execution = None
    numerical_failed = []
    if args.numerical_junit:
        numerical_execution = {"artifacts": [], "executed": 0, "passed": 0,
                               "failed": 0, "skipped": 0, "failed_tests": []}
        for path in args.numerical_junit:
            if not os.path.isfile(path):
                missing_evidence.append("numerical-junit")
                continue
            numerical = parse_junit(path)
            if numerical is None:
                missing_evidence.append("malformed-numerical-junit")
                continue
            passed, failed, skipped, failures, _ = numerical
            if passed + failed + skipped == 0:
                missing_evidence.append("empty-numerical-junit")
                continue
            numerical_execution["artifacts"].append(path)
            numerical_execution["passed"] += passed
            numerical_execution["failed"] += failed
            numerical_execution["skipped"] += skipped
            numerical_execution["executed"] += passed + failed + skipped
            numerical_execution["failed_tests"].extend(failures)
            numerical_failed.extend(failures)

    # ASan
    asan_present = bool(args.asan_dir and os.path.isdir(args.asan_dir) and os.listdir(args.asan_dir))
    if asan_present:
        text = ""
        for dp, _, files in os.walk(args.asan_dir):
            for f in files:
                text += read_text(os.path.join(dp, f)) + "\n"
        leak_config_ok = "detect_leaks=1" in text or "detect_leaks=1" in os.environ.get("ASAN_OPTIONS", "")
        # also check workflow? can't; require in logs or env
        if "LeakSanitizer" in text or "ERROR: LeakSanitizer" in text or "ERROR: AddressSanitizer" in text:
            leak_status = "LEAKS_DETECTED" if "LeakSanitizer" in text else "FAIL"
        else:
            leak_status = "PASS" if leak_config_ok else "MISSING_CONFIG"
        # sanitizer status: fail on actual errors, not generic FAIL
        if "ERROR:" in text or "LeakSanitizer" in text or "runtime error:" in text:
            sanitizer_status["asan"] = "FAIL"
        else:
            sanitizer_status["asan"] = "PASS"
        if not leak_config_ok:
            missing_evidence.append("asan-leak-config")
    else:
        sanitizer_status["asan"] = "MISSING"
        missing_evidence.append("asan-logs")
        leak_status = "MISSING"

    # TSan
    tsan_present = bool(args.tsan_dir and os.path.isdir(args.tsan_dir) and os.listdir(args.tsan_dir))
    if tsan_present:
        text = ""
        for dp, _, files in os.walk(args.tsan_dir):
            for f in files:
                text += read_text(os.path.join(dp, f)) + "\n"
        if "ThreadSanitizer:" in text or "ERROR:" in text:
            sanitizer_status["tsan"] = "FAIL"
        else:
            sanitizer_status["tsan"] = "PASS"
    else:
        sanitizer_status["tsan"] = "MISSING"
        missing_evidence.append("tsan-logs")

    sanitizer_job_results = {
        name: os.environ[key]
        for name, key in (("asan", "ASAN_JOB_RESULT"), ("tsan", "TSAN_JOB_RESULT"))
        if key in os.environ
    }
    sanitizer_failed = (
        any(status != "PASS" for status in sanitizer_status.values())
        or any(result != "success" for result in sanitizer_job_results.values())
    )

    # Witness
    sha = args.candidate_sha or git(["git", "rev-parse", "HEAD"])
    storage = {}
    for duration, profile in ((300, "storage-5min"), (1800, "storage-30min")):
        if args.profile not in (profile, "full"):
            continue
        storage[duration] = verified_witness(args.witness_dir, "witness.json", "witness.log",
                                             "storage", duration, sha)
        if storage[duration] is None:
            missing_evidence.append(profile.replace("storage-", "witness-") + "-metrics")
    preparation = None
    if storage:
        preparation = verified_witness(args.witness_dir, "preparation.json",
                                       "preparation-memory-witness.log", "preparation", None, sha)
        if preparation is None:
            missing_evidence.append("memory-evidence")

    report = {
        "schema_version": 2,
        "task_id": "CI-01",
        "candidate_commit_sha": sha,
        "source_tree_sha": args.tree_sha or git(["git", "rev-parse", "HEAD^{tree}"]),
        "workflow_run_id": args.run_id,
        "runner_environment": platform.platform(),
        "verification_profile": args.profile,
        "test_counts": {"passed": passed_tests, "failed": len(failed_tests), "skipped": skipped_count},
        "failed_tests": failed_tests,
        "skipped_tests": [],
        "skipped_count": skipped_count,
        "test_manifest_comparison": test_manifest_comparison,
        "numerical_execution": numerical_execution,
        "sanitizer_configuration": sanitizer_status,
        "sanitizer_job_results": sanitizer_job_results,
        "sanitizer_execution_status": "FAIL" if sanitizer_failed else "PASS",
        "leak_detection_status": leak_status,
        "leak_detection_config": "detect_leaks=1" if leak_config_ok else "missing",
        "witness_5min": storage.get(300),
        "witness_30min": storage.get(1800),
        "memory_budget_measurements": preparation,
        "artifact_references": [],
        "mandatory_gate_status": args.status,
        "missing_evidence": missing_evidence,
        "final_automated_verdict": args.status,
    }

    leak_failed = leak_status in ("LEAKS_DETECTED", "FAIL")
    if missing_evidence or failed_tests or numerical_failed or sanitizer_failed or leak_failed:
        report["mandatory_gate_status"] = "FAIL"
        report["final_automated_verdict"] = "FAIL"

    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w") as f:
        json.dump(report, f, indent=2)
    print(f"Wrote {args.out}")

    if report["final_automated_verdict"] == "FAIL":
        sys.exit(1)
    sys.exit(0)

if __name__ == "__main__":
    main()

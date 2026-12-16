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
            if data["seconds"] != seconds:
                continue
            log = path.parent.parent / "logs" / log_name
            expected = document(kind, log.read_text(), sha, data["fixture"], seconds)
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
    ap.add_argument("--asan-dir", default="")
    ap.add_argument("--tsan-dir", default="")
    ap.add_argument("--witness-dir", default="")
    args = ap.parse_args()

    missing_evidence = []
    failed_tests = []
    skipped_tests = []
    passed_tests = 0
    sanitizer_status = {}
    leak_status = "NOT_RUN"
    leak_config_ok = False
    manifest_expected = None
    manifest_names = []

    # Release JUnit + manifest
    junit_files = find_files(args.release_dir, ".xml")
    if not junit_files:
        missing_evidence.append("release-junit")
    parsed_junit_ok = False
    all_names = []
    for jf in junit_files:
        res = parse_junit(jf)
        if res is None:
            missing_evidence.append("malformed-junit")
            continue
        p, f, sk, fails, names = res
        parsed_junit_ok = True
        passed_tests += p
        failed_tests.extend(fails)
        skipped_tests.extend([n for n in names if n not in fails][:0])  # placeholder
        # skipped names not in junit name list easily; count only
        skipped_tests = skipped_tests  # keep count via separate? We'll store count
        all_names.extend(names)
    # Count skipped properly: recompute
    skipped_count = 0
    for jf in junit_files:
        res = parse_junit(jf)
        if res is None:
            continue
        p, f, sk, fails, names = res
        skipped_count += sk
    # store skipped count in report via failed? We'll add field later

    manifest_files = find_files(args.release_dir, "ctest-manifest.json")
    if manifest_files:
        for mf in manifest_files:
            mr = parse_manifest(mf)
            if mr is not None:
                manifest_expected, manifest_names = mr
                break
    else:
        if args.release_dir:
            missing_evidence.append("release-manifest")

    # Verify expected test count
    test_manifest_comparison = None
    if manifest_expected is not None:
        total_junit = passed_tests + len(failed_tests) + skipped_count
        test_manifest_comparison = {
            "expected": manifest_expected,
            "junit_total": total_junit,
            "passed": passed_tests,
            "failed": len(failed_tests),
            "skipped": skipped_count,
            "not_run": manifest_expected - total_junit,
        }
        if total_junit != manifest_expected:
            missing_evidence.append("test-count-mismatch")
    elif args.release_dir and "release-manifest" not in missing_evidence:
        missing_evidence.append("release-manifest")

    if args.release_dir and not parsed_junit_ok:
        missing_evidence.append("release-junit")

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
    if missing_evidence or failed_tests or sanitizer_failed or leak_failed:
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

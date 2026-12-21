#!/usr/bin/env python3
import argparse, hashlib, json, os, platform, re, subprocess, sys, xml.etree.ElementTree as ET
from collections import Counter
from pathlib import Path

from witness_metrics import document

ACCEPTANCE_CONTRACT_PATH = Path(__file__).with_name("acceptance_contract.json")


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
    # Returns outcome counts and raw identity components for role-specific mapping.
    passed = 0
    failed = 0
    skipped = 0
    failures = []
    skipped_names = []
    cases = []
    try:
        tree = ET.parse(path)
        for tc in tree.iter("testcase"):
            name = tc.get("name", "")
            classname = tc.get("classname", "")
            if tc.find("failure") is not None or tc.find("error") is not None:
                failed += 1
                failures.append(name)
                outcome = "failed"
            elif tc.find("skipped") is not None:
                skipped += 1
                skipped_names.append(name)
                outcome = "skipped"
            else:
                passed += 1
                outcome = "passed"
            cases.append({"name": name, "classname": classname, "outcome": outcome})
    except Exception:
        return None  # malformed
    return passed, failed, skipped, failures, skipped_names, cases

def parse_manifest(path):
    try:
        data = json.loads(Path(path).read_text())
    except Exception:
        return None
    tests = data.get("tests") if isinstance(data, dict) else None
    if not isinstance(tests, list):
        return None
    names = []
    for t in tests:
        name = t.get("name") if isinstance(t, dict) else t
        if not isinstance(name, str) or not name:
            return None
        names.append(name)
    return len(tests), names


def identity_candidates(case):
    name = case["name"]
    classname = case["classname"]
    candidates = {name} if name else set()
    if classname and name:
        candidates.add(f"{classname}.{name}")
    return candidates


def map_identity(case, allowed):
    matches = identity_candidates(case) & allowed
    if len(matches) == 1:
        return next(iter(matches)), None
    if len(matches) > 1:
        return None, "ambiguous"
    return None, "unexpected"


def load_acceptance_contract(expected_sha256=None):
    try:
        raw = ACCEPTANCE_CONTRACT_PATH.read_bytes()
    except OSError as error:
        raise ValueError(f"cannot read acceptance contract: {error}") from error
    actual_sha256 = hashlib.sha256(raw).hexdigest()
    if expected_sha256 and actual_sha256 != expected_sha256.lower():
        raise ValueError(
            "acceptance contract digest mismatch: "
            f"expected {expected_sha256.lower()}, got {actual_sha256}")
    try:
        data = json.loads(raw)
    except json.JSONDecodeError as error:
        raise ValueError(f"cannot read acceptance contract: {error}") from error
    if not isinstance(data, dict) or data.get("schema_version") != 1:
        raise ValueError("unsupported acceptance contract schema")

    profiles = data.get("profiles")
    contracts = data.get("numerical_contracts")
    if not isinstance(profiles, dict) or not isinstance(contracts, dict):
        raise ValueError("acceptance contract profiles or numerical contracts are malformed")
    if "full" not in profiles:
        raise ValueError("acceptance contract does not define the full profile")

    numerical_tests = {}
    for contract_name, contract in contracts.items():
        if not isinstance(contract_name, str) or not isinstance(contract, dict):
            raise ValueError("malformed numerical acceptance contract")
        version = contract.get("version")
        tests = contract.get("mandatory_tests")
        if not isinstance(version, int) or version < 1:
            raise ValueError(f"invalid version for numerical contract {contract_name}")
        if (not isinstance(tests, list)
                or not tests
                or any(not isinstance(name, str) or not name for name in tests)
                or len(set(tests)) != len(tests)):
            raise ValueError(f"invalid mandatory test set for numerical contract {contract_name}")
        numerical_tests[contract_name] = {
            "version": version,
            "tests": frozenset(tests),
        }

    for profile_name, profile in profiles.items():
        if not isinstance(profile_name, str) or not isinstance(profile, dict):
            raise ValueError("malformed acceptance profile")
        contract_name = profile.get("numerical_contract")
        if contract_name is not None and contract_name not in numerical_tests:
            raise ValueError(f"profile {profile_name} references an unknown numerical contract")

    full_contract_name = profiles["full"].get("numerical_contract")
    if full_contract_name is None:
        raise ValueError("full acceptance profile must require numerical evidence")
    full_tests = numerical_tests[full_contract_name]["tests"]
    return {
        "profiles": profiles,
        "numerical_contracts": numerical_tests,
        "numerical_contract_name": full_contract_name,
        "numerical_contract_version": numerical_tests[full_contract_name]["version"],
        "numerical_tests": full_tests,
        "sha256": actual_sha256,
    }


def file_identity(path):
    absolute = os.path.realpath(os.path.abspath(path))
    try:
        stat = os.stat(absolute)
        return ("inode", stat.st_dev, stat.st_ino)
    except OSError:
        return ("path", absolute)


def duplicate_file_indices(paths):
    first_by_identity = {}
    duplicates = set()
    for index, path in enumerate(paths):
        identity = file_identity(path)
        if identity in first_by_identity:
            duplicates.add(index)
        else:
            first_by_identity[identity] = index
    return duplicates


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
    ap.add_argument("--policy-sha", default=os.environ.get("POLICY_SHA", ""))
    ap.add_argument("--run-id", default=os.environ.get("GITHUB_RUN_ID", ""))
    ap.add_argument("--status", default="PASS")
    ap.add_argument("--release-dir", default="")
    # Explicit artifact roles. The primary JUnit execution is matched against
    # the CTest manifest; numerical executions are reported independently.
    ap.add_argument("--primary-junit", action="append", default=[])
    ap.add_argument("--numerical-junit", action="append", default=[])
    ap.add_argument("--require-numerical", action="store_true")
    ap.add_argument("--acceptance-contract", default="")
    ap.add_argument("--acceptance-contract-version", type=int)
    ap.add_argument("--acceptance-contract-sha256", default="")
    ap.add_argument("--asan-dir", default="")
    ap.add_argument("--tsan-dir", default="")
    ap.add_argument("--witness-dir", default="")
    args = ap.parse_args()

    try:
        contract_pin_requested = bool(
            args.acceptance_contract
            or args.acceptance_contract_version is not None
            or args.acceptance_contract_sha256)
        if contract_pin_requested and not (
                args.acceptance_contract
                and args.acceptance_contract_version is not None
                and args.acceptance_contract_sha256):
            raise ValueError(
                "acceptance contract pin requires name, version, and SHA-256")
        acceptance_contract = load_acceptance_contract(
            args.acceptance_contract_sha256 or None)
        profile_policy = acceptance_contract["profiles"].get(args.profile)
        if profile_policy is None:
            raise ValueError(f"unsupported verification profile: {args.profile}")
        profile_contract_name = profile_policy["numerical_contract"]
        if args.acceptance_contract and args.acceptance_contract != profile_contract_name:
            raise ValueError(
                f"acceptance contract {args.acceptance_contract} is incompatible "
                f"with profile {args.profile}")
        numerical_required = (
            profile_contract_name is not None or args.require_numerical
            or bool(args.acceptance_contract))
        if numerical_required:
            numerical_contract_name = (
                profile_contract_name or args.acceptance_contract
                or acceptance_contract["numerical_contract_name"])
            numerical_contract = acceptance_contract["numerical_contracts"][numerical_contract_name]
            normative_numerical_tests = set(numerical_contract["tests"])
            numerical_contract_version = numerical_contract["version"]
            if (args.acceptance_contract_version is not None
                    and numerical_contract_version != args.acceptance_contract_version):
                raise ValueError(
                    f"acceptance contract {numerical_contract_name} version "
                    f"{numerical_contract_version} does not match pinned version "
                    f"{args.acceptance_contract_version}")
        else:
            numerical_contract_name = None
            normative_numerical_tests = set()
            numerical_contract_version = None
    except (KeyError, TypeError, ValueError) as error:
        ap.error(str(error))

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
        numerical_paths = {file_identity(path) for path in args.numerical_junit}
        primary_paths = [path for path in find_files(args.release_dir, ".xml")
                         if file_identity(path) not in numerical_paths]
    primary_duplicates = duplicate_file_indices(primary_paths)
    if primary_duplicates:
        missing_evidence.append("duplicate-junit-artifact")
    primary_paths = [path for index, path in enumerate(primary_paths)
                     if index not in primary_duplicates]
    skipped_count = 0
    primary_total = None
    primary_failed = []
    primary_skipped = []
    primary_cases = []
    if len(primary_paths) == 1:
        primary = parse_junit(primary_paths[0]) if os.path.isfile(primary_paths[0]) else None
        if primary is None:
            missing_evidence.append("release-junit" if not os.path.isfile(primary_paths[0])
                                    else "malformed-junit")
        else:
            passed_tests, _, skipped_count, primary_failed, primary_skipped, primary_cases = primary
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
            if len(set(manifest_names)) != len(manifest_names):
                missing_evidence.append("duplicate-manifest-identity")
    elif len(manifest_files) > 1:
        missing_evidence.append("ambiguous-release-manifest")
    elif args.release_dir:
        missing_evidence.append("release-manifest")

    # Match only the primary execution against the CTest manifest.
    test_manifest_comparison = None
    if manifest_expected is not None and primary_total is not None:
        manifest_set = set(manifest_names)
        mapped = []
        unexpected = []
        ambiguous = []
        for case in primary_cases:
            identity, issue = map_identity(case, manifest_set)
            if identity is not None:
                mapped.append(identity)
            elif issue == "ambiguous":
                ambiguous.append(case["name"])
            else:
                unexpected.append(case["name"])
        identity_counts = Counter(mapped)
        duplicates = sorted(name for name, count in identity_counts.items() if count > 1)
        missing = sorted(manifest_set - set(identity_counts))
        test_manifest_comparison = {
            "expected": manifest_expected,
            "executed": primary_total,
            "junit_total": primary_total,
            "passed": passed_tests,
            "failed": len(primary_failed),
            "skipped": skipped_count,
            "not_run": manifest_expected - primary_total,
            "missing_identities": missing,
            "unexpected_identities": unexpected,
            "duplicate_identities": duplicates,
            "ambiguous_identities": ambiguous,
        }
        if primary_total != manifest_expected:
            missing_evidence.append("test-count-mismatch")
        if missing:
            missing_evidence.append("missing-primary-testcase")
        if unexpected:
            missing_evidence.append("unexpected-primary-testcase")
        if duplicates:
            missing_evidence.append("duplicate-primary-testcase")
        if ambiguous:
            missing_evidence.append("ambiguous-primary-testcase")
        if skipped_count:
            missing_evidence.append("skipped-primary-tests")

    # Full-profile numerical coverage is checked independently in all three
    # artifacts. Neither the manifest nor candidate-generated JUnit can define
    # or reduce the normative set.
    numerical_contract_coverage = None
    if numerical_required:
        manifest_set = set(manifest_names)
        missing_manifest_tests = sorted(normative_numerical_tests - manifest_set)
        if missing_manifest_tests:
            missing_evidence.append("missing-mandatory-numerical-manifest-test")

        primary_counts = Counter()
        primary_ambiguous = []
        for case in primary_cases:
            identity, issue = map_identity(case, normative_numerical_tests)
            if identity is not None:
                primary_counts[identity] += 1
            elif issue == "ambiguous":
                primary_ambiguous.append(case["name"])
        missing_primary_tests = sorted(normative_numerical_tests - set(primary_counts))
        duplicate_primary_tests = sorted(
            name for name, count in primary_counts.items() if count > 1)
        if missing_primary_tests:
            missing_evidence.append("missing-mandatory-numerical-primary-testcase")
        if duplicate_primary_tests:
            missing_evidence.append("duplicate-mandatory-numerical-primary-testcase")
        if primary_ambiguous:
            missing_evidence.append("ambiguous-mandatory-numerical-primary-testcase")
        numerical_contract_coverage = {
            "contract": numerical_contract_name,
            "version": numerical_contract_version,
            "expected": len(normative_numerical_tests),
            "manifest_present": sorted(normative_numerical_tests & manifest_set),
            "manifest_missing": missing_manifest_tests,
            "primary_present": sorted(primary_counts),
            "primary_missing": missing_primary_tests,
            "primary_duplicates": duplicate_primary_tests,
            "primary_ambiguous": primary_ambiguous,
        }

    # Auxiliary numerical executions: separate identity, separate gate.
    numerical_execution = None
    numerical_failed = []
    numerical_expected = normative_numerical_tests if numerical_required else set()
    if numerical_required and not args.numerical_junit:
        missing_evidence.append("required-numerical-junit")
    if numerical_required and not numerical_expected:
        missing_evidence.append("numerical-selection-empty")
    if args.numerical_junit or numerical_required:
        numerical_execution = {
            "artifacts": [], "expected": len(numerical_expected),
            "executed": 0, "passed": 0, "failed": 0, "skipped": 0,
            "failed_tests": [], "skipped_tests": [], "missing_tests": [],
            "unexpected_tests": [], "duplicate_tests": [], "ambiguous_tests": [],
        }
        duplicate_numerical = duplicate_file_indices(args.numerical_junit)
        if duplicate_numerical:
            missing_evidence.append("duplicate-junit-artifact")
        primary_file_ids = {file_identity(path) for path in primary_paths}
        overlapping_numerical = {
            index for index, path in enumerate(args.numerical_junit)
            if file_identity(path) in primary_file_ids
        }
        if overlapping_numerical:
            missing_evidence.append("overlapping-junit-roles")
        numerical_identities = []
        numerical_unexpected = []
        numerical_ambiguous = []
        for index, path in enumerate(args.numerical_junit):
            if index in duplicate_numerical or index in overlapping_numerical:
                continue
            if not os.path.isfile(path):
                missing_evidence.append("numerical-junit")
                continue
            numerical = parse_junit(path)
            if numerical is None:
                missing_evidence.append("malformed-numerical-junit")
                continue
            passed, failed, skipped, failures, skipped_names, cases = numerical
            if passed + failed + skipped == 0:
                missing_evidence.append("empty-numerical-junit")
                continue
            numerical_execution["artifacts"].append(path)
            numerical_execution["passed"] += passed
            numerical_execution["failed"] += failed
            numerical_execution["skipped"] += skipped
            numerical_execution["executed"] += passed + failed + skipped
            numerical_execution["failed_tests"].extend(failures)
            numerical_execution["skipped_tests"].extend(skipped_names)
            numerical_failed.extend(failures)
            for case in cases:
                identity, issue = map_identity(case, numerical_expected)
                if identity is not None:
                    numerical_identities.append(identity)
                elif issue == "ambiguous":
                    numerical_ambiguous.append(case["name"])
                else:
                    numerical_unexpected.append(case["name"])
        numerical_counts = Counter(numerical_identities)
        numerical_duplicates = sorted(
            name for name, count in numerical_counts.items() if count > 1)
        numerical_missing = sorted(numerical_expected - set(numerical_counts))
        numerical_execution["missing_tests"] = numerical_missing
        numerical_execution["unexpected_tests"] = numerical_unexpected
        numerical_execution["duplicate_tests"] = numerical_duplicates
        numerical_execution["ambiguous_tests"] = numerical_ambiguous
        if numerical_missing:
            missing_evidence.append("missing-numerical-testcase")
        if numerical_unexpected:
            missing_evidence.append("unexpected-numerical-testcase")
        if numerical_duplicates:
            missing_evidence.append("duplicate-numerical-testcase")
        if numerical_ambiguous:
            missing_evidence.append("ambiguous-numerical-testcase")
        if numerical_execution["skipped"]:
            missing_evidence.append("skipped-numerical-testcase")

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
        "policy_commit_sha": args.policy_sha,
        "workflow_run_id": args.run_id,
        "runner_environment": platform.platform(),
        "verification_profile": args.profile,
        "numerical_required": numerical_required,
        "numerical_acceptance_contract": (
            {
                "name": numerical_contract_name,
                "version": numerical_contract_version,
                "sha256": acceptance_contract["sha256"],
            }
            if numerical_required else None),
        "test_counts": {"passed": passed_tests, "failed": len(failed_tests), "skipped": skipped_count},
        "failed_tests": failed_tests,
        "skipped_tests": primary_skipped + (
            numerical_execution["skipped_tests"] if numerical_execution else []),
        "skipped_count": skipped_count,
        "test_manifest_comparison": test_manifest_comparison,
        "numerical_contract_coverage": numerical_contract_coverage,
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

#!/usr/bin/env python3
import argparse, json, os, platform, subprocess, sys

def git(cmd):
    try:
        return subprocess.check_output(cmd, text=True).strip()
    except Exception:
        return None

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--profile', default='smoke')
    ap.add_argument('--candidate-sha', default=os.environ.get('CANDIDATE_SHA',''))
    ap.add_argument('--tree-sha', default=os.environ.get('TREE_SHA',''))
    ap.add_argument('--run-id', default=os.environ.get('GITHUB_RUN_ID',''))
    ap.add_argument('--status', default='SUBMITTED_FOR_CI')
    args=ap.parse_args()
    report={
      "schema_version":1,
      "task_id":"CI-01",
      "candidate_commit_sha":args.candidate_sha or git(['git','rev-parse','HEAD']),
      "source_tree_sha":args.tree_sha or git(['git','rev-parse','HEAD^{tree}']),
      "workflow_run_id":args.run_id,
      "runner_environment":platform.platform(),
      "verification_profile":args.profile,
      "test_counts":{},
      "failed_tests":[],
      "skipped_tests":[],
      "test_manifest_comparison":None,
      "sanitizer_configuration":{},
      "sanitizer_execution_status":"NOT_RUN",
      "leak_detection_status":"NOT_RUN",
      "witness_duration":None,
      "pcm_frame_counts":{},
      "analysis_frame_counts":{},
      "numerical_comparison_results":{},
      "memory_budget_measurements":{},
      "disk_quota_measurements":{},
      "artifact_references":[],
      "mandatory_gate_status":args.status,
      "missing_evidence":[],
      "final_automated_verdict":args.status
    }
    os.makedirs(os.path.dirname(args.out) or '.', exist_ok=True)
    with open(args.out,'w') as f:
        json.dump(report,f,indent=2)
    print(f"Wrote {args.out}")

if __name__=='__main__':
    main()

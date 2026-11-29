#!/usr/bin/env python3
"""Inspect native-generated feedback and reject malformed/incomplete evidence."""
import importlib.util
import json
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location(
    "feedback_inspector", ROOT / "tools/bench/inspect_policy_feedback.py")
inspector = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inspector)


def main():
    with tempfile.TemporaryDirectory(prefix="tactix-feedback-inspector-") as directory:
        path = pathlib.Path(directory) / "records.jsonl"
        subprocess.run([sys.argv[1], str(path)], check=True, timeout=30,
                       stdout=subprocess.DEVNULL)
        raw = path.read_text()
        rows = [json.loads(line) for line in raw.splitlines()]
        summary = inspector.inspect(path)
        assert summary["terminal"] == {"verdict": 20, "stop": "unsat"}
        assert summary["actions"]["ConflictAnalysis"]["records"] > 0
        assert summary["actions"]["Decide"]["applications"] > 0
        assert summary["intervals"]["resume-search"] > 0
        assert "fixture\"\\\n\t" in summary["metadata"]
        output = pathlib.Path(directory) / "summary.json"
        subprocess.run([sys.executable, str(ROOT / "tools/bench/inspect_policy_feedback.py"),
                        str(path), "--output", str(output)], check=True)
        assert json.loads(output.read_text()) == summary

        def rejected(text, expected):
            path.write_text(text)
            try:
                inspector.inspect(path)
            except ValueError as error:
                assert expected in str(error), (expected, str(error))
            else:
                raise AssertionError(f"accepted corrupt evidence: {expected}")

        def encode(changed):
            return "".join(json.dumps(row) + "\n" for row in changed)

        original = encode(rows)
        path.write_text(original)

        action = next(i for i, row in enumerate(rows) if row["type"] == "action")
        changed = json.loads(json.dumps(rows))
        changed[action]["after_delta"]["set"]["unknown"] = 1
        rejected(encode(changed), "unknown observation delta replacement")
        changed = json.loads(json.dumps(rows))
        changed[action]["after_delta"]["clear"] = ["last_action"]
        rejected(encode(changed), "invalid observation delta clear list")
        arrays = changed = json.loads(json.dumps(rows))
        array_action = next(i for i, row in enumerate(arrays)
                            if row.get("after_delta", {}).get("native_arrays"))
        field = next(iter(changed[array_action]["after_delta"]["native_arrays"]))
        changed[array_action]["after_delta"]["native_arrays"][field][0][0] = 1 << 30
        rejected(encode(changed), "native array index order")

        compressed = pathlib.Path(directory) / "records.jsonl.gz"
        subprocess.run([sys.argv[1], str(compressed)], check=True, timeout=30,
                       stdout=subprocess.DEVNULL)
        assert compressed.read_bytes().startswith(b"\x1f\x8b")
        assert inspector.inspect(compressed)["version"] == 2

        rejected(encode(rows[:-1]), "incomplete")
        rejected(original + "{}\n", "after session end")
        changed = json.loads(json.dumps(rows))
        changed[action]["sequence"] += 1
        rejected(encode(changed), "sequence gap")
        changed = json.loads(json.dumps(rows))
        changed[action]["outcome"]["after"]["strategy"] += 1
        rejected(encode(changed), "state mismatch")
        changed = json.loads(json.dumps(rows))
        changed[action + 1]["value"] = -1
        rejected(encode(changed), "elapsed nanos")
        changed = json.loads(json.dumps(rows))
        del changed[1]["observation"]["local_search_candidates"]
        rejected(encode(changed), "missing candidate observation")
        changed = json.loads(json.dumps(rows))
        changed[1]["observation"]["local_search_candidates"] = [{
            "id": 0, "formula_touch_epoch": 0, "formula_root_assignments": 0,
            "external_variables": 2, "objective": 0, "objective_exact": True,
            "effort": 1, "effort_unit": 0}]
        rejected(encode(changed), "candidate identity")
        changed = json.loads(json.dumps(rows))
        changed[1]["observation"]["semantic_variable_candidates"] = [{
            "id": 0, "action_id": 1, "arena_generation": 0,
            "touch_epoch": 0, "strategy_epoch": 0, "producer": 0,
            "existing_variables": 1, "introduced_variables": 0}]
        rejected(encode(changed), "semantic variable candidate identity")
        changed = json.loads(json.dumps(rows))
        changed[1]["observation"]["native"]["solve_nanos"] = 1
        rejected(encode(changed), "native timing")
        rejected(raw.replace('"type":"header"',
                                     '"type":"header","type":"header"', 1),
                 "duplicate JSON field")
        changed = rows[:action + 1] + rows[action + 2:]
        rejected(encode(changed), "elapsed record")
        changed = json.loads(json.dumps(rows))
        changed[action]["outcome"]["status"] = 99
        rejected(encode(changed), "invocation status")
        changed = json.loads(json.dumps(rows))
        changed[0]["version"] = 3
        rejected(encode(changed), "unsupported header")
        changed[0]["version"] = True
        rejected(encode(changed), "header version")
        changed = json.loads(json.dumps(rows))
        changed[action]["sequence"] = True
        rejected(encode(changed), "action sequence")
        changed = json.loads(json.dumps(rows))
        changed[1]["observation"]["fast_glue"] = float("inf")
        rejected(encode(changed).replace("Infinity", "1e999"), "fast_glue")
        changed = json.loads(json.dumps(rows))
        changed[1]["observation"]["version"] = 9
        rejected(encode(changed), "unsupported observation version")
        subprocess.run([sys.argv[1], str(path), "invalid"], check=True, timeout=30,
                       stdout=subprocess.DEVNULL)
        rejected_summary = inspector.inspect(path)
        assert rejected_summary["actions"]["ResumeSearch"]["stop"] == {"invalid": 1}
        rejected_rows = [json.loads(line) for line in path.read_text().splitlines()]
        bad_request = rejected_rows[2]["request"]
        assert bad_request["version"] == 7 and bad_request["search_components"][0] == 255

        subprocess.run([sys.argv[2], directory, "feedback"], check=True, timeout=30,
                       stdout=subprocess.DEVNULL)
        default_records = sorted(pathlib.Path(directory).glob("profile-*.feedback.jsonl"))
        expected_records = {
            f"profile-{profile}-pigeons-{pigeons}.feedback.jsonl"
            for profile in range(6) for pigeons in (4, 6)
        }
        assert {record.name for record in default_records} == expected_records
        for default_path in default_records:
            default_summary = inspector.inspect(default_path)
            assert default_summary["terminal"]["verdict"] in (10, 20)
        with inspector.open_records(default_records[-1]) as source:
            default_rows = [json.loads(line) for line in source]
        native_action = next(i for i, row in enumerate(default_rows)
                             if row["type"] == "action" and "native_request" in row)
        changed = json.loads(json.dumps(default_rows))
        changed[native_action]["native_request"]["overshoot"] += 1
        rejected(encode(changed), "native overshoot mismatch")
        changed = json.loads(json.dumps(default_rows))
        changed[native_action]["native_request"]["unlimited"] = 1
        rejected(encode(changed), "native unlimited")
        native_rows = json.loads(json.dumps(default_rows))
        description = native_rows[native_action]["native_request"]
        description["version"] = 2
        description["affine_matrix"] = {
            "status": 1, "event": "", "synchronization_work": description["work"],
            "session_work": 0, "reason_width": 0, "planner_work": 0,
            "revalidation_work": 0, "proof_additions": 0, "proof_deletions": 0,
            "helper_extent": 0, "journal_bytes": 0, "bcp_pending": False,
        }
        path.write_text(encode(native_rows))
        inspector.inspect(path)
        changed = json.loads(json.dumps(native_rows))
        changed[native_action]["native_request"]["affine_matrix"]["status"] = 10
        rejected(encode(changed), "affine matrix status")
        changed = json.loads(json.dumps(native_rows))
        changed[native_action]["native_request"]["affine_matrix"]["bcp_pending"] = 1
        rejected(encode(changed), "affine matrix bcp pending")
        changed = json.loads(json.dumps(native_rows))
        changed[native_action]["native_request"]["affine_matrix"]["synchronization_work"] = \
            changed[native_action]["native_request"]["work"] + 1
        rejected(encode(changed), "affine matrix synchronization work exceeds native work")
        changed = json.loads(json.dumps(native_rows))
        changed[native_action]["native_request"]["version"] = 3
        rejected(encode(changed), "unsupported native request version")
        changed = json.loads(json.dumps(default_rows))
        changed[1]["observation"]["native_policy_state"] = 7
        rejected(encode(changed), "native policy state")
    print("native feedback inspection and corruption controls passed")


if __name__ == "__main__":
    main()

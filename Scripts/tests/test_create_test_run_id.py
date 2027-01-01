from __future__ import annotations

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

SCRIPT_DIRECTORY = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SCRIPT_DIRECTORY))

import create_test_run_id  # noqa: E402


class CreateTestRunIdTests(unittest.TestCase):
    def invoke_helper(self, workspace: Path, *, rotation_side_effect=None):
        output_file = workspace / "state" / "run-id.txt"
        artifact_root = workspace / "TestRuns"
        argv = [
            "create_test_run_id.py",
            "--output-file",
            str(output_file),
            "--artifact-root",
            str(artifact_root),
        ]
        captured = io.StringIO()
        with patch.object(sys, "argv", argv), contextlib.redirect_stdout(captured):
            if rotation_side_effect is None:
                exit_code = create_test_run_id.main()
            else:
                with patch.object(
                    create_test_run_id,
                    "_rotate_current",
                    side_effect=rotation_side_effect,
                ):
                    exit_code = create_test_run_id.main()
        return exit_code, output_file, artifact_root, captured.getvalue()

    def test_first_run_creates_current_and_writes_run_metadata(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            workspace = Path(temporary_directory)
            exit_code, output_file, artifact_root, _ = self.invoke_helper(workspace)

            self.assertEqual(0, exit_code)
            self.assertTrue((artifact_root / "current").is_dir())
            self.assertFalse((artifact_root / ".prev").exists())
            self.assertTrue(output_file.is_file())

            lines = output_file.read_text(encoding="ascii").splitlines()
            self.assertEqual(2, len(lines))
            self.assertRegex(lines[0], r"^[0-9a-f]{32}$")
            self.assertEqual("run_directory=current", lines[1])
            self.assertEqual([], list(output_file.parent.glob("*.tmp")))

    def test_second_run_rotates_previous_artifacts_and_uses_a_new_run_id(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            workspace = Path(temporary_directory)
            _, first_output, artifact_root, _ = self.invoke_helper(workspace)
            first_run_id = first_output.read_text(encoding="ascii").splitlines()[0]

            current = artifact_root / "current"
            (current / "keep-for-debugging.txt").write_text("previous run")
            previous = artifact_root / ".prev"
            previous.mkdir()
            (previous / "stale-backup.txt").write_text("stale")

            _, second_output, _, _ = self.invoke_helper(workspace)
            second_lines = second_output.read_text(encoding="ascii").splitlines()

            self.assertNotEqual(first_run_id, second_lines[0])
            self.assertEqual("run_directory=current", second_lines[1])
            self.assertEqual(
                "previous run",
                (previous / "keep-for-debugging.txt").read_text(encoding="utf-8"),
            )
            self.assertFalse((previous / "stale-backup.txt").exists())
            self.assertEqual([], list(current.iterdir()))

    def test_rotation_failure_uses_unique_fallback_and_preserves_current(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            workspace = Path(temporary_directory)
            artifact_root = workspace / "TestRuns"
            current = artifact_root / "current"
            current.mkdir(parents=True)
            marker = current / "keep.txt"
            marker.write_text("do not discard")

            def fail_rotation(_current, _previous, warnings):
                warnings.append("Could not rotate current artifacts [test]")
                return False

            _, output_file, _, output = self.invoke_helper(
                workspace,
                rotation_side_effect=fail_rotation,
            )
            lines = output_file.read_text(encoding="ascii").splitlines()
            fallback_directory = lines[1].removeprefix("run_directory=")

            self.assertRegex(fallback_directory, r"^[0-9a-f]{32}$")
            self.assertNotEqual("current", fallback_directory)
            self.assertEqual("do not discard", marker.read_text(encoding="utf-8"))
            warning_file = artifact_root / fallback_directory / "rotation-warnings.txt"
            self.assertIn(
                "Could not rotate current artifacts",
                warning_file.read_text(encoding="utf-8"),
            )
            self.assertIn("Could not rotate current artifacts", output)

    def test_previous_backup_file_is_removed_before_new_run(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            workspace = Path(temporary_directory)
            artifact_root = workspace / "TestRuns"
            artifact_root.mkdir()
            previous = artifact_root / ".prev"
            previous.write_text("stale file")

            self.invoke_helper(workspace)

            self.assertTrue((artifact_root / "current").is_dir())
            self.assertFalse(previous.exists())


if __name__ == "__main__":
    unittest.main()

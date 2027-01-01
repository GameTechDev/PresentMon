from __future__ import annotations

import argparse
import os
import shutil
import uuid
from pathlib import Path


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Create a unique run identifier and rotate test artifacts."
    )
    parser.add_argument("--output-file", type=Path, required=True)
    parser.add_argument("--artifact-root", type=Path, required=True)
    return parser.parse_args()


def _remove_previous(path: Path, warnings: list[str]) -> None:
    if not path.exists():
        return
    try:
        if path.is_dir() and not path.is_symlink():
            shutil.rmtree(path)
        else:
            path.unlink()
    except OSError as error:
        warnings.append(f"Could not remove previous artifact backup [{path}]: {error}")


def _rotate_current(current: Path, previous: Path, warnings: list[str]) -> bool:
    if not current.exists():
        return True
    try:
        os.replace(current, previous)
        return True
    except OSError as error:
        warnings.append(f"Could not rotate current artifacts [{current}] to [{previous}]: {error}")
        return False


def main() -> int:
    arguments = parse_arguments()
    output_file = arguments.output_file.resolve()
    artifact_root = arguments.artifact_root.resolve()
    artifact_root.mkdir(parents=True, exist_ok=True)
    output_file.parent.mkdir(parents=True, exist_ok=True)

    run_id = uuid.uuid4().hex
    current = artifact_root / "current"
    previous = artifact_root / ".prev"
    warnings: list[str] = []

    _remove_previous(previous, warnings)
    rotated = _rotate_current(current, previous, warnings)

    if rotated:
        try:
            current.mkdir(parents=True, exist_ok=False)
            run_directory = "current"
        except OSError as error:
            warnings.append(f"Could not create current artifact directory [{current}]: {error}")
            run_directory = run_id
    else:
        run_directory = run_id

    selected_directory = artifact_root / run_directory
    try:
        selected_directory.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        raise RuntimeError(
            f"Could not create an isolated artifact directory under [{artifact_root}]: {error}"
        ) from error

    if warnings:
        warning_file = selected_directory / "rotation-warnings.txt"
        try:
            warning_file.write_text("\n".join(warnings) + "\n", encoding="utf-8")
        except OSError as error:
            print(f"warning: could not write [{warning_file}]: {error}")
        for warning in warnings:
            print(f"warning: {warning}")

    temporary_file = output_file.with_name(output_file.name + f".{os.getpid()}.tmp")
    temporary_file.write_text(
        f"{run_id}\nrun_directory={run_directory}\n",
        encoding="ascii",
    )
    os.replace(temporary_file, output_file)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

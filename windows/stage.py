"""Prepare a Windows x64 release directory using the embeddable Python ZIP and wheels."""

import argparse
from pathlib import Path, PurePosixPath
import shutil
import zipfile


ROOT = Path(__file__).resolve().parents[1]
MODELS = (
    "config.json", "v4_ctc.int8.onnx", "v4_ctc_e2e_vocab.txt", "LICENSE.txt",
    "silero/config.json", "silero/silero_vad.onnx", "silero/LICENSE.txt",
)


def install_wheel(wheel: Path, packages: Path):
    with zipfile.ZipFile(wheel) as archive:
        for member in archive.infolist():
            path = PurePosixPath(member.filename)
            if member.is_dir():
                continue
            if path.is_absolute() or ".." in path.parts or "\\" in member.filename or ":" in member.filename:
                raise ValueError(f"Invalid wheel path: {member.filename}")
            if path.parts[0].endswith(".data"):
                if path.parts[1] not in ("purelib", "platlib"):
                    continue
                path = PurePosixPath(*path.parts[2:])
            target = packages.joinpath(*path.parts)
            target.parent.mkdir(parents=True, exist_ok=True)
            with archive.open(member) as source, target.open("xb") as destination:
                shutil.copyfileobj(source, destination)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("exe", "python-zip", "wheels", "models", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--vc-redist", type=Path, help="Optional original Microsoft redistributable installer.")
    parser.add_argument("--llvm-license", type=Path, help="License notice when building with LLVM-MinGW.")
    args = parser.parse_args()
    required = (ROOT / "windows/requirements.txt").read_text().splitlines()
    wheels = sorted(args.wheels.glob("*.whl"))
    for requirement in required:
        name, version = requirement.split("==")
        prefix = f"{name.replace('-', '_')}-{version}-"
        wheels_for_requirement = [wheel for wheel in wheels if wheel.name.lower().startswith(prefix)]
        if len(wheels_for_requirement) != 1:
            parser.error(f"Expected exactly one wheel for {requirement}")
    if len(wheels) != len(required):
        parser.error("The wheel directory contains unexpected files.")

    args.output.mkdir(parents=True)
    runtime = args.output / "runtime"
    packages = runtime / "Lib/site-packages"
    packages.mkdir(parents=True)
    with zipfile.ZipFile(args.python_zip) as archive:
        archive.extractall(runtime)
    (runtime / "python313._pth").write_text("python313.zip\n.\nLib/site-packages\n", encoding="ascii")
    for wheel in wheels:
        install_wheel(wheel, packages)
    shutil.copyfile(ROOT / "gigaam/engine.py", runtime / "engine.py")
    shutil.copyfile(ROOT / "windows/worker.py", runtime / "worker.py")
    shutil.copyfile(args.exe, args.output / "Govori.exe")

    for name in MODELS:
        target = args.output / "models" / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(args.models / name, target)
    shutil.copyfile(ROOT / "LICENSE", args.output / "LICENSE.txt")
    shutil.copyfile(ROOT / "windows/quickstart.txt", args.output / "README.txt")
    if args.llvm_license:
        shutil.copyfile(args.llvm_license, args.output / "LICENSE-LLVM.txt")
    if args.vc_redist:
        shutil.copyfile(args.vc_redist, args.output / "VC_redist.x64.exe")


if __name__ == "__main__":
    main()

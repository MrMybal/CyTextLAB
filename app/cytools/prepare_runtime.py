"""Assemble a relocatable Windows runtime from CPython and CyToolsCore wheels."""

import argparse
from email.parser import BytesParser
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile


DEPENDENCIES = (
    "attrs==26.1.0",
    "jsonschema==4.26.0",
    "jsonschema-specifications==2025.9.1",
    "psutil==7.2.2",
    "referencing==0.37.0",
    "rpds-py==2026.6.3",
    "typing-extensions==4.16.0",
)
CORE = "0.14.0"
CORE_METADATA = f"cytools_core-{CORE}.dist-info/METADATA"
CORE_DLL = "cytools_core/native/cytools_communication.dll"


def prepare(options):
    with ZipFile(options.wheel) as wheel:
        metadata = BytesParser().parsebytes(wheel.read(CORE_METADATA))
        if metadata["License-Expression"] != "MIT" or metadata["Version"] != CORE or CORE_DLL not in wheel.namelist():
            raise ValueError("Supply the official CyToolsCore 0.14.0 Windows platform wheel")
    with TemporaryDirectory(prefix="cytextlab-runtime-", dir=options.output.parent) as scratch:
        runtime = Path(scratch) / "runtime"
        runtime.mkdir()
        with ZipFile(options.python_embed) as archive:
            archive.extractall(runtime)
        paths, = runtime.glob("python*._pth")
        version = re.fullmatch(r"python(3\d{2})\._pth", paths.name)
        if version is None or int(version[1][1:]) < 11 or not (runtime / "python.exe").is_file():
            raise ValueError("Supply the x64 embeddable CPython ZIP, version 3.11 or later")
        abi = version[1]
        paths.write_text(f"python{abi}.zip\n.\nsite-packages\n", encoding="ascii")
        pip = [sys.executable, "-m", "pip", "install", "--only-binary=:all:", "--platform", "win_amd64",
               "--implementation", "cp", "--python-version", abi, "--abi", f"cp{abi}", "--no-compile",
               "--target", str(runtime / "site-packages")]
        if options.wheel_dir:
            pip.extend(("--no-index", "--find-links", str(options.wheel_dir)))
        subprocess.run([*pip, str(options.wheel), *DEPENDENCIES], check=True)
        subprocess.run([str(runtime / "python.exe"), "-IB", "-c",
                        "from importlib.metadata import version; "
                        "from cytools_core.transports._native import library; "
                        f"assert version('cytools-core') == {CORE!r}; library()"], check=True)
        runtime.rename(options.output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--python-embed", type=Path, required=True)
    parser.add_argument("--wheel", type=Path, required=True)
    parser.add_argument("--wheel-dir", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    options.output = options.output.resolve()
    if options.output.exists():
        parser.error("--output must be a new directory")
    options.output.parent.mkdir(parents=True, exist_ok=True)
    prepare(options)


if __name__ == "__main__":
    main()

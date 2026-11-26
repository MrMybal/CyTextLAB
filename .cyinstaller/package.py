"""Create a signed CyTextLab release from a fresh CMake install tree."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = Path(__file__).with_name("cyinstaller.json")


def package(options):
    engine = options.engine.resolve(strict=True)
    if not engine.with_name("cyinstall-ui.exe").is_file():
        raise ValueError("Place the matching cyinstall-ui.exe beside cyinstall.exe")
    key = options.key.resolve(strict=True)
    if key.is_relative_to(ROOT):
        raise ValueError("Keep the publisher signing key outside the source repository")
    build = options.build_dir.resolve(strict=True)
    version = (build / "app" / "desktop-version.txt").read_text(encoding="ascii").strip()
    output = options.output.resolve()
    if output.exists():
        raise ValueError("--output must be a new directory")
    output.parent.mkdir(parents=True, exist_ok=True)

    with TemporaryDirectory(prefix="cytextlab-package-", dir=output.parent) as temporary:
        work = Path(temporary)
        payload = work / "app"
        subprocess.run([options.cmake, "--install", str(build), "--config", "Release", "--prefix", str(payload)],
                       check=True)
        notices = payload / "LICENCES" / "CyInstaller"
        shutil.copytree(options.engine_source / "licenses", notices)
        shutil.copy2(options.engine_source / "LICENSE", notices / "CyInstaller-MIT.txt")
        marker = payload / "bin" / "cyinstaller-release.txt"
        marker.write_text("online\n" if options.distribution else "offline\n", encoding="ascii")

        manifest = MANIFEST
        if options.distribution:
            data = json.loads(MANIFEST.read_text(encoding="utf-8"))
            data["source"]["github"] = options.distribution
            manifest = work / MANIFEST.name
            manifest.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

        subprocess.run([str(engine), "manifest", "validate", str(manifest)], check=True)
        command = [str(engine), "release", "--manifest", str(manifest), "--changelog", str(options.changelog.resolve()),
                   "--app-dir", str(payload), "--version", version, "--platform", "win-x64",
                   "--out", str(output), "--key", str(key)]
        if options.previous:
            command.extend(("--previous", str(options.previous.resolve(strict=True))))
        if not options.distribution:
            command.append("--no-websetup")
        subprocess.run(command, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--engine", type=Path, default=Path("D:/_Project/CyInstaller/build/bin/Release/cyinstall.exe"))
    parser.add_argument("--engine-source", type=Path, default=Path("D:/_Project/CyInstaller"),
                        help="Source tree matching the engine, for its third-party license notices")
    parser.add_argument("--key", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--previous", type=Path)
    parser.add_argument("--distribution", metavar="OWNER/REPO", help="Public GitHub release repo for online updates")
    parser.add_argument("--changelog", type=Path, default=ROOT / "CHANGELOG.md")
    parser.add_argument("--cmake", default="cmake")
    options = parser.parse_args()
    try:
        package(options)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()

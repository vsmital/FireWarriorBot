import argparse
import hashlib
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile


DXWRAPPER_SHA256 = "3894368ebce69f348d08e189c2f0818c49aa3b18ad01e06348743bf6a29af97a"


def main():
    parser = argparse.ArgumentParser(description="Create the installable FireWarriorBot ZIP.")
    parser.add_argument("plugin", type=Path)
    parser.add_argument("dxwrapper_zip", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    release_dir = Path(__file__).resolve().parent
    if hashlib.sha256(args.dxwrapper_zip.read_bytes()).hexdigest() != DXWRAPPER_SHA256:
        parser.error("dxwrapper archive does not match the pinned v1.8.8600.25 release")

    with ZipFile(args.dxwrapper_zip) as upstream:
        wrapper_files = {
            "d3d9.dll": upstream.read("Stub/d3d9.dll"),
            "dxwrapper.dll": upstream.read("dxwrapper.dll"),
            "dxwrapper License.txt": upstream.read("License.txt"),
        }

    with ZipFile(args.output, "w", ZIP_DEFLATED) as package:
        package.write(args.plugin, "fw_mp_bots.asi")
        for name, contents in wrapper_files.items():
            package.writestr(name, contents)
        for name in ("dxwrapper.ini", "Play FireWarriorBot.bat", "README.txt"):
            package.write(release_dir / name, name)
        package.write(release_dir.parent / "source" / "fw_bots.ini", "fw_bots.ini")
        package.write(release_dir.parents[1] / "LICENSE", "FireWarriorBot License.txt")


if __name__ == "__main__":
    main()

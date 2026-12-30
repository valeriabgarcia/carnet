"""Makes a folder with Carnet and every library it needs, which runs on any Windows 10 or 11 computer.

Run in the MSYS2 UCRT64 environment that built it:
    meson setup build && meson compile -C build
    python packaging/windows/bundle.py build dist/Carnet
"""

import os
import pathlib
import shutil
import struct
import subprocess
import sys


def imports(file):
    """Names of the DLLs a program or library loads at start, from its import table."""
    data = file.read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    sections, optional_size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    table = struct.unpack_from("<I", data, pe + 24 + 112 + 8)[0]  # 64-bit: the second data directory

    def offset(address):
        for i in range(sections):
            size, start, raw_size, raw = struct.unpack_from("<IIII", data, pe + 24 + optional_size + 40 * i + 8)
            if start <= address < start + max(size, raw_size):
                return raw + address - start
        raise ValueError(f"{file}: address outside its sections")

    names = []
    at = offset(table) if table else None
    while at is not None and (name := struct.unpack_from("<I", data, at + 12)[0]):
        start = offset(name)
        names.append(data[start : data.index(b"\0", start)].decode())
        at += 20
    return names


def main():
    build, out = map(pathlib.Path, sys.argv[1:])
    prefix = pathlib.Path(sys.executable).parent.parent  # .../ucrt64
    if out.exists():
        sys.exit(f"{out} already exists; remove it or choose another folder")
    subprocess.run(["meson", "install", "-C", build, "--no-rebuild", "--quiet"], check=True,
                   env=os.environ | {"DESTDIR": str(out.resolve())})
    # With the prefix C:/ or similar, meson keeps the folders below it.
    program = next(out.rglob("carnet.exe"))
    home = program.parent.parent
    if home != out:
        staged = out.with_name(out.name + ".staged")
        home.rename(staged)
        shutil.rmtree(out)
        staged.rename(out)
    bin_dir = out / "bin"

    # Picture formats and font settings, which are found beside the libraries at run time.
    loaders = "lib/gdk-pixbuf-2.0"
    shutil.copytree(prefix / loaders, out / loaders, ignore=shutil.ignore_patterns("*.a"))
    shutil.copytree(prefix / "etc/fonts", out / "etc/fonts")
    shutil.copytree(prefix / "share/fontconfig", out / "share/fontconfig")
    # GLib starts other programs, such as the browser for a link, through this.
    shutil.copy2(prefix / "bin/gspawn-win64-helper.exe", bin_dir)

    pending = [bin_dir / "carnet.exe", bin_dir / "gspawn-win64-helper.exe", *(out / loaders).rglob("*.dll")]
    copied = set()
    while pending:
        for name in imports(pending.pop()):
            source = prefix / "bin" / name
            if name.lower() not in copied and source.exists():  # the others belong to Windows
                copied.add(name.lower())
                pending.append(pathlib.Path(shutil.copy2(source, bin_dir)))

    # The licenses of the libraries come along.
    licenses = prefix / "share/licenses"
    if licenses.exists():
        shutil.copytree(licenses, out / "share/licenses", dirs_exist_ok=True)
    size = sum(f.stat().st_size for f in out.rglob("*") if f.is_file())
    print(f"{out}: {len(copied)} libraries, {size / 1e6:.0f} MB")


if __name__ == "__main__":
    main()

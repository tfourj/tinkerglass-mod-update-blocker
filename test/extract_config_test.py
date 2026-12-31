"""Checks the extraction with made-up configs. Run from this repository: python3 test/extract_config_test.py"""

import io
import pathlib
import re
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile


def config(product="zv300", release="01.00.1800", module="10.00.70.12"):
    xml = (f'<?xml version="1.0"?><dji><device id="{product}"><firmware formal="{release}">'
           f'<release version="{release}"><module id="2805" version="{module}">x</module>'
           "</release></firmware></device></dji>").encode()
    size = 0xE0 + 0x180 + len(xml)
    head = struct.pack("<4sIIIIIII", b"IM*H", 2, size, 0, 0xE0, 0x180, len(xml), size)
    return head.ljust(0xE0 + 0x180, b"\1") + xml


def run(*files):
    command = [sys.executable, "tools/extract_config.py", "--out", out, *files]
    return subprocess.run(command, capture_output=True, text=True)


with tempfile.TemporaryDirectory() as folder:
    folder = pathlib.Path(folder)
    good = config()
    module = b"IM*H" + bytes(5000)
    update = folder / "update"
    update.mkdir()
    (update / "zv300.cfg.sig").write_bytes(good)
    (update / "zv300_2805.fw.sig").write_bytes(module)
    (update / "empty").touch()
    with tarfile.open(folder / "all.bin", "w") as package:
        for name, data in (("zv300_2805.fw.sig", module), ("zv300.cfg.sig", good)):
            info = tarfile.TarInfo(name)
            info.size = len(data)
            package.addfile(info, io.BytesIO(data))
    with zipfile.ZipFile(folder / "all.zip", "w", zipfile.ZIP_DEFLATED) as package:
        package.writestr("update/zv300.cfg.sig", good)

    for number, path in enumerate((update, update / "zv300.cfg.sig", folder / "all.bin", folder / "all.zip")):
        out = folder / f"out{number}"
        result = run(path)
        assert result.returncode == 0, result.stderr
        assert (out / "zv300-01.00.1800.cfg.sig").read_bytes() == good
        assert '{ "Reporting 01.00.1800 to apps", { 1, 0, 1800 }, { 10, 0, 70, 12 } },' in result.stdout
    assert "already there" in run(update).stdout

    # Cut off, without versions, or two that differ: nothing is guessed.
    out = folder / "bad"
    for data in good[:-1], module, config(release="../../../x"), b"":
        (folder / "bad.bin").write_bytes(data)
        assert run(folder / "bad.bin").returncode == 1
    assert not out.exists()
    (folder / "two.bin").write_bytes(good + config(module="10.00.70.13"))
    assert "two different" in run(folder / "two.bin").stderr
    # The mod has the config of every version that it can report, and the script writes them the same way.
    out = folder / "assets"
    source = re.sub(r"\s+", " ", pathlib.Path("src/spoof.c").read_text())
    result = run("assets")
    lines = re.findall(r'\{ "Reporting .*\},', result.stdout)
    assert result.returncode == 0 and len(lines) == 4 and all(line in source for line in lines)
    for path in pathlib.Path("assets").iterdir():
        assert (out / path.name).read_bytes() == path.read_bytes()
    for product, table in ("zv300", "N3"), ("zv902", "G3"):
        rows = source.split(f"{table}[] = {{")[1].split("};")[0]
        for release in re.findall(r"Reporting (\S+)", rows):
            assert (out / f"{product}-{release}.cfg.sig").exists()
print("ok")

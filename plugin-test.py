"""Installs made-up plugins through the window's own code. Usage: plugin-test.py, after make gui-test."""
import hashlib, io, json, os, pathlib, subprocess, tarfile, tempfile

here = pathlib.Path(__file__).resolve().parent
tmp = pathlib.Path(tempfile.mkdtemp())
root = tmp / "plugins"
SOURCE = """#include "plugin-api.h"
static const PulsePlugin p = {PULSE_PLUGIN_VERSION, "sample", "Sample", [] { return false; }, [] { return QString("@V@"); }, []() -> QWidget* { return nullptr; }};
extern "C" __attribute__((visibility("default"))) const PulsePlugin* cachy_pulse_plugin(const char*) { return &p; }"""


def library(version):
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "Qt6Core"], text=True).split()
    subprocess.run(["c++", "-std=c++17", "-fPIC", "-shared", f"-I{here}", "-xc++", "-", "-o", tmp / "p.so", *flags],
                   input=SOURCE.replace("@V@", version), text=True, check=True)
    return (tmp / "p.so").read_bytes()


def archive(name, files):
    with tarfile.open(tmp / name, "w:gz") as t:
        for path, data in files.items():
            info = tarfile.TarInfo(path)
            info.size = len(data)
            t.addfile(info, io.BytesIO(data))
    return tmp / name


def info(version="1.0", api=3, id="sample"):
    return json.dumps({"id": id, "title": "Sample", "summary": "", "version": version, "api": api}).encode()


def install(file, sha=None, version="1.0", api=3, url=None, online="on"):
    sha = sha or hashlib.sha256(file.read_bytes()).hexdigest()
    (tmp / "index.json").write_text(json.dumps({"plugins": [{"id": "sample", "title": "Sample", "summary": "", "version": version,
                                                             "api": api, "sha256": sha, "url": url or file.as_uri()}]}))
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", CACHY_PULSE_PLUGINS=str(root), PULSE_TEST_INSTALL="sample", PULSE_TEST_ONLINE=online,
               PULSE_TEST_CATALOG=(tmp / "index.json").as_uri())
    return subprocess.run([here / "gui-test"], env=env, capture_output=True, text=True, timeout=20, check=True).stdout


def loaded():
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen", CACHY_PULSE_PLUGINS=str(root))
    return subprocess.run([here / "gui-test", "--list-plugins"], env=env, capture_output=True, text=True, timeout=20, check=True).stdout.split()


one = library("1.0")
good = archive("good.tar.gz", {"sample/plugin.so": one, "sample/plugin.json": info()})
assert "does not match its checksum" in install(good, sha="0" * 64) and not (root / "sample").exists()
assert "Restart to load it" not in install(good, url="https://example.com/evil.tar.gz") and not (root / "sample").exists()
assert "newer Cachy Pulse" in install(good, api=5) and not (root / "sample").exists()
for name, files in {"other": {"other/plugin.so": one, "other/plugin.json": info(id="other")},
                    "empty": {"sample/readme": b""},
                    "old": {"sample/plugin.so": one, "sample/plugin.json": info(api=2)},
                    "escape": {"../escaped": b"x", "sample/plugin.so": one, "sample/plugin.json": info()}}.items():
    out = install(archive(name + ".tar.gz", files))
    assert "Restart to load it" not in out and not (root / "sample").exists(), (name, out)
assert not (tmp / "escaped").exists() and not (root / "escaped").exists()

out = install(good, online="off")  # Without consent, nothing is fetched.
assert "does not contact GitHub" in out and "sample" not in out and not (root / "sample").exists(), out
out = install(good)
assert "Restart to load it" in out and "Checksum confirmed. SHA-256: " + hashlib.sha256(good.read_bytes()).hexdigest() in out, out
assert loaded() == ["sample"]
two = archive("two.tar.gz", {"sample/plugin.so": library("2.0"), "sample/plugin.json": info("2.0")})
install(two, sha="0" * 64, version="2.0")
assert loaded() == ["sample"] and json.loads((root / "sample/plugin.json").read_text())["version"] == "1.0", "a bad update did harm"
install(two, version="2.0")
assert loaded() == ["sample"] and json.loads((root / "sample/plugin.json").read_text())["version"] == "2.0"
assert [p.name for p in root.iterdir()] == ["sample"], "left something behind"

# A plugin with a probe needs no library, but the probe has to be there.
report = {"sample/plugin.json": info("3.0", api=4), "sample/probe": b"#!/bin/sh\necho '{}'\n"}
assert "Restart to load it" not in install(archive("bare.tar.gz", {"sample/plugin.json": info("3.0", api=4)}), version="3.0", api=4) or loaded() == ["sample"]
assert json.loads((root / "sample/plugin.json").read_text())["version"] == "2.0"
install(archive("report.tar.gz", report), version="3.0", api=4)
assert json.loads((root / "sample/plugin.json").read_text())["version"] == "3.0"
(root / "sample/probe").chmod(0o755)
assert loaded() == ["sample"]
(root / "sample/probe").unlink()
assert loaded() == []

# Broken plugins are skipped and do not stop the program.
(root / "junk").mkdir(); (root / "junk/plugin.so").write_text("junk"); (root / "junk/plugin.json").write_bytes(info(id="junk"))
(root / "sample/plugin.json").write_bytes(info(api=2))
assert loaded() == []
print("PASS plugins")

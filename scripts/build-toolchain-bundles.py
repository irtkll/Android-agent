#!/usr/bin/env python3
"""Build the prebuilt Termux toolchain bundles consumed by tools.pkg.

For each root package this downloads the aarch64 .deb plus its Depends closure
from a Termux mirror, merges the Termux prefix into one isolated package root,
rewrites absolute symlinks, strips docs/man, and writes <name>-<version>.tar.gz
plus repo.json under dist/toolchain.

Usage:
    scripts/build-toolchain-bundles.py
    TERMUX_MIRROR=https://mirrors.ustc.edu.cn/termux/apt/termux-main ...
    LANZOU_BASE='https://.../toolchain' scripts/build-toolchain-bundles.py

The generated repo.json uses LANZOU_BASE for `url`; set FALLBACK_BASE to fill
the optional `fallback` field. Upload the .tar.gz files and repo.json to that
location before users can sync it.
"""
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import tarfile
import urllib.parse
import urllib.request

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "dist" / "toolchain"
CACHE = OUT / "packages"
INDEX = CACHE / "Packages.gz"
MIRROR = os.environ.get(
    "TERMUX_MIRROR",
    "https://mirrors.tuna.tsinghua.edu.cn/termux/apt/termux-main",
).rstrip("/")
LANZOU_BASE = os.environ.get("LANZOU_BASE", "__LANZOU_URL__").rstrip("/")
FALLBACK_BASE = os.environ.get("FALLBACK_BASE", "").rstrip("/")
PREFIX = "data/data/com.termux/files/usr"


def load_index():
    CACHE.mkdir(parents=True, exist_ok=True)
    if not INDEX.is_file():
        url = f"{MIRROR}/dists/stable/main/binary-aarch64/Packages.gz"
        print(f":: get {url}", flush=True)
        request = urllib.request.Request(
            url, headers={"User-Agent": "androidagent-bundles"})
        with urllib.request.urlopen(request, timeout=120) as response:
            INDEX.write_bytes(response.read())
    packages = {}
    with gzip.open(INDEX, "rt", encoding="utf-8", errors="replace") as handle:
        stanza = {}
        for line in handle:
            line = line.rstrip("\n")
            if not line:
                if "Package" in stanza:
                    packages[stanza["Package"]] = stanza
                stanza = {}
                continue
            if line[0] in " \t" or ":" not in line:
                continue
            key, value = line.split(":", 1)
            stanza[key] = value.strip()
        if "Package" in stanza:
            packages[stanza["Package"]] = stanza
    return packages


def dep_names(value):
    result = []
    for part in (value or "").split(","):
        part = part.strip().split("|")[0].strip()
        part = part.split("(")[0].strip().split(":")[0].strip()
        if part:
            result.append(part)
    return result


def resolve(index, roots):
    order, seen = [], set()
    stack = list(roots)
    while stack:
        name = stack.pop(0)
        if name in seen:
            continue
        if name not in index:
            raise SystemExit(f"missing package in index: {name}")
        seen.add(name)
        info = index[name]
        for dep in dep_names(info.get("Pre-Depends")) + dep_names(
                info.get("Depends")):
            if dep not in seen:
                stack.append(dep)
        order.append(name)
    return order


def download(info):
    filename = info["Filename"]
    target = CACHE / os.path.basename(filename)
    if target.is_file():
        return target
    url = urllib.parse.urljoin(MIRROR + "/", filename)
    print(f"  get {target.name}", flush=True)
    request = urllib.request.Request(
        url, headers={"User-Agent": "androidagent-bundles"})
    with urllib.request.urlopen(request, timeout=120) as response:
        data = response.read()
    digest = hashlib.sha256(data).hexdigest()
    if digest != info["SHA256"]:
        raise SystemExit(f"sha256 mismatch for {filename}: {digest}")
    target.write_bytes(data)
    return target


def ar_members(data):
    if not data.startswith(b"!<arch>\n"):
        raise SystemExit("not an ar archive")
    offset = 8
    while offset + 60 <= len(data):
        header = data[offset:offset + 60]
        name = header[0:16].decode("ascii", "replace").strip().rstrip("/")
        size = int(header[48:58].decode("ascii").strip())
        body = data[offset + 60:offset + 60 + size]
        yield name, body
        offset += 60 + size + (size & 1)


def extract_deb(path, destination):
    payload = None
    for name, body in ar_members(path.read_bytes()):
        if name.startswith("data.tar"):
            payload = body
            break
    if payload is None:
        raise SystemExit(f"no data.tar in {path}")
    stream = io.BytesIO(payload)
    if payload[:2] == b"\x1f\x8b":
        stream = gzip.GzipFile(fileobj=stream)
    with tarfile.open(fileobj=stream, mode="r:*") as archive:
        archive.extractall(destination, filter="tar")


def merge_tree(source, destination):
    for entry in os.scandir(source):
        target = os.path.join(destination, entry.name)
        if entry.is_symlink():
            if os.path.lexists(target):
                if os.path.isdir(target) and not os.path.islink(target):
                    shutil.rmtree(target)
                else:
                    os.remove(target)
            os.symlink(os.readlink(entry.path), target)
        elif entry.is_dir(follow_symlinks=False):
            os.makedirs(target, exist_ok=True)
            merge_tree(entry.path, target)
        else:
            if os.path.isdir(target) and not os.path.islink(target):
                shutil.rmtree(target)
            shutil.copy2(entry.path, target, follow_symlinks=False)


def rewrite_links(stage):
    """Absolute Termux symlinks become relative links inside the bundle."""
    absolute = "/" + PREFIX
    for root, dirs, files in os.walk(stage):
        for name in dirs + files:
            path = os.path.join(root, name)
            if not os.path.islink(path):
                continue
            target = os.readlink(path)
            if target == absolute:
                suffix = ""
            elif target.startswith(absolute + "/"):
                suffix = target[len(absolute):]
            else:
                continue
            new_target = os.path.relpath(str(stage) + suffix,
                                         os.path.dirname(path))
            os.remove(path)
            os.symlink(new_target, path)


def trim(stage):
    for relative in ("share/man", "share/doc", "share/info", "share/locale",
                     "lib/python3.14/test", "lib/python3.14/ensurepip",
                     "include/python3.14/internal"):
        path = Path(stage) / relative
        if path.is_symlink() or path.is_file():
            path.unlink()
        elif path.is_dir():
            shutil.rmtree(path)
    for root, dirs, files in os.walk(stage):
        for name in files:
            if name.endswith(".a") and "python3.14" not in root:
                try:
                    os.remove(os.path.join(root, name))
                except OSError:
                    pass
        for name in list(dirs):
            if name == "__pycache__":
                shutil.rmtree(os.path.join(root, name), ignore_errors=True)
                dirs.remove(name)


def bin_entries(stage):
    directory = Path(stage) / "bin"
    if not directory.is_dir():
        return []
    return [f"bin/{name}" for name in sorted(os.listdir(directory))
            if (directory / name).is_symlink() or (directory / name).is_file()]


def build(index, name, version, roots, env, description):
    order = resolve(index, roots)
    print(f":: {name}: {' '.join(order)}", flush=True)
    stage = Path("/tmp") / f"bundle-{name}"
    raw = Path("/tmp") / f"bundle-{name}-raw"
    shutil.rmtree(stage, ignore_errors=True)
    shutil.rmtree(raw, ignore_errors=True)
    stage.mkdir(parents=True)
    for package in order:
        info = index[package]
        deb = download(info)
        extract_dir = raw / package
        extract_dir.mkdir(parents=True)
        extract_deb(deb, extract_dir)
        usr = extract_dir / PREFIX
        if usr.is_dir():
            merge_tree(usr, stage)
        else:
            print(f"  warn: {package} has no termux prefix", flush=True)
    rewrite_links(stage)
    trim(stage)
    archive = OUT / f"{name}-{version}.tar.gz"
    with tarfile.open(archive, "w:gz", compresslevel=9) as tar:
        for entry in sorted(os.listdir(stage)):
            tar.add(stage / entry, arcname=entry)
    digest = hashlib.sha256()
    with open(archive, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    entry = {
        "name": name,
        "version": version,
        "arch": "arm64-v8a",
        "url": f"{LANZOU_BASE}/{archive.name}",
        "sha256": digest.hexdigest(),
        "size": archive.stat().st_size,
        "bin": bin_entries(stage),
        "deps": [],
        "env": env,
        "description": description,
    }
    if FALLBACK_BASE:
        entry["fallback"] = f"{FALLBACK_BASE}/{archive.name}"
    print(f":: {name}: {entry['size']} bytes sha256={entry['sha256']}",
          flush=True)
    return entry


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    index = load_index()
    entries = [
        build(index, "busybox", "1.38.0-1", ["busybox"],
              ["LD_LIBRARY_PATH=@{PREFIX}/lib"],
              "Termux busybox 1.38.0 with sh/ash applets"),
        build(index, "git", "2.56.1-1", ["git"],
              ["LD_LIBRARY_PATH=@{PREFIX}/lib",
               "GIT_EXEC_PATH=@{PREFIX}/libexec/git-core",
               "GIT_TEMPLATE_DIR=@{PREFIX}/share/git-core/templates",
               "GIT_SSL_CAINFO=@{PREFIX}/etc/tls/cert.pem",
               "TERMINFO=@{PREFIX}/share/terminfo"],
              "Git 2.56.1 with libcurl/openssl/pcre2 runtime"),
        build(index, "python", "3.14.10-1",
              ["python", "python-pip", "python-ensurepip-wheels"],
              ["LD_LIBRARY_PATH=@{PREFIX}/lib", "PYTHONHOME=@{PREFIX}",
               "TERMINFO=@{PREFIX}/share/terminfo"],
              "CPython 3.14.10 with stdlib, pip and runtime libraries"),
    ]
    path = OUT / "repo.json"
    path.write_text(json.dumps({"name": "AndroidAgent toolchain",
                                "packages": entries},
                               ensure_ascii=False, indent=2) + "\n",
                    encoding="utf-8")
    print(f":: wrote {path}", flush=True)


if __name__ == "__main__":
    main()

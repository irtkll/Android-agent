#!/usr/bin/env python3
"""Convert Termux .deb packages into AndroidAgent package archives.

For every package in the requested dependency closure this downloads the
aarch64 .deb, rewrites absolute symlinks, strips docs/man, and writes its own
<name>-<version>.tar.gz.  All converted packages install into one shared
`usr/` prefix, and repo.json records the Termux dependency graph as our
`deps` edges, so `pkg -S jq` installs jq and oniguruma as separate packages.

`tools.pkg` only ever reads repo.json / .tar.gz output; it never reads a .deb.

Usage:
    scripts/build-toolchain-bundles.py
    scripts/build-toolchain-bundles.py --package jq --output /tmp/aa-repo
    scripts/build-toolchain-bundles.py --package jq --package tree \\
        --output /tmp/aa-repo --base-url https://example.com/toolchain
    TERMUX_MIRROR=https://mirrors.ustc.edu.cn/termux/apt/termux-main ...

The curated default set is written under dist/toolchain with Gitee/Lanzou
URLs.  With --package, the output defaults to file:// URLs so it can be
installed directly with `pkg -Sy --repo file:///tmp/aa-repo/repo.json`.
"""
import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tarfile
import tempfile
import urllib.parse
import urllib.request

# On Android the Python bundle is self-contained; OpenSSL's default trust path
# still points at the old Termux prefix, so point it at the bundle copy.
_证书 = Path(sys.prefix) / "etc/tls/cert.pem"
if _证书.is_file():
    os.environ.setdefault("SSL_CERT_FILE", str(_证书))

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
GITEE_RELEASE_BASE = os.environ.get(
    "GITEE_RELEASE_BASE",
    "https://gitee.com/eeeeei/androidagent-toolchain/releases/download/"
    "toolchain-v2",
).rstrip("/")
BASE_URL = None
TRIM_OUTPUT = True
BUNDLE_ONLY = {
    item.strip()
    for item in os.environ.get("BUNDLE_ONLY", "").split(",")
    if item.strip()
}
# termux-tools/termux-auth 依赖 Termux App 的登录/终端脚本，命令行工具不需要，
# 打进自包含包反而会引用不存在的 Termux API。
EXCLUDE = {
    "termux-tools", "termux-auth", "termux-am", "termux-api", "termux-exec",
    "termux-keyring",
}
PREFIX = "data/data/com.termux/files/usr"
SHARED_DIR = "usr"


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


def dep_groups(value):
    groups = []
    for part in (value or "").split(","):
        alternatives = []
        for alt in part.split("|"):
            name = alt.strip().split("(")[0].strip().split(":")[0].strip()
            if name:
                alternatives.append(name)
        if alternatives:
            groups.append(alternatives)
    return groups


def provider_map(index):
    providers = {}
    for name, info in index.items():
        for group in dep_groups(info.get("Provides")):
            for virtual in group:
                providers.setdefault(virtual, name)
    return providers


def resolve(index, roots):
    providers = provider_map(index)
    order, seen = [], set()

    def visit(name):
        real = name if name in index else providers.get(name)
        if real is None:
            raise SystemExit(f"missing package in index: {name}")
        if real in seen:
            return
        seen.add(real)
        info = index[real]
        groups = dep_groups(info.get("Pre-Depends")) + dep_groups(
            info.get("Depends"))
        for alternatives in groups:
            available = [candidate for candidate in alternatives
                         if candidate not in EXCLUDE]
            if not available:
                continue
            chosen = None
            for candidate in available:
                target = (candidate if candidate in index
                          else providers.get(candidate))
                if target is not None:
                    chosen = target
                    break
            if chosen is None:
                raise SystemExit(
                    f"missing dependency for {real}: "
                    f"{' | '.join(alternatives)}")
            visit(chosen)
        order.append(real)

    for root in roots:
        visit(root)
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


def package_version(info):
    """Termux versions may carry an epoch; keep repo/METADATA identifiers safe."""
    version = (info.get("Version") or "0").split(":", 1)[-1]
    return re.sub(r"[^A-Za-z0-9._+~-]", "_", version) or "0"


def env_for_stages(stages):
    """All split packages install into one shared prefix; use one env superset."""
    env = ["LD_LIBRARY_PATH=@{PREFIX}/lib"]
    cert = any((stage / "etc/tls/cert.pem").exists() or
               (stage / "etc/tls/cert.pem").is_symlink()
               for stage in stages)
    if cert:
        env += ["SSL_CERT_FILE=@{PREFIX}/etc/tls/cert.pem",
                "CURL_CA_BUNDLE=@{PREFIX}/etc/tls/cert.pem"]
    if any((stage / "share/terminfo").is_dir() for stage in stages):
        env.append("TERMINFO=@{PREFIX}/share/terminfo")
    if any((stage / "libexec/git-core").is_dir() for stage in stages):
        env += ["GIT_EXEC_PATH=@{PREFIX}/libexec/git-core",
                "GIT_TEMPLATE_DIR=@{PREFIX}/share/git-core/templates"]
        if cert:
            env.append("GIT_SSL_CAINFO=@{PREFIX}/etc/tls/cert.pem")
    if any((stage / "lib").is_dir() and
           any((stage / "lib").glob("python3.*")) for stage in stages):
        env.append("PYTHONHOME=@{PREFIX}")
    return env


def direct_deps(index, providers, name):
    info = index[name]
    groups = dep_groups(info.get("Pre-Depends")) + dep_groups(
        info.get("Depends"))
    result = []
    for alternatives in groups:
        for candidate in alternatives:
            if candidate in EXCLUDE:
                continue
            target = (candidate if candidate in index
                      else providers.get(candidate))
            if target is not None:
                if target not in result:
                    result.append(target)
                break
    return result


def stage_package(index, name):
    info = index[name]
    deb = download(info)
    stage = Path(tempfile.mkdtemp(prefix=f"package-{name}-stage-"))
    raw = Path(tempfile.mkdtemp(prefix=f"package-{name}-raw-"))
    try:
        extract_deb(deb, raw)
        usr = raw / PREFIX
        if usr.is_dir():
            merge_tree(usr, stage)
        else:
            print(f"  warn: {name} has no termux prefix", flush=True)
        rewrite_links(stage)
        if TRIM_OUTPUT:
            trim(stage)
        return stage
    except BaseException:
        shutil.rmtree(stage, ignore_errors=True)
        raise
    finally:
        shutil.rmtree(raw, ignore_errors=True)


def archive_package(name, version, stage, deps, env, description):
    archive = OUT / f"{name}-{version}.tar.gz"
    with tarfile.open(archive, "w:gz", compresslevel=9) as tar:
        for entry in sorted(os.listdir(stage)):
            tar.add(stage / entry, arcname=entry)
    digest = hashlib.sha256()
    with open(archive, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    base = BASE_URL or GITEE_RELEASE_BASE or LANZOU_BASE
    entry = {
        "name": name,
        "version": version,
        "arch": "arm64-v8a",
        "dir": SHARED_DIR,
        "url": f"{base}/{archive.name}",
        "sha256": digest.hexdigest(),
        "size": archive.stat().st_size,
        "bin": bin_entries(stage),
        "deps": deps,
        "env": env,
        "description": description,
    }
    if FALLBACK_BASE:
        entry["fallback"] = f"{FALLBACK_BASE}/{archive.name}"
    print(f":: {name}: {entry['size']} bytes sha256={entry['sha256']}",
          flush=True)
    return entry


def build_split(index, roots):
    order = resolve(index, roots)
    providers = provider_map(index)
    print(f":: converting {len(order)} packages: {' '.join(order)}",
          flush=True)
    stages = {}
    try:
        for name in order:
            stages[name] = stage_package(index, name)
        env = env_for_stages(stages.values())
        entries = []
        for name in order:
            info = index[name]
            entries.append(
                archive_package(name, package_version(info), stages[name],
                                direct_deps(index, providers, name), env,
                                (info.get("Description") or name).strip()))
        return entries
    finally:
        for stage in stages.values():
            shutil.rmtree(stage, ignore_errors=True)


def main():
    global OUT, CACHE, INDEX, MIRROR, BASE_URL, TRIM_OUTPUT
    parser = argparse.ArgumentParser(
        description="Convert Termux .deb packages into AndroidAgent packages")
    parser.add_argument("--package", action="append", default=[],
                        metavar="NAME",
                        help="convert this Termux package and its dependencies")
    parser.add_argument("--output", metavar="DIR",
                        help="output repo directory (default: dist/toolchain)")
    parser.add_argument("--mirror", metavar="URL",
                        help="Termux repository base URL")
    parser.add_argument("--base-url", metavar="URL",
                        help="URL prefix written to repo.json")
    parser.add_argument("--no-trim", action="store_true",
                        help="keep docs/man/locale files")
    args = parser.parse_args()

    if args.output:
        OUT = Path(args.output).expanduser().resolve()
        CACHE = OUT / "packages"
        INDEX = CACHE / "Packages.gz"
    if args.mirror:
        MIRROR = args.mirror.rstrip("/")
    TRIM_OUTPUT = not args.no_trim
    OUT.mkdir(parents=True, exist_ok=True)

    index = load_index()
    if args.package:
        if args.base_url:
            BASE_URL = args.base_url.rstrip("/")
        else:
            BASE_URL = OUT.as_uri()
        entries = build_split(index, list(dict.fromkeys(args.package)))
    else:
        if args.base_url:
            BASE_URL = args.base_url.rstrip("/")
        specs = [
            ("busybox", ["busybox"]),
            ("git", ["git"]),
            ("python", ["python"]),
            ("python-pip", ["python-pip"]),
            ("python-ensurepip-wheels", ["python-ensurepip-wheels"]),
            ("bash", ["bash"]),
            ("coreutils", ["coreutils"]),
            ("curl", ["curl"]),
            ("jq", ["jq"]),
            ("less", ["less"]),
            ("nano", ["nano"]),
            ("openssh", ["openssh"]),
            ("tree", ["tree"]),
        ]
        selected = [
            spec for spec in specs
            if not BUNDLE_ONLY or spec[0] in BUNDLE_ONLY
        ]
        roots = []
        for name, spec_roots in selected:
            for root in spec_roots:
                if root not in roots:
                    roots.append(root)
        entries = build_split(index, roots)
    path = OUT / "repo.json"
    existing = {}
    if path.is_file():
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
            for item in data.get("packages", []):
                existing[item.get("name")] = item
        except (OSError, ValueError):
            existing = {}
    built_names = {entry["name"] for entry in entries}
    merged = [item for name, item in existing.items()
              if name not in built_names]
    merged.extend(entries)
    path.write_text(json.dumps({"name": "AndroidAgent toolchain",
                                "packages": merged},
                               ensure_ascii=False, indent=2) + "\n",
                    encoding="utf-8")
    print(f":: wrote {path}", flush=True)


if __name__ == "__main__":
    main()

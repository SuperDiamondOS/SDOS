#!/usr/bin/env python3
"""get_client.py [FOLDER]: downloads Valve's 64-bit Linux Steam client from Valve's own update server, checks the
checksums of its package list and unpacks it to FOLDER/client (default: ~/.cache/sdos-steam). About 1 GB.
Nothing of it is part of SDOS; Valve's Steam Subscriber Agreement applies to it."""
import hashlib, os, re, subprocess, sys, zipfile
from concurrent.futures import ThreadPoolExecutor

SERVER = "https://client-update.fastly.steamstatic.com/"
base = os.path.abspath(os.path.expanduser(sys.argv[1] if len(sys.argv) > 1 else "~/.cache/sdos-steam"))
zips, client = base + "/zips", base + "/client"
os.makedirs(zips, exist_ok=True); os.makedirs(client, exist_ok=True)


def curl(name, to):
    subprocess.run(["curl", "-sS", "--fail", "--retry", "3", "-o", to, SERVER + name], check=True)


def right(path, sha):
    if not os.path.exists(path): return False
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""): h.update(b)
    return h.hexdigest() == sha


listing = base + "/steam_client_steamrt64.txt"
curl("steam_client_steamrt64", listing)
packages = []
for name, body in re.findall(r'^\t"([^"]+)"\s*\n\t\{(.*?)^\t\}', open(listing, errors="replace").read(), re.S | re.M):
    d = dict(re.findall(r'"([^"]+)"\s*"([^"]*)"', body))
    if not re.fullmatch(r"[\w.]+", d["file"]): sys.exit("odd file name in the list: " + d["file"])
    packages.append((name, d["file"], int(d["size"]), d["sha2"]))
if not packages: sys.exit("the list of packages looks different now, this script needs an update")
print(len(packages), "packages,", sum(p[2] for p in packages) >> 20, "MiB", flush=True)


def get(package):
    name, file, size, sha = package; path = zips + "/" + file
    if not right(path, sha):
        curl(file, path)
        if not right(path, sha): sys.exit("wrong checksum: " + name)
    print("  ok", name, flush=True)


with ThreadPoolExecutor(3) as pool: list(pool.map(get, packages))
for name, file, size, sha in packages:
    with zipfile.ZipFile(zips + "/" + file) as z:
        for i in z.infolist():
            n = i.filename.replace("\\", "/"); mode = i.external_attr >> 16
            if n.startswith("/") or ".." in n.split("/"): sys.exit("bad path in %s: %s" % (name, n))
            to = os.path.join(client, n)
            if n.endswith("/"): os.makedirs(to, exist_ok=True); continue
            os.makedirs(os.path.dirname(to), exist_ok=True)
            if os.path.lexists(to): os.remove(to)
            if mode & 0o170000 == 0o120000:
                target = z.read(i).decode()
                if target.startswith("/") or ".." in target.split("/"): sys.exit("bad link in %s: %s" % (name, n))
                os.symlink(target, to); continue
            with z.open(i) as a, open(to, "wb") as b:
                for part in iter(lambda: a.read(1 << 20), b""): b.write(part)
            os.chmod(to, (mode & 0o777) or 0o644)
print("unpacked to", client)

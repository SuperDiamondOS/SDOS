"""Minecraft launcher for SDOS, on minecraft-launcher-lib.

    MCLAUNCH                                     menu
    MCLAUNCH list [release|snapshot|beta|alpha|installed] [TEXT]
    MCLAUNCH get VERSION                         download only
    MCLAUNCH play VERSION [--name NAME] [--size WxH] [--graphics opengl|vulkan]
  Everywhere: --dir FOLDER for the game files.

Plays offline with any player name: worlds of this computer and servers that do not ask
Mojang about their players. The game files come from Mojang's servers.
"""
import glob
import hashlib
import json
import os
import platform
import queue
import signal
import subprocess
import sys
import threading
import time
import types
import uuid

# What the library expects of its system.
platform.system = lambda: "Linux"
try:
    import lzma
except ImportError:             # only for Mojang's own Java, which SDOS cannot run
    sys.modules["lzma"] = types.ModuleType("lzma")

import requests
import sdos
from minecraft_launcher_lib import command, install, utils
from minecraft_launcher_lib import _helper

JARS = "/SDOS/PROGRAMS/OPENJDK/jars/"
JARS25 = "/SDOS/PROGRAMS/OPENJDK25/jars/"
MANIFEST = "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json"
KINDS = {"release": "release", "snapshot": "snapshot", "beta": "old_beta", "alpha": "old_alpha"}
SHOW = ["all", "release", "snapshot", "beta", "alpha", "installed"]
GRAPHICS = ["opengl", "vulkan"]
SIZES = ["427x240", "640x360", "854x480", "1280x720"]
UNTRIED = "2021-03-10"          # snapshot 21w10a: the first one that wants OpenGL 3.2, which is new in SDOS
JAVA25 = "2025-12-12"           # after 1.21.11: 26.1 and its snapshots want Java 25, a second Java in SDOS
LWJGL25 = "3.4.3"               # the native side of LWJGL that comes with it fits only the classes of this version (Minecraft 26.4)
# SDOS has its own LWJGL; the others are programs for other systems.
OWN = ("org.lwjgl", "net.java.jinput", "net.java.jutils", "net.minecraft:launchwrapper", "ca.weblite:java-objc-bridge")


LARGER = "2021-06-01"           # 1.17
LARGE = "2018-07-01"            # 1.13: from then on 512 MiB are too few, Java would clean up all the time


class Problem(Exception): pass


def valid_name(name): return 0 < len(name) <= 16 and all(c.isascii() and (c.isalnum() or c == "_") for c in name)


# ---- files ---------------------------------------------------------------------
class Files:
    def __init__(self, folder=None):
        # A partition that already has the game's files, or the home folder.
        found = sorted(glob.glob("/mnt/*/MC"))
        self.root = os.path.abspath(folder or (found[0] if found else os.path.join(os.path.expanduser("~"), "MC")))
        os.makedirs(self.root, exist_ok=True)
        self.settings_file = os.path.join(self.root, "launcher.json")
        self.name, self.size = "Player", SIZES[0]
        self.memory, self.graphics = 512, "opengl"      # graphics: for Minecraft 26, which could also use Vulkan
        try:
            with open(self.settings_file, encoding="utf-8") as f:
                s = json.load(f)
            if valid_name(str(s.get("name", ""))): self.name = s["name"]
            if s.get("size") in SIZES: self.size = s["size"]
            self.memory = max(128, int(s.get("memory", 512)))
            if s.get("graphics") in GRAPHICS: self.graphics = s["graphics"]
        except (OSError, ValueError, AttributeError, TypeError):
            pass
        self.versions = []

    def path(self, *parts): return os.path.join(self.root, *parts)

    def save(self):
        with open(self.settings_file, "w", encoding="utf-8") as f:
            json.dump({"name": self.name, "size": self.size, "memory": self.memory, "graphics": self.graphics}, f)

    def load_versions(self):
        """The list from Mojang; without a network the one from last time."""
        saved = self.path("versions.json")
        try:
            r = requests.get(MANIFEST, headers={"user-agent": _helper.get_user_agent()})
            r.raise_for_status()
            data, note = r.json(), ""
            with open(saved, "wb") as f:
                f.write(r.content)
        except OSError as e:
            try:
                with open(saved, "rb") as f:
                    data = json.load(f)
            except (OSError, ValueError):
                raise Problem("no list of versions: %s" % e) from e
            note = "No answer from Mojang (%s): this is the list from last time." % e
        self.versions = data["versions"]
        return note

    def find(self, version):
        for v in self.versions:
            if v["id"].lower() == version.lower():
                return v
        raise Problem("there is no version " + version)

    def marker(self, version): return self.path("versions", version, "complete.txt")
    def installed(self, version): return os.path.exists(self.marker(version))

    def data(self, version):
        with open(self.path("versions", version, version + ".json"), encoding="utf-8") as f:
            return json.load(f)

    def select(self, show, text=""):
        text = text.lower()
        kind = KINDS.get(show)
        if show == "installed":
            # One look at the folder instead of 900 at files.
            try: have = {n for n in os.listdir(self.path("versions")) if self.installed(n)}
            except OSError: have = set()
        return [v for v in self.versions if (kind is None or v["type"] == kind) and (show != "installed" or v["id"] in have) and text in v["id"].lower()]


def runs(v):
    """Why a version cannot run in SDOS yet, or ''."""
    return "needs Java 25" if v["releaseTime"][:10] >= JAVA25 and not os.path.exists(JARS25 + "mcstart.jar") else ""


def new_java(data): return data.get("javaVersion", {}).get("majorVersion", 8) >= 25


# ---- download ---------------------------------------------------------------------
def wanted(libraries):
    """Without what SDOS has itself. Minecraft 26 brings the classes of LWJGL, only the libraries for Linux stay away."""
    own = OWN[1:] if any(l["name"].startswith("org.lwjgl:lwjgl:3.4") for l in libraries) else OWN
    return [l for l in libraries if not l["name"].startswith(own) and "natives" not in l and ":natives-" not in l["name"] and (
        "rules" not in l or _helper.parse_rule_list(l["rules"], {}))]


class Progress:
    """One line every few seconds: what, how many, speed, time left."""
    def __init__(self, say):
        self.say, self.what, self.max, self.at, self.done = say, "", 0, 0, False
        self.phase = time.monotonic()
        self.thread = threading.Thread(target=self.watch, daemon=True)

    def status(self, text):
        if text.startswith("Download ") and text[9:] in ("Libraries", "Assets"):
            self.what, self.at, self.phase = text[9:], 0, time.monotonic()

    def callbacks(self):
        def progress(n): self.at = n
        def maximum(n): self.max = n + 1
        return {"setStatus": self.status, "setProgress": progress, "setMax": maximum}

    def watch(self):
        last, before = time.monotonic(), requests.received
        while not self.done:
            time.sleep(0.25)
            now = time.monotonic()
            if now - last < 3 or self.done: continue
            speed, last, before = (requests.received - before) / (now - last), now, requests.received
            line = "%s %d/%d" % (self.what, self.at, self.max) if self.max and self.at < self.max else "Game file"
            line += "   %.1f MiB so far   %d KiB/s" % (requests.received / 1048576, speed / 1024)
            if self.max and 0 < self.at < self.max:
                left = (now - self.phase) / self.at * (self.max - self.at)
                line += "   about %d:%02d left" % (left // 60, left % 60)
            self.say(line)

    def __enter__(self): self.thread.start(); return self
    def __exit__(self, *a): self.done = True; self.thread.join()


def assets(data, path, callback):
    """Sounds and languages, thousands of small files. Several threads fetch, one writes: a USB
    stick is slowest when many write at once. Checksums are taken in memory, not read back."""
    if "assetIndex" not in data: return
    callback["setStatus"]("Download Assets")
    index = os.path.join(path, "assets", "indexes", data["assets"] + ".json")
    _helper.download_file(data["assetIndex"]["url"], index, {}, sha1=data["assetIndex"]["sha1"])
    with open(index, encoding="utf-8") as f: size = {o["hash"]: o["size"] for o in json.load(f)["objects"].values()}
    def place(h): return os.path.join(path, "assets", "objects", h[:2], h)
    def there(h):
        try: return os.path.getsize(place(h)) == size[h]
        except OSError: return False
    missing = [h for h in sorted(size) if not there(h)]
    callback["setMax"](len(missing) - 1)
    todo, arrived, end = queue.SimpleQueue(), queue.Queue(24), threading.Event()
    for h in missing: todo.put(h)
    def fetch():
        while not end.is_set():
            try: h = todo.get_nowait()
            except queue.Empty: return
            try:
                r = requests.get("https://resources.download.minecraft.net/" + h[:2] + "/" + h, headers={"user-agent": _helper.get_user_agent()})
                r.raise_for_status()
                if hashlib.sha1(r.content).hexdigest() != h: raise ValueError("a file arrived damaged: " + h)
                arrived.put((h, r.content))
            except Exception as e: arrived.put((h, e))
    for _ in range(5): threading.Thread(target=fetch, daemon=True).start()
    try:
        for n in range(len(missing)):
            h, content = arrived.get()
            if isinstance(content, Exception): raise content
            os.makedirs(os.path.dirname(place(h)), exist_ok=True)
            with open(place(h), "wb") as f: f.write(content)
            callback["setProgress"](n + 1)
    finally: end.set()


def lay_out(files, data):
    """Versions before 1.7.3 want the sounds under their names, not under their checksums."""
    with open(files.path("assets", "indexes", data["assets"] + ".json"), encoding="utf-8") as f:
        index = json.load(f)
    if index.get("map_to_resources"): target = files.path("play", "pre-1.6", ".minecraft", "resources")
    elif index.get("virtual"): target = files.path("assets", "virtual", data["assets"])
    else: return
    made = set()
    for name, o in index["objects"].items():
        to = os.path.join(target, *name.split("/"))
        if not os.path.abspath(to).startswith(target + os.sep): continue
        try:
            if os.path.getsize(to) == o["size"]: continue
        except OSError: pass
        if os.path.dirname(to) not in made:
            os.makedirs(os.path.dirname(to), exist_ok=True); made.add(os.path.dirname(to))
        with open(files.path("assets", "objects", o["hash"][:2], o["hash"]), "rb") as f: content = f.read()
        with open(to, "wb") as f: f.write(content)


def stop(*_):
    """Esc or Ctrl+C during a download. Waiting for its threads could take minutes."""
    print("\nStopped. What has arrived is kept.", flush=True)
    os._exit(1)


def waiting(work):
    """Runs it in a thread. Python notices Ctrl+C only when this one, the first, wakes up now and then."""
    failed = []
    def run():
        try: work()
        except BaseException as e: failed.append(e)
    t = threading.Thread(target=run, daemon=True); t.start()
    while t.is_alive():
        t.join(0.3)
        if sdos.get_key(0) == "\x1b": stop()
    if failed: raise failed[0]


def download(files, version, say):
    """All files of a version. What is there and right stays."""
    v = files.find(version)
    version = v["id"]
    say("Downloading %s to %s (Esc stops)" % (version, files.root))
    libraries, java, old_assets = install.install_libraries, install.install_jvm_runtime, install.install_assets
    install.install_assets = assets
    install.install_libraries = lambda id, l, path, callback, *a: libraries(id, wanted(l), path, callback, *a)
    install.install_jvm_runtime = lambda *a, **k: None      # SDOS brings its Java
    start = time.monotonic()
    before = signal.signal(signal.SIGINT, stop)
    try:
        with Progress(say) as p:
            waiting(lambda: install.install_minecraft_version(version, files.root, callback=p.callbacks()))
        data = files.data(version)
        if not os.path.exists(files.path("versions", version, version + ".jar")):
            raise Problem("Mojang's server did not send the game file")
        for l in wanted(data["libraries"]):
            if not os.path.exists(_helper.get_library_path(l["name"], files.root)):
                raise Problem("missing library " + l["name"])
        if "assets" in data: lay_out(files, data)
    except (OSError, ValueError) as e:
        raise Problem("download failed: %s. Try again: what has arrived is kept." % e) from e
    finally:
        install.install_libraries, install.install_jvm_runtime, install.install_assets = libraries, java, old_assets
        signal.signal(signal.SIGINT, before)
    with open(files.marker(version), "w") as f: f.write(time.strftime("%Y-%m-%d\n"))
    say("%s is complete (%.0f seconds)" % (version, time.monotonic() - start))


# ---- start ---------------------------------------------------------------------
def first_settings(folder):
    """A new game folder starts with a short view distance and "Fast" graphics: "Far" and "Fancy", the game's own choice, are slow here."""
    file = os.path.join(folder, "options.txt")
    if os.path.exists(file): return
    os.makedirs(folder, exist_ok=True)
    with open(file, "w", newline="\n") as f: f.write("viewDistance:2\nrenderDistance:4\nsimulationDistance:5\nfancyGraphics:false\ngraphicsMode:0\ngraphicsPreset:\"custom\"\ncloudRange:16\nimprovedFog:false\nimprovedTransparency:false\n")    # before 1.7, since 1.7, since 1.18; before 1.16, since 1.16; since 1.21.11, where another preset would set the distances itself; since 1.21.6; the last two since 26


def memory_choices(files, version):
    """MiB for Java. A new version gets more, if SDOS has that much in one piece: after long use, or in a computer with 2 GiB, it may not."""
    data = files.data(version); date = data.get("releaseTime", "")
    more = [1400, 1024]           # Java cleans up less often; of 4 GiB, enough is left for textures and everything else
    if files.memory == 512 and new_java(data): return more + [640, 600]
    if files.memory == 512 and date >= LARGE: return more + [700, 600, 512] if date >= LARGER else more[1:] + [600, 512]
    return [files.memory]


def java_arguments(files, version, memory):
    data = files.data(version)
    size = files.size.split("x")
    old = "launchwrapper" in data["mainClass"]
    world = files.path("play", "pre-1.6" if old else version)
    # The folder from before there was this launcher.
    if os.path.exists(files.path("jars", version + ".jar")) and os.path.isdir(files.path("game")): world = files.path("game")
    os.makedirs(world, exist_ok=True)
    first_settings(os.path.join(world, ".minecraft") if old else world)
    new = new_java(data); folder = JARS25 if new else JARS
    own = [] if new else ["lwjgl3.jar"] if any(l["name"].startswith("org.lwjgl:lwjgl:3") for l in data["libraries"]) else ["lwjgl.jar", "lwjgl_util.jar"]
    jars = [folder + j for j in ["mcstart.jar"] + own] + [_helper.get_library_path(l["name"], files.root) for l in wanted(data["libraries"])]
    jars.append(files.path("versions", version, version + ".jar"))
    options = {"username": files.name, "token": "0", "executablePath": "JAVA", "nativesDirectory": "/", "gameDirectory": world,
               "uuid": uuid.uuid3(types.SimpleNamespace(bytes=b""), "OfflinePlayer:" + files.name).hex,     # like offline servers
               "jvmArguments": ["-Xms%dm" % (memory // 3), "-Xmx%dm" % memory, "-Djava.awt.headless=true"] + (
                                # The classes of LWJGL for older Java, which call C functions; memory from the C library.
                                ["-Djdk.util.jar.enableMultiRelease=false", "-Dorg.lwjgl.system.allocator=system", "-Dos.name=Linux"] if new else
                                ["--add-exports=java.base/jdk.internal.org.objectweb.asm=ALL-UNNAMED"]),
               "customResolution": True, "resolutionWidth": size[0], "resolutionHeight": size[1]}
    if not os.path.exists(folder + "mcstart.jar"): raise Problem("mcstart.jar is missing: build openjdk, lwjgl and mclaunch together")
    if old:
        return options["jvmArguments"] + ["-cp", ":".join(jars), "McStart", files.name, "-", files.size, world]
    libraries, command.get_libraries = command.get_libraries, lambda *a: ":".join(dict.fromkeys(jars))
    try: line = command.get_minecraft_command(version, files.root, options)[1:]
    finally: command.get_libraries = libraries
    line = ["legacy" if before == "--userType" else a for before, a in zip([""] + line, line)]
    line.insert(line.index(data["mainClass"]), "sdos.McRun")
    # Folders for libraries of Linux, and settings of another VM. Minecraft 26 tries whether it can write to these folders.
    if new:
        line += ["--graphicsBackend", files.graphics]
        for part in ("jna", "lwjgl", "netty"): os.makedirs(files.path("natives", part), exist_ok=True)
        own = ["-Djna.tmpdir=" + files.path("natives", "jna"), "-Dorg.lwjgl.system.SharedLibraryExtractPath=" + files.path("natives", "lwjgl"), "-Dio.netty.native.workdir=" + files.path("natives", "netty")]
    line = ["0" if a in ("${clientid}", "${auth_xuid}") else a for a in line]
    return own * new + [a for a in line if not a.startswith(("-Djava.library.path", "-Djna.tmpdir", "-Dorg.lwjgl.system.SharedLibraryExtractPath", "-Dio.netty.native.workdir", "-XX:"))]


def play(files, version, say):
    v = files.find(version)
    version = v["id"]
    if runs(v): raise Problem("%s %s, which this SDOS does not have. Versions up to 1.21.11 can be tried." % (version, runs(v)))
    if v["releaseTime"][:10] >= UNTRIED: say("Versions from 1.17 on are new here: expect faults, and few pictures per second.")
    # The list of libraries may have changed with the launcher.
    if not files.installed(version) or not all(os.path.exists(_helper.get_library_path(l["name"], files.root)) for l in wanted(files.data(version)["libraries"])):
        download(files, version, say)
    data = files.data(version); has = [l["name"].split(":")[2] for l in data["libraries"] if l["name"].startswith("org.lwjgl:lwjgl:")]
    if new_java(data) and not has[0].startswith(LWJGL25): raise Problem("%s wants LWJGL %s. With Java 25 SDOS has only %s: try 26.4.1." % (version, has[0], LWJGL25))
    # In a file: the command line of SDOS is too short for the class path.
    arguments = files.path("start.txt")
    choices = memory_choices(files, version)
    say("Starting Minecraft %s as %s. The first picture takes about a minute." % (version, files.name))
    sys.stdout.flush()
    for memory in choices:
        with open(arguments, "w", encoding="utf-8", newline="\n") as f:
            for a in java_arguments(files, version, memory): f.write('"%s"\n' % a.replace("\\", "\\\\").replace('"', '\\"'))
        began = time.time(); code = subprocess.run(["JAVA25" if new_java(data) else "JAVA", "@" + arguments]).returncode
        if code != 1 or time.time() - began > 15 or memory == choices[-1]: break      # Java without its memory ends at once
        say("Java did not start with %d MiB, trying less." % memory); sys.stdout.flush()
    say("Minecraft %s has ended%s" % (version, " (code %d)" % code if code else ""))
    return code


# ---- menu ---------------------------------------------------------------------
class Menu:
    ROWS, FIELDS = 13, 4
    NORMAL, BRIGHT, MARK, DIM = 0x07, 0x0F, 0x1F, 0x08

    def __init__(self, files):
        self.files, self.show, self.text, self.row, self.top = files, 1, "", self.FIELDS, 0
        self.name, self.note = files.name, ""

    def line(self, text, color=None):
        sys.stdout.flush()
        sdos.color(self.NORMAL if color is None else color)
        sys.stdout.write(text[:78].ljust(78))
        sys.stdout.flush()
        sdos.color(self.NORMAL)
        sys.stdout.write("\n")

    def draw(self):
        f = self.files
        sdos.clear()
        self.line(" Minecraft for SDOS   %d versions   files: %s" % (len(f.versions), f.root), self.BRIGHT)
        fields = [" Player name : %s%s" % (self.name, "_" if self.row == 0 else ""),
                  " Show        : < %s >" % SHOW[self.show],
                  " Search      : %s%s" % (self.text, "_" if self.row == 2 else ""),
                  " Window size : < %s >" % f.size]
        for i, t in enumerate(fields): self.line(t, self.MARK if i == self.row else None)
        self.line("-" * 78, self.DIM)
        at = self.row - self.FIELDS
        if at >= 0: self.top = max(min(self.top, at), at - self.ROWS + 1, 0)
        for i in range(self.top, self.top + self.ROWS):
            if i >= len(self.list): self.line(" (no version fits)" if not i else ""); continue
            v = self.list[i]
            state = runs(v) or ("installed" if f.installed(v["id"]) else "")
            self.line(" %-34s %-10s %s   %s" % (v["id"], v["type"].replace("old_", ""), v["releaseTime"][:10], state),
                      self.MARK if i == at else self.DIM if runs(v) else None)
        self.line("-" * 78, self.DIM)
        self.line(" " + (self.note or "%d of %d" % (max(at, 0) + 1 if self.list else 0, len(self.list))), self.BRIGHT if self.note else None)
        sys.stdout.write(" Up/Down choose  Left/Right page or change  type to search  Enter play  Esc end")
        sys.stdout.flush()

    def filter(self):
        self.list, self.top = self.files.select(SHOW[self.show], self.text), 0

    def keep_name(self):
        if valid_name(self.name): self.files.name = self.name
        else: self.note = "A name has 1 to 16 letters, digits or _"; return False
        self.files.save()
        return True

    def key(self, k):
        """False ends the menu."""
        self.note = ""
        last = self.FIELDS + len(self.list) - 1
        if k == "\x1b": return False
        if k == sdos.KEY_UP: self.row = max(self.row - 1, 0)
        elif k == sdos.KEY_DOWN: self.row = min(self.row + 1, last)
        elif k in (sdos.KEY_LEFT, sdos.KEY_RIGHT):
            step = 1 if k == sdos.KEY_RIGHT else -1
            if self.row == 1: self.show = (self.show + step) % len(SHOW); self.filter()
            elif self.row == 3:
                self.files.size = SIZES[(SIZES.index(self.files.size) + step) % len(SIZES)]; self.files.save()
            elif self.row >= self.FIELDS: self.row = min(max(self.row + step * self.ROWS, self.FIELDS), max(last, self.FIELDS))
        elif k == "\t": self.row = self.row + 1 if self.row < self.FIELDS else 0
        elif k in "\r\n":
            if self.row < self.FIELDS:
                if self.row or self.keep_name(): self.row += 1
            elif self.list and self.keep_name(): self.start(self.list[self.row - self.FIELDS]["id"])
        elif k in "\b\x7f":
            if self.row == 0: self.name = self.name[:-1]
            else: self.text = self.text[:-1]; self.filter(); self.row = min(self.row, self.FIELDS)
        elif len(k) == 1 and k.isprintable():
            if self.row == 0: self.name = (self.name + k)[:16]
            else: self.text = (self.text + k)[:30]; self.filter(); self.row = min(self.row, self.FIELDS)
        self.row = min(self.row, self.FIELDS + max(len(self.list) - 1, 0))
        return True

    def start(self, version):
        sdos.clear()
        try:
            code = play(self.files, version, print)
            self.note = "Minecraft %s ended with code %d" % (version, code) if code else ""
            if code:
                print("Any key: back to the menu")
                sys.stdout.flush()
                sdos.get_key(None)
        except Problem as e: self.note = str(e)

    def run(self):
        print("Asking Mojang for the list of versions...")
        self.note = self.files.load_versions()
        self.filter()
        more = True
        while more:
            self.draw()
            more = self.key(sdos.get_key(None))
            while more and (k := sdos.get_key(0)): more = self.key(k)      # draw once for keys that came together
        sdos.clear()


def main(args):
    def option(name):
        if name not in args: return None
        i = args.index(name)
        if i + 1 >= len(args): raise Problem(name + " needs a value")
        value = args[i + 1]; del args[i:i + 2]
        return value
    folder, name, size, graphics = option("--dir"), option("--name"), option("--size"), option("--graphics")
    files = Files(folder)
    if name:
        if not valid_name(name): raise Problem("a name has 1 to 16 letters, digits or _")
        files.name = name
    if size:
        if len(size.split("x")) != 2 or not all(n.isdigit() and int(n) for n in size.split("x")): raise Problem("a size looks like 640x360")
        files.size = size
    if graphics:
        if graphics.lower() not in GRAPHICS: raise Problem("graphics are opengl or vulkan")
        files.graphics = graphics.lower()
    if not args: Menu(files).run(); return 0
    what, rest = args[0].lower(), args[1:]
    if what == "list":
        note = files.load_versions()
        show = rest.pop(0).lower() if rest and rest[0].lower() in SHOW else "all"
        found = files.select(show, " ".join(rest))
        for v in found: print("%-34s %-10s %s  %s" % (v["id"], v["type"].replace("old_", ""), v["releaseTime"][:10], runs(v)))
        print("%d versions. %s" % (len(found), note))
        return 0
    if what in ("play", "get") and rest:
        files.load_versions()
        version = " ".join(rest)
        if what == "play": return play(files, version, print)
        download(files, version, print)
        return 0
    print(__doc__)
    return 1


if __name__ == "__main__":
    try: sys.exit(main(sys.argv[1:]))
    except Problem as e: sys.exit("MCLAUNCH: %s" % e)
    except KeyboardInterrupt: sys.exit(1)

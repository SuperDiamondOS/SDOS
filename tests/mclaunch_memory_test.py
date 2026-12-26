"""MCLAUNCH.PY: play() with a pretend Java that gets only so much memory."""
import re, types
src = open("/mnt/e/SDCodexOS/src_expansions/mclaunch/static_files/SDOS/PROGRAMS/MCLAUNCH/MCLAUNCH.PY", encoding="utf-8").read(); compile(src, "MCLAUNCH.PY", "exec")
part = lambda name: re.search(r"^def %s\(.*?(?=^\S)" % name, src, re.S | re.M).group(0)
clock = [0.0]; runs = []
def run_test(free, date, setting=512, lasts=100, code_after=0, java=17):
    runs.clear()
    def start(command):
        text = open("/tmp/mclaunch-start.txt").read(); m = int(re.search(r"-Xmx(\d+)m", text).group(1)); runs.append(m)
        if m > free: clock[0] += 1; return types.SimpleNamespace(returncode=1)
        clock[0] += lasts; return types.SimpleNamespace(returncode=code_after)
    g = {"LARGE": "2018-07-01", "LARGER": "2021-06-01", "LWJGL25": "3.4.3", "UNTRIED": "9", "runs": lambda v: 0, "wanted": lambda l: [], "Problem": Exception, "download": None, "os": __import__("os"), "sys": __import__("sys"),
         "time": types.SimpleNamespace(time=lambda: clock[0]), "subprocess": types.SimpleNamespace(run=start), "java_arguments": lambda f, v, m: ["-Xms%dm" % (m // 3), "-Xmx%dm" % m]}
    exec(part("new_java") + part("memory_choices") + part("play"), g); said = []
    files = types.SimpleNamespace(memory=setting, name="Player", find=lambda v: {"id": v, "releaseTime": date}, data=lambda v: {"releaseTime": date, "javaVersion": {"majorVersion": java}, "libraries": [{"name": "org.lwjgl:lwjgl:3.4.3"}]}, installed=lambda v: True, path=lambda n: "/tmp/mclaunch-start.txt")
    return g["play"](files, "x", said.append), list(runs)
assert run_test(800, "2023-06-12") == (0, [700])
assert run_test(650, "2023-06-12") == (0, [700, 600])
assert run_test(550, "2023-06-12") == (0, [700, 600, 512])
assert run_test(100, "2023-06-12") == (1, [700, 600, 512])
assert run_test(800, "2018-10-22") == (0, [600]) and run_test(550, "2020-08-10") == (0, [600, 512])
assert run_test(800, "2015-12-09") == (0, [512]) and run_test(800, "2023-06-12", 1024) == (1, [1024])
assert run_test(800, "2023-06-12", lasts=60, code_after=1) == (1, [700])        # a crash later on: not again
assert run_test(900, "2026-10-01", java=25) == (0, [1000, 850])
print("launcher memory: ok")
"""Generate typed preemption guards without changing the public KernelApi ABI."""
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parents[2]
header = (root / "src/files/SDOS/LIBS/KERNEL.LIB/user_api.h").read_text()
body = header.split("struct KernelApi {", 1)[1].split("};", 1)[0]
body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
body = re.sub(r"//[^\n]*", "", body)
entries = re.findall(r"([^;]+?)\(\*(\w+)\)\((.*?)\);", body, re.S)
output = ["/* Generated from user_api.h by generate_api_gates.py. */"]
names = []
for ret, name, args in entries:
    ret, args = " ".join(ret.split()), " ".join(args.split())
    params = [] if args == "void" else args.split(",")
    params = [re.search(r"(\w+)\s*(?:\[.*?\])?$", p.strip()).group(1) for p in params]
    call = f"g_kernel_api.{name}({', '.join(params)})"
    if name == "lib_open":
        call = "SDOS_OPEN_OWNED(path)"
    elif name == "mem_alloc":
        call = "kernel_api_user_alloc(size)"
    elif name == "mem_realloc":
        call = "kernel_api_user_realloc(pointer, size)"
    waits = name in ("yield", "thread_wait", "ipc_control")
    named = f'"{name}"'
    if name == "desktop_start":
        # WM.BIN asks these in every round. They only read numbers: like desktop_control they do not wait
        # for a storage call of another program, or the screen stands still while a game saves.
        named = '(enabled==DESKTOP_STATUS||enabled==DESKTOP_EXIT_PENDING||enabled==DESKTOP_CLIENTS)?"desktop_control":"desktop_start"'
    output += [f"static {ret} api_gate_{name}({args}) {{", f'    task_kernel_enter_named({named});']
    if waits:
        output += ["    task_termination_point(1);"]
    output += [f"    {call};" if ret == "void" else f"    {ret} result = {call};"]
    if waits:
        output += ["    task_termination_point(0);"]
    output += ["    task_kernel_leave();"]
    if ret != "void":
        output += ["    return result;"]
    output += ["}"]
    names += [name]
if len(entries) != body.count(";"):
    raise SystemExit("Unsupported KernelApi declaration; no unguarded entries allowed")
output.insert(1, '#ifdef SDOS_ARM32\n#define SDOS_OPEN_OWNED(path) kernel_api_lib_checked(path, g_kernel_api.lib_open(path))\n#else\n#define SDOS_OPEN_OWNED(path) kernel_api_lib_checked(path, kernel_api_lib_open_owned(path, task_current()))\n#endif')
output += ['#ifdef SDOS_ARM32', 'static struct KernelApi g_user_api;', 'static void init_api_gates(void) {',
           '    static int initialized; if(initialized)return; initialized=1;', '    g_user_api=g_kernel_api;']
output += [f'    if(g_kernel_api.{name})g_user_api.{name}=api_gate_{name};' for name in names]
output += ['}', '#else', "static const struct KernelApi g_user_api = {"]
output += [f"    .{name} = api_gate_{name}," for name in names]
output += ["};", '#endif', '#undef SDOS_OPEN_OWNED', ""]
path = pathlib.Path(sys.argv[1])
path.parent.mkdir(parents=True, exist_ok=True)
text = "\n".join(output)
if not path.exists() or path.read_text() != text:
    path.write_text(text)

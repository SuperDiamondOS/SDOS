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
output += [f'#include "{h}"' for h in ("users.h", "net_dispatch.h", "wifi_session.h", "wifi_hotspot.h", "desktop_api.h", "screen_capture.h", "sound_capture.h", "monitor_api.h")]
names = []
# Rights (users_api.h): (when it is needed, which, what the program gets without it). Here and not in
# the functions, so that it is the same for all processors and never stops the kernel itself.
NETWORK, SERVER = "USER_RIGHT_NETWORK", "USER_RIGHT_SERVER"
RIGHTS = {
    "net_resolve_host": [("1", NETWORK, "NET_TRANSPORT_PERMISSION")],
    "net_ping_host": [("1", NETWORK, "NET_TRANSPORT_PERMISSION")],
    "net_http_get": [("1", NETWORK, "NET_TRANSPORT_PERMISSION")],
    "net_tcp_connect": [("1", NETWORK, "NET_TRANSPORT_PERMISSION")],
    "net_tcp_send": [("1", NETWORK, "NET_TRANSPORT_PERMISSION")],
    "net_tcp_recv": [("1", NETWORK, "NET_TRANSPORT_PERMISSION")],
    "net_send_test": [("1", NETWORK, "-1")],
    "net_transport": [("operation!=NET_TCP_CLOSE&&operation!=NET_UDP_CLOSE&&operation!=NET_DNS_GET", NETWORK, "NET_TRANSPORT_PERMISSION"),
                      ("operation==NET_TCP_LISTEN", SERVER, "NET_TRANSPORT_PERMISSION")],
    "wifi_control": [("operation!=WIFI_CONTROL_STATUS", "USER_RIGHT_WIFI", "WIFI_HOTSPOT_PERMISSION")],
    "audio_open": [("1", "USER_RIGHT_AUDIO", "-1")],
    "audio_set_active": [("1", "USER_RIGHT_AUDIO", "-1")],
    "desktop_control": [("operation==DESK_CAPTURE||operation==DESK_SOUND", "USER_RIGHT_SCREEN", "-1"),
                        ("operation==DESK_VOLUME&&data&&size==sizeof(int)&&*(int*)data>=0", "USER_RIGHT_AUDIO", "-1")],
    "usb_control": [("1", "USER_RIGHT_USB", "-1")],
    "power_reboot": [("1", "USER_RIGHT_POWER", None)], "power_shutdown": [("1", "USER_RIGHT_POWER", None)],
    "power_suspend": [("1", "USER_RIGHT_POWER", None)], "power_hibernate": [("1", "USER_RIGHT_POWER", None)],
    "power_semireboot": [("1", "USER_RIGHT_POWER", "-1")],
    "font_set_data": [("1", "USER_RIGHT_DISPLAY", "-1")],
    "rtc_set_time": [("1", "USER_RIGHT_CLOCK", "-1")],
    "display_set_active": [("1", "USER_RIGHT_DISPLAY", "-1")], "gpu_set_active": [("1", "USER_RIGHT_DISPLAY", "-1")],
    "monitor_control": [("operation==MONITOR_CONFIGURE||operation==MONITOR_RESET||operation==MONITOR_LAYOUT_SET", "USER_RIGHT_DISPLAY", "-1")],
}
unknown = set(RIGHTS) - {name for _, name, _ in entries}
if unknown:
    raise SystemExit("Rights for unknown API entries: " + ", ".join(sorted(unknown)))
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
    elif name == "mem_free":
        call = f"kernel_api_user_free({params[0]})"
    elif name == "lib_close":
        call = f"SDOS_CLOSE_OWNED({params[0]})"
    waits = name in ("yield", "thread_wait", "ipc_control")
    named = f'"{name}"'
    if name == "desktop_start":
        # WM.BIN asks these in every round. They only read numbers: like desktop_control they do not wait
        # for a storage call of another program, or the screen stands still while a game saves.
        named = '(enabled==DESKTOP_STATUS||enabled==DESKTOP_EXIT_PENDING||enabled==DESKTOP_CLIENTS)?"desktop_control":"desktop_start"'
    output += [f"static {ret} api_gate_{name}({args}) {{", f'    task_kernel_enter_named({named});']
    if waits:
        output += ["    task_termination_point(1);"]
    if ret != "void":
        output += [f"    {ret} result;"]
    for when, right, error in RIGHTS.get(name, []):
        output += [f"    if(({when})&&users_refused({right})) " + ('g_kernel_api.print("Not allowed.\\n");' if ret == "void" else f"result = {error};"), "    else"]
    output += [f"    {call};" if ret == "void" else f"    result = {call};"]
    if name == "proc_list":     # what others typed, and for some also what they run, is not for everybody
        output += [f"    if(result>0&&{params[1]}&&users_hide_process) users_hide_process({params[1]}, users_refused(USER_RIGHT_PROCESSES));"]
    if waits:
        output += ["    task_termination_point(0);"]
    output += ["    task_kernel_leave();"]
    if ret != "void":
        output += ["    return result;"]
    output += ["}"]
    names += [name]
if len(entries) != body.count(";"):
    raise SystemExit("Unsupported KernelApi declaration; no unguarded entries allowed")
output.insert(1, '#ifdef SDOS_ARM32\n#define SDOS_OPEN_OWNED(path) kernel_api_lib_checked(path, g_kernel_api.lib_open(path))\n#define SDOS_CLOSE_OWNED(h) g_kernel_api.lib_close(h)\n#else\n#define SDOS_OPEN_OWNED(path) kernel_api_lib_checked(path, kernel_api_lib_open_owned(path, kernel_api_process_task(task_current())))\n/* Not the libraries of drivers and other programs. */\n#define SDOS_CLOSE_OWNED(h) (kernel_api_lib_owner(h)==kernel_api_process_task(task_current())?g_kernel_api.lib_close(h):-1)\n#endif')
output += ['#ifdef SDOS_ARM32', 'static struct KernelApi g_user_api;', 'static void init_api_gates(void) {',
           '    static int initialized; if(initialized)return; initialized=1;', '    g_user_api=g_kernel_api;']
output += [f'    if(g_kernel_api.{name})g_user_api.{name}=api_gate_{name};' for name in names]
output += ['}', '#else', "static const struct KernelApi g_user_api = {"]
output += [f"    .{name} = api_gate_{name}," for name in names]
output += ["};", '#endif', '#undef SDOS_OPEN_OWNED', '#undef SDOS_CLOSE_OWNED', ""]
path = pathlib.Path(sys.argv[1])
path.parent.mkdir(parents=True, exist_ok=True)
text = "\n".join(output)
if not path.exists() or path.read_text() != text:
    path.write_text(text)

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
output += [f'#include "{h}"' for h in ("users.h", "net_dispatch.h", "wifi_session.h", "wifi_hotspot.h", "desktop_api.h", "screen_capture.h", "sound_capture.h", "monitor_api.h", "user_requests.h")]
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
# Addresses that ring 3 programs pass (user_requests.h). By type: "const char*" is a text; "struct X*",
# "usize*" and "u32*" lead to one such value, to be written unless const. Everything else is here: how
# many bytes, or None if the kernel does not use the memory there or the function checks by itself.
SIZES = {
    ("fs_read_file", "data"): "max_size", ("fs_write_file", "data"): "size", ("fs_append_file", "data"): "size",
    ("fs_read_area", "data"): "length", ("fs_write_area", "data"): "size", ("fs_readlink", "target"): "capacity",
    ("net_ping_host", "out_ttl"): "1", ("net_http_get", "out_data"): "out_size", ("term_exec_capture", "out_data"): "out_size",
    ("net_tcp_send", "data"): "len", ("net_tcp_recv", "data"): "max_len", ("video_blit_320x200", "frame_buffer"): "64000U",
    ("font_set_data", "data"): "size", ("audio_write", "pcm"): "user_audio_bytes(frame_count)",
    ("wifi_control", "status"): "status_size", ("keyboard_get_state", "held"): "size",
    ("window_present", "pixels"): "desktop_present_size(stride)", ("console_read", "cells"): "user_times(count,2U)",
    ("system_usage", "out"): "size", ("proc_usage", "out"): "size", ("monitor_control", "data"): "size",
    ("desktop_control", "data"): "size", ("user_control", "request"): "user_account_request(operation)",
    ("user_control", "out"): "size", ("net_transport", "request"): "size", ("storage_control", "request"): "size",
    ("usb_control", "request"): "size", ("pty_control", "request"): "size", ("driver_control", "request"): "size",
    ("env_control", "request"): "size", ("ipc_control", "message"): "size", ("cwd_get", "out"): "size",
    ("mem_realloc", "pointer"): None, ("mem_free", "pointer"): None, ("thread_create", "arg"): None,
    ("thread_set_tls", "base"): None, ("thread_wake", "word"): None, ("mem_protect", "address"): None,
    ("mem_release", "address"): None, ("mem_alias", "address"): None, ("mem_alias", "memory"): None,
    ("mem_give", "memory"): None, ("mem_present", "address"): None,
}
SPECIAL = {
    ("video_blit_rect", "frame_buffer"): "user_blit(frame_buffer,source_stride,x,y,w,h)",
    ("video_blit_frame", "frame_buffer"): "user_blit(frame_buffer,source_stride,0,0,g_video_width,g_video_height)",
    ("wifi_control", "request"): "user_wifi_request(operation,request)",
    ("thread_wait", "word"): "(!word||ring3_user_range((const void*)word,4U,RING3_READ|RING3_SHORT))",
}
# May be 0, and the function knows it. Texts and other memory that is only read may always be 0.
OPTIONAL = {
    ("fs_read_file", "out_size"), ("fs_read_area", "out_read"), ("net_ping_host", "out_rtt_ms"), ("net_ping_host", "out_ip"),
    ("net_ping_host", "out_ttl"), ("net_tcp_recv", "out_len"), ("font_get_data", "out_size"), ("keyboard_get_state", "modifiers"),
    ("wifi_control", "status"), ("desktop_control", "data"), ("user_control", "out"), ("monitor_control", "data"),
    ("net_transport", "request"), ("storage_control", "request"), ("usb_control", "request"), ("pty_control", "request"),
    ("driver_control", "request"), ("env_control", "request"), ("ipc_control", "message"),
}
# Requests that lead to more addresses.
REQUESTS = {"storage_control", "net_transport", "pty_control", "usb_control", "desktop_control"}
# These answer 1 for yes, so that -1 would be a yes too.
YES_OR_NO = {"fs_is_dir", "fs_is_file", "fs_list_dir", "fs_get_mount_info", "proc_list", "textdisp_get_info"}
used = set()
def address_checks(name, args):
    checks = []
    for p in [] if args == "void" else args.split(","):
        kind, param, array = re.match(r"(.*?)(\w+)\s*(\[.*?\])?$", p.strip()).groups()
        kind, key = kind.replace(" *", "*").strip(), (name, param)
        if not kind.endswith("*") and not array:
            continue
        used.add(key)
        if key in SPECIAL:
            checks.append(SPECIAL[key])
            continue
        if kind == "const char*":
            checks.append(f"ring3_user_string({param})")
            continue
        if key in SIZES:
            size = SIZES[key]
            if size is None:
                continue
        elif array:
            size = array.strip("[]")
        elif re.fullmatch(r"(const )?(struct \w+|usize|u32)\*", kind):
            size = f"sizeof(*{param})"
        else:
            raise SystemExit(f"{name}: how much memory does {param} ({kind}) lead to? See SIZES.")
        read = kind.startswith("const")
        check = f"ring3_user_range({param},{size},{'RING3_READ' if read else 'RING3_WRITE'})"
        checks.append(f"(!{param}||{check})" if read or key in OPTIONAL else check)
    return "&&".join(checks)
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
    elif name in REQUESTS:
        call = f"user ? RING3_REQUEST({name}, {', '.join(params)}) : {call}"
    checks = address_checks(name, args)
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
    if checks:
        # Counts and sizes: nothing. Void functions say nothing, and do nothing.
        wrong = "(void)0;" if ret == "void" else "result = 0;" if ret.endswith("*") or ret in ("usize", "u32", "u8", "char") or name in YES_OR_NO else "result = -1;"
        output += ["    int user = RING3_CALL();",
                   f'    if(user&&!RING3_ALLOWED("{name}", {checks})) {wrong}', "    else"]
    for when, right, error in RIGHTS.get(name, []):
        output += [f"    if(({when})&&users_refused({right})) " + ('g_kernel_api.print("Not allowed.\\n");' if ret == "void" else f"result = {error};"), "    else"]
    output += [f"    {call};" if ret == "void" else f"    result = {call};"]
    if name == "proc_list":     # what others typed, and for some also what they run, is not for everybody
        output += [f"    if(result>0&&{params[1]}&&users_hide_process) users_hide_process({params[1]}, users_refused(USER_RIGHT_PROCESSES));"]
    if waits:
        output += ["    task_termination_point(0);"]
    if checks:
        output += ["    if(user) RING3_DONE();"]
    output += ["    task_kernel_leave();"]
    if ret != "void":
        output += ["    return result;"]
    output += ["}"]
    names += [name]
known = set(SIZES) | set(SPECIAL) | OPTIONAL
if known - used:
    raise SystemExit("Unknown API parameters: " + ", ".join(".".join(k) for k in sorted(known - used)))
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

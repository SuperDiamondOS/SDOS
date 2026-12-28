#!/bin/bash
# mkroot.sh OUT [CLIENT]: makes the folder that STEAM uses in SDOS (steam, its Linux libraries, SDOS's helpers).
#   OUT      a new folder, about 700 MB
#   CLIENT   Valve's client from get_client.py (default: ~/.cache/sdos-steam/client)
# On Debian x86_64 (also in WSL) with gcc, binutils and python3. For the OpenGL headers, either build the
# expansion lwjgl once or install libgl-dev (or set GL_HEADERS to the folder that has GL/gl.h).
set -eu
R=$(realpath -m "${1:?usage: mkroot.sh OUT [CLIENT]}"); C=$(realpath "${2:-$HOME/.cache/sdos-steam/client}")
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd); lx=$here/../../linux/vendor/linux; fonts=$here/../../openjdk/vendor/openjdk/build/sdos/fonts
[ ! -e "$R" ] || { echo "$R exists already"; exit 1; }
F=$(echo "$C"/steamrt64/pv-runtime/steam-runtime-steamrt/steamrt3c_platform_*/files); S=$F/lib/x86_64-linux-gnu
[ -d "$S" ] || { echo "no Steam client with its runtime in $C (get_client.py)"; exit 1; }
G=${GL_HEADERS:-}; for d in "$HOME/.cache/sdos-lwjgl/gl/usr/include" /usr/include; do [ -n "$G" ] || { [ -f "$d/GL/gl.h" ] && G=$d; } || :; done
[ -n "$G" ] || { echo "GL/gl.h is missing: apt install libgl-dev"; exit 1; }
L=$R/lib/x86_64-linux-gnu; T=$R/steam/steamrt64
mkdir -p "$L" "$T/locales" "$R"/{lib64,bin,root/.steam/sdk64,tmp,run/user/0,run/pressure-vessel,steam/logs,etc/fonts,etc/ssl/certs,usr/bin,usr/lib/sdos/glibc,usr/share/fonts,usr/share/X11/locale}

echo "libraries"
# Valve's runtime comes without its symbolic links: files are found by the name that is stored in them
declare -A at have; while read -r name file; do at[$name]=$file; done < <(for f in "$S"/lib*.so* "$S"/ld-*.so* "$S"/nss/*.so "$S"/pulseaudio/*.so; do
    [ -f "$f" ] || continue; n=$(objdump -p "$f" 2>/dev/null | awk '/SONAME/{print $2}'); [ -z "$n" ] || echo "$n $f"; done)
# what the programs of Steam name in their text, too: they load it later
named=$(for f in libcef.so steamui.so steamclient.so steamwebhelper steam chromehtml.so vgui2_s.so libSDL3.so.0 libvideo.so; do strings -n 6 "$C/steamrt64/$f"; done | grep -E '^lib[A-Za-z0-9_+.-]+\.so(\.[0-9.]+)?$' | sort -u |
    grep -vE '^lib(GL|EGL|vulkan|OpenGL|gbm|drm|jack|pipewire|systemd|openvr|VkLayer)' || :)
todo=(steam steamwebhelper steamui.so steamclient.so vgui2_s.so chromehtml.so filesystem_stdio.so friendsui.so libvideo.so steamservice.so crashhandler.so libaudio.so gameoverlayrenderer.so libSDL3.so.0 libSDL3_ttf.so.0
    libEGL.so libGLESv2.so libvk_swiftshader.so libudev.so.1 libnm.so.0 libpulse.so.0 libasound.so.2 libopenal.so.1 libstdc++.so.6 libvulkan.so.1
    libsoftokn3.so libfreeblpriv3.so libfreebl3.so libnssckbi.so libssl3.so libnss_files.so.2 libnss_dns.so.2 libnss_compat.so.2 libresolv.so.2 libanl.so.1 libutil.so.1 libnsl.so.1 libcrypt.so.1 libthread_db.so.1 libBrokenLocale.so.1
    libXcursor.so.1 libXss.so.1 libXi.so.6 libXfixes.so.3 libXrandr.so.2 libXrender.so.1 libXext.so.6 libXinerama.so.1 libXtst.so.6 libXxf86vm.so.1 libXpm.so.4 libxkbcommon-x11.so.0 libxcb-xkb.so.1 libxcb-icccm.so.4 libxcb-util.so.1)
for n in $named; do if [ -f "$C/steamrt64/$n" ] || [ -n "${at[$n]:-}" ]; then todo+=("$n"); fi; done
for p in "$F"/bin/{bash,dirname,uname,env,dash} "$F/bin/steam-runtime-supervisor"; do todo+=($(objdump -p "$p" | awk '/NEEDED/{print $2}')); done
while [ ${#todo[@]} -gt 0 ]; do
    n=${todo[0]}; todo=("${todo[@]:1}"); [ -z "${have[$n]:-}" ] || continue; have[$n]=1
    case $n in ld-linux*|libGL.so.1|libGLX.so.0|libGLdispatch.so.0) continue;; esac
    if [ -f "$C/steamrt64/$n" ]; then p=$C/steamrt64/$n; cp "$p" "$T/"; else p=${at[$n]:-}; [ -n "$p" ] || { echo "  not in the runtime: $n"; continue; }; cp "$p" "$L/$n"; fi
    todo+=($(objdump -p "$p" | awk '/NEEDED/{print $2}'))
done
# games do not see Steam's own copies of these
for n in libSDL3.so.0 libdecor-0.so.0 libogg.so.0 libvorbis.so.0 libvorbisenc.so.2 libnsl.so.2; do [ -z "${at[$n]:-}" ] || cp "${at[$n]}" "$L/$n"; done
cp "${at[ld-linux-x86-64.so.2]}" "$R/lib64/ld-linux-x86-64.so.2"; cp "${at[ld-linux-x86-64.so.2]}" "$L/ld-linux-x86-64.so.2"

echo "Steam"
cp "$C"/steamrt64/{*.pak,icudtl.dat,vk_swiftshader_icd.json,fossilize_replay,steam-launch-wrapper} "$T/"; cp "$C/steamrt64/locales/en-US.pak" "$T/locales/"
mkdir -p "$R"/steam/{ubuntu12_32,ubuntu12_64} "$T/pv-runtime/steam-runtime-steamrt/bin"
cp "$C/steamrt64/steam-launch-wrapper" "$R/steam/ubuntu12_32/"; cp "$C/ubuntu12_64/fossilize_replay" "$R/steam/ubuntu12_64/"; cp "$F/bin/steam-runtime-supervisor" "$T/pv-runtime/steam-runtime-steamrt/bin/"
for d in public resource steamui friends clientui graphics steam bin; do cp -r "$C/$d" "$R/steam/"; done
# English only, and nothing for other systems
find "$R/steam" -type f \( -name '*.txt' -o -name '*-json.js' -o -name '*.json' \) | grep -E '_(arabic|brazilian|bulgarian|czech|danish|dutch|finnish|french|german|greek|hungarian|indonesian|italian|japanese|koreana|latam|malay|norwegian|polish|portuguese|romanian|russian|schinese|sc_schinese|spanish|swedish|tchinese|thai|turkish|ukrainian|vietnamese)[-.]' | tr '\n' '\0' | xargs -0 -r rm -f
find "$R/steam" -type f \( -name '*.exe' -o -name '*.dll' \) -delete
cp "$C"/linux64/{steamclient.so,crashhandler.so} "$R/root/.steam/sdk64/" 2>/dev/null || cp "$C"/steamrt64/{steamclient.so,crashhandler.so} "$R/root/.steam/sdk64/"
cat > "$T/steamwebhelper.sh" <<'EOF'
#!/bin/bash
set -eu
cd "$(dirname "$0")"
# libnm is loaded before there are threads: from a slow drive, its start and that of GTK wait for each other forever
export LD_PRELOAD="/lib/x86_64-linux-gnu/libnm.so.0 /lib/x86_64-linux-gnu/libmallinfo.so"
export VK_ICD_FILENAMES=/steam/steamrt64/vk_swiftshader_icd.json VK_DRIVER_FILES=/steam/steamrt64/vk_swiftshader_icd.json
# no exec: Steam ignores connections of its own direct children
./steamwebhelper --no-sandbox --disable-gpu --disable-gpu-compositing --no-zygote --single-process \
  --enable-low-end-device-mode --disable-smooth-scrolling --force-prefers-reduced-motion --wm-window-animations-disabled --animation-duration-scale=0 "$@"
EOF
echo keep > "$R/steam/logs/.keep"

echo "system files"
cp "$F"/bin/{bash,dirname,uname,env} "$R/usr/bin/"; cp "$F/bin/bash" "$R/bin/bash"; cp "$F/bin/dash" "$R/bin/sh"
cp -rL "$F/etc/fonts" "$R/etc/" 2>/dev/null || :
printf '<?xml version="1.0"?>\n<!DOCTYPE fontconfig SYSTEM "fonts.dtd">\n<fontconfig><dir>/usr/share/fonts</dir><cachedir>/tmp/fc</cachedir></fontconfig>\n' | tee "$R/etc/fonts.conf" > "$R/etc/fonts/fonts.conf"
find "$F/share/fonts" -type f -name 'DejaVu*.ttf' 2>/dev/null | head -8 | tr '\n' '\0' | xargs -0 -r cp -t "$R/usr/share/fonts"
[ -n "$(ls "$R/usr/share/fonts")" ] || cp "$fonts"/DejaVu*.ttf "$R/usr/share/fonts/"
printf 'root:x:0:0:root:/root:/bin/sh\n' > "$R/etc/passwd"; printf 'root:x:0:\n' > "$R/etc/group"; printf 'passwd: files\ngroup: files\nhosts: files dns\n' > "$R/etc/nsswitch.conf"
o=$(find "$F" -name 'os-release*' -type f | head -1); mkdir -p "$R/usr/lib"; cp "$o" "$R/etc/os-release"; cp "$o" "$R/usr/lib/os-release"
c=$F/etc/ssl/certs/ca-certificates.crt; [ -f "$c" ] || c=/etc/ssl/certs/ca-certificates.crt; cp -L "$c" "$R/etc/ssl/certs/ca-certificates.crt"
for f in C en_US.UTF-8 compose.dir locale.alias locale.dir; do cp -r "/usr/share/X11/locale/$f" "$R/usr/share/X11/locale/" 2>/dev/null || echo "  no /usr/share/X11/locale/$f here (package libx11-data)"; done
# games such as those made with Unity need a newer C library than Valve's runtime has: the one of this system
for l in ld-linux-x86-64.so.2 libc.so.6 libm.so.6 libpthread.so.0 libdl.so.2 librt.so.1 libanl.so.1 libresolv.so.2 libutil.so.1; do cp -L "/lib/x86_64-linux-gnu/$l" "$R/usr/lib/sdos/glibc/$l"; done

echo "SDOS's own parts"
# Steam's windows only copy pictures (libgl); games get all of OpenGL
sh "$lx/libgl/build.sh" "$L/libGL.so.1"; sh "$lx/gl/build.sh" "$R/usr/lib/sdos/libGL.so.1" "$L/libX11.so.6" "$G"
sh "$lx/lsof/build.sh" "$R/usr/bin/lsof"; sh "$lx/mallinfo/build.sh" "$L/libmallinfo.so"; sh "$lx/sound/build.sh" "$R" "$L/libasound.so.2"; sh "$lx/steam/unity.sh" "$R/usr/lib/sdos/unity-player"
gcc -O2 -Wall -Wextra -o "$T/reaper" "$lx/steam/reaper.c"; cp "$T/reaper" "$R/steam/ubuntu12_32/reaper"
find "$R" -type l | while read -r l; do t=$(realpath "$l") && [ -f "$t" ] && { rm "$l"; cp "$t" "$l"; } || rm -f "$l"; done      # FAT has none
du -sh "$R"; echo "done: python3 $here/serve.py $R, then in SDOS: STEAM INSTALL http://THIS-PC:8000"

# Steam for SDOS (unofficial)

Adds the command `STEAM`, which starts Valve's Linux client with `LINUX.BIN` (expansion `linux`) and
looks after the folder it lives in. x86_64 only. Not made, supported or approved by Valve.

```sh
EXPANSIONS='linux;steam_UNOFFICIAL' ARCH=x86_64 ./build.sh
```

This expansion contains nothing of Valve's. You fetch the client from Valve's server on your PC
(Debian, also in WSL) and send it to SDOS over your own network:

```sh
python3 tools/get_client.py                  # about 1 GB to ~/.cache/sdos-steam
bash tools/mkroot.sh ~/steam-root            # Steam, its libraries and SDOS's helpers, about 850 MB
python3 tools/serve.py ~/steam-root          # offers it on port 8000 until you stop it
```

In SDOS, on a volume with 2 GB free:

```
STEAM ROOT /mnt/NAME/STEAM
STEAM INSTALL http://YOUR-PC:8000
STEAM
```

| Command | |
| --- | --- |
| `STEAM [OPTIONS]` | starts Steam; options go to Steam. Closing its window ends it (`LINUX -q`) |
| `STEAM ROOT [FOLDER]` | shows or sets the folder; kept in `/SDOS/env/51-STEAM-ROOT.envscr` |
| `STEAM CHECK` | lists important files that are missing |
| `STEAM DRIVES` | offers every volume in Steam's install window |
| `STEAM INSTALL URL` | fetches what is missing or different; run it again to continue |

Without `STEAM_ROOT`, the first folder `STEAM` on a volume is used.

## As an app

`./build.sh` in this folder also makes `dist/x86_64/expansions/steam_UNOFFICIAL/STEAMAPP.ZIP` for SDOSAppBox. SDOS
needs `LINUX.BIN` of the expansion `linux`, too.

```
APPBOX INSTALL /mnt/NAME/STEAMAPP.ZIP
```

The app asks for `INTERNET`, `ACCESS_ALL_FILES` and `AUDIO`, and then where Steam should go. That needs 2 GB free. The
choices are the data folder of the app (`~/sdosappboxappdata/org.sdos.steam/STEAM`, the default if it has room), folders that
have Steam already, other drives with room, or a folder that you type. If Steam is not there yet, it asks for the
address of your PC and gets the client, as above. `folder.txt` in the data folder says where Steam is. To choose again:

```
APPBOX RUN org.sdos.steam FOLDER
```

`APPBOX REMOVE org.sdos.steam` leaves the data folder and Steam's folder.

**Icons.** The app's icon on the desktop is a drawn one until Steam is there; then the app uses the picture that comes with
Valve's client on your drive. Every completely installed game gets an icon of its own, which starts it with
`-applaunch`. The icons follow what you install and remove while Steam runs. If Steam is open already, a click on its icon brings
its window to the front, and a click on a game hands that game to it.

Without `ACCESS_ALL_FILES` Steam only has its own folder. As an app it cannot change SDOS or read its passwords.

**Drives.** Steam only offers folders from its own list when it installs a game. Each start of `STEAM`
adds a folder `SteamLibrary` on every volume that can be written and has 256 MB or more, and enters it in that list. `/` is the
volume with the Steam folder, `/mnt/host` the system volume of SDOS, `/mnt/host/mnt/NAME` any other.

**PATH.** `/SDOS/env/50-STEAM.envscr` adds `/SDOS/PROGRAMS/STEAM` to it.

Do not hand on a folder in which you have signed in: it contains your login.

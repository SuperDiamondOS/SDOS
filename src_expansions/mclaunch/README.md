# Minecraft launcher for SDOS

A menu with every version on Mojang's servers (release, snapshot, beta, alpha), a player
name and offline start. Written in Python on minecraft-launcher-lib.

```sh
EXPANSIONS='cpython;openjdk;lwjgl;mclaunch' ARCH=x86_64 ./build.sh
ARCH=x86_64 SDOS_FS_SIZE_MB=512 ./package.sh --mbr-img
```

In SDOS:

```
MCLAUNCH                                     menu
MCLAUNCH list [release|snapshot|beta|alpha|installed] [TEXT]
MCLAUNCH get VERSION                         download only
MCLAUNCH play VERSION [--name NAME] [--size WxH]
```

Game files go to the folder `MC` of a mounted partition (`/mnt/*/MC`) if there is one, else to
`MC` in the home folder; `--dir FOLDER` chooses another. They are downloaded from Mojang when a
version is first played and are not part of SDOS. Each version has its own worlds
(`play/VERSION`); all versions before 1.6 share `play/pre-1.6`.

Esc stops a download; the next `get` or `play` continues it.

What runs: versions up to 1.21.11. a1.2.6, b1.7.3, 1.5.2, 1.7.10, 1.8.9, 1.12.2, 1.13.2,
1.16.5, 1.20.1, 1.21.5 and 1.21.11 were tried on a Lenovo G510. Versions from snapshot 17w43a on use LWJGL 3. From snapshot
21w10a (1.17) on Minecraft needs OpenGL 3.2 or 3.3: SDOS has the parts it uses. Expect few pictures per
second there. From 26.1 on Minecraft wants Java 25 (`JAVA25`, a second Java in SDOS). Versions before 1.6 were
applets: `McStart` (`vendor/minecraft-launcher-lib/build/java`) starts them without AWT.

Before 1.14 all music plays in one thread of the game's sound library, and that thread could end
for good when a world was opened. `McSound` corrects its loop while the game is loaded.

A new game folder starts with a short view distance and "Fast" graphics; the game's video
settings change both. F11 changes between the window and the full screen.

Without a Microsoft account there are single-player worlds and servers in offline mode only.

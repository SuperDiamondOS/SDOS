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

What runs: versions up to 1.12.2, which use LWJGL 2. From snapshot 17w43a on Minecraft needs
LWJGL 3, which SDOS does not have; the menu lists those versions and says so. Versions before
1.6 were applets: `McStart` (`vendor/minecraft-launcher-lib/build/java`) starts them without AWT.

Without a Microsoft account there are single-player worlds and servers in offline mode only.

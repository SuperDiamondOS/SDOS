STEAM (unofficial, not made or supported by Valve)

STEAM                  start Steam; closing its window ends it
STEAM ROOT [FOLDER]    show or set the folder with Steam
STEAM CHECK            what is missing in it
STEAM DRIVES           offer all volumes in Steam's install window
STEAM INSTALL URL      get Steam's files from your PC

Steam itself does not come with SDOS. On a PC with Debian (or WSL), in the
folder src_expansions/steam_UNOFFICIAL of the SDOS sources:

  python3 tools/get_client.py
  bash tools/mkroot.sh ~/steam-root
  python3 tools/serve.py ~/steam-root

Then here, on a volume with 2 GB free:

  STEAM ROOT /mnt/NAME/STEAM
  STEAM INSTALL http://YOUR-PC:8000
  STEAM

As an app (STEAMAPP.ZIP) it asks where Steam should go, and every installed
game gets an icon on the desktop. To choose the folder again:

  APPBOX RUN org.sdos.steam FOLDER

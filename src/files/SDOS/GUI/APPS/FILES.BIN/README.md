# GUI FILES

- Click a row to select; double-click its name/icon to open. Enter and Open also open the focused item.
- Check boxes or Space toggle individual selections. Ctrl+A selects all. Right-click preserves an existing multi-selection and offers Open, Copy, Paste, Select all, and Clear selection.
- Ctrl+C copies references, never file contents. Ctrl+V streams the selected files/directories into the current directory. Existing destinations are never replaced. Arrow keys move through the directory; the listing grows dynamically rather than stopping at 64 entries.
- The shared per-user clipboard has an unchanged 1024-byte payload. A large path selection is rejected without replacing the previous clipboard; it is never silently truncated. One reference remains compatible with old FILE clients; multiple references use CLIPBOARD_FILES.
- Files stream in 64 KiB chunks. There is no 64 MiB limit; FAT32's per-file maximum remains 4 GiB minus 1 byte. The GUI yields and updates progress/cursor between chunks. Escape or Cancel stops a copy.
- The copy popup first counts the selected tree, then shows total percentage, bytes, file/folder counts, current filename and an estimated time remaining. It repaints only the popup while copying in a managed window. Out-of-space and other failures open a dismissible error panel.
- Columns (or C) configures Name, Size, Type, Created, Modified and Attributes. Toggle/reorder them, drag header separators to resize, and use the horizontal scrollbar or Left/Right for wide tables. Settings persist per user in `~/.AppData/SDOS/settings/files-columns.ini`.
- Drives (or D) lists mounted volumes automatically. Wide windows also show the list in a sidebar. Used/free capacity bars turn red below 10% free. Counting is incremental; unknown, unavailable and read-only media are not mistaken for full disks.
- Directories are traversed without following leaf symlinks. Kernel canonical paths prevent self/descendant copies through mount, home, symlink, or short-name aliases. Canonicalization and all file operations keep normal caller permissions.
- Creation/modification/access timestamps and read-only/hidden/system/archive attributes are restored when supplied by the source filesystem. Missing metadata or failed updates produce a warning, not a preservation claim. Directory metadata is restored after children.
- A batch stops on its first failed item; earlier completed items remain. Interrupted/cancelled/failed copies can leave a clearly named SDCP*.TMP staging item. These are intentionally not recursively deleted: another process or replacement media could have changed their contents. Review and remove partial items manually when safe.
- The window reacquires resized surfaces during copy progress. Directory listings distinguish end-of-directory from errors using STORAGE_FS_READ_DIR; legacy boolean listing is only a browsing compatibility fallback.

Current filesystem API limitation: staging file creation is not yet exclusive.
Final commits use no-clobber rename, but another writer racing the temporary
name could win between the existence check and fs_write_file. An atomic
create-if-absent kernel operation is needed to close that last race.

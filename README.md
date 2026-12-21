# Switch Launcher

By Zumoly.

For an upgrade, copy SwitchLauncher.nro over /switch/SwitchFolders/SwitchFolders.nro on the SD card to keep the existing forwarder target. On a fresh installation, you can use /switch/SwitchLauncher/SwitchLauncher.nro and configure your forwarder for that path. The NRO has the new icon and author. Regenerate the HOME forwarder with the included icon.jpg if you also want its HOME tile to change.

The upper-right header shows free and total space for the SD card and the NAND user partition.

The launcher keeps its installed-title cache and your library in /config/switch-launcher. Existing installations move the entire /config/switch-folders directory on first launch, carrying folders, preferences, and custom icons forward. The first launch after updating classifies cached titles in the background. Forwarder filtering uses common title ID patterns and matching names from NROs under /switch. Custom titles can need a manual correction.

## Controls

- In the library, press Y to add. In the picker, press X to cycle Both, Homebrew forwarders and Installed games. A green check marks titles already in the current folder. A adds an unchecked title. Y changes how the selected title is classified.
- In the library, press L3 to rearrange shortcuts. Use the D-pad to move the selected tile or the page buttons to move by a page. L3, A or B finishes. All has its own shortcut order.
- By default, L/R change app pages and ZL/ZR change folders. Plus creates folders and Minus opens options. Choose Controller layout in Options to swap those pairs or swap X and L3 for moving and arranging shortcuts. The picker keeps X for filters.
- In the library, A launches, X moves a shortcut to another folder, and R3 opens a confirmation before removing a shortcut. Options also offers eleven color themes and folder management. Up to three favorite folders stay next to All.

## Game Database

- Refresh Games List rereads names, icons and types for installed titles.
- Check for New Installs checks installed title IDs and fetches details for new entries.
- Auto Check controls the startup install check and starts On. Either manual action works when Auto Check is Off. Folder assignments, custom title types and shortcut order are saved independently of the database.

## Audio

Choose Audio in Options. Music and sound effects have independent switches. Select Built-in only, Custom only, or Mixed. Mixed alternates built-in and custom tracks when both are available. Music and effects start enabled with the built-in playlist selected.

Put custom MP3, Ogg Vorbis (.ogg), or PCM WAV files directly in /switch/SwitchLauncher/music on the SD card. Mono and stereo are supported. WAV can be 8-, 16-, or 32-bit PCM, or 32-bit float. The launcher creates the folder and scans it when it starts. Choose Rescan custom music to refresh it while the launcher is open. Custom only stays quiet if the folder is empty. Next track skips the current track.

## Build

Run make in the devkitPro shell with devkitA64, libnx, Switch SDL2/Mesa, Jansson, mpg123 and Vorbis installed.

The document viewer uses the devkitPro portlibs packages `switch-mupdf`, `switch-libjpeg-turbo`, `switch-freetype`, `switch-harfbuzz`, `switch-libpng`, and `switch-bzip2`. The licenses and pinned source/build information are in `third-party/document-libraries`.

The build compiles the supplied FFmpeg source for devkitA64 using `third-party/ffmpeg/build-switch.sh`. The recipe requires Bash, tar and xz. See `third-party/ffmpeg/NOTICE.txt` for the FFmpeg source and license.

The stb headers are from nothings/stb revision 6b5799bae8a1fe3792691ef4b72ae26434c3e799. Their licenses are in the headers. Atkinson Hyperlegible is distributed under the license in romfs/OFL.txt.

## SD Explorer video playback

Press A on an MP4 or choose Play video from the file actions. The built-in player supports H.264 with optional AAC audio at up to 1080p. Press A again to pause or resume, or B to return to the file list. Other recognized video containers still use NXMP.

## SD Explorer documents and photos

Press A on a JPEG or PDF file. JPEG previews decode at a reduced resolution when the original is large. For PDFs, use L/R to change pages, A to cycle zoom, the D-pad to pan, X for the deletion confirmation, and B to return to the file list. Password-protected PDFs prompt for the password when needed.

Long folder tabs scroll automatically. The library heading includes the full active folder name. In the Add picker, hold A on a checked title to open the removal prompt. Removing it from a custom folder keeps its shortcut in All.

Open Options then Launchers Options to switch between independent folder and shortcut libraries. Launcher 1 keeps your existing collection. The last selection is saved. Audio, controls, and the installed-title database are shared. In the Add picker, Left from the first title or ZL from the first page wraps to the end.

In Launchers Options, press X to rename the highlighted launcher or + to create and open a new launcher. You can keep up to 32 launchers.



In Options, open Launcher Colors & Layout and select Icon Style to toggle between Classic and Artwork. Artwork uses larger art and places up to two lines of text on a translucent black overlay.

Icons per page cycles through 10, 18 and 24 in both the collection and Add Games.

Tap Y to open Add Games. Hold Y in All or a folder to pick a random game from that view. Press A to launch the displayed game or B to cancel.

Press + in Add Games to pick an individual NRO from the SD card. The path is saved with the shortcut. Direct opening requires a loader that supports launching another NRO, such as hbmenu.

Use Options > Search Games to filter the current folder or the All collection by title. In Add Games, press L3 to search installed titles within the current filter. B clears an active search.

Hold X on a game in the library and choose Change icon. Choose a JPG or PNG from the SD card, choose Online, or restore the default icon. Online reuses Icon Crop NX search for Brave Images, Google Images through Serper, and Wikimedia Commons. Press X to search, A to preview a square crop, and A again to apply it. ZR switches providers. Google uses the shared Icon Crop NX Serper key, which can be entered with Y. Custom icons are shared across launcher profiles.

On All, tap X to search and tap R3 to cycle Custom, A-Z, Z-A, Newest added and Oldest added. Hold X for icon settings or hold R3 to confirm removal. Each launcher remembers its own All order.

Left and Right wrap at the ends of the game grid. Holding a stick direction or D-pad direction repeats navigation. On All, tap L3 to cycle sort order backward or R3 to cycle forward; hold L3 for its previous Arrange/Move action.

Hold X on a game in All or a folder, or find Game/App settings beneath the folder actions in Options. Move or copy the selected shortcut between folders, remove the shortcut, change its icon, or open the uninstall warning. Copy keeps both shortcuts. Uninstall removes installed software and its HOME Menu entry, or deletes the selected standalone NRO file, after confirmation. For homebrew forwarders, choose Remove forwarder only or Remove forwarder and homebrew folder. To remove the entire folder, open the app’s folder under /switch, press X to select it, then confirm the displayed path. The folder must contain a Switch NRO.

Hold Minus in the library to search the current view. Tap Minus for its configured action. The new-folder keyboard is titled Create New Folder.


### Homebrew Apps/Games

Open Options → Homebrew Apps/Games to browse NROs under /switch. The launcher indexes filenames in the background and loads the embedded name and icon only for the focused entry. Press + to refresh after copying apps to the SD card. Press Y to open uninstall. A removes the NRO only. Y opens full removal for apps in a dedicated /switch subfolder. The confirmation shows the folder and associated HOME forwarder. Switch Launcher forwarders are matched by NRO path. Press X on the full removal screen to choose a third-party forwarder manually. The current list remains available during refresh. Press A to open a forwarder draft with the selected NRO, name and default icon. Press X to add an NRO shortcut to a folder in the active launcher.

### Forwarder creation

Open Options then Forwarder creation. For a standard forwarder, select an NRO, edit its HOME name, select an icon from the SD card or Online, choose its address space and review the icon preview. Install Forwarder registers it directly on the HOME Menu. Save NSP separately exports to /switch/SwitchLauncher/forwarders. The builder reads only the header_key from your existing /switch/prod.keys or /prod.keys.

Special NSP mode packages a native AArch32 loader ExeFS template (a PFS0 file with main and main.npdm). It keeps the loader's title ID, address-space settings and internal target. Use a loader built for the actual port. Strike Team's loader uses sdmc:/switch/cod_st/cod_st.nro. An already packaged, encrypted installation NSP is not an ExeFS template.

**Options → Install NSP** installs compatible single-title NSPs after confirmation, including Switch Launcher forwarders, base games, updates and DLC. Updates and DLC require the installed base game. The built-in installer supports rights-free packages with plain or AES-CTR metadata. AES-CTR requires the corresponding key_area_key entry in your existing prod.keys. Compatible single-title ticketed packages can also install directly. Use the configurable external installer for unsupported packages and multi-title bundles. The picker starts in the forwarder export folder when available. The installer uses the same header key and HOME registration as direct forwarder creation.

The forwarder Creator field is copied from the NRO metadata when present. Edit Creator to credit a special ExeFS template or an NRO without author metadata. On the Install NSP confirmation, X opens DBI by default for games, updates and DLC. Press Y to choose another installer NRO. The shortcut is saved across sessions. Press Minus in the NRO picker to reset it to DBI. Select the package again in the installer.

### Album takeover and music volume

Options → Album takeover can make Switch Launcher the Album handler on a standard Atmosphère setup. It saves the current /hbmenu.nro to /hbmenu.switch-launcher-backup.nro. Return to the same option to restore it. Disable Sphaira’s Replace hbmenu on exit before switching, if enabled. The Album installation is a separate NRO copy. To update it after updating the main NRO, restore the previous handler and enable takeover again.

Options → Audio → Music volume adjusts browsing music from 0% to 100% with Left/Right. The default is 60%. Sound effects have a separate on/off setting.

Under Options → Launcher Colors & Layout, Button colors and SD and NAND colors cycle independently through Xbox 360, Classic, White on black, White on blue, and White on green. Xbox 360 is the default. The storage readouts use raised badges in every preset.

After installing a forwarder, Switch Launcher checks for new installs and updates the just-installed forwarder’s name and icon. Metadata for other cached entries is reused. Refresh Games List remains available for a full refresh.

**Options → Icon Save** exports the selected launcher icon (including an applied online icon), extracts embedded artwork from an NRO, or replaces an NRO embedded icon with a local or online image. Exports go to /switch/SwitchLauncher/icons, with numbered filenames when needed. Before each replacement the launcher saves and verifies a full backup next to the original, for example Game.nro.bk. Further edits create Game.nro.1.bk, Game.nro.2.bk, and so on. Each backup includes the icon from before that edit. The replacement writes only to the NRO’s existing icon slot. It preserves the file length, executable, title metadata, RomFS, and any extra data outside the icon. Images are compressed to fit. If an image still does not fit, the NRO is left intact. Existing launcher icon overrides take precedence until restored to default.

### SD Card Management

Open Options → SD Card Management. A opens a folder, launches an NRO, or shows a file preview. PNG, JPG and common text files have built-in previews. X opens Copy, Move, Rename, Delete and Properties. Folder properties shows the combined size of the files inside it and its subfolders. Delete shows the selected path and requires confirmation. Folder deletion includes its contents. To copy or move, choose the action, navigate to the destination folder, then press Y to paste. + creates a folder. ZR cycles single pane, split with the current folder mirrored to the right, and split with the SD root on the right. D-pad Left and Right switch panes. R also toggles the active pane. L refreshes, B goes up and Minus closes the manager. Both panes can browse independently. Existing destination items are protected from overwrite.

### Additional tools in 1.8.0

- Icon Save can search online and save icons without applying them. Y also exports the image from the normal online preview.
- In Add Games, R3 opens uninstall. The forwarder-only choice leaves the target NRO and data folder in place. Full uninstall displays the expected app folder if the forwarder target can be identified.
- In Homebrew Apps/Games, Minus shows missing targets for tracked forwarders and recognized forwarders with readable, unencrypted target metadata. A opens forwarder-only uninstall.
- Standard forwarder creation shows the NRO’s embedded title. AArch32 NROs automatically use the bundled hbl32 loader, with no separate loader NSP. Raw Android APKs are outside this format.
- In SD Card Management, L3 creates a text file. When previewing a text file below 4 KiB, X edits the selected line and Y appends a line. The image preview supports JPG, PNG, BMP, GIF (first frame) and TGA.

Hold ZL and tap D-pad Left or Right to play the previous or next track. Options → Auto-organize by genre groups titles from the installed games and HOME forwarders into folders in the active launcher. Classification uses title names. Existing folder memberships are preserved. Run it again after adding titles.

In Launcher Options, Y deletes a launcher after confirmation while keeping installed software. In Add Games, hold L and press A to add the entire selected category to the current folder after confirmation. Existing shortcuts are skipped, and standalone NROs are excluded from bulk add and auto-organize.

Options → Game Database → Archived titles & batch uninstall shows HOME entries without installed content and distinguishes known game-card entries. X switches between archived and all HOME titles, A marks an entry, and Y opens confirmation. Standalone NROs use their existing uninstall tool.

The library tabs are Homebrews (NRO), Homebrews (Forwarders), Switch Games, All, and then your folders. The NRO section shows NROs discovered under /switch without importing them. The two installed-title sections show the console catalog independently of folder membership. Use the tab shoulder buttons to move between sections and folders. D-pad Left and Right navigate the grid. In Add Games, hold ZL and press A to launch the highlighted title. When a folder is active, press Y after installing a forwarder to add it to that folder.

The three built-in tabs are automatic lists. In Homebrews (NRO), focusing an app shows its embedded name. Hold X for NRO-only or folder deletion, launcher icon changes, embedded icon replacement, and icon export.

Hold X in Homebrews (NRO) and select Install forwarder to open a draft for that NRO. In SD Card Management, A on an NSP opens install confirmation, L/R change pages, D-pad Left/Right switch panes, and R3 refreshes.

Single-title ticketed NSPs can install through the file manager using their matching ticket and certificate chain. Horizon processes the original tickets. Common-ticket AES-CTR metadata requires the corresponding titlekek entry in your console key file. Other package formats may still need the external installer.

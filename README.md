<div align="center">
  <img src="icon.jpg" width="120" alt="Switch Launcher icon">
  <h1>Switch Launcher</h1>
  <p><strong>Your games, homebrew, files and media — together on Nintendo Switch.</strong></p>
  <p>By <a href="https://github.com/Zumoly">Zumoly</a> · v1.8.81 · Nintendo Switch homebrew</p>
</div>

Switch Launcher is a customizable game and homebrew library for Nintendo Switch. Organize your collection into folders, launch installed games and homebrew forwarders, discover NROs, and manage your microSD card directly from your console. It also includes a forwarder builder, NSP installer, file transfer tools, media viewers and a built-in music player.

![Switch Launcher v1.8.81 showing a personalized homebrew folder, favorite tabs and storage information](docs/launcher-v1.8.81.jpg)

## Feature highlights

### Library and launchers

- Automatic **Homebrews (NRO)**, **Homebrews (Forwarders)**, **Switch Games** and **All** sections, with independent user-created folders.
- Up to 32 named launcher profiles, each with its own collection, folders and custom ordering. Create, rename, switch or delete profiles; your last active profile is remembered.
- Create, rename, reorder and favorite up to three folders next to All. Rearrange individual shortcuts, copy or move between folders, and confirm before removing a shortcut.
- Auto-organize installed games and forwarders by estimated genre, with confirmation. Standalone NROs are excluded from bulk organization.
- Add titles individually or in bulk by category; green check marks identify existing folder members. Browse individual NRO files, search by name and launch a highlighted title from the picker.
- Sort All by custom order, A–Z, Z–A, newest added or oldest added. Wrap navigation and continuous directional input make large libraries easier to browse.
- Recent Games presents the console's recent HOME title order, with selectable views and item actions.
- Hold Y to choose a random title from the current folder or library, with artwork, name and launch confirmation.
- Background NRO indexing and lazy metadata loading keep the homebrew browser responsive. Installed-title metadata is cached, with incremental checks for new installations.
- Game Database options include full refresh, new-install checks, automatic checks, progress percentage and cancellation confirmation. Archived HOME titles and missing forwarders can be identified, and installed titles can be marked for batch uninstall.
- Homebrew removal offers NRO-only, forwarder-only and full supported app-folder removal options. Installed title uninstall removes the HOME entry, with a confirmation.

### Themes, layout, controller and touch

- Multiple color themes, adjustable text sizes, icon artwork or classic cards, and 10, 18 or 24 icons per page.
- Raised controller badges with Xbox 360, Classic and white-on-black, blue or green palettes; independent choices for SD/NAND badges and shortcut indicators.
- Optional folder/app options sidebar; enlarged artwork with translucent title labels; scrolling long folder names and full folder name in the heading.
- Smooth focus animations, page navigation, current app count and live SD/NAND free-space information.
- Reassign page/tab shoulders, Plus/Minus, arrangement and search/action controls. Reorder the main Options menu.
- Map ZL or ZR combinations with ABXY, plus ZR directional shortcuts, to apps or Options items. Existing assignments are shown when remapping, and holding a trigger reveals assigned shortcuts.
- Built-in controls guide, touch folder tabs and swipe navigation; two-finger horizontal swipe changes library folders.

### Forwarders and installation

- Create NRO forwarders with editable HOME title, creator, icon, address-space choice and icon preview. Preserve the NRO author's metadata by default.
- Directly install created forwarders or export an NSP separately. Optionally add the newly installed forwarder to the active folder.
- Browse NROs by their embedded title or actual filename and start forwarder creation directly from the homebrew list or file manager.
- Automatic AArch32 NRO forwarders using the bundled hbl32 loader; special ExeFS-template forwarders for compatible native ports.
- Built-in NSP installation from Options or the file manager for compatible single-title base games, updates, DLC and forwarders, including supported encrypted and ticketed packages. Required console keys must already be available.
- Configurable external installer shortcut (DBI by default) for other package formats or workflows.
- Optional Album takeover for standard Atmosphère setups, with backup and restore of the previous hbmenu handler.

### Icon tools

- Change a game or app icon using local images, its existing artwork or online search, and restore the default at any time.
- Search, crop, preview and save online artwork through Icon Crop NX-style providers (Brave Images, Google Images via Serper and Wikimedia Commons). Provider configuration or an API key may be required.
- Export current icons, extract NRO artwork, save online images directly, and save beside the corresponding app or in the launcher's icon folder.
- Replace embedded NRO icons and optionally edit author metadata. A verified full .bk backup is saved beside the original before editing, preserving the original executable and assets for recovery.

### SD card management

- Single-pane and dual-pane file browsing, with independent folders, mirrored or SD-root views and D-pad/left-stick pane switching.
- Open, select, copy, move, paste, rename, delete, create files and folders, and inspect recursive folder size.
- Multiple selection, confirmation before destructive actions, overwrite prompts and configurable automatic overwrite.
- Favorite folders shared across the file explorer, icon picker and file sharing. Quick navigation to favorites, refresh and sorting by name or size, page navigation and adjustable explorer text size.
- ZIP compression and extraction directly in the file actions menu.
- Touch file navigation and long-press actions.
- Create forwarders from NRO files or install compatible NSPs directly from the explorer.

### Images, PDFs, text and video

- Image previews for JPEG, PNG, BMP, GIF (first frame) and TGA, with higher-resolution decoding for supported large pictures.
- **Picture zoom from 100% to 300%, with pinch-to-zoom and finger drag in v1.8.81.** Use ZL/ZR or A for controller zoom, D-pad or stick to pan, L/R to browse neighboring media, and X to request deletion.
- PDF viewer with page navigation, zoom and panning, including supported password-protected documents.
- Open and edit small text files, append lines, and create new files.
- Built-in MP4 playback for supported H.264 video with optional AAC audio, up to 1080p. A pauses/resumes and B returns to browsing. Other recognized video formats can open through NXMP.

### File transfers

- **Send Files & Folders** integrates LocalSend-compatible transfers over a shared local network, including compatible Wi-Fi networks and hotspots. It works with the Windows LocalSend app, as well as compatible peers, without internet access.
- Send individual or multiple files and folders, select a discovered receiver or enter an address, and receive transfers with accept/decline and trusted-sender options.
- Stable device identity, transfer progress, completion sounds and transient received-file/folder notifications. Receive location and notification sound are configurable.
- **USB MTP** exposes the microSD card to Windows File Explorer over a USB connection. Includes configurable overwrite behavior, storage color badge, controller disconnection shortcut and a black-screen mode for OLED protection.
- Active file transfers inhibit sleep and launch shortcuts to avoid interrupting the operation.

### Audio

- Independent browsing music and sound-effect controls, volume adjustment, previous/next track and play/pause shortcuts.
- Built-in music, custom music or a mixed playlist. Put MP3, Ogg Vorbis or PCM WAV tracks in the music folder beside the NRO.
- Three file-transfer notification sounds: Ding, Chime and Pulse.

### Updates

- Drop a new NRO into the Update folder next to the launcher. Open **Options → Update Switch Launcher** to compare installed and available versions.
- Install newer versions, or confirm a downgrade. Manage update candidates and backed-up versions, and choose to close and reopen after an update.
- The latest version includes touch gestures in the picture viewer and controller zoom/pan support for pictures and PDFs.

## Installation

Copy SwitchLauncher.nro to the following location on your microSD card and open it through a compatible homebrew loader. Title takeover or a HOME forwarder can be used for full-memory access where supported.

| Purpose | SD card path |
| --- | --- |
| Launcher | /switch/SwitchLauncher/SwitchLauncher.nro |
| Custom music | /switch/SwitchLauncher/music/ |
| Saved icons | /switch/SwitchLauncher/icons/ |
| Exported forwarders | /switch/SwitchLauncher/forwarders/ |
| Received files (default) | /switch/SwitchLauncher/Received/ |
| Updates | /switch/SwitchLauncher/Update/ |
| Library, preferences and database | /config/switch-launcher/ |

If upgrading from the former SwitchFolders build, retain your original forwarder target or regenerate it for the new path. The legacy configuration directory is migrated on first launch. Album takeover installs a separate copy of the NRO; restore and re-enable takeover to update that copy.

## Getting around

Controls vary by view and can be customized in **Options → Controller layout**. The on-screen hints and **All Controls / Shortcuts** guide show the active mappings.

| Action | Typical controls |
| --- | --- |
| Launch highlighted app | A |
| Select an app | D-pad / left stick |
| Add games to a folder | Y |
| Random game | Hold Y |
| Search / game actions | X / hold X (configurable) |
| Sort All | L3 / R3 |
| Change folder or page | L/R and ZL/ZR (configurable) |
| Options | + or − (configurable) |
| Music previous/next | ZL + D-pad left/right |
| Music play/pause | ZL + D-pad down |
| USB MTP | ZL + D-pad up |
| Close / back | B |

## Build from source

Run make in the devkitPro shell with devkitA64, libnx and Switch portlibs, including SDL2/Mesa, Jansson, mpg123 and Vorbis.

The document viewer uses the devkitPro portlibs packages switch-mupdf, switch-libjpeg-turbo, switch-freetype, switch-harfbuzz, switch-libpng and switch-bzip2. See third-party/document-libraries for licenses and pinned build information.

The build compiles FFmpeg for devkitA64 using third-party/ffmpeg/build-switch.sh. Bash, tar and xz are required. See third-party/ffmpeg/NOTICE.txt for source and licensing information.

## Credits

Switch Launcher is developed by Zumoly. Thanks to the Nintendo Switch homebrew community and the projects that make these features possible, including devkitPro/libnx, SDL2, Icon Crop NX, Sphaira, LocalSend, libhaze, FFmpeg, MuPDF, stb and the bundled font and loader projects. Third-party notices and licenses are supplied with their respective sources and assets.


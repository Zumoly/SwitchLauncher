#include <switch.h>
#include <jansson.h>
#include <errno.h>
#include <fcntl.h>
#include <ctype.h>
#include <dirent.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "media.h"
#include "audio.h"
#include "video.h"
#include "pdf_view.h"
#include "forwarder.h"
#include "online.h"
#include "nro_icon.h"
#include "sd_files.h"
#include "lan_send.h"
#include "lan_receive.h"
#include "mtp_mode.h"
#include "launcher_update.h"
#include <curl/curl.h>

#define LAUNCHER_CONFIG_DIR "sdmc:/config/switch-launcher"
#define LEGACY_CONFIG_DIR "sdmc:/config/switch-folders"

typedef struct {
    const char *dir, *library, *backup, *temp, *catalog, *catalogBackup, *catalogTemp;
    const char *icons, *customIcons;
} ConfigPaths;

#define CONFIG_PATHS(root) {root, root "/library.json", root "/library.bak", root "/library.tmp", \
    root "/catalog.json", root "/catalog.bak", root "/catalog.tmp", root "/icons", root "/custom-icons"}
static const ConfigPaths launcherPaths = CONFIG_PATHS(LAUNCHER_CONFIG_DIR);
static const ConfigPaths legacyPaths = CONFIG_PATHS(LEGACY_CONFIG_DIR);
static const ConfigPaths *configPaths = &launcherPaths;
#define CONFIG_DIR (configPaths->dir)
#define CONFIG (configPaths->library)
#define BACKUP (configPaths->backup)
#define TEMP (configPaths->temp)
#define CATALOG (configPaths->catalog)
#define CATALOG_BACKUP (configPaths->catalogBackup)
#define CATALOG_TEMP (configPaths->catalogTemp)
#define ICON_DIR (configPaths->icons)
#define CUSTOM_ICON_DIR (configPaths->customIcons)
#define MAX_PAGE 24
#define RANDOM_ICON_SLOT MAX_PAGE
#define ICON_SLOTS (MAX_PAGE+1)
#define NRO_PATH_SIZE 512
#define MAX_FOLDERS 64
#define MAX_LAUNCHERS 32

typedef struct {
    u64 id;
    char name[513], nroPath[NRO_PATH_SIZE];
    bool classified, forwarder;
} Title;

typedef enum { Library, Picker, Move, Options, Colors, Reorder, Controls, ReorderApps, Audio, Database, ConfirmRemove, Launchers, ConfirmRandom, NroBrowser, IconOptions, IconBrowser, GameOptions, CopyShortcut, ConfirmUninstall, ForwarderMenu, ForwarderBrowser, ForwarderIconOptions, OnlineIcons, UninstallScope, UninstallFolder, HomebrewList, HomebrewFolder, NspBrowser, ConfirmNsp, InstallerBrowser, AlbumOptions, ConfirmHomebrewUninstall, SelectHomebrewForwarder, IconTools, IconToolBrowser, NroIconSource, ConfirmNroIcon, SdManager, OrphanForwarders, ConfirmLauncherDelete, ConfirmBulkAdd, BatchTitles, ConfirmBatchUninstall, NroActions, LaunchShortcut, LanSettings, UsbMtp, ConfirmAutoGenre, IconExportFolder, LauncherUpdater, RecentGames } View;

typedef struct {
    u64 titleId;
    SDL_Texture *texture;
    bool loaded;
} TileIcon;

static SDL_Renderer *renderer;
static Title *titles;
static size_t titleCount;
static size_t *visible;
static size_t visibleCount;
static size_t *picker, pickerCount;
typedef enum { Both, Forwarders, Games, FilterCount } Filter;
static Filter filter = Both;
static const char *filterNames[] = {"Both installed types", "Homebrew forwarders", "Installed games"};
enum { SectionNro, SectionForwarders, SectionGames, SectionAll, SectionCount };
static int librarySection = SectionAll;
static int nroCursor;
static int homebrewPreviewSlot = -1;
static bool homebrewPreviewIsGrid;
static const char *sectionNames[] = {"Homebrews (NRO)","Homebrews (Forwarders)","Switch Games","All"};
static Title *scannedTitles;
static size_t scannedCount, scanCapacity;
static pthread_t scanner;
static atomic_bool scanDone;
enum { ScanRunning, ScanCanceled, ScanFinishing };
static atomic_int scanPhase;
static atomic_int scanPercent;
static bool scanCancelPrompt, scanBackPending;
static Uint32 scanNoticeAt, scanBackPressed;
static bool manualHomebrewRefresh;
typedef enum { ScanIncremental, ScanFull } ScanKind;
static bool scanning, manualScan, scanSucceeded;
static ScanKind scanKind;
static u64 scanInstalledForwarder;
static size_t scanAdded, scanSkipped;
static char scanNote[160], databaseStatus[160];
static u64 ownTitle;
enum { RecentGamePage = 8, RecentGameStrip = 5 };
typedef struct { u64 id; char name[513]; } RecentGame;
static RecentGame *recentGames;
static size_t recentCount, recentRow;
static TileIcon recentIcons[RecentGameStrip];
static const char *ownNroPath;
static LauncherUpdate launcherUpdate;
static pthread_t launcherUpdateThread;
static bool launcherUpdateBusy, launcherDowngradeConfirm, launcherUpdateDeleteConfirm;
static SdEntry *launcherBackups;
static size_t launcherBackupCount, launcherBackupRow;
static bool launcherBackupsOpen, launcherBackupDeleteConfirm;
static Title *homebrewApps;
static Title homebrewUninstall;
static bool nroTabAction;
static bool homebrewFull;
static char homebrewDataFolder[NRO_PATH_SIZE];
static u64 homebrewForwarder;
static size_t homebrewForwarderRow;
enum { HomebrewRows = 7 };
static size_t homebrewCount, homebrewSelected, homebrewFirstRow;
static Title *homebrewIncoming;
static size_t homebrewIncomingCount, homebrewIncomingCapacity;
static bool homebrewInitialized, homebrewPreviewTask, homebrewRefreshRequested;
static bool homebrewQuickScan, homebrewDeepScanPending;
static Title homebrewPreviewApp;
static IconPixels homebrewPreviewPixels;
static bool nativeGridPreview;
static unsigned iconRevision, previewRevision;
static Uint32 homebrewFocusTime;
static u64 homebrewPreviewId;
static pthread_t homebrewWorker;
static atomic_bool homebrewDone, homebrewCancel;
static bool homebrewLoading, homebrewScanFailed, homebrewIncomingFailed, forwarderFromHomebrew;
static SDL_Texture *homebrewIcon;
static u64 homebrewIconId;
static char homebrewDisplayName[513];
static json_t *library;
static View view = Library;
static int tab, selected, pickerSelected, menuSelected;
static bool optionsReordering;
static size_t moving;
static u64 pendingRemovalTitle, pendingIconTitle, pendingRefreshButton;
static bool searchHoldArmed;
static bool randomHoldArmed;
static bool openedFromGameOptions;
static View gameOptionsOrigin = Library;
static View removalOrigin = Library;
static bool scrollingTabs;
static Uint32 tabScrollStart;

static bool pickerView(void)
{
    return view == Picker || view == ConfirmBulkAdd || view == NroBrowser || (view == ConfirmRemove && removalOrigin == Picker);
}
static char status[160];
typedef enum { BatchUnknown, BatchInstalled, BatchArchived, BatchGameCard } BatchState;
typedef struct { u64 id; char name[513]; BatchState state; bool marked, removed; } BatchEntry;
static BatchEntry *batchEntries;
static size_t batchCount, batchCursor, batchChecked, batchWork, batchRemoved, batchFailed, batchWarnings;
static bool batchArchivedOnly, batchDeleting, batchNs;
static char librarySearch[200], pickerSearch[200];

typedef struct {
    char path[SD_PATH_SIZE];
    SdEntry *items;
    size_t count, selection;
} SdPane;

enum { SdSingle, SdMirror, SdRootRight, SdModeCount };
enum { SdCopy, SdPaste, SdMove, SdRename, SdDelete, SdSelectAll, SdProperties,
    SdNewFolder, SdNewFile, SdZip, SdPlay, SdBrowseVideo, SdFileAction, SdActionCount };
enum { SdFavoriteRows = 8 };
static const char *sdModeNames[] = {"Single pane", "Split: mirror folder", "Split: SD root on right"};
static const char *sdActionNames[] = {"Copy", "Paste", "Move", "Rename", "Delete", "Select all",
    "Size & properties", "New folder", "New file", "Compress to ZIP", "Play video", "Browse media", "Extract ZIP"};
static SdPane sdPanes[2];
static int sdMode, sdActive, sdAction;
static bool sdBrowserMenu;
enum { SdBrowserTextSize, SdBrowserOverwrite, SdBrowserRefresh, SdBrowserSettingCount };
static const char *const sdSortNames[SdSortCount] = {"A–Z","Z–A","Size: smallest first","Size: largest first"};
enum { ControlsSwapXHoldRow = 3, ControlsGuideRow, ControlsShortcutsRow, ControlsGuidePages = 7 };
static bool controlsGuideOpen;
static int controlsGuidePage;
static int sdBrowserSetting;
static bool sdActionsOpen, sdPreviewOpen, sdTransferring, sdClipboardFolder, sdClipboardMove;
static bool sdFavoritesOpen, sdSendMode, sdSending, sdSendConfirm, sdReceivePicker;
static bool sdFavoritesFromOptions;
static bool sdSendingMarked;
static LanSendItem sdMarked[LanSendLimit];
static size_t sdMarkedCount;
static LanReceive lanReceiver = {.lock=PTHREAD_MUTEX_INITIALIZER};
static pthread_t lanReceiveWorker;
static bool lanReceiving, lanOfferVisible, lanTrustList;
static bool mtpActive, mtpRestoreReceive, mtpScreenBlack;
static const SDL_Color mtpBadgeColors[] = {
    {177,45,52,255}, {44,98,190,255}, {40,132,59,255}, {111,65,164,255}, {26,28,34,255}
};
static char sdSpace[80] = "SD  Checking space...";
static View mtpReturnView;
static Uint32 mtpLastDraw;
static size_t lanTrustIndex;
static unsigned visibleOfferSerial;
static char transferNotice[100];
static Uint32 transferNoticeAt;
static bool enableLanReceiving(void);
static LanSend sdSendJob;
static pthread_t sdSendWorker;
static LanPeer sdPeers[LanPeerLimit];
static size_t sdPeerCount;
static Uint32 sdDiscoveryStarted;
static bool sdReceiversOpen, sdDiscovering;
static size_t sdReceiverIndex;
static size_t sdFavoriteIndex;
static bool iconFavoritesOpen;

static const char *membershipBadgeKey(void)
{
    if (tab) return NULL;
    if (librarySection == SectionForwarders) return "forwarderMembershipBadges";
    if (librarySection == SectionGames) return "gameMembershipBadges";
    return NULL;
}

static json_t *sdFavorites(void)
{
    return json_object_get(library,"sdFavorites");
}
static char sdClipboard[SD_PATH_SIZE], sdPreviewName[SD_ENTRY_NAME], sdPreviewData[4096];
static size_t sdPreviewTop, sdTextLine, sdTextBytes;
static bool sdTextEditable;
static char sdTextPath[SD_PATH_SIZE], sdTextOriginal[4096];
static uint64_t sdPreviewSize;
static SDL_Texture *sdPreviewImage;
typedef enum { SdMediaNone, SdMediaPhoto, SdMediaVideo, SdMediaPdf } SdMediaType;
static int sdPdfPage;
static float sdPreviewZoom;
static float sdPreviewPanX, sdPreviewPanY;
static SdMediaType sdPreviewMedia;
static bool sdDeleteFromPreview;
static SdEntry *sdClipboardItems, *sdDeleteItems;
static size_t sdClipboardCount, sdDeleteCount, sdBatchNext, sdBatchSucceeded;
static char sdBatchDestination[SD_PATH_SIZE];
static bool sdBatchRunning, sdBatchDelete;
static SdTransfer sdTransfer;
static bool sdDeleteConfirm, sdPropertiesOpen, sdReplaceConfirm, sdReplaceNewText;
static pthread_t sdWorker;
static Uint32 sdProgressTick;
static TileIcon icons[ICON_SLOTS];
static const SDL_Color ink = {244, 253, 251, 255};
typedef struct {
    const char *name;
    SDL_Color background, surface, card, focus, accent;
} Theme;

static const Theme themes[] = {
    {"Mint",   {11,29,35,255}, {19,42,48,255}, {28,57,63,255}, {35,77,76,255}, {109,233,187,255}},
    {"Ocean",  {12,24,46,255}, {23,39,66,255}, {33,53,84,255}, {40,69,110,255}, {121,191,255,255}},
    {"Violet", {25,15,39,255}, {43,29,60,255}, {60,42,79,255}, {81,54,105,255}, {217,159,255,255}},
    {"Amber",  {36,23,13,255}, {54,37,23,255}, {74,52,33,255}, {96,66,39,255}, {255,197,109,255}},
    {"Slate",  {19,23,28,255}, {31,38,45,255}, {45,54,63,255}, {60,72,83,255}, {210,223,236,255}},
    {"Cherry", {39,12,23,255}, {62,23,39,255}, {83,33,54,255}, {106,42,68,255}, {255,130,163,255}},
    {"Lime",   {20,31,9,255}, {33,51,17,255}, {48,68,25,255}, {64,89,33,255}, {197,241,107,255}},
    {"Lagoon", {9,30,37,255}, {15,49,58,255}, {25,67,78,255}, {31,87,98,255}, {90,239,247,255}},
    {"Peach",  {44,21,18,255}, {66,34,28,255}, {87,48,40,255}, {111,62,50,255}, {255,167,130,255}},
    {"Indigo", {20,17,48,255}, {33,28,73,255}, {48,42,98,255}, {62,54,123,255}, {163,171,255,255}},
    {"Gold",   {33,27,11,255}, {51,43,19,255}, {71,61,29,255}, {91,77,37,255}, {250,219,109,255}}
};
#define THEME_COUNT ((int)(sizeof(themes) / sizeof(*themes)))
static const SDL_Color muted = {186, 201, 205, 255};
static const SDL_Color dark = {15, 23, 30, 255};

typedef enum { XboxPalette, ClassicPalette, BlackPalette, BluePalette, GreenPalette, PaletteCount } Palette;
static const char *paletteNames[] = {"Xbox 360", "Classic", "White on black", "White on blue", "White on green"};
static const char *buttonPaletteKey = "buttonPalette", *storagePaletteKey = "storagePalette";
static const char *shortcutPaletteKey = "shortcutPalette";
static const char *triggerPaletteKey = "shortcutTriggerPalette";
enum { ShortcutPaletteRow = 7, TriggerPaletteRow, FirstThemeRow };

static Palette paletteSetting(const char *key)
{
    json_int_t value = json_integer_value(json_object_get(library, key));
    return value >= 0 && value < PaletteCount ? (Palette)value : XboxPalette;
}

static const Theme *theme(void)
{
    json_int_t index = json_integer_value(json_object_get(library, "theme"));
    return &themes[index >= 0 && index < THEME_COUNT ? index : 0];
}

static json_t *launcherProfile(int number)
{
    return number == 1 ? library :
        json_array_get(json_object_get(library, "launcherProfiles"), number-2);
}

static bool validLauncher(json_t *profile)
{
    json_t *names = json_object_get(profile, "folders");
    return json_is_array(names) && json_array_size(names) <= MAX_FOLDERS
        && json_is_object(json_object_get(profile, "entries"));
}

static int launcherCount(void)
{
    size_t count = json_array_size(json_object_get(library, "launcherProfiles"))+1;
    if (count < 3 && !json_is_true(json_object_get(library,"launcherProfilesExplicit"))) return 3;
    return count > MAX_LAUNCHERS ? MAX_LAUNCHERS : (int)count;
}

static int activeLauncher(void)
{
    json_int_t number = json_integer_value(json_object_get(library, "activeLauncher"));
    if (number < 2 || number > launcherCount()) return 1;
    return validLauncher(launcherProfile((int)number)) ? (int)number : 1;
}

static json_t *launcherLibrary(void)
{
    return launcherProfile(activeLauncher());
}

static void launcherName(int number, char *name, size_t size)
{
    const char *custom = json_string_value(json_object_get(launcherProfile(number), "launcherName"));
    if (custom && *custom) snprintf(name, size, "%s", custom);
    else snprintf(name, size, "Launcher %d", number);
}

static json_t *folders(void) { return json_object_get(launcherLibrary(), "folders"); }
static json_t *entries(void) { return json_object_get(launcherLibrary(), "entries"); }
static int folderCount(void) { return (int)json_array_size(folders()); }

static void titleKey(u64 id, char key[17])
{
    snprintf(key, 17, "%016" PRIX64, id);
}

static const char *folderName(int index)
{
    if (index <= 0) return "All";
    const char *name = json_string_value(json_array_get(folders(), index - 1));
    return name ? name : "Unnamed folder";
}

static json_t *shortcutFolders(size_t index)
{
    char key[17];
    titleKey(titles[index].id, key);
    return json_object_get(entries(), key);
}

static int membership(size_t index)
{
    json_t *value = shortcutFolders(index);
    if (json_is_array(value)) value = json_array_get(value, 0);
    if (!json_is_integer(value)) return -1;
    json_int_t folder = json_integer_value(value);
    return folder >= 0 && folder <= folderCount() ? (int)folder : 0;
}

static bool includesFolder(json_t *value, int folder)
{
    if (json_is_integer(value)) return json_integer_value(value) == folder;
    size_t i;
    json_t *item;
    json_array_foreach(value, i, item) {
        if (json_is_integer(item) && json_integer_value(item) == folder) return true;
    }
    return false;
}

static bool inFolder(size_t index, int folder)
{
    return folder ? includesFolder(shortcutFolders(index), folder) : membership(index) >= 0;
}

static bool inCustomFolder(size_t index)
{
    const json_t *value = shortcutFolders(index);
    int count = folderCount();
    if (json_is_integer(value)) {
        json_int_t folder = json_integer_value(value);
        return folder > 0 && folder <= count;
    }
    size_t i;
    json_t *item;
    json_array_foreach(value,i,item) {
        json_int_t folder = json_integer_value(item);
        if (folder > 0 && folder <= count) return true;
    }
    return false;
}

typedef struct {
    int columns, rows, stepX, stepY;
} CardGrid;

static const CardGrid cardGrids[] = {{5,2,233,184}, {6,3,194,122}, {8,3,146,122}};
#define GRID_COUNT ((int)(sizeof(cardGrids)/sizeof(*cardGrids)))

static int gridIndex(void)
{
    json_int_t saved = json_integer_value(json_object_get(library, "cardGrid"));
    return saved >= 0 && saved < GRID_COUNT ? (int)saved : 0;
}

static const char *const textSizeNames[] = {"Standard","Large","Extra Large"};
enum { TextSizeCount = sizeof(textSizeNames)/sizeof(*textSizeNames) };

static int textSizeSetting(void)
{
    json_t *saved = json_object_get(library,"textSize");
    json_int_t value = json_integer_value(saved);
    return json_is_integer(saved) && value >= 0 && value < TextSizeCount ? (int)value : 1;
}

static int launcherText(int size)
{
    return size+3*textSizeSetting();
}

static bool folderSidebarVisible(void)
{
    return tab && !pickerView() && json_is_true(json_object_get(library,"folderSidebar"));
}

static int gridPage(void)
{
    const CardGrid *grid = &cardGrids[gridIndex()];
    return grid->columns*grid->rows;
}

static bool option(const char *key)
{
    return json_is_true(json_object_get(library, key));
}

static bool touchEnabled(void)
{
    return !json_is_false(json_object_get(library,"touchEnabled"));
}

static bool audioEnabled(const char *key)
{
    return !json_is_false(json_object_get(library, key));
}

static bool autoCheck(void)
{
    return !json_is_false(json_object_get(library, "autoCheckInstalls"));
}

static const char *musicModes[] = {"Built-in only", "Custom only", "Mixed"};

static MusicMode musicMode(void)
{
    json_int_t selected = json_integer_value(json_object_get(library, "musicMode"));
    return selected >= 0 && selected < MusicModeCount ? (MusicMode)selected : MusicBuiltIn;
}

static int musicVolume(void)
{
    json_t *setting = json_object_get(library, "musicVolume");
    if (!json_is_integer(setting)) return 60;
    json_int_t value = json_integer_value(setting);
    return value < 0 ? 0 : value > 100 ? 100 : (int)value;
}

static void applyAudioSettings(void)
{
    audioConfigure(audioEnabled("musicEnabled"), audioEnabled("effectsEnabled"), musicMode(), musicVolume());
}

static const char *orderKey(void)
{
    return tab ? "folderAppOrder" : "allAppOrder";
}

static bool isForwarder(size_t index)
{
    char key[17];
    titleKey(titles[index].id, key);
    json_t *override = json_object_get(json_object_get(library, "titleTypes"), key);
    return json_is_boolean(override) ? json_is_true(override) : titles[index].forwarder;
}

static bool addedHere(size_t index)
{
    return inFolder(index, tab);
}

static uint32_t searchCharacter(const unsigned char **cursor)
{
    uint32_t value;
    ssize_t bytes = decode_utf8(&value, *cursor);
    if (bytes <= 0) {
        value = **cursor;
        bytes = 1;
    }
    *cursor += bytes;
    if ((value >= 'A' && value <= 'Z') || (value >= 0xC0 && value <= 0xDE && value != 0xD7))
        value += 32;
    if (value == 0x152 || value == 0x178) value = value == 0x152 ? 0x153 : 0xFF;
    return value;
}

static bool matchesSearch(const char *name, const char *query)
{
    const unsigned char *word = (const unsigned char *)query;
    while (*word) {
        while (isspace(*word)) ++word;
        if (!*word) break;
        const unsigned char *end = word;
        while (*end && !isspace(*end)) ++end;
        const unsigned char *start = (const unsigned char *)name;
        bool matched = false;
        while (*start && !matched) {
            const unsigned char *actual = start, *expected = word;
            while (*actual && expected < end) {
                uint32_t hay = searchCharacter(&actual);
                if (hay != searchCharacter(&expected)) break;
                if (expected == end) matched = true;
            }
            if (!matched) searchCharacter(&start);
        }
        if (!matched) return false;
        word = end;
    }
    return true;
}

static void rebuildPicker(u64 keep)
{
    pickerCount = 0;
    int current = -1;
    for (size_t i = 0; i < titleCount; ++i) {
        if (titles[i].nroPath[0] || !matchesSearch(titles[i].name, pickerSearch)) continue;
        if (filter != Both && isForwarder(i) != (filter == Forwarders)) continue;
        if (titles[i].id == keep) current = (int)pickerCount;
        picker[pickerCount++] = i;
    }
    if (current >= 0) pickerSelected = current;
    if (pickerSelected >= (int)pickerCount) pickerSelected = pickerCount ? (int)pickerCount-1 : 0;
}

static u64 pickerTitle(void)
{
    return pickerCount ? titles[picker[pickerSelected]].id : 0;
}

typedef enum { SortCustom, SortAZ, SortZA, SortNewest, SortOldest, SortCount } GameSort;
static const char *sortNames[] = {"Custom", "A-Z", "Z-A", "Newest added", "Oldest added"};

static GameSort allSort(void)
{
    json_int_t saved = json_integer_value(json_object_get(launcherLibrary(), "allSort"));
    return saved >= 0 && saved < SortCount ? (GameSort)saved : SortCustom;
}

static void placeVisible(const char *id, size_t *front)
{
    if (!id || strlen(id) != 16) return;
    u64 wanted = strtoull(id, NULL, 16);
    for (size_t j = *front; j < visibleCount; ++j) {
        if (titles[visible[j]].id != wanted) continue;
        size_t found = visible[j];
        memmove(&visible[*front+1], &visible[*front], (j-*front)*sizeof(*visible));
        visible[(*front)++] = found;
        break;
    }
}

static bool onNroSection(void)
{
    return !tab && librarySection == SectionNro;
}

static size_t nroSectionCount(void)
{
    if (!librarySearch[0]) return homebrewCount;
    size_t count = 0;
    for (size_t i = 0; i < homebrewCount; ++i)
        if (matchesSearch(homebrewApps[i].name,librarySearch)) ++count;
    return count;
}

static size_t nroSectionIndex(size_t row)
{
    if (!librarySearch[0]) return row < homebrewCount ? row : homebrewCount;
    for (size_t i = 0; i < homebrewCount; ++i) {
        if (!matchesSearch(homebrewApps[i].name,librarySearch)) continue;
        if (!row) return i;
        --row;
    }
    return homebrewCount;
}

static void rebuild(void)
{
    visibleCount = 0;
    for (size_t i = 0; i < titleCount; ++i) {
        bool nro = titles[i].nroPath[0] != 0;
        if (!tab && librarySection == SectionNro) continue;
        if (!tab && librarySection != SectionAll) {
            if (nro || isForwarder(i) != (librarySection == SectionForwarders)) continue;
        } else if (!inFolder(i,tab)) continue;
        if (matchesSearch(titles[i].name,librarySearch)) visible[visibleCount++] = i;
    }
    GameSort sort = tab ? SortCustom : allSort();
    size_t front = 0;
    json_t *value;
    if (sort == SortCustom) {
        json_t *order = json_object_get(launcherLibrary(), orderKey());
        size_t i;
        json_array_foreach(order, i, value) {
            placeVisible(json_string_value(value), &front);
        }
    } else if (sort == SortOldest || sort == SortNewest) {
        const char *id;
        json_object_foreach(entries(), id, value) {
            (void)value;
            placeVisible(id, &front);
        }
    }
    if (sort == SortZA || sort == SortNewest) {
        for (size_t i = 0; i < visibleCount/2; ++i) {
            size_t j = visibleCount-1-i, item = visible[i];
            visible[i] = visible[j];
            visible[j] = item;
        }
    }
    if (selected >= (int)visibleCount) selected = visibleCount ? (int)visibleCount-1 : 0;
}

static json_t *readLibrary(const char *path)
{
    json_t *root = json_load_file(path, JSON_REJECT_DUPLICATES, NULL);
    json_t *names = json_object_get(root, "folders");
    if (json_is_array(names) && json_array_size(names) <= MAX_FOLDERS
        && json_is_object(json_object_get(root, "entries"))) {
        size_t index;
        json_t *name;
        json_array_foreach(names, index, name) {
            if (!json_is_string(name) || !json_string_length(name)) {
                json_decref(root);
                return NULL;
            }
        }
        return root;
    }
    json_decref(root);
    return NULL;
}

static void migrateConfigDirectory(void)
{
    struct stat legacy, current;
    if (stat(LEGACY_CONFIG_DIR, &legacy) || !S_ISDIR(legacy.st_mode)) return;
    if (!stat(LAUNCHER_CONFIG_DIR, &current)) {
        if (!S_ISDIR(current.st_mode)) configPaths = &legacyPaths;
        return;
    }
    if (errno != ENOENT || rename(LEGACY_CONFIG_DIR, LAUNCHER_CONFIG_DIR))
        configPaths = &legacyPaths;
}

static json_t *load(void)
{
    json_t *root = readLibrary(CONFIG);
    if (!root) root = readLibrary(BACKUP);
    if (!root) root = json_pack("{s:[],s:{}}", "folders", "entries");
    return root;
}

static bool writeJson(json_t *data, const char *path, const char *backup,
    const char *temp)
{
    mkdir("sdmc:/config", 0777);
    mkdir(CONFIG_DIR, 0777);
    if (json_dump_file(data, temp, JSON_INDENT(2) | JSON_ENSURE_ASCII)) return false;
    FILE *file = fopen(temp, "r+b");
    if (!file) return false;
    int flushed = fsync(fileno(file));
    int closed = fclose(file);
    if (flushed || closed) return false;

    json_t *previous = json_load_file(path, JSON_REJECT_DUPLICATES, NULL);
    if (previous) {
        json_decref(previous);
        if (unlink(backup) && errno != ENOENT) return false;
        if (rename(path, backup)) return false;
    } else if (unlink(path) && errno != ENOENT) {
        return false;
    }
    return rename(temp, path) == 0;
}

static bool commit(json_t *before, bool changed)
{
    if (before && changed && writeJson(library, CONFIG, BACKUP, TEMP)) {
        json_decref(before);
        rebuild();
        return true;
    }
    if (before) {
        json_decref(library);
        library = before;
    }
    snprintf(status, sizeof(status), "Could not save the library to the SD card.");
    return false;
}

static void setMusicVolume(int value)
{
    json_t *before = json_deep_copy(library);
    if (commit(before, before && !json_object_set_new(library, "musicVolume", json_integer(value))))
        applyAudioSettings();
}

static bool ensureLauncher(int number)
{
    if (number == 1) return validLauncher(library);
    json_t *profiles = json_object_get(library, "launcherProfiles");
    if (!json_is_array(profiles)) {
        if (json_object_set_new(library, "launcherProfiles", json_array())) return false;
        profiles = json_object_get(library, "launcherProfiles");
    }
    while (json_array_size(profiles) < (size_t)(number-1)) {
        if (json_array_append_new(profiles, json_pack("{s:[],s:{}}", "folders", "entries")))
            return false;
    }
    return validLauncher(launcherProfile(number)) ||
        !json_array_set_new(profiles, number-2, json_pack("{s:[],s:{}}", "folders", "entries"));
}

static void selectLauncher(json_t *before, int number, bool ok)
{
    if (ok) ok = !json_object_set_new(library, "activeLauncher", json_integer(number));
    int previousTab = tab;
    tab = 0;
    if (commit(before, ok)) {
        selected = pickerSelected = 0;
        librarySection = SectionAll;
        librarySearch[0] = pickerSearch[0] = 0;
        rebuild();
        rebuildPicker(0);
        char name[120];
        launcherName(number, name, sizeof(name));
        snprintf(status, sizeof(status), "%s selected.", name);
    } else tab = previousTab;
}

static void switchLauncher(int number)
{
    if (number == activeLauncher()) return;
    json_t *before = json_deep_copy(library);
    if (!before) {
        commit(NULL, false);
        return;
    }
    selectLauncher(before, number, ensureLauncher(number));
}

static bool deleteLauncher(int number)
{
    const int count = launcherCount(), active = activeLauncher();
    if (count <= 1 || number < 1 || number > count) return false;
    json_t *before = json_deep_copy(library);
    bool ok = before && ensureLauncher(count);
    json_t *profiles = json_object_get(library,"launcherProfiles");
    if (ok && number == 1) {
        json_t *replacement = json_array_get(profiles,0);
        const char *keys[] = {"folders","entries","launcherName","favorites","allSort","allAppOrder","folderAppOrder","launchShortcuts"};
        for (size_t i = 0; i < sizeof(keys)/sizeof(*keys) && ok; ++i) {
            json_t *value = json_object_get(replacement,keys[i]);
            if (value) ok = !json_object_set(library,keys[i],value);
            else json_object_del(library,keys[i]);
        }
    }
    if (ok) ok = !json_array_remove(profiles,number == 1 ? 0 : (size_t)(number-2)) &&
        !json_object_set_new(library,"launcherProfilesExplicit",json_true());
    int next = active == number ? (number < count ? number : count-1) : active - (active > number);
    if (ok) ok = !json_object_set_new(library,"activeLauncher",json_integer(next));
    int priorTab = tab;
    if (active == number) tab = 0;
    if (!commit(before,ok)) {
        tab = priorTab;
        return false;
    }
    if (active == number) {
        selected = pickerSelected = 0;
        librarySection = SectionAll;
        librarySearch[0] = pickerSearch[0] = 0;
        rebuild();
        rebuildPicker(0);
    }
    menuSelected = number > launcherCount() ? launcherCount()-1 : number-1;
    snprintf(status,sizeof(status),"Launcher deleted.");
    return true;
}

static bool appendFolder(json_t *list, int folder)
{
    return !folder || includesFolder(list, folder) ||
        !json_array_append_new(list, json_integer(folder));
}

static bool saveMembership(const char *key, json_t *list)
{
    size_t count = json_array_size(list);
    if (count > 1) return !json_object_set(entries(), key, list);
    return !json_object_set_new(entries(), key,
        json_integer(count ? json_integer_value(json_array_get(list, 0)) : 0));
}

static bool addTitleIdToFolder(u64 id, int folder)
{
    char key[17];
    titleKey(id,key);
    json_t *existing = json_object_get(entries(),key);
    if (includesFolder(existing,folder)) return true;
    json_t *list = json_is_array(existing) ? json_copy(existing) : json_array();
    bool ok = list != NULL;
    if (ok && json_is_integer(existing)) ok = appendFolder(list,(int)json_integer_value(existing));
    if (ok) ok = appendFolder(list,folder) && saveMembership(key,list);
    json_decref(list);
    return ok;
}

static bool addFolderMembership(size_t index, int folder)
{
    return addTitleIdToFolder(titles[index].id,folder);
}

static bool matchesBulkCategory(size_t index)
{
    return !titles[index].nroPath[0] && (filter == Both || isForwarder(index) == (filter == Forwarders));
}

static size_t countBulkAdd(void)
{
    size_t count = 0;
    for (size_t i = 0; i < titleCount; ++i)
        if (matchesBulkCategory(i) && !includesFolder(shortcutFolders(i),tab)) ++count;
    return count;
}

static bool bulkAddShortcuts(void)
{
    if (!tab || !countBulkAdd()) return false;
    json_t *before = json_deep_copy(library);
    bool ok = before != NULL;
    size_t count = 0;
    for (size_t i = 0; i < titleCount && ok; ++i) {
        if (!matchesBulkCategory(i) || includesFolder(shortcutFolders(i),tab)) continue;
        ok = addFolderMembership(i,tab);
        if (ok) ++count;
    }
    if (!commit(before,ok)) return false;
    snprintf(status,sizeof(status),"Added %zu shortcuts to %s.",count,folderName(tab));
    return true;
}

static bool transferShortcut(size_t index, int from, int to, bool copy)
{
    json_t *before = json_deep_copy(library);
    if (!before) return commit(NULL, false);
    char key[17];
    titleKey(titles[index].id, key);
    if (to < 0) return commit(before, !json_object_del(entries(), key));

    json_t *current = shortcutFolders(index);
    json_t *list = json_array();
    bool ok = list != NULL;
    if (ok && json_is_integer(current)) {
        int folder = (int)json_integer_value(current);
        if (copy || (from >= 0 && folder != from)) ok = appendFolder(list, folder);
    } else if (ok) {
        size_t i;
        json_t *item;
        json_array_foreach(current, i, item) {
            int folder = (int)json_integer_value(item);
            if ((copy || (from >= 0 && folder != from)) && !appendFolder(list, folder)) {
                ok = false;
                break;
            }
        }
    }
    if (ok) ok = appendFolder(list, to) && saveMembership(key, list);
    json_decref(list);
    return commit(before, ok);
}

static void overrideType(size_t index)
{
    json_t *before = json_deep_copy(library);
    if (!before) {
        commit(NULL, false);
        return;
    }
    json_t *types = json_object_get(library, "titleTypes");
    if (!json_is_object(types)) {
        if (json_object_set_new(library, "titleTypes", json_object())) {
            commit(before, false);
            return;
        }
        types = json_object_get(library, "titleTypes");
    }
    char key[17];
    titleKey(titles[index].id, key);
    bool forwarder = !isForwarder(index);
    if (commit(before, !json_object_set_new(types, key, json_boolean(forwarder)))) {
        rebuildPicker(titles[index].id);
        snprintf(status, sizeof(status), "Listed under %s.", filterNames[forwarder ? Forwarders : Games]);
    }
}

static int orderPosition(json_t *order, size_t index)
{
    char key[17];
    titleKey(titles[index].id, key);
    size_t slot;
    json_t *entry;
    json_array_foreach(order, slot, entry) {
        const char *id = json_string_value(entry);
        if (id && !strcmp(key, id)) return (int)slot;
    }
    return -1;
}

static void reorderApps(int next)
{
    if (next == selected) return;
    json_t *before = json_deep_copy(library);
    if (!before) {
        commit(NULL, false);
        return;
    }
    const char *key = orderKey();
    json_t *order = json_object_get(launcherLibrary(), key);
    json_t *updated = json_is_array(order) ? json_copy(order) : json_array();
    bool ok = updated != NULL;
    // Add unseen IDs before remapping positions so other folders keep their order.
    for (size_t i = 0; i < visibleCount && ok; ++i) {
        if (orderPosition(updated, visible[i]) >= 0) continue;
        char id[17];
        titleKey(titles[visible[i]].id, id);
        ok = !json_array_append_new(updated, json_string(id));
    }
    int first = selected < next ? selected : next;
    int last = selected > next ? selected : next;
    int positions[MAX_PAGE+1];
    for (int i = first; i <= last && ok; ++i) {
        positions[i-first] = orderPosition(updated, visible[i]);
        ok = positions[i-first] >= 0;
    }
    for (int i = first; i <= last && ok; ++i) {
        int source = i == next ? selected : next > selected ? i+1 : i-1;
        char id[17];
        titleKey(titles[visible[source]].id, id);
        ok = !json_array_set_new(updated, positions[i-first], json_string(id));
    }
    if (ok) ok = !json_object_set(launcherLibrary(), key, updated);
    json_decref(updated);
    if (commit(before, ok)) selected = next;
}

static int compareTitles(const void *a, const void *b)
{
    const Title *first = a, *second = b;
    int order = strcasecmp(first->name, second->name);
    if (order) return order;
    return (first->id > second->id) - (first->id < second->id);
}

static void iconPath(u64 id, char *path, size_t size)
{
    snprintf(path, size, "%s/%016" PRIX64 ".jpg", ICON_DIR, id);
}

static bool forwarderId(u64 id)
{
    unsigned family = (unsigned)(id >> 56);
    return family == 0x05 || (family == 0x01 && ((id >> 48) & 0xff) != 0);
}

static bool appendScanned(Title item)
{
    if (scannedCount == scanCapacity) {
        size_t next = scanCapacity ? scanCapacity*2 : 64;
        Title *more = realloc(scannedTitles, next*sizeof(*scannedTitles));
        if (!more) return false;
        scannedTitles = more;
        scanCapacity = next;
    }
    scannedTitles[scannedCount++] = item;
    return true;
}

static u64 nroId(const char *path)
{
    u64 hash = UINT64_C(14695981039346656037);
    for (; *path; ++path) {
        unsigned char byte = (unsigned char)*path;
        if (byte >= 'A' && byte <= 'Z') byte += 'a'-'A';
        hash = (hash ^ byte)*UINT64_C(1099511628211);
    }
    return UINT64_C(0xFE00000000000000) | (hash & UINT64_C(0x00FFFFFFFFFFFFFF));
}

static bool assetFits(const NroAssetSection *section, u64 remaining)
{
    return section->offset <= remaining && section->size <= remaining-section->offset;
}

static void storeIconBytes(u64 id, const void *data, size_t size);

static bool readNroMetadata(const char *path, const char *filename, size_t stem, u64 size,
    json_t *names, Title *result, unsigned char **preview, size_t *previewSize, char *author, size_t authorSize, bool skipIcon)
{
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    NroHeader header;
    if (fseek(file, sizeof(NroStart), SEEK_SET) || fread(&header, sizeof(header), 1, file) != 1
        || header.magic != NROHEADER_MAGIC || header.size < sizeof(NroStart)+sizeof(header)
        || header.size > size) {
        fclose(file);
        return false;
    }
    Title item = {.id = nroId(path), .classified = true};
    snprintf(item.nroPath, sizeof(item.nroPath), "%s", path);
    snprintf(item.name, sizeof(item.name), "%.*s", (int)stem, filename);
    if (names) json_array_append_new(names, json_string(item.name));
    u64 remaining = size-header.size;
    NroAssetHeader assets;
    if (remaining >= sizeof(assets) && !fseek(file, header.size, SEEK_SET)
        && fread(&assets, sizeof(assets), 1, file) == 1
        && assets.magic == NROASSETHEADER_MAGIC && assets.version == NROASSETHEADER_VERSION) {
        if (assetFits(&assets.nacp, remaining) && assets.nacp.size >= sizeof(NacpStruct)
            && header.size+assets.nacp.offset <= LONG_MAX
            && !fseek(file, (long)(header.size+assets.nacp.offset), SEEK_SET)) {
            NacpStruct nacp;
            if (fread(&nacp, sizeof(nacp), 1, file) == 1) {
                NacpLanguageEntry *preferred = NULL;
                if (R_SUCCEEDED(nacpGetLanguageEntry(&nacp, &preferred))
                    && preferred && preferred->name[0])
                    snprintf(item.name, sizeof(item.name), "%.*s",
                        (int)sizeof(preferred->name), preferred->name);
                if (author && authorSize) {
                    const NacpLanguageEntry *credit = preferred && preferred->author[0] ? preferred : NULL;
                    for (size_t i = 0; !credit && i < sizeof(nacp.lang)/sizeof(*nacp.lang); ++i)
                        if (nacp.lang[i].author[0]) credit = &nacp.lang[i];
                    if (credit) snprintf(author, authorSize, "%.*s", (int)sizeof(credit->author), credit->author);
                }
                if (names) {
                    for (size_t i=0; i<sizeof(nacp.lang)/sizeof(*nacp.lang); ++i) {
                        size_t length = strnlen(nacp.lang[i].name, sizeof(nacp.lang[i].name));
                        if (length) json_array_append_new(names, json_stringn(nacp.lang[i].name, length));
                    }
                }
            }
        }
        char cachedIcon[128];
        iconPath(item.id, cachedIcon, sizeof(cachedIcon));
        if (result && !skipIcon && assetFits(&assets.icon, remaining) && assets.icon.size && assets.icon.size <= 0x20000
            && header.size+assets.icon.offset <= LONG_MAX
            && (preview || access(cachedIcon, F_OK))
            && !fseek(file, (long)(header.size+assets.icon.offset), SEEK_SET)) {
            unsigned char *icon = malloc((size_t)assets.icon.size);
            if (icon && fread(icon, 1, (size_t)assets.icon.size, file) == assets.icon.size) {
                if (preview) {
                    *preview = icon;
                    *previewSize = (size_t)assets.icon.size;
                    icon = NULL;
                } else storeIconBytes(item.id, icon, (size_t)assets.icon.size);
            }
            free(icon);
        }
    }
    fclose(file);
    if (result) *result = item;
    return true;
}

static bool readNroFile(const char *path, const char *filename, size_t stem, u64 size, json_t *names, Title *result)
{
    return readNroMetadata(path, filename, stem, size, names, result, NULL, NULL, NULL, 0, false);
}

static void scanNroDirectory(json_t *names, const char *path, int depth)
{
    DIR *dir = opendir(path);
    if (!dir) return;
    struct dirent *entry;
    while (atomic_load(&scanPhase) != ScanCanceled && (entry = readdir(dir))) {
        if (entry->d_name[0] == '.') continue;
        char full[sizeof(((Title *)0)->nroPath)];
        int length = snprintf(full, sizeof(full), "%s/%s", path, entry->d_name);
        if (length < 0 || (size_t)length >= sizeof(full)) continue;
        struct stat info;
        if (stat(full, &info)) continue;
        if (S_ISDIR(info.st_mode)) {
            if (depth) scanNroDirectory(names, full, depth-1);
            continue;
        }
        size_t filename = strlen(entry->d_name);
        if (!S_ISREG(info.st_mode) || filename <= 4 || strcasecmp(entry->d_name+filename-4, ".nro"))
            continue;
        if (!strcasecmp(full, "sdmc:/switch/SwitchLauncher/SwitchLauncher.nro")
            || !strcasecmp(full, "sdmc:/switch/SwitchFolders/SwitchFolders.nro")) continue;
        readNroFile(full, entry->d_name, filename-4, (u64)info.st_size, names, NULL);
    }
    closedir(dir);
}

static bool classify(const Title *title, json_t *nroNames)
{
    if (forwarderId(title->id)) return true;
    size_t i;
    json_t *entry;
    json_array_foreach(nroNames, i, entry) {
        const char *name = json_string_value(entry);
        if (name && !strcasecmp(title->name, name)) return true;
    }
    return false;
}

static Title *loadCatalog(size_t *count)
{
    json_t *catalog = json_load_file(CATALOG, JSON_REJECT_DUPLICATES, NULL);
    if (!catalog) catalog = json_load_file(CATALOG_BACKUP, JSON_REJECT_DUPLICATES, NULL);
    size_t capacity = json_object_size(catalog);
    Title *result = capacity ? malloc(capacity * sizeof(*result)) : NULL;
    if (result) {
        const char *key;
        json_t *value;
        json_object_foreach(catalog, key, value) {
            if (strlen(key) != 16 || strspn(key, "0123456789ABCDEFabcdef") != 16) continue;
            u64 id = strtoull(key, NULL, 16);
            json_t *type = json_object_get(value, "forwarder");
            const char *name = json_string_value(json_is_object(value)
                ? json_object_get(value, "name") : value);
            const char *path = json_string_value(json_object_get(value, "nroPath"));
            if (!id || id == ownTitle || !name || !*name) continue;
            if ((id >> 56) == 0xFE && (!path || strncmp(path, "sdmc:/", 6)
                || strlen(path) >= sizeof(result[*count].nroPath) || nroId(path) != id)) continue;
            if ((id >> 56) != 0xFE) path = NULL;
            result[*count] = (Title){.id = id, .classified = json_is_boolean(type),
                .forwarder = json_is_boolean(type) ? json_is_true(type) : forwarderId(id)};
            snprintf(result[*count].name, sizeof(result[*count].name), "%s", name);
            if (path) snprintf(result[*count].nroPath, sizeof(result[*count].nroPath), "%s", path);
            ++*count;
        }
        qsort(result, *count, sizeof(*result), compareTitles);
    }
    json_decref(catalog);
    return result;
}

static void storeIconBytes(u64 id, const void *data, size_t size)
{
    char path[128];
    iconPath(id, path, sizeof(path));
    char temp[144];
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *file = fopen(temp, "wb");
    if (!file) return;
    bool valid = fwrite(data, 1, size, file) == size;
    if (fclose(file) || !valid || (unlink(path) && errno != ENOENT)
        || rename(temp, path)) unlink(temp);
}

static Result scanInstalled(ScanKind kind, json_t *nroNames)
{
    Result rc = nsInitialize();
    if (R_FAILED(rc)) return rc;
    NsApplicationControlData *data = malloc(sizeof(*data));
    if (!data) {
        nsExit();
        return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    }
    bool loadedNroNames = false;
    int total = 0;
    NsApplicationRecord records[64];
    while (atomic_load(&scanPhase) != ScanCanceled) {
        s32 found = 0;
        rc = nsListApplicationRecord(records,64,total,&found);
        if (R_FAILED(rc) || found <= 0) break;
        total += found;
        if (found < 64) break;
    }
    if (R_FAILED(rc)) goto done;
    for (int offset = 0; atomic_load(&scanPhase) != ScanCanceled;) {
        s32 found = 0;
        rc = nsListApplicationRecord(records, 64, offset, &found);
        if (R_FAILED(rc) || found <= 0) break;
        for (int i = 0; i < found && atomic_load(&scanPhase) != ScanCanceled; ++i) {
            int percent = total ? (int)((int64_t)(offset+i)*100/total) : 0;
            atomic_store(&scanPercent,percent < 99 ? percent : 99);
            u64 id = records[i].application_id;
            if (!id || id == ownTitle) continue;
            const Title *cached = NULL;
            for (size_t j = 0; j < titleCount; ++j) {
                if (titles[j].id == id) {
                    cached = &titles[j];
                    break;
                }
            }
            Title item = {.id = id};
            if (cached && kind == ScanIncremental && id != scanInstalledForwarder) {
                item = *cached;
            } else {
                u64 bytes = 0;
                Result meta = nsGetApplicationControlData(NsApplicationControlSource_Storage,
                    id, data, sizeof(*data), &bytes);
                if (R_FAILED(meta) || bytes < sizeof(data->nacp)) {
                    ++scanSkipped;
                    if (!cached) continue;
                    item = *cached;
                } else {
                    NacpLanguageEntry *language = NULL;
                    if (R_SUCCEEDED(nacpGetLanguageEntry(&data->nacp, &language))
                        && language && language->name[0])
                        snprintf(item.name, sizeof(item.name), "%.*s",
                            (int)sizeof(language->name), language->name);
                    else
                        titleKey(id, item.name);
                    if (bytes > sizeof(data->nacp) && bytes <= sizeof(*data))
                        storeIconBytes(id, data->icon, (size_t)(bytes-sizeof(data->nacp)));
                }
            }
            if (!cached) ++scanAdded;
            if (id == scanInstalledForwarder) {
                item.forwarder = true;
                item.classified = true;
            } else if (!item.classified) {
                if (nroNames && !loadedNroNames && !forwarderId(item.id)) {
                    scanNroDirectory(nroNames, "sdmc:/switch", 3);
                    loadedNroNames = true;
                }
                item.forwarder = classify(&item, nroNames);
                item.classified = true;
            }
            if (!appendScanned(item)) {
                rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
                goto done;
            }
        }
        offset += found;
        if (found < 64) break;
    }

done:
    free(data);
    nsExit();
    return rc;
}

static bool saveCatalog(const Title *items, size_t count)
{
    json_t *catalog = json_object();
    bool ok = catalog != NULL;
    for (size_t i = 0; i < count && ok; ++i) {
        char key[17];
        titleKey(items[i].id, key);
        json_t *name = json_string(items[i].name);
        if (!name) name = json_string(key);
        json_t *entry = name ? json_pack("{s:o,s:b}", "name", name,
            "forwarder", (int)items[i].forwarder) : NULL;
        if (entry && items[i].nroPath[0] && json_object_set_new(entry, "nroPath",
                json_string(items[i].nroPath))) {
            json_decref(entry);
            entry = NULL;
        }
        ok = json_object_set_new(catalog, key, entry) == 0;
    }
    if (ok) ok = writeJson(catalog, CATALOG, CATALOG_BACKUP, CATALOG_TEMP);
    json_decref(catalog);
    return ok;
}

static void *refreshCatalog(void *unused)
{
    (void)unused;
    mkdir("sdmc:/config", 0777);
    mkdir(CONFIG_DIR, 0777);
    mkdir(ICON_DIR, 0777);
    json_t *nroNames = json_array();
    Result rc = scanInstalled(scanKind, nroNames);
    json_decref(nroNames);
    if (R_FAILED(rc)) {
        scannedCount = 0;
        snprintf(scanNote, sizeof(scanNote),
            "Installed-title scan failed (0x%08X). Using the saved list.", rc);
    }
    bool ok = true;
    for (size_t i = 0; i < titleCount && ok; ++i)
        if (R_FAILED(rc) || titles[i].nroPath[0]) ok = appendScanned(titles[i]);
    int phase = ScanRunning;
    if (ok && R_SUCCEEDED(rc)) atomic_store(&scanPercent,99);
    scanSucceeded = atomic_compare_exchange_strong(&scanPhase,&phase,ScanFinishing) && ok;
    if (scanSucceeded) {
        if (scannedCount) qsort(scannedTitles, scannedCount, sizeof(*scannedTitles), compareTitles);
        bool changed = scanKind == ScanFull || scannedCount != titleCount;
        for (size_t i = 0; i < scannedCount && !changed; ++i)
            changed = titles[i].id != scannedTitles[i].id || titles[i].classified != scannedTitles[i].classified
                || titles[i].forwarder != scannedTitles[i].forwarder
                || strcmp(titles[i].name, scannedTitles[i].name)
                || strcmp(titles[i].nroPath, scannedTitles[i].nroPath);
        if (changed && !saveCatalog(scannedTitles, scannedCount))
            snprintf(scanNote, sizeof(scanNote), "Could not save the installed-title cache.");
    } else {
        free(scannedTitles);
        scannedTitles = NULL;
        scannedCount = 0;
        if (atomic_load(&scanPhase) != ScanCanceled && !scanNote[0])
            snprintf(scanNote, sizeof(scanNote), "Could not refresh the title catalog. Using the saved list.");
    }
    atomic_store(&scanDone, true);
    return NULL;
}

static bool startRefresh(ScanKind kind, bool manual, u64 installedForwarder)
{
    if (scanning) return false;
    scanKind = kind;
    scanInstalledForwarder = installedForwarder;
    manualScan = manual;
    scanSucceeded = false;
    scanAdded = scanSkipped = scannedCount = scanCapacity = 0;
    scanNote[0] = 0;
    atomic_store(&scanDone, false);
    atomic_store(&scanPhase,ScanRunning);
    atomic_store(&scanPercent,0);
    scanNoticeAt = SDL_GetTicks();
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        if (!pthread_attr_setstacksize(&attributes, 0x20000))
            scanning = pthread_create(&scanner, &attributes, refreshCatalog, NULL) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (scanning) {
        snprintf(databaseStatus, sizeof(databaseStatus), "%s",
            kind == ScanFull ? "Refreshing the full games list..." : "Checking for new installs...");
    } else {
        snprintf(databaseStatus, sizeof(databaseStatus), "Could not start the games list scan.");
        if (!manual) snprintf(status, sizeof(status), "%s", databaseStatus);
    }
    return scanning;
}

static bool applyRefresh(void)
{
    if (!scanning || !atomic_load(&scanDone) || optionsReordering || (view == Move || view == ReorderApps || view == ConfirmRemove || view == ConfirmRandom || view == IconOptions || view == IconBrowser || view == IconExportFolder || view == GameOptions || view == LaunchShortcut || view == CopyShortcut || view == ConfirmUninstall || view == OnlineIcons || view == UninstallScope || view == UninstallFolder || view == SelectHomebrewForwarder)) return false;
    pthread_join(scanner, NULL);
    scanning = false;
    scanNoticeAt = SDL_GetTicks();
    if (!scanSucceeded) {
        snprintf(databaseStatus, sizeof(databaseStatus), "%s",
            atomic_load(&scanPhase) == ScanCanceled ? "Database refresh stopped. Using the saved list." : scanNote);
        return true;
    }
    size_t *newVisible = scannedCount ? malloc(scannedCount * sizeof(*visible)) : NULL;
    size_t *newPicker = scannedCount ? malloc(scannedCount * sizeof(*picker)) : NULL;
    if (scannedCount && (!newVisible || !newPicker)) {
        free(newVisible);
        free(newPicker);
        free(scannedTitles);
        scannedTitles = NULL;
        snprintf(databaseStatus, sizeof(databaseStatus), "Could not display the refreshed list.");
        if (!manualScan) snprintf(status, sizeof(status), "%s", databaseStatus);
        return true;
    }
    u64 selectedId = visibleCount ? titles[visible[selected]].id : 0;
    u64 pickerId = pickerTitle();
    free(titles);
    free(visible);
    free(picker);
    titles = scannedTitles;
    scannedTitles = NULL;
    titleCount = scannedCount;
    visible = newVisible;
    picker = newPicker;
    rebuild();
    rebuildPicker(pickerId);
    for (size_t i = 0; i < visibleCount; ++i)
        if (titles[visible[i]].id == selectedId) selected = (int)i;
    for (int i = 0; i < ICON_SLOTS; ++i) {
        if (scanKind != ScanFull &&
            (!scanInstalledForwarder || icons[i].titleId != scanInstalledForwarder)) continue;
        if (icons[i].texture) SDL_DestroyTexture(icons[i].texture);
        icons[i] = (TileIcon){0};
    }
    ++iconRevision;
    if (scanNote[0]) snprintf(databaseStatus, sizeof(databaseStatus), "%s", scanNote);
    else if (scanSkipped) snprintf(databaseStatus, sizeof(databaseStatus),
        "%zu titles listed. Metadata unavailable for %zu.", titleCount, scanSkipped);
    else if (scanKind == ScanFull) snprintf(databaseStatus, sizeof(databaseStatus),
        "Games list refreshed. %zu entries found.", titleCount);
    else if (scanAdded) snprintf(databaseStatus, sizeof(databaseStatus),
        "New installs found: %zu.", scanAdded);
    else snprintf(databaseStatus, sizeof(databaseStatus), "No new installs found.");
    atomic_store(&scanPercent,100);
    return true;
}

typedef struct {
    char *name, *display;
    bool directory;
} BrowserItem;

static bool browsingIcons, browsingTemplates;

static bool choosingIcon(void)
{
    return browsingIcons && (view == IconBrowser || view == ForwarderBrowser || view == IconToolBrowser);
}
static bool uninstallFromPicker, uninstallFromOrphans;
static u64 *orphanIds;
static size_t orphanCount, orphanSelected;
typedef struct { u64 id; char path[NRO_PATH_SIZE]; } OrphanCandidate;
static OrphanCandidate *orphanCandidates;
static size_t orphanCandidateCount, orphanResultCount;
static pthread_t orphanWorker;
static atomic_bool orphanDone, orphanCancel;
static bool orphanScanning;
enum { SaveSelectedIcon, SaveSelectedIconToFolder, ExtractNroIcon, ReplaceNroIcon, SearchOnlineIcon, IconToolCount };
static Title iconExportTitle;
static View iconExportOrigin;
static int iconToolRow;
static u64 iconToolTitle;
static char iconToolNro[NRO_PATH_SIZE], iconToolName[256], iconToolMessage[160];
static char iconToolAuthor[NRO_AUTHOR_SIZE];
static bool iconToolCanEditAuthor, iconToolAuthorEdited;
static unsigned char *iconReplacement;
static size_t iconReplacementSize;
static pthread_t iconToolWorker;
static atomic_bool iconToolDone;
static bool iconToolWorking, iconToolOk;
static char nspInstallPath[NRO_PATH_SIZE], nspInstallMessage[160];
static pthread_t nspInstallWorker;
static atomic_bool nspInstallDone;
static bool nspInstalling, nspInstallOk;
static size_t nspBrowserSelection;
static bool nspBrowserNeedsRestore, nspFromSd;
static bool forwarderFromNroTab, forwarderFromSd;
static const char *installerKey = "nspInstallerNro";
static View onlineOrigin;
static Provider onlineProvider;
static const char *onlineProviders[] = {"Brave Images", "Google Images", "Wikimedia Commons"};
#define ONLINE_KEY "sdmc:/switch/IconCropNX/serper-key.txt"
static char onlineKey[KEY_SIZE], onlineQuery[513], onlineError[160];
static SearchPage onlinePage, onlineIncoming;
static int onlineSelected, onlineOffset, onlineRequestOffset;
static bool onlineSocket, onlineReady, onlineBusy, onlineDownload, onlineOk;
static pthread_t onlineThread;
static atomic_bool onlineDone;
static unsigned char *onlineImage, *forwarderOnlineJpeg;
static size_t onlineImageSize, forwarderOnlineSize;
static SDL_Texture *onlinePreview;
static char uninstallFolder[NRO_PATH_SIZE];
static char uninstallAutoTarget[NRO_PATH_SIZE];
static bool uninstallIsForwarder;
static int uninstallChoice;
static char browserPath[NRO_PATH_SIZE] = "sdmc:/switch";
static BrowserItem *browserItems;
static size_t browserCount, browserSelected;

static void releaseBrowserItems(BrowserItem *items, size_t count)
{
    for (size_t i = 0; i < count; ++i) { free(items[i].name); free(items[i].display); }
    free(items);
}

static int compareBrowserItems(const void *a, const void *b)
{
    const BrowserItem *left = a, *right = b;
    if (left->directory != right->directory) return left->directory ? -1 : 1;
    return strcasecmp(left->name, right->name);
}

static bool nroExtension(const char *name)
{
    size_t length = strlen(name);
    return length > 4 && !strcasecmp(name+length-4, ".nro");
}

static bool joinBrowserPath(char path[NRO_PATH_SIZE], const char *directory, const char *name)
{
    size_t length = strlen(directory);
    const char *separator = length && directory[length-1] != '/' ? "/" : "";
    int total = snprintf(path, NRO_PATH_SIZE, "%s%s%s", directory, separator, name);
    return total >= 0 && total < NRO_PATH_SIZE;
}

static bool imageExtension(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && (!strcasecmp(dot, ".png") || !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg") ||
        !strcasecmp(dot, ".jpe"));
}

static const char *configuredInstaller(void)
{
    const char *path = json_string_value(json_object_get(library, installerKey));
    return path && !strncmp(path, "sdmc:/", 6) && nroExtension(path) && !strchr(path, '"') ? path : NULL;
}

static bool saveInstaller(const char *path)
{
    json_t *before = json_deep_copy(library);
    return commit(before, before && !json_object_set_new(library, installerKey, json_string(path)));
}

static bool validInstallerNro(const char *path)
{
    if (strchr(path, '"') || (ownNroPath && !strcasecmp(path, ownNroPath))) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    char magic[4];
    bool ok = !fseek(file, 16, SEEK_SET) && fread(magic, 1, sizeof(magic), file) == sizeof(magic) &&
        !memcmp(magic, "NRO0", sizeof(magic));
    fclose(file);
    return ok;
}

static bool nspExtension(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && !strcasecmp(dot, ".nsp");
}

static bool forwarderSpecial;
static int forwarderAddress = 1, forwarderRow;
static char forwarderTarget[NRO_PATH_SIZE], forwarderIcon[NRO_PATH_SIZE];
static char forwarderDefaultIcon[128], forwarderName[513], forwarderResult[160];
static u64 lastInstalledForwarder;
static bool forwarderCopyOpen;

static Palette shortcutTriggerPalette(void)
{
    return json_object_get(library,triggerPaletteKey) ? paletteSetting(triggerPaletteKey) : BluePalette;
}
static char forwarderAuthor[sizeof(((NacpLanguageEntry *)0)->author)];
static const char *addressModes[] = {"32-bit", "36-bit", "32-bit (no alias)", "39-bit"};
static const int addressSequence[] = {2, 3, 1, 0};
enum { ForwarderType, ForwarderTarget, ForwarderName, ForwarderAuthor, ForwarderIcon, ForwarderAddress,
    ForwarderInstall, ForwarderSave, ForwarderRows };
static SDL_Texture *forwarderPreview;
static unsigned char *forwarderJpeg;
static size_t forwarderJpegSize;

static bool openBrowserDirectory(const char *path)
{
    DIR *directory = opendir(path);
    if (!directory) {
        snprintf(status, sizeof(status), "Could not open this SD card folder.");
        return false;
    }
    BrowserItem *items = NULL;
    size_t count = 0, capacity = 0;
    bool ok = true;
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        char child[NRO_PATH_SIZE];
        struct stat info;
        if (!joinBrowserPath(child, path, entry->d_name) || stat(child, &info)) continue;
        bool folder = S_ISDIR(info.st_mode);
        if ((view == UninstallFolder || view == IconExportFolder) && !folder) continue;
        if (!folder && (!S_ISREG(info.st_mode) || !(browsingIcons ?
            imageExtension(entry->d_name) : browsingTemplates ?
            nspExtension(entry->d_name) : nroExtension(entry->d_name)))) continue;
        if (view != ForwarderMenu && view != ForwarderBrowser &&
            (!strcasecmp(child, "sdmc:/switch/SwitchLauncher/SwitchLauncher.nro")
            || !strcasecmp(child, "sdmc:/switch/SwitchFolders/SwitchFolders.nro"))) continue;
        if (count == capacity) {
            size_t next = capacity ? capacity*2 : 32;
            BrowserItem *more = realloc(items, next*sizeof(*items));
            if (!more) {
                ok = false;
                break;
            }
            items = more;
            capacity = next;
        }
        char *name = strdup(entry->d_name);
        if (!name) {
            ok = false;
            break;
        }
        items[count++] = (BrowserItem){.name = name, .directory = folder};
    }
    closedir(directory);
    if (!ok) {
        releaseBrowserItems(items, count);
        snprintf(status, sizeof(status), "Could not list this SD card folder.");
        return false;
    }
    if (count) qsort(items, count, sizeof(*items), compareBrowserItems);
    releaseBrowserItems(browserItems, browserCount);
    browserItems = items;
    browserCount = count;
    browserSelected = 0;
    if (path != browserPath) snprintf(browserPath, sizeof(browserPath), "%s", path);
    status[0] = 0;
    return true;
}

static bool browserHasParent(void)
{
    return strcmp(browserPath, "sdmc:/") != 0 &&
        (view != UninstallFolder || strcmp(browserPath, "sdmc:/switch") != 0);
}

static bool addNroShortcut(const char *path, const char *name, int folder)
{
    u64 id = nroId(path);
    size_t index = 0;
    while (index < titleCount && titles[index].id != id) ++index;
    if (index == titleCount) {
        if (scanning) {
            snprintf(status, sizeof(status), "Database scan running. Try adding the NRO again when it finishes.");
            return false;
        }
        struct stat info;
        Title item;
        mkdir("sdmc:/config", 0777);
        mkdir(CONFIG_DIR, 0777);
        mkdir(ICON_DIR, 0777);
        if (stat(path, &info) || !S_ISREG(info.st_mode) ||
            !readNroFile(path, name, strlen(name)-4, (u64)info.st_size, NULL, &item)) {
            snprintf(status, sizeof(status), "This file could not be opened as a Switch NRO.");
            return false;
        }
        size_t count = titleCount+1;
        Title *updated = malloc(count*sizeof(*updated));
        size_t *newVisible = malloc(count*sizeof(*newVisible));
        size_t *newPicker = malloc(count*sizeof(*newPicker));
        if (!updated || !newVisible || !newPicker) {
            free(updated);
            free(newVisible);
            free(newPicker);
            snprintf(status, sizeof(status), "Could not allocate the NRO shortcut.");
            return false;
        }
        if (titleCount) memcpy(updated, titles, titleCount*sizeof(*titles));
        updated[index] = item;
        qsort(updated, count, sizeof(*updated), compareTitles);
        if (!saveCatalog(updated, count)) {
            free(updated);
            free(newVisible);
            free(newPicker);
            snprintf(status, sizeof(status), "Could not save the NRO path.");
            return false;
        }
        u64 keepPicker = pickerTitle();
        free(titles);
        free(visible);
        free(picker);
        titles = updated;
        visible = newVisible;
        picker = newPicker;
        titleCount = count;
        rebuild();
        rebuildPicker(keepPicker);
        index = 0;
        while (titles[index].id != id) ++index;
    }
    if (inFolder(index, folder)) {
        snprintf(status, sizeof(status), "This NRO is already in %s.", folderName(folder));
        return false;
    } else if (transferShortcut(index, 0, folder, true)) {
        snprintf(status, sizeof(status), "NRO shortcut saved in %s.", folderName(folder));
        return true;
    }
    return false;
}

#define ICON_IMAGE_FOLDER "sdmc:/switch/SwitchLauncher/icons"
#define CUSTOM_ICON_LIMIT (4*1024*1024)

static void customIconPath(u64 id, char path[128], const char *suffix)
{
    snprintf(path, 128, "%s/%016" PRIX64 ".%s", CUSTOM_ICON_DIR, id, suffix);
}

static unsigned char *readIconBytes(const char *path, int limit, int *count)
{
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    long bytes = !fseek(file, 0, SEEK_END) ? ftell(file) : -1;
    unsigned char *data = NULL;
    if (bytes > 0 && bytes <= limit && !fseek(file, 0, SEEK_SET)) {
        data = malloc((size_t)bytes);
        if (data && fread(data, 1, (size_t)bytes, file) != (size_t)bytes) {
            free(data);
            data = NULL;
        }
    }
    fclose(file);
    if (data) *count = (int)bytes;
    return data;
}

static SDL_Texture *loadIconFile(const char *path, int limit)
{
    int bytes;
    unsigned char *data = readIconBytes(path, limit, &bytes);
    if (!data) return NULL;
    SDL_Texture *texture = decodeIcon(data, bytes);
    free(data);
    return texture;
}

static void invalidateIcon(u64 id)
{
    ++iconRevision;
    for (int i = 0; i < ICON_SLOTS; ++i) {
        if (icons[i].titleId != id) continue;
        if (icons[i].texture) SDL_DestroyTexture(icons[i].texture);
        icons[i] = (TileIcon){0};
    }
}

static const char *iconFileExtension(const unsigned char *data, int bytes)
{
    if (bytes >= 8 && !memcmp(data, "\x89PNG\r\n\x1a\n", 8)) return "png";
    if (bytes >= 3 && !memcmp(data, "\xff\xd8\xff", 3)) return "jpg";
    return NULL;
}

static void exportIconTo(const char *name, const unsigned char *data, int bytes, const char *directory)
{
    const char *extension = data ? iconFileExtension(data,bytes) : NULL;
    if (!extension) {
        snprintf(status,sizeof(status),"No readable JPG or PNG icon was found.");
        return;
    }
    if (!strcmp(directory,ICON_IMAGE_FOLDER)) {
        mkdir("sdmc:/switch",0777);
        mkdir("sdmc:/switch/SwitchLauncher",0777);
        mkdir(ICON_IMAGE_FOLDER,0777);
    }
    char safe[75];
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)name; *p && n < sizeof(safe)-1; ++p)
        safe[n++] = isalnum(*p) || *p == '-' || *p == '_' ? (char)*p : '_';
    safe[n] = 0;
    const char *stem = n ? safe : "Icon";
    for (int copy = 0; copy < 1000; ++copy) {
        char filename[100], path[NRO_PATH_SIZE];
        if (copy) snprintf(filename,sizeof(filename),"%s-%d.%s",stem,copy,extension);
        else snprintf(filename,sizeof(filename),"%s.%s",stem,extension);
        if (!joinBrowserPath(path,directory,filename)) break;
        int fd = open(path,O_WRONLY|O_CREAT|O_EXCL,0666);
        if (fd < 0 && errno == EEXIST) continue;
        if (fd < 0) break;
        FILE *out = fdopen(fd,"wb");
        bool saved = false;
        if (out) {
            saved = fwrite(data,1,(size_t)bytes,out) == (size_t)bytes && !fflush(out) && !fsync(fd);
            if (fclose(out)) saved = false;
        } else close(fd);
        if (!saved) {
            unlink(path);
            break;
        }
        snprintf(status,sizeof(status),"Saved %s",filename);
        return;
    }
    snprintf(status,sizeof(status),"Could not save the icon to the SD card.");
}

static void exportIcon(const char *name, const unsigned char *data, int bytes)
{
    exportIconTo(name,data,bytes,ICON_IMAGE_FOLDER);
}

static void exportTitleIconTo(const Title *item, const char *directory)
{
    char path[128];
    int bytes = 0;
    customIconPath(item->id,path,"img");
    unsigned char *data = readIconBytes(path,CUSTOM_ICON_LIMIT,&bytes);
    if (!data) {
        customIconPath(item->id,path,"bak");
        data = readIconBytes(path,CUSTOM_ICON_LIMIT,&bytes);
    }
    if (!data && item->nroPath[0]) data = readEmbeddedNroIcon(item->nroPath,&bytes);
    if (!data) {
        iconPath(item->id,path,sizeof(path));
        data = readIconBytes(path,0x20000,&bytes);
    }
    if (!data && !item->nroPath[0] && R_SUCCEEDED(nsInitialize())) {
        u64 size = 0;
        NsApplicationControlData *control = malloc(sizeof(*control));
        if (control && R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_Storage,
                item->id, control, sizeof(*control), &size)) &&
            size > sizeof(control->nacp) && size <= sizeof(*control)) {
            exportIconTo(item->name,control->icon,(int)(size-sizeof(control->nacp)),directory);
            free(control);
            nsExit();
            return;
        }
        free(control);
        nsExit();
    }
    exportIconTo(item->name,data,bytes,directory);
    free(data);
}

static void exportTitleIcon(const Title *item)
{
    exportTitleIconTo(item,ICON_IMAGE_FOLDER);
}

static void openIconExportFolder(const Title *item)
{
    const char *target = item && item->nroPath[0] ? item->nroPath : NULL;
    char directory[NRO_PATH_SIZE], resolved[NRO_PATH_SIZE];
    if (item && !target && item->id) {
        char key[17];
        titleKey(item->id,key);
        target = json_string_value(json_object_get(json_object_get(library,"forwarderPaths"),key));
        if (!target && item->forwarder && readInstalledForwarderTarget(item->id,resolved,sizeof(resolved)))
            target = resolved;
    }
    if (target && target[0] == '/' && strlen(target)+5 < sizeof(directory))
        snprintf(directory,sizeof(directory),"sdmc:%s",target);
    else if (target && !strncmp(target,"sdmc:/",6) && strlen(target) < sizeof(directory))
        snprintf(directory,sizeof(directory),"%s",target);
    else directory[0] = 0;

    iconExportOrigin = view;
    iconExportTitle = item ? *item : (Title){0};
    view = IconExportFolder;
    if (directory[0] && sdParent(directory) && openBrowserDirectory(directory)) return;
    if (openBrowserDirectory("sdmc:/switch") || openBrowserDirectory("sdmc:/")) {
        status[0] = 0;
        return;
    }
    view = iconExportOrigin;
}

static void saveSelectedIcon(bool chooseFolder)
{
    size_t index = 0;
    while (index < titleCount && titles[index].id != iconToolTitle) ++index;
    if (index == titleCount) {
        snprintf(status,sizeof(status),"Select a game or NRO shortcut first.");
        return;
    }
    const Title *item = &titles[index];
    if (chooseFolder) openIconExportFolder(item);
    else exportTitleIcon(item);
}

static void clearIconReplacement(void)
{
    free(iconReplacement);
    iconReplacement = NULL;
    iconReplacementSize = 0;
}

static void confirmIconReplacement(void)
{
    iconToolCanEditAuthor = readEmbeddedNroAuthor(iconToolNro,iconToolAuthor);
    iconToolAuthorEdited = false;
    view = ConfirmNroIcon;
}

static void chooseIconToolFile(const char *path, const char *filename)
{
    int bytes = 0;
    if (browsingIcons) {
        unsigned char *source = readIconBytes(path,CUSTOM_ICON_LIMIT,&bytes);
        clearIconReplacement();
        if (source) iconReplacement = makeForwarderJpeg(source,bytes,&iconReplacementSize);
        free(source);
        if (!iconReplacement) {
            snprintf(status,sizeof(status),"Choose a readable JPG or PNG image.");
            return;
        }
        confirmIconReplacement();
        return;
    }
    unsigned char *icon = readEmbeddedNroIcon(path,&bytes);
    snprintf(iconToolName,sizeof(iconToolName),"%.*s",(int)strlen(filename)-4,filename);
    if (iconToolRow == ExtractNroIcon) {
        exportIcon(iconToolName,icon,bytes);
        free(icon);
        return;
    }
    if (!icon) {
        snprintf(status,sizeof(status),"This NRO has no readable embedded icon.");
        return;
    }
    free(icon);
    if (!strcasecmp(path,"sdmc:/hbmenu.nro") ||
        !strcasecmp(path,"sdmc:/hbmenu.switch-launcher-backup.nro") ||
        !strcasecmp(path,"sdmc:/switch/hbmenu.nro") || (ownNroPath && !strcasecmp(path,ownNroPath))) {
        snprintf(status,sizeof(status),"This NRO is protected.");
        return;
    }
    snprintf(iconToolNro,sizeof(iconToolNro),"%s",path);
    view = NroIconSource;
}

static void *runIconReplacement(void *unused)
{
    (void)unused;
    int capacity = 0;
    unsigned char *oldIcon = readEmbeddedNroIcon(iconToolNro,&capacity);
    iconToolOk = false;
    if (!oldIcon) {
        snprintf(iconToolMessage,sizeof(iconToolMessage),"The NRO's original icon is unavailable.");
    } else {
        free(oldIcon);
        if (iconReplacementSize > (size_t)capacity) {
            size_t fittedSize = 0;
            unsigned char *fitted = fitNroJpeg(iconReplacement,(int)iconReplacementSize,(size_t)capacity,&fittedSize);
            if (fitted) {
                free(iconReplacement);
                iconReplacement = fitted;
                iconReplacementSize = fittedSize;
            }
        }
        iconToolOk = replaceEmbeddedNroIcon(iconToolNro,iconReplacement,iconReplacementSize,
            iconToolAuthorEdited ? iconToolAuthor : NULL,iconToolMessage,sizeof(iconToolMessage));
    }
    atomic_store(&iconToolDone,true);
    return NULL;
}

static void startIconReplacement(void)
{
    atomic_store(&iconToolDone,false);
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        if (!pthread_attr_setstacksize(&attributes,0x20000))
            iconToolWorking = pthread_create(&iconToolWorker,&attributes,runIconReplacement,NULL) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!iconToolWorking) snprintf(status,sizeof(status),"Could not start the NRO icon replacement.");
}

static bool finishIconReplacement(void)
{
    if (!iconToolWorking || !atomic_load(&iconToolDone)) return false;
    pthread_join(iconToolWorker,NULL);
    iconToolWorking = false;
    snprintf(status,sizeof(status),"%s",iconToolMessage);
    if (iconToolOk) {
        u64 id = nroId(iconToolNro);
        mkdir(CONFIG_DIR,0777);
        mkdir(ICON_DIR,0777);
        storeIconBytes(id,iconReplacement,iconReplacementSize);
        invalidateIcon(id);
        if (homebrewIconId == id) homebrewIconId = 0;
        clearIconReplacement();
        view = nroTabAction ? NroActions : IconTools;
    }
    return true;
}

static bool storeCustomIcon(u64 id, const void *data, size_t bytes)
{
    char path[128], backup[128], temp[128];
    customIconPath(id, path, "img");
    customIconPath(id, backup, "bak");
    customIconPath(id, temp, "tmp");
    mkdir("sdmc:/config", 0777);
    mkdir(CONFIG_DIR, 0777);
    mkdir(CUSTOM_ICON_DIR, 0777);
    FILE *file = fopen(temp, "wb");
    if (!file) return false;
    bool ok = fwrite(data, 1, bytes, file) == bytes && !fflush(file) && !fsync(fileno(file));
    if (fclose(file) || !ok) {
        unlink(temp);
        return false;
    }
    bool existing = !access(path, F_OK);
    if (existing && ((unlink(backup) && errno != ENOENT) || rename(path, backup))) {
        unlink(temp);
        return false;
    }
    if (rename(temp, path)) {
        if (existing) rename(backup, path);
        unlink(temp);
        return false;
    }
    unlink(backup);
    return true;
}

static const Title *iconActionTitle(void)
{
    return nroTabAction ? &homebrewUninstall : &titles[moving];
}

static void useCustomIcon(const char *path)
{
    int bytes;
    unsigned char *data = readIconBytes(path, CUSTOM_ICON_LIMIT, &bytes);
    SDL_Texture *tested = data ? decodeIcon(data, bytes) : NULL;
    if (!tested) {
        free(data);
        snprintf(status, sizeof(status), "Use a readable JPG or PNG up to 4 MB for an app icon.");
        return;
    }
    SDL_DestroyTexture(tested);
    u64 id = iconActionTitle()->id;
    bool saved = storeCustomIcon(id, data, (size_t)bytes);
    free(data);
    if (!saved) {
        snprintf(status, sizeof(status), "Could not save the icon to the SD card.");
        return;
    }
    invalidateIcon(id);
    view = IconOptions;
    snprintf(status, sizeof(status), "Custom icon saved.");
}

static void restoreIcon(void)
{
    char path[128];
    u64 id = iconActionTitle()->id;
    customIconPath(id, path, "bak");
    bool ok = !unlink(path) || errno == ENOENT;
    customIconPath(id, path, "img");
    if (ok) ok = !unlink(path) || errno == ENOENT;
    if (ok) invalidateIcon(id);
    snprintf(status, sizeof(status), "%s", ok ? "Default icon restored." : "Could not remove the custom icon.");
}

static void clearForwarderPreview(void)
{
    if (forwarderPreview) SDL_DestroyTexture(forwarderPreview);
    forwarderPreview = NULL;
    free(forwarderJpeg);
    forwarderJpeg = NULL;
    forwarderJpegSize = 0;
}

static bool updateForwarderPreview(void)
{
    clearForwarderPreview();
    if (forwarderOnlineJpeg && !forwarderIcon[0]) {
        forwarderJpeg = malloc(forwarderOnlineSize);
        if (!forwarderJpeg) return false;
        memcpy(forwarderJpeg, forwarderOnlineJpeg, forwarderOnlineSize);
        forwarderJpegSize = forwarderOnlineSize;
        forwarderPreview = decodeIcon(forwarderJpeg, (int)forwarderJpegSize);
        return forwarderPreview != NULL;
    }
    int bytes = 0;
    const char *path = forwarderIcon[0] ? forwarderIcon : forwarderDefaultIcon;
    unsigned char *source = *path ? readIconBytes(path, CUSTOM_ICON_LIMIT, &bytes) : NULL;
    if (!source && !forwarderIcon[0])
        source = readIconBytes("romfs:/forwarder/default.jpg", 0x20000, &bytes);
    if (source) forwarderJpeg = makeForwarderJpeg(source, bytes, &forwarderJpegSize);
    free(source);
    if (!forwarderJpeg) return false;
    forwarderPreview = decodeIcon(forwarderJpeg, (int)forwarderJpegSize);
    return forwarderPreview != NULL;
}

static void selectForwarderFile(const char *path, const char *filename)
{
    forwarderCopyOpen = false;
    if (browsingIcons) {
        char previous[NRO_PATH_SIZE];
        snprintf(previous, sizeof(previous), "%s", forwarderIcon);
        snprintf(forwarderIcon, sizeof(forwarderIcon), "%s", path);
        if (!updateForwarderPreview()) {
            snprintf(forwarderIcon, sizeof(forwarderIcon), "%s", previous);
            updateForwarderPreview();
            snprintf(status, sizeof(status), "Choose a readable JPG or PNG.");
            return;
        }
        free(forwarderOnlineJpeg);
        forwarderOnlineJpeg = NULL;
    } else if (forwarderSpecial) {
        snprintf(forwarderTarget, sizeof(forwarderTarget), "%s", path);
        forwarderAuthor[0] = 0;
        snprintf(forwarderName, sizeof(forwarderName), "%.*s", (int)(strlen(filename)-4), filename);
    } else {
        Title entry;
        char author[sizeof(forwarderAuthor)] = {0};
        struct stat info;
        mkdir("sdmc:/config", 0777);
        mkdir(CONFIG_DIR, 0777);
        mkdir(ICON_DIR, 0777);
        if (stat(path, &info) || !S_ISREG(info.st_mode) ||
            !readNroMetadata(path, filename, strlen(filename)-4, (u64)info.st_size, NULL, &entry,
                NULL, NULL, author, sizeof(author), false)) {
            snprintf(status, sizeof(status), "This file is not a readable Switch NRO.");
            return;
        }
        snprintf(forwarderTarget, sizeof(forwarderTarget), "%s", path);
        snprintf(forwarderName, sizeof(forwarderName), "%s", entry.name);
        snprintf(forwarderAuthor, sizeof(forwarderAuthor), "%s", author);
        iconPath(entry.id, forwarderDefaultIcon, sizeof(forwarderDefaultIcon));
        if (view == HomebrewList || view == NroActions || view == SdManager) {
            free(forwarderOnlineJpeg);
            forwarderOnlineJpeg = NULL;
            forwarderIcon[0] = 0;
        }
    }
    if (!browsingIcons) updateForwarderPreview();
    forwarderResult[0] = 0;
    forwarderRow = ForwarderInstall;
    if (!browsingIcons) lastInstalledForwarder = 0;
    view = ForwarderMenu;
}

static void createForwarder(bool install)
{
    if (!forwarderTarget[0] || !forwarderName[0]) {
        snprintf(status, sizeof(status), "Choose a target and enter a name.");
        return;
    }
    if (install && scanning) {
        applyRefresh();
        if (scanning) {
            snprintf(status, sizeof(status), "Wait for database analysis before installing.");
            return;
        }
    }
    if (!forwarderJpeg && !updateForwarderPreview()) {
        snprintf(status, sizeof(status), "Could not prepare the icon. Choose another JPG or PNG.");
        return;
    }
    forwarderResult[0] = 0;
    char message[160];
    bool ok = buildForwarder(forwarderTarget, forwarderSpecial, forwarderAddress, forwarderName, forwarderAuthor, install,
        forwarderJpeg, forwarderJpegSize, message, sizeof(message));
    if (ok) {
        if (install) {
            lastInstalledForwarder = strtoull(message,NULL,16);
            snprintf(forwarderResult, sizeof(forwarderResult), "HOME title ID %.16s", message);
            if (!forwarderSpecial) {
                json_t *before = json_deep_copy(library);
                json_t *paths = json_object_get(library,"forwarderPaths");
                if (before && !paths) {
                    json_object_set_new(library,"forwarderPaths",json_object());
                    paths = json_object_get(library,"forwarderPaths");
                }
                commit(before,before && paths && !json_object_set_new(paths,message,json_string(forwarderTarget)));
            }
            snprintf(status, sizeof(status), "Forwarder installed on the HOME Menu.");
            startRefresh(ScanIncremental, false, lastInstalledForwarder);
            forwarderCopyOpen = lastInstalledForwarder != 0;
            menuSelected = tab ? tab-1 : 0;
        } else {
            snprintf(forwarderResult, sizeof(forwarderResult), "%s", message);
            snprintf(status, sizeof(status), "NSP saved in /switch/SwitchLauncher/forwarders.");
        }
    } else snprintf(status, sizeof(status), "%s", message);
}

static void selectBrowserItem(void)
{
    bool parent = browserHasParent();
    if (parent && browserSelected == 0) {
        char folder[NRO_PATH_SIZE];
        snprintf(folder, sizeof(folder), "%s", browserPath);
        char *slash = strrchr(folder, '/');
        if (slash == folder+5) slash[1] = 0;
        else *slash = 0;
        openBrowserDirectory(folder);
        return;
    }
    size_t index = browserSelected-(parent ? 1 : 0);
    if (index >= browserCount) return;
    const BrowserItem *item = &browserItems[index];
    char path[NRO_PATH_SIZE];
    if (!joinBrowserPath(path, browserPath, item->name)) return;
    if (item->directory) openBrowserDirectory(path);
    else if (view == ForwarderBrowser) selectForwarderFile(path, item->name);
    else if (view == IconToolBrowser) chooseIconToolFile(path, item->name);
    else if (view == NspBrowser) {
        snprintf(nspInstallPath, sizeof(nspInstallPath), "%s", path);
        view = ConfirmNsp;
    }
    else if (view == InstallerBrowser) {
        if (!validInstallerNro(path)) snprintf(status, sizeof(status), "Choose a readable Switch NRO.");
        else if (saveInstaller(path)) view = ConfirmNsp;
    }
    else if (browsingIcons) useCustomIcon(path);
    else addNroShortcut(path, item->name, tab);
}

static void panel(int x, int y, int w, int h, int radius, SDL_Color color)
{
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
    SDL_Rect center = {x, y + radius, w, h - 2*radius};
    SDL_RenderFillRect(renderer, &center);
    int inset = radius;
    for (int row = 0; row < radius; ++row) {
        int dy = radius - row - 1;
        while (inset > 0 && (radius - inset + 1)*(radius - inset + 1) + dy*dy <= radius*radius)
            --inset;
        SDL_RenderDrawLine(renderer, x + inset, y + row, x + w - inset - 1, y + row);
        SDL_RenderDrawLine(renderer, x + inset, y + h - row - 1,
            x + w - inset - 1, y + h - row - 1);
    }
}

static SDL_Color shade(SDL_Color face, SDL_Color tint, unsigned strength)
{
    return (SDL_Color){
        (face.r*(100-strength)+tint.r*strength)/100,
        (face.g*(100-strength)+tint.g*strength)/100,
        (face.b*(100-strength)+tint.b*strength)/100, face.a
    };
}

static void raisedBadge(int x, int y, int width, int height, SDL_Color face)
{
    int radius = height/3;
    const SDL_Color black = {0,0,0,255}, white = {255,255,255,255};
    panel(x, y+3, width, height, radius, shade(face, black, 61));
    panel(x, y, width, height, radius, shade(face, white, 30));
    panel(x+1, y+2, width-2, height-2, radius-1, face);
    panel(x+3, y+3, width-6, height/3, height/6, shade(face, white, 15));
}

static SDL_Color paletteFace(Palette palette, char key)
{
    if (palette == BlackPalette) return (SDL_Color){26,28,34,255};
    if (palette == BluePalette) return (SDL_Color){28,87,171,255};
    if (palette == GreenPalette) return (SDL_Color){27,110,64,255};
    if (palette == ClassicPalette) return theme()->card;
    switch (key) {
        case 'A': return (SDL_Color){40,132,59,255};
        case 'B': return (SDL_Color){177,45,52,255};
        case 'X': return (SDL_Color){44,98,190,255};
        case 'Y': return (SDL_Color){227,177,32,255};
        default: return (SDL_Color){77,84,94,255};
    }
}

enum { StorageBadgeTextSize = 18, StorageBadgePadding = 24 };

static void drawStorageBadge(int right, int y, int width, const char *text, SDL_Color face, SDL_Color textColor)
{
    raisedBadge(right-width,y,width,24,face);
    labelInRow(right-width+12,y,width-16,24,StorageBadgeTextSize,text,textColor);
}

static bool isPromptButton(const char *word)
{
    static const char *keys[] = {"A","B","X","Y","L","R","ZL","ZR","L3","R3",
        "+","-","L/R","ZL/ZR","L3/R3","Left","Right","Up","Down","D-pad"};
    for (size_t i = 0; i < sizeof(keys)/sizeof(*keys); ++i)
        if (!strcmp(word, keys[i])) return true;
    return false;
}

static void drawButtonFace(int x, int y, int width, int height, SDL_Color face, bool shadow)
{
    enum { Steps = 8, EdgePoints = 4*(Steps+1) };
    SDL_Vertex vertices[1+2*EdgePoints];
    int indices[9*EdgePoints];
    const SDL_Color white = {255,255,255,255}, black = {0,0,0,255};
    static float cosine[EdgePoints], sine[EdgePoints];
    static bool samplesReady;
    if (!samplesReady) {
        for (int i = 0; i < EdgePoints; ++i) {
            float angle = (i/(Steps+1)+i%(Steps+1)/(float)Steps)*1.570796327f;
            cosine[i] = cosf(angle);
            sine[i] = sinf(angle);
        }
        samplesReady = true;
    }
    const float radius = fminf(width,height)/2;
    vertices[0] = (SDL_Vertex){{x+width/2.0f,y+height/2.0f},face,{0,0}};
    for (int i = 0; i < EdgePoints; ++i) {
        int corner = i/(Steps+1);
        float cx = corner == 0 || corner == 3 ? width-radius : radius;
        float cy = corner <= 1 ? height-radius : radius;
        for (int edge = 0; edge < 2; ++edge) {
            float r = radius-(edge ? 0 : 1);
            float px = cx+cosine[i]*r, py = cy+sine[i]*r;
            SDL_Color tone = shadow ? face : py < height/2.0f ?
                shade(face,white,(unsigned)(42*(1-2*py/height))) :
                shade(face,black,(unsigned)(36*(2*py/height-1)));
            if (edge) tone.a = 0;
            vertices[1+i*2+edge] = (SDL_Vertex){{x+px,y+py},tone,{0,0}};
        }
        int a = 1+i*2, b = 1+((i+1)%EdgePoints)*2;
        int triangles[] = {0,a,b, a,a+1,b, b,a+1,b+1};
        memcpy(indices+i*9,triangles,sizeof(triangles));
    }
    if (SDL_RenderGeometry(renderer,NULL,vertices,1+2*EdgePoints,indices,9*EdgePoints) < 0)
        panel(x,y,width,height,(int)radius,face);
}

static int layoutPrompts(int x, int y, int height, int size, const char *line,
    SDL_Color color, Palette palette, bool render)
{
    const int start = x;
    while (*line) {
        if (*line == ' ') {
            x += labelWidth(" ", size);
            ++line;
            continue;
        }
        size_t count = strcspn(line, " ");
        char word[256];
        size_t length = count < sizeof(word)-1 ? count : sizeof(word)-1;
        memcpy(word, line, length);
        word[length] = 0;
        line += count;
        int width = labelWidth(word, size);
        if (isPromptButton(word)) {
            const int badgeHeight = size+3;
            const int badgeWidth = width+8 > badgeHeight ? width+8 : badgeHeight;
            if (render) {
                bool gold = palette == XboxPalette && !strcmp(word,"Y");
                SDL_Color face = paletteFace(palette,word[0]);
                int top = y+(height-badgeHeight)/2-1;
                drawButtonFace(x,top+2,badgeWidth,badgeHeight,shade(face,dark,72),true);
                drawButtonFace(x,top,badgeWidth,badgeHeight,face,false);
                labelInRow(x+(badgeWidth-width)/2, y-1, width+1, height, size, word, gold ? dark : ink);
            }
            x += badgeWidth;
        } else {
            if (render) labelInRow(x, y, width+1, height, size, word, color);
            x += width;
        }
    }
    return x-start;
}

static void prompts(int x, int y, int width, int height, int size, const char *line, SDL_Color color)
{
    Palette palette = paletteSetting(buttonPaletteKey);
    if (palette == ClassicPalette) {
        labelInRow(x, y, width, height, size, line, color);
        return;
    }
    while (size > 12 && layoutPrompts(0,0,height,size,line,color,palette,false) > width) --size;
    layoutPrompts(x,y,height,size,line,color,palette,true);
}

static SDL_Texture *loadCachedTitleIcon(u64 id)
{
    char path[128];
    customIconPath(id,path,"img");
    SDL_Texture *texture = loadIconFile(path,CUSTOM_ICON_LIMIT);
    if (!texture) {
        customIconPath(id,path,"bak");
        texture = loadIconFile(path,CUSTOM_ICON_LIMIT);
    }
    if (!texture) {
        iconPath(id,path,sizeof(path));
        texture = loadIconFile(path,0x20000);
    }
    return texture;
}

static SDL_Texture *titleIcon(int slot, const Title *title, bool sdIndex)
{
    u64 id = title->id;
    TileIcon *icon = &icons[slot];
    if (icon->loaded && icon->titleId == id) return icon->texture;
    if (sdIndex || slot != RANDOM_ICON_SLOT) return NULL;
    if (icon->texture) SDL_DestroyTexture(icon->texture);
    *icon = (TileIcon){.loaded = true, .titleId = id};
    icon->texture = loadCachedTitleIcon(id);
    if (!icon->texture && slot == RANDOM_ICON_SLOT && title->nroPath[0]) {
        int bytes = 0;
        unsigned char *data = readEmbeddedNroIcon(title->nroPath,&bytes);
        if (data) icon->texture = decodeIcon(data,bytes);
        free(data);
    }
    return icon->texture;
}

static void clearRecentIcons(void)
{
    for (size_t i = 0; i < RecentGameStrip; ++i) {
        if (recentIcons[i].texture) SDL_DestroyTexture(recentIcons[i].texture);
        recentIcons[i] = (TileIcon){0};
    }
}

static SDL_Texture *recentGameIcon(size_t row)
{
    u64 id = recentGames[row].id;
    TileIcon *icon = &recentIcons[row%RecentGameStrip];
    if (icon->loaded && icon->titleId == id) return icon->texture;
    if (icon->texture) SDL_DestroyTexture(icon->texture);
    *icon = (TileIcon){.loaded=true,.titleId=id,.texture=loadCachedTitleIcon(id)};
    if (!icon->texture && R_SUCCEEDED(nsInitialize())) {
        u64 size = 0;
        NsApplicationControlData *data = malloc(sizeof(*data));
        if (data) {
            Result rc = nsGetApplicationControlData(NsApplicationControlSource_CacheOnly,id,data,sizeof(*data),&size);
            if (R_FAILED(rc) || size <= sizeof(data->nacp))
                rc = nsGetApplicationControlData(NsApplicationControlSource_Storage,id,data,sizeof(*data),&size);
            if (R_SUCCEEDED(rc) && size > sizeof(data->nacp) && size <= sizeof(*data))
                icon->texture = decodeIcon(data->icon,(int)(size-sizeof(data->nacp)));
        }
        free(data);
        nsExit();
    }
    return icon->texture;
}

static void drawRecentGameIcon(size_t row, SDL_Rect area)
{
    SDL_Texture *texture = recentGameIcon(row);
    if (texture) SDL_RenderCopy(renderer,texture,NULL,&area);
    else {
        panel(area.x,area.y,area.w,area.h,12,theme()->card);
        int size = 24;
        int width = labelWidth("NX",size);
        labelInRow(area.x+(area.w-width)/2,area.y,width+2,area.h,size,"NX",muted);
    }
}

static SDL_Texture *getIcon(int slot, size_t index)
{
    return titleIcon(slot,&titles[index],false);
}

enum { GRID_SLIDE_MS = 300, ICON_POP_MS = 315, ICON_RISE_MS = 120 };

typedef struct {
    bool initialized, picker;
    int folder, launcher, page, cursor;
    Filter filter;
    u64 focusedTitle;
    Uint32 slideStart, popStart;
    int slideDistance;
    bool popping;
} GridAnimation;

static GridAnimation grid;
static bool animatingGrid;

static float easeInOut(float t)
{
    return t*t*(3.0f-2.0f*t);
}

static void animateGrid(bool picker, int page, int cursor, u64 focusedTitle, Uint32 now)
{
    int launcher = activeLauncher();
    if (!grid.initialized || grid.picker != picker || grid.folder != tab || grid.launcher != launcher
        || grid.page != page || (picker && grid.filter != filter)) {
        int direction = page != grid.page ? (page > grid.page ? 1 : -1) : tab < grid.folder ? -1 : 1;
        grid.slideDistance = grid.initialized ? direction*28 : 0;
        grid.slideStart = now;
        grid.popping = focusedTitle != 0;
        grid.popStart = now;
    } else if (grid.cursor != cursor || grid.focusedTitle != focusedTitle) {
        grid.popping = focusedTitle != 0;
        grid.popStart = now;
    }
    grid.initialized = true;
    grid.picker = picker;
    grid.folder = tab;
    grid.launcher = launcher;
    grid.page = page;
    grid.filter = filter;
    grid.cursor = cursor;
    grid.focusedTitle = focusedTitle;
}

static float focusPop(Uint32 age)
{
    if (age >= ICON_POP_MS) return 0.0f;
    if (age < ICON_RISE_MS) return easeInOut(age/(float)ICON_RISE_MS);
    return 1.0f-easeInOut((age-ICON_RISE_MS)/(float)(ICON_POP_MS-ICON_RISE_MS));
}

static void artworkCard(SDL_Rect card, SDL_Texture *texture, const char *name, float grow)
{
    SDL_Rect bounds = {card.x+6, card.y+6, card.w-12, card.h-12};
    if (texture) {
        int width, height;
        if (!SDL_QueryTexture(texture, NULL, NULL, &width, &height) && width > 0 && height > 0) {
            float scaleX = (bounds.w+2*grow)/width;
            float scaleY = (bounds.h+2*grow)/height;
            float scale = scaleX > scaleY ? scaleX : scaleY;
            float w = width*scale, h = height*scale;
            SDL_FRect art = {bounds.x+(bounds.w-w)/2, bounds.y+(bounds.h-h)/2, w, h};
            SDL_RenderSetClipRect(renderer, &bounds);
            SDL_RenderCopyF(renderer, texture, NULL, &art);
            SDL_RenderSetClipRect(renderer, NULL);
        }
    } else {
        panel(bounds.x, bounds.y, bounds.w, bounds.h, 12, dark);
        labelInRow(card.x+card.w/2-17, card.y+10, 45, card.h/2, 25, "NX", theme()->accent);
    }
    int size = launcherText(card.h > 120 ? 22 : 17);
    int width = bounds.w-14;
    char lines[2][520];
    int count = splitCardTitle(name, width, size, lines);
    int bandHeight = count*(size+4)+4;
    int bandY = bounds.y+bounds.h-bandHeight-3;
    panel(bounds.x+3, bandY, bounds.w-6, bandHeight, 8, (SDL_Color){0, 0, 0, 174});
    for (int i = 0; i < count; ++i)
        labelInRow(bounds.x+7, bandY+2+i*(size+4), width, size+4, size, lines[i], ink);
}

typedef enum { BadgeNone, BadgeInFolder, BadgeOutsideFolders } MembershipBadge;

static void tile(int slot, const Title *title, bool sdIndex, MembershipBadge membershipBadge, bool focused, int slide, float pop)
{
    const CardGrid *grid = &cardGrids[gridIndex()];
    int stepX = folderSidebarVisible() ? 880/grid->columns : grid->stepX;
    SDL_Rect card = {64+slot%grid->columns*stepX, 204+slot/grid->columns*grid->stepY+slide,
        stepX-15, grid->stepY-16};
    int x = card.x, y = card.y;
    bool compact = card.h < 120;
    const Theme *colors = theme();
    if (focused) panel(x-3, y-3, card.w+6, card.h+6, 17, colors->accent);
    panel(x, y, card.w, card.h, 14, focused ? colors->focus : colors->card);
    SDL_Texture *texture = titleIcon(slot,title,sdIndex);
    float grow = focused ? pop*(compact ? 2.0f : 3.0f) : 0.0f;
    if (option("artworkCards")) {
        artworkCard(card, texture, title->name, grow);
    } else {
        int side = compact ? 64 : 108;
        int top = compact ? 8 : 13;
        SDL_FRect cover = {x+(card.w-side)/2-grow, y+top-grow, side+2*grow, side+2*grow};
        if (texture) SDL_RenderCopyF(renderer, texture, NULL, &cover);
        else {
            panel((int)cover.x, (int)cover.y, (int)cover.w, (int)cover.h, 12, dark);
            labelInRow(x+card.w/2-(compact ? 13 : 26), y+top, side, side,
                compact ? 24 : 42, "NX", colors->accent);
        }
        labelInRow(x+10, y+top+side+3, card.w-20, card.h-top-side-6,
            launcherText(compact ? 17 : 22), title->name, ink);
    }
    if (title->nroPath[0]) {
        int badge = compact ? 29 : 39;
        panel(x+7, y+8, badge, 19, 7, dark);
        labelInRow(x+11, y+8, badge-6, 19, compact ? 12 : 15, "NRO", colors->accent);
    }
    if (membershipBadge != BadgeNone) {
        int badge = compact ? 24 : 31;
        int bx = x+card.w-badge-8, by = y+8;
        bool checked = membershipBadge == BadgeInFolder;
        panel(bx,by,badge,badge,badge/2,checked ? (SDL_Color){34,145,79,255} : (SDL_Color){177,45,52,255});
        SDL_SetRenderDrawColor(renderer, 245, 255, 248, 255);
        for (int stroke = -1; stroke <= 1; ++stroke) {
            if (checked) {
                SDL_RenderDrawLine(renderer,bx+badge/4,by+badge/2+stroke,bx+badge*2/5,by+badge*2/3+stroke);
                SDL_RenderDrawLine(renderer,bx+badge*2/5,by+badge*2/3+stroke,bx+badge*3/4,by+badge/3+stroke);
            } else {
                SDL_RenderDrawLine(renderer,bx+badge/3,by+badge/3+stroke,bx+badge*2/3,by+badge*2/3+stroke);
                SDL_RenderDrawLine(renderer,bx+badge/3,by+badge*2/3+stroke,bx+badge*2/3,by+badge/3+stroke);
            }
        }
    }
}

static bool favorite(int folder)
{
    json_t *favorites = json_object_get(launcherLibrary(), "favorites");
    for (size_t i = 0; i < json_array_size(favorites); ++i)
        if (json_integer_value(json_array_get(favorites, i)) == folder) return true;
    return false;
}

static int folderOrder(int order[MAX_FOLDERS+1])
{
    int count = 1;
    order[0] = 0;
    for (int i = 1; i <= folderCount(); ++i)
        if (favorite(i)) order[count++] = i;
    for (int i = 1; i <= folderCount(); ++i)
        if (!favorite(i)) order[count++] = i;
    return count;
}

static int orderedPosition(const int *order, int count, int folder)
{
    for (int i = 0; i < count; ++i)
        if (order[i] == folder) return i;
    return 0;
}

static void tabLabel(int x, int width, const char *name, SDL_Color color)
{
    int size = launcherText(22);
    int full = labelWidth(name,size);
    if (full <= width) {
        labelInRow(x,136,width,42,size,name,color);
        return;
    }
    scrollingTabs = true;
    const int pause = 950;
    int overflow = full-width;
    int travel = overflow*1000/42;
    int phase = (SDL_GetTicks()-tabScrollStart) % (2*(pause+travel));
    int offset = 0;
    if (phase >= pause && phase < pause+travel) offset = (phase-pause)*overflow/travel;
    else if (phase >= pause+travel && phase < 2*pause+travel) offset = overflow;
    else if (phase >= 2*pause+travel) offset = overflow-(phase-2*pause-travel)*overflow/travel;
    SDL_Rect clip = {x, 139, width, 36};
    SDL_RenderSetClipRect(renderer, &clip);
    labelInRow(x-offset,136,full+2,42,size,name,color);
    SDL_RenderSetClipRect(renderer, NULL);
}

typedef struct { SDL_Rect rect; int folder, section; } LibraryTab;
static LibraryTab drawnTabs[MAX_FOLDERS+SectionCount];
static size_t drawnTabCount;

static void tabs(void)
{
    drawnTabCount = 0;
    int order[MAX_FOLDERS+1];
    int count = folderOrder(order);
    int total = count+SectionCount-1;
    int activePosition = tab ? orderedPosition(order,count,tab)+SectionCount-1 : librarySection;
    const int sectionWidths[] = {177,245,147,88};
    const int folderWidth = 140, gap = 10, available = 1152;
    int used = 0, first = 0;
    for (int i = 0; i <= activePosition; ++i) {
        used += (i < SectionCount ? sectionWidths[i] : folderWidth)+gap;
        while (used-gap > available) {
            used -= (first < SectionCount ? sectionWidths[first] : folderWidth)+gap;
            ++first;
        }
    }
    const Theme *colors = theme();
    int x = 64;
    for (int i = first; i < total; ++i) {
        int width = i < SectionCount ? sectionWidths[i] : folderWidth;
        if (x+width > 64+available) break;
        int folder = i < SectionCount ? 0 : order[i-SectionCount+1];
        drawnTabs[drawnTabCount++] = (LibraryTab){.rect={x,136,width,42},.folder=folder,
            .section=i < SectionCount ? i : SectionAll};
        bool pinned = folder && favorite(folder);
        bool active = i == activePosition;
        panel(x,136,width,42,14,active ? colors->accent : colors->card);
        if (pinned) label(x+11,144,16,22,"*",active ? dark : colors->accent);
        int left = pinned ? 28 : 12;
        tabLabel(x+left,width-left-11,
            i < SectionCount ? sectionNames[i] : folderName(folder),active ? dark : ink);
        x += width+gap;
    }
}

enum { OptionLaunchers, OptionColors, OptionControls, OptionAudio, OptionDatabase, OptionSearch, OptionHomebrew, OptionForwarder, OptionInstallNsp, OptionAlbum, OptionIconTools, OptionSdManager, OptionAutoGenre, OptionSendFiles, OptionLanSettings, OptionUsbMtp, OptionLauncherUpdate,
    OptionRecentGames, OptionSdFavorites, OptionFavorite, OptionReorder, OptionRename, OptionDelete, OptionGame, OptionCount };

enum { GameMove, GameCopy, GameRemove, GameIcon, GameUninstall, GameLaunchShortcut, GameActionCount };

static bool gameActionAvailable(int action)
{
    return (!membershipBadgeKey() && gameOptionsOrigin != RecentGames) ||
        (action != GameMove && action != GameRemove);
}
enum { NroLaunchShortcut = 6, NroActionCount };
static const struct { u64 button; const char *key, *label; } launchSlots[] = {
    {HidNpadButton_A, "A", "ZL + A"}, {HidNpadButton_B, "B", "ZL + B"},
    {HidNpadButton_X, "X", "ZL + X"}, {HidNpadButton_Y, "Y", "ZL + Y"},
    {HidNpadButton_A, "ZR+A", "ZR + A"}, {HidNpadButton_B, "ZR+B", "ZR + B"},
    {HidNpadButton_X, "ZR+X", "ZR + X"}, {HidNpadButton_Y, "ZR+Y", "ZR + Y"},
    {HidNpadButton_Up, "ZR+Up", "ZR + D-pad Up"},
    {HidNpadButton_Down, "ZR+Down", "ZR + D-pad Down"},
    {HidNpadButton_Left, "ZR+Left", "ZR + D-pad Left"},
    {HidNpadButton_Right, "ZR+Right", "ZR + D-pad Right"}
};
enum { LaunchSlotsPerPage = 4, LaunchZrFirstSlot = 4, LaunchSlotCount = sizeof(launchSlots)/sizeof(*launchSlots) };
static Title shortcutTarget;
static View shortcutOrigin;
static bool shortcutChoosing, shortcutApps;
static size_t shortcutChoice;

static json_t *launchSlot(int slot)
{
    return json_object_get(json_object_get(launcherLibrary(),"launchShortcuts"),launchSlots[slot].key);
}

#define ALBUM_ROOT "sdmc:/hbmenu.nro"
#define ALBUM_BACKUP "sdmc:/hbmenu.switch-launcher-backup.nro"
#define ALBUM_STAGE "sdmc:/hbmenu.switch-launcher-stage.nro"
#define LAUNCHER_NRO "sdmc:/switch/SwitchLauncher/SwitchLauncher.nro"

static bool albumRestore, albumAvailable, albumConfirm;
static char albumOwner[120];

static bool albumNroName(const char *path, char *name, size_t size)
{
    struct stat info;
    Title item;
    const char *file = strrchr(path,'/')+1;
    unsigned char *icon = NULL;
    size_t bytes = 0;
    bool valid = !stat(path,&info) && S_ISREG(info.st_mode) &&
        readNroMetadata(path,file,strlen(file)-4,(u64)info.st_size,NULL,&item,&icon,&bytes,NULL,0,false);
    free(icon);
    if (valid) snprintf(name,size,"%s",item.name);
    return valid;
}

static void refreshAlbumOptions(void)
{
    char current[sizeof(albumOwner)];
    bool hasCurrent = albumNroName(ALBUM_ROOT,current,sizeof(current));
    albumRestore = access(ALBUM_BACKUP,F_OK) == 0;
    bool isLauncher = hasCurrent && !strcasecmp(current,"Switch Launcher");
    bool rootMissing = !hasCurrent && access(ALBUM_ROOT,F_OK) != 0;
    albumAvailable = albumRestore ? (isLauncher || rootMissing) &&
        albumNroName(ALBUM_BACKUP,albumOwner,sizeof(albumOwner)) :
        hasCurrent && !isLauncher;
    if (!albumRestore)
        snprintf(albumOwner,sizeof(albumOwner),"%s",hasCurrent ? current : "Unavailable");
}

static bool copyAlbumNro(const char *source)
{
    FILE *in = fopen(source,"rb");
    if (!in) return false;
    int fd = open(ALBUM_STAGE,O_WRONLY|O_CREAT|O_EXCL,0666);
    if (fd < 0) {
        fclose(in);
        return false;
    }
    FILE *out = fdopen(fd,"wb");
    if (!out) close(fd);
    unsigned char *buffer = malloc(128*1024);
    bool ok = out && buffer;
    while (ok) {
        size_t bytes = fread(buffer,1,128*1024,in);
        if (!bytes) {
            ok = !ferror(in);
            break;
        }
        ok = fwrite(buffer,1,bytes,out) == bytes;
    }
    if (ok) ok = !fflush(out) && !fsync(fd);
    if (out && fclose(out)) ok = false;
    fclose(in);
    free(buffer);
    if (!ok) unlink(ALBUM_STAGE);
    return ok;
}

static void changeAlbumHandler(void)
{
    bool restore = albumRestore;
    refreshAlbumOptions();
    if (!albumAvailable || albumRestore != restore) {
        snprintf(status,sizeof(status),"Album files changed. Review the current state first.");
        return;
    }
    if (restore) {
        bool moved = access(ALBUM_ROOT,F_OK) == 0;
        if (moved && (access(ALBUM_STAGE,F_OK) == 0 || rename(ALBUM_ROOT,ALBUM_STAGE))) {
            snprintf(status,sizeof(status),"Could not move Switch Launcher out of Album.");
            return;
        }
        if (rename(ALBUM_BACKUP,ALBUM_ROOT)) {
            bool rolledBack = !moved || !rename(ALBUM_STAGE,ALBUM_ROOT);
            snprintf(status,sizeof(status),"%s",rolledBack ? "Could not restore the saved Album handler." :
                "Restore failed. The original handler is still in the root backup file.");
            return;
        }
        char stagedName[120];
        if (moved || (albumNroName(ALBUM_STAGE,stagedName,sizeof(stagedName)) &&
            !strcasecmp(stagedName,"Switch Launcher"))) unlink(ALBUM_STAGE);
        snprintf(status,sizeof(status),"Album handler restored. Reopen Album to use it.");
    } else {
        char name[120];
        if (!albumNroName(LAUNCHER_NRO,name,sizeof(name)) || strcasecmp(name,"Switch Launcher")) {
            snprintf(status,sizeof(status),"Install Switch Launcher in /switch/SwitchLauncher first.");
            return;
        }
        if (!copyAlbumNro(LAUNCHER_NRO)) {
            snprintf(status,sizeof(status),"Could not stage Switch Launcher on the SD card.");
            return;
        }
        if (!albumNroName(ALBUM_STAGE,name,sizeof(name)) || strcasecmp(name,"Switch Launcher") ||
            access(ALBUM_BACKUP,F_OK) == 0 || rename(ALBUM_ROOT,ALBUM_BACKUP)) {
            unlink(ALBUM_STAGE);
            snprintf(status,sizeof(status),"Could not back up the current Album handler.");
            return;
        }
        if (rename(ALBUM_STAGE,ALBUM_ROOT)) {
            bool restored = !rename(ALBUM_BACKUP,ALBUM_ROOT);
            if (restored) unlink(ALBUM_STAGE);
            snprintf(status,sizeof(status),"%s",restored ? "Could not set Switch Launcher as the Album handler." :
                "Album update failed. The original handler is still in the root backup file.");
            return;
        }
        snprintf(status,sizeof(status),"Switch Launcher will open the next time you enter Album.");
    }
    refreshAlbumOptions();
}

static int menuCount(void)
{
    if (view == Move) return folderCount()+1;
    if (view == CopyShortcut || view == HomebrewFolder) return folderCount();
    if (view == GameOptions) return GameActionCount;
    if (view == Colors) return THEME_COUNT+FirstThemeRow;
    if (view == Controls) return ControlsShortcutsRow+1;
    if (view == Audio) return 6;
    if (view == Database) return 4;
    if (view == Launchers) return launcherCount();
    return (tab ? OptionGame : OptionFavorite)+(visibleCount ? 1 : 0);
}

static const char *const optionKeys[OptionCount] = {
    "launchers","colorsLayout","controls","audio","database","search","homebrew",
    "forwarder","installNsp","album","iconTools","sdManager","autoGenre","sendFiles","lanSettings","usbMtp","launcherUpdate",
    "recentGames","sdFavorites","favoriteFolder","reorderFolders","renameFolder","deleteFolder","gameSettings"
};
static int optionsDraft[OptionCount], optionsOriginalRow;

static void readOptionsOrder(int order[OptionCount])
{
    json_t *saved = json_object_get(library,"optionsOrder");
    for (int first = 0; first < OptionCount; first = first ? OptionCount : OptionFavorite) {
        int end = first ? OptionCount : OptionFavorite;
        int next = first;
        bool seen[OptionCount] = {0};
        for (size_t row = 0; row < json_array_size(saved) && row < OptionCount; ++row) {
            const char *key = json_string_value(json_array_get(saved,row));
            if (!key) continue;
            for (int item = first; item < end; ++item) {
                if (seen[item] || strcmp(key,optionKeys[item])) continue;
                seen[item] = true;
                order[next++] = item;
                break;
            }
        }
        for (int item = first; item < end; ++item)
            if (!seen[item]) order[next++] = item;
    }
}

static int optionSlotAt(const int order[OptionCount], int row)
{
    for (int slot = 0; slot < OptionCount; ++slot) {
        int item = order[slot];
        if (item == OptionGame ? !visibleCount : item >= OptionFavorite && !tab) continue;
        if (!row--) return slot;
    }
    return -1;
}

static int optionAt(int row)
{
    int order[OptionCount];
    if (!optionsReordering) readOptionsOrder(order);
    const int *current = optionsReordering ? optionsDraft : order;
    int slot = optionSlotAt(current,row);
    return slot < 0 ? OptionCount : current[slot];
}

static int optionsRow(int item)
{
    int order[OptionCount];
    readOptionsOrder(order);
    for (int row = 0; row < OptionCount; ++row) {
        int slot = optionSlotAt(order,row);
        if (slot < 0) break;
        if (order[slot] == item) return row;
    }
    return 0;
}

static void saveOptionsOrder(void)
{
    json_t *before = json_deep_copy(library);
    json_t *order = json_array();
    bool ok = before && order;
    for (int slot = 0; slot < OptionCount && ok; ++slot)
        ok = !json_array_append_new(order,json_string(optionKeys[optionsDraft[slot]]));
    if (ok) ok = !json_object_set(library,"optionsOrder",order);
    json_decref(order);
    if (commit(before,ok)) optionsReordering = false;
}

static bool rearrangeOptions(u64 keys)
{
    if (!optionsReordering) {
        if (!(keys & HidNpadButton_X)) return false;
        readOptionsOrder(optionsDraft);
        optionsOriginalRow = menuSelected;
        optionsReordering = true;
        return true;
    }
    if (keys & HidNpadButton_B) {
        optionsReordering = false;
        menuSelected = optionsOriginalRow;
    } else if (keys & (HidNpadButton_A | HidNpadButton_X)) {
        saveOptionsOrder();
    } else if (keys & (HidNpadButton_AnyUp | HidNpadButton_AnyDown)) {
        int row = menuSelected + ((keys & HidNpadButton_AnyUp) ? -1 : 1);
        if (row < 0 || row >= menuCount() || (row < OptionFavorite) != (menuSelected < OptionFavorite))
            return true;
        int from = optionSlotAt(optionsDraft,menuSelected);
        int to = optionSlotAt(optionsDraft,row);
        if (from >= 0 && to >= 0) {
            int picked = optionsDraft[from];
            optionsDraft[from] = optionsDraft[to];
            optionsDraft[to] = picked;
            menuSelected = row;
        }
    }
    return true;
}

static bool analysisInProgress(void)
{
    return scanning && !atomic_load(&scanDone);
}

static const char slowdownWarning[] = "Database analysis in progress. The launcher may slow down.";
static const SDL_Color warningColor = {255, 208, 125, 255};

static bool showRefreshNotice(Uint32 now)
{
    return scanning || manualHomebrewRefresh ||
        (databaseStatus[0] && now-scanNoticeAt < 6500);
}

static void refreshMessage(char *message, size_t size)
{
    if (scanning) {
        if (atomic_load(&scanPhase) == ScanCanceled) snprintf(message,size,"Stopping database refresh...");
        else snprintf(message,size,"%s  %d%%",databaseStatus,atomic_load(&scanPercent));
    } else if (manualHomebrewRefresh) snprintf(message,size,"Checking SD card for homebrew...");
    else if (atomic_load(&scanPercent) == 100) snprintf(message,size,"100%%  |  %s",databaseStatus);
    else snprintf(message,size,"%s",databaseStatus);
}

static size_t homebrewForwarderIndex(size_t row)
{
    for (size_t i = 0; i < titleCount; ++i) {
        if (titles[i].nroPath[0] || titles[i].id == ownTitle || !isForwarder(i)) continue;
        if (!row) return i;
        --row;
    }
    return titleCount;
}

static size_t homebrewForwarderCount(void)
{
    size_t count = 0;
    for (size_t i = 0; i < titleCount; ++i)
        if (!titles[i].nroPath[0] && titles[i].id != ownTitle && isForwarder(i)) ++count;
    return count;
}

static size_t catalogTitleIndex(u64 id)
{
    for (size_t i = 0; i < titleCount; ++i)
        if (titles[i].id == id) return i;
    return titleCount;
}

static void confirmationPath(const char *path, int y)
{
    while (*path) {
        char line[NRO_PATH_SIZE];
        size_t length = 0;
        while (path[length]) {
            size_t next = length+1;
            while (((unsigned char)path[next] & 0xc0) == 0x80) ++next;
            memcpy(line,path,next);
            line[next] = 0;
            if (labelWidth(line,14) > 548 && length) break;
            length = next;
        }
        line[length] = 0;
        labelInRow(355,y,557,18,14,line,muted);
        path += length;
        y += 18;
    }
}

static size_t batchMarkedCount(void)
{
    size_t count = 0;
    for (size_t i = 0; i < batchCount; ++i) if (batchEntries[i].marked) ++count;
    return count;
}

static size_t batchVisibleCount(void)
{
    if (!batchArchivedOnly) return batchCount;
    size_t count = 0;
    for (size_t i = 0; i < batchCount; ++i) if (batchEntries[i].state == BatchArchived) ++count;
    return count;
}

static BatchEntry *batchVisibleEntry(size_t row)
{
    for (size_t i = 0; i < batchCount; ++i) {
        if (batchArchivedOnly && batchEntries[i].state != BatchArchived) continue;
        if (!row) return &batchEntries[i];
        --row;
    }
    return NULL;
}

    static const char *const gameActions[GameActionCount] = {
        [GameMove] = "Move to", [GameCopy] = "Copy to", [GameRemove] = "Remove",
        [GameIcon] = "Change icon", [GameUninstall] = "Uninstall",
        [GameLaunchShortcut] = "Assign launch shortcut"
    };

static const char *launcherOptionName(int option)
{
    static const char *const options[OptionCount] = {
        [OptionLaunchers] = "Launchers Options",
        [OptionColors] = "Launcher Colors & Layout",
        [OptionControls] = "Controller layout",
        [OptionAudio] = "Audio",
        [OptionDatabase] = "Game Database",
        [OptionSearch] = "Search Games",
        [OptionHomebrew] = "Homebrew Apps/Games",
        [OptionForwarder] = "Forwarder creation",
        [OptionInstallNsp] = "Install NSP",
        [OptionAlbum] = "Album takeover",
        [OptionIconTools] = "Icon Save",
        [OptionSdManager] = "SD Card Management",
        [OptionSendFiles] = "Send Files & Folders",
        [OptionLanSettings] = "Transfer settings",
        [OptionUsbMtp] = "USB MTP",
        [OptionLauncherUpdate] = "Update Switch Launcher",
        [OptionRecentGames] = "Recent Games",
        [OptionSdFavorites] = "Favorite folders",
        [OptionAutoGenre] = "Auto-organize by genre",
        [OptionFavorite] = "Add to favorites",
        [OptionReorder] = "Rearrange folder",
        [OptionRename] = "Rename folder",
        [OptionDelete] = "Delete folder",
        [OptionGame] = "Game/App settings"
    };
    if (option == OptionFavorite && favorite(tab)) return "Remove from favorites";
    return options[option];
}

static int shortcutOption(const json_t *entry)
{
    const char *key = json_string_value(json_object_get(entry,"option"));
    for (int i = 0; key && i < OptionFavorite; ++i)
        if (!strcmp(key,optionKeys[i])) return i;
    return -1;
}

static const char *shortcutAssignment(int slot)
{
    const json_t *entry = launchSlot(slot);
    int option = shortcutOption(entry);
    if (option >= 0) return launcherOptionName(option);
    const char *name = json_string_value(json_object_get(entry,"name"));
    return name ? name : "Unassigned";
}

static void drawLauncherOptions(void)
{
    const Theme *colors = theme();
    const int left = tab ? 152 : 320;
    const int right = 688;
    panel(left,88,tab ? 516 : 640,544,23,colors->surface);
    labelInRow(left+30,99,tab ? 456 : 580,43,launcherText(34),"Launcher options",ink);
    if (tab) {
        panel(right,88,440,544,23,colors->surface);
        labelInRow(right+25,99,390,43,launcherText(33),"Folders / Apps",ink);
        labelInRow(right+25,145,390,37,launcherText(24),folderName(tab),muted);
    }

    int end = menuCount();
    int order[OptionCount];
    if (!optionsReordering) readOptionsOrder(order);
    const int *current = optionsReordering ? optionsDraft : order;
    for (int row = 0; row < end; ++row) {
        int slot = optionSlotAt(current,row);
        if (slot < 0) continue;
        bool side = tab && row >= OptionFavorite;
        int x = side ? right+22 : left+26;
        int y = side ? 202+(row-OptionFavorite)*50 : 145+row*22;
        int width = side ? 396 : tab ? 464 : 588;
        int height = side ? 45 : 21;
        bool focused = row == menuSelected;
        bool picked = focused && optionsReordering;
        if (focused) panel(x,y,width,height,9,colors->accent);
        labelInRow(x+13,y,width-(picked ? 90 : 26),height,launcherText(side ? 23 : 21),
            launcherOptionName(current[slot]),focused ? dark : ink);
        if (picked) labelInRow(x+width-71,y,63,height,launcherText(17),"Move",dark);
    }
    if (status[0]) labelInRow(left+30,592,tab ? 456 : 580,26,launcherText(17),status,colors->accent);
    else prompts(left+30,585,tab ? 456 : 580,30,launcherText(19),optionsReordering ?
        "Up / Down  Move    A / X  Save    B  Cancel" : "A  Open    X  Rearrange    B  Back",muted);
}

static void drawFolderGameOptions(void)
{
    const Theme *colors = theme();
    panel(908,179,310,424,20,colors->surface);
    labelInRow(928,193,270,40,launcherText(27),"Game/App settings",ink);
    labelInRow(928,236,270,36,launcherText(20),titles[moving].name,muted);
    for (int row = 0; row < GameActionCount; ++row) {
        int y = 281+row*43;
        bool focused = menuSelected == row;
        if (focused) panel(922,y,282,39,10,colors->accent);
        labelInRow(934,y,256,39,launcherText(22),gameActions[row],focused ? dark : ink);
    }
    if (status[0]) labelInRow(928,554,270,32,launcherText(17),status,colors->accent);
    else prompts(928,550,270,32,launcherText(18),"A  Select    B  Back",muted);
}

enum { LanReceiveFolder, LanNotifySound, LanListen, LanTrustedSenders, LanSettingsCount };
static const char *const notificationNames[] = {"Ding","Chime","Pulse"};
#define RECEIVED_DEFAULT "sdmc:/switch/SwitchLauncher/Received"

static const char *receiveDirectory(void)
{
    const char *path = json_string_value(json_object_get(library,"receiveDirectory"));
    return path && !strncmp(path,"sdmc:/",6) && strlen(path) < SD_PATH_SIZE ? path : RECEIVED_DEFAULT;
}

static json_t *trustedLanSenders(void)
{
    return json_object_get(library,"trustedLanSenders");
}

static NotificationSound transferSound(void)
{
    json_int_t sound = json_integer_value(json_object_get(library,"transferSound"));
    return sound >= 0 && sound < NotificationCount ? (NotificationSound)sound : NotificationDing;
}

static void drawControlsGuide(void)
{
    const char *pages = option("swapShoulders") ? "ZL / ZR" : "L / R";
    const char *tabs = option("swapShoulders") ? "L / R" : "ZL / ZR";
    const char *options = option("swapPlusMinus") ? "+" : "-";
    const char *newFolder = option("swapPlusMinus") ? "-" : "+";
    const char *arrange = option("swapXStick") ? "X" : "L3";
    const char *move = option("swapXStick") ? "L3" : "X";
    const char *xAction = option("swapXHold") ? "X" : "Hold X";
    const char *xSearch = option("swapXHold") ? "Hold X" : "X";
    static const char *const headings[ControlsGuidePages] = {
        "Library", "Folders", "Add Games", "SD Explorer", "Media and touch",
        "USB MTP and file sharing", "Global shortcuts"
    };
    const char *const rows[ControlsGuidePages][8][2] = {
        {{"D-pad / Left stick","Select an app"},{"A","Open selected app"},{pages,"Change app page"},
         {tabs,"Change folder or section"},{options,"Open Options"},{newFolder,"Create New Folder"},
         {xSearch,"Search apps and games"},{"L3 / R3","Cycle sort order on All"}},
        {{arrange,"Arrange shortcuts in a folder"},{move,"Move a shortcut"},{xAction,"Game/App settings in a folder"},
         {xAction,"Assign a launch shortcut from All"},{"Hold Y","Random game, with confirmation"},
         {"Y","Open the add menu"},{"R3","Remove a folder shortcut"},{"X in Options","Rearrange Options menu items"}},
        {{"A / Hold A","Add or remove a highlighted item"},{"L + A","Add all in the current filter"},
         {"ZL + A","Launch highlighted item or assigned app"},{"X / Y","Change filter / change item type"},
         {"L3 / R3","Search / uninstall"},{"ZL / ZR","Change page"},{"+","Pick an NRO file"},{"B","Back to folder"}},
        {{"A","Open the selected item or play video"},{"X / Hold touch","Open file and folder actions"},
         {"Y / Hold Y","Select one / select all"},{"L / R","Change list page"},{"Left / Right","Switch active pane"},
         {"ZR","Change single or split view"},{"L3 / R3","Sort / favorite current folder"},
         {"ZL / -","Favorites / Explorer Options"}},
        {{"Tap twice","Open the selected item in Explorer"},{"Hold touch","Open Explorer actions"},
         {"D-pad / Left stick","Browse media / pan zoomed pictures"},{"ZL / ZR in picture or PDF","Zoom out / in; L/R browse or page"},
         {"A / X in media preview","Zoom or play / delete with confirmation"},{"One-finger swipe","Change launcher page"},
         {"Two-finger swipe","Change launcher folder"},{"Tap a folder tab","Go straight to that folder"}},
        {{"L","Change SD badge color in MTP"},{"X","Toggle Auto overwrite in MTP"},
         {"Y","Black screen in MTP"},{"ZL + ZR","Disconnect external controller in MTP"},
         {"Hold -","Send Files from SD Explorer"},{"Y / X","Mark / send files in Send Files"},
         {"ZR","Show receivers in Send Files"}},
        {{"ZL or ZR + A/B/X/Y","Launch an assigned shortcut"},{"ZL + D-pad Up","Open USB MTP"},
         {"ZL + D-pad Down","Play or pause browsing music"},{"ZL + D-pad Left","Previous song"},
         {"ZL + D-pad Right","Next song"},{"ZR + D-pad","Launch a directional shortcut"},
         {"+","Close Options and its submenus"}}
    };
    char section[80];
    snprintf(section,sizeof(section),"%s  %d/%d",headings[controlsGuidePage],controlsGuidePage+1,ControlsGuidePages);
    labelInRow(353,112,565,55,launcherText(33),"All Controls / Shortcuts",ink);
    labelInRow(355,171,557,37,launcherText(21),section,theme()->accent);
    for (int i = 0; i < 8 && rows[controlsGuidePage][i][0]; ++i) {
        int y = 218+i*39;
        labelInRow(355,y,207,35,20,rows[controlsGuidePage][i][0],ink);
        labelInRow(568,y,350,35,20,rows[controlsGuidePage][i][1],muted);
    }
    prompts(355,552,557,33,21,"Left / Right  Page    L / R  Page    B  Back",muted);
}

static void drawSdFavoritePicker(bool iconPicker);

static void drawModal(void)
{
    const Theme *colors = theme();
    panel(0, 0, 1280, 720, 0, (SDL_Color){7,12,19,190});
    if (view == Options) {
        drawLauncherOptions();
        return;
    }
    if (view == GameOptions && tab && gameOptionsOrigin != RecentGames) {
        drawFolderGameOptions();
        return;
    }
    if (view != RecentGames) panel(321, 103, 638, 514, 23, colors->surface);
    if (view == Controls && controlsGuideOpen) {
        drawControlsGuide();
        return;
    }
    if (view == RecentGames) {
        bool horizontal = option("recentGamesHorizontal");
        panel(112,103,1056,514,23,colors->surface);
        labelInRow(146,112,974,55,launcherText(36),"Recent Games",ink);
        labelInRow(146,162,974,28,19,"HOME Menu order · Last played",muted);
        if (recentCount && horizontal) {
            size_t first = recentRow > 2 ? recentRow-2 : 0;
            if (recentCount > RecentGameStrip && first+RecentGameStrip > recentCount)
                first = recentCount-RecentGameStrip;
            for (size_t i = first; i < recentCount && i < first+RecentGameStrip; ++i) {
                int x = 147+(int)(i-first)*198;
                bool focused = i == recentRow;
                panel(x,224,190,251,12,focused ? colors->accent : colors->card);
                drawRecentGameIcon(i,(SDL_Rect){x+13,238,164,164});
                char lines[2][520];
                int rows = splitCardTitle(recentGames[i].name,174,20,lines);
                for (int row = 0; row < rows; ++row)
                    labelInRow(x+8,407+row*26,174,25,20,lines[row],focused ? dark : ink);
            }
        } else if (recentCount) {
            size_t first = recentRow/RecentGamePage*RecentGamePage;
            for (size_t i = first; i < recentCount && i < first+RecentGamePage; ++i) {
                int y = 199+(int)(i-first)*39;
                bool focused = i == recentRow;
                if (focused) panel(143,y,677,36,9,colors->accent);
                labelInRow(156,y,650,36,22,recentGames[i].name,focused ? dark : ink);
            }
            drawRecentGameIcon(recentRow,(SDL_Rect){863,229,226,226});
        }
        if (!recentCount) labelInRow(146,210,974,35,22,"No HOME Menu titles found.",muted);
        if (status[0]) labelInRow(146,520,794,28,18,status,colors->accent);
        if (recentCount) {
            char position[48];
            snprintf(position,sizeof(position),"%zu of %zu",recentRow+1,recentCount);
            int width = labelWidth(position,20);
            labelInRow(1134-width,520,width+2,28,20,position,muted);
        }
        prompts(146,552,974,33,20,horizontal ?
            "Left / Right  Scroll    A  Open    X  Actions    Y  List view    R3  Refresh    L/R  Page    B  Back" :
            "A  Open    X  Actions    Y  Horizontal view    R3  Refresh    L/R  Page    B  Back",muted);
        return;
    }
    if (view == LauncherUpdater) {
        if (launcherBackupsOpen) {
            labelInRow(353,112,565,55,launcherText(36),"Launcher backups",ink);
            if (!launcherBackupCount)
                labelInRow(355,183,557,35,22,"No saved launcher versions found.",muted);
            size_t first = launcherBackupRow/7*7;
            for (size_t i = first; i < launcherBackupCount && i < first+7; ++i) {
                int y = 177+(int)(i-first)*43;
                bool focused = i == launcherBackupRow;
                if (focused) panel(351,y,578,39,10,colors->accent);
                labelInRow(367,y,544,39,21,launcherBackups[i].name,focused ? dark : ink);
            }
            labelInRow(355,493,557,32,20,launcherBackupDeleteConfirm ?
                "Permanently delete the highlighted backup?" : status,
                launcherBackupDeleteConfirm ? warningColor : muted);
            prompts(355,552,557,33,21,launcherBackupDeleteConfirm ?
                "A  Delete backup    B  Cancel" : launcherBackupCount ?
                "Y  Delete backup    B  Back" : "B  Back",muted);
            return;
        }
        labelInRow(353,112,565,55,launcherText(36),"Update Switch Launcher",ink);
        labelInRow(355,177,557,32,21,"Put a Switch Launcher NRO in this folder.",muted);
        if (launcherUpdate.directory[0]) confirmationPath(launcherUpdate.directory,217);
        if (launcherUpdateBusy) {
            labelInRow(355,365,557,43,25,launcherUpdate.applying ?
                "Verifying and installing update..." : "Checking the Update folder...",colors->accent);
        } else {
            char release[120];
            if (launcherUpdate.installed)
                snprintf(release,sizeof(release),"Installed %s. Restart to use it.",launcherUpdate.version);
            else if (launcherUpdate.candidate[0])
                snprintf(release,sizeof(release),"Installed %s    Available %s",launcherUpdate.current,launcherUpdate.version);
            else snprintf(release,sizeof(release),"Running %s",SWITCH_LAUNCHER_VERSION);
            labelInRow(355,349,557,38,25,release,colors->accent);
            const char *help = launcherUpdate.installed ?
                (envHasNextLoad() ? "A  Close and reopen    X  Backups    B  Back" : "A  Close to reopen manually    X  Backups    B  Back") :
                "X  Backups    R  Rescan    B  Back";
            if (launcherUpdate.candidate[0] && !launcherUpdate.installed) {
                labelInRow(355,391,557,37,21,strrchr(launcherUpdate.candidate,'/')+1,ink);
                if (launcherUpdateDeleteConfirm) {
                    labelInRow(355,431,557,30,20,"Delete this file from the Update folder?",warningColor);
                    help = "A  Delete file    B  Cancel";
                } else if (launcherDowngradeConfirm) {
                    labelInRow(355,431,557,30,20,"Downgrading can remove newer features and settings.",warningColor);
                    help = "A  Install older version anyway    B  Cancel";
                } else {
                    const char *comparison = launcherUpdate.comparison == UpdateNewer ? "Newer version found." :
                        launcherUpdate.comparison == UpdateSame ? "Same version. No update needed." : "Older version found.";
                    labelInRow(355,431,557,28,20,comparison,muted);
                    help = launcherUpdate.comparison == UpdateNewer ?
                        "A  Install    X  Backups    Y  Delete file    R  Rescan    B  Back" :
                        launcherUpdate.comparison == UpdateOlder ?
                        "A  Downgrade    X  Backups    Y  Delete file    R  Rescan    B  Back" :
                        "X  Backups    Y  Delete file    R  Rescan    B  Back";
                }
            }
            if (status[0]) labelInRow(355,474,557,31,19,status,muted);
            prompts(355,552,557,33,21,help,muted);
        }
        return;
    }
    if (view == UsbMtp) {
        MtpStatus usb = mtpStatus();
        size_t color = (size_t)json_integer_value(json_object_get(library,"mtpBadgeColor")) %
            (sizeof(mtpBadgeColors)/sizeof(*mtpBadgeColors));
        const char *rate = usb.speed == UsbDeviceSpeed_Super ? "USB SuperSpeed" :
            usb.speed == UsbDeviceSpeed_High ? "USB High Speed" : "USB Full Speed";
        labelInRow(353,112,270,55,launcherText(36),"USB MTP",ink);
        drawStorageBadge(927,128,labelWidth(sdSpace,StorageBadgeTextSize)+StorageBadgePadding,
            sdSpace,mtpBadgeColors[color],ink);
        labelInRow(355,190,557,40,launcherText(24),usb.connected ? rate : "Waiting for a USB data connection",colors->accent);
        labelInRow(355,244,557,39,launcherText(21),"Open Nintendo Switch in Windows File Explorer.",ink);
        labelInRow(355,289,557,39,launcherText(21),"Select microSD Card to copy files and folders.",muted);
        if (usb.transferring && usb.connected) {
            char progress[80];
            snprintf(progress,sizeof(progress),"%s   %.1f MiB",usb.writing ? "Copying to SD" : "Copying from SD",
                usb.transferred/(1024.0*1024));
            labelInRow(355,386,557,42,launcherText(24),progress,colors->accent);
        }
        if (status[0]) labelInRow(355,496,557,33,19,status,warningColor);
        prompts(355,344,557,31,20,"ZL + ZR  Disconnect controller",muted);
        prompts(355,447,557,31,21,option("mtpOverwrite") ?
            "L  SD badge color    X  Auto overwrite on" :
            "L  SD badge color    X  Auto overwrite off",muted);
        prompts(355,552,557,33,21,"Y  Black screen    B  Stop and go back    +  Close",muted);
        return;
    }
    if (view == LanSettings) {
        if (lanTrustList) {
            labelInRow(353,112,565,55,launcherText(35),"Trusted senders",ink);
            size_t count = json_array_size(trustedLanSenders());
            if (!count) labelInRow(355,176,557,39,21,"Trust a sender from an incoming transfer prompt.",muted);
            size_t first = lanTrustIndex/7*7;
            for (size_t i = first; i < count && i < first+7; ++i) {
                const json_t *entry = json_array_get(trustedLanSenders(),i);
                const char *alias = json_string_value(json_object_get(entry,"alias"));
                const char *address = json_string_value(json_object_get(entry,"address"));
                int y = 174+(int)(i-first)*47;
                bool focus = lanTrustIndex == i;
                if (focus) panel(351,y,578,43,10,colors->accent);
                labelInRow(365,y,374,43,launcherText(21),alias ? alias : "Unknown sender",focus ? dark : ink);
                labelInRow(753,y,158,43,18,address ? address : "",focus ? dark : muted);
            }
            if (status[0]) labelInRow(355,514,557,27,19,status,colors->accent);
            prompts(355,552,557,33,21,"X  Remove trust    B  Back",muted);
            return;
        }
        labelInRow(353,112,565,55,launcherText(36),"Transfer settings",ink);
        char sound[80];
        snprintf(sound,sizeof(sound),"Notification sound   %s",notificationNames[transferSound()]);
        const char *rows[] = {"Receive folder", sound, lanReceiving ?
            (atomic_load(&lanReceiver.accepting) ? "Receiving   On" : "Receiving   Off") : "Receiving   Off",
            "Trusted senders"};
        for (int i = 0; i < LanSettingsCount; ++i) {
            int y = 182+i*76;
            bool focus = menuSelected == i;
            if (focus) panel(351,y,578,68,12,colors->accent);
            labelInRow(369,y,542,i == 0 ? 34 : 68,launcherText(24),rows[i],focus ? dark : ink);
            if (!i) labelInRow(369,y+35,542,28,launcherText(17),receiveDirectory()+5,focus ? dark : muted);
        }
        if (status[0]) labelInRow(355,493,557,35,19,status,colors->accent);
        prompts(355,552,557,33,21,"A  Select    X  Preview sound    B  Back",muted);
        return;
    }
    if (view == ForwarderMenu) {
        if (forwarderCopyOpen) {
            labelInRow(353,112,565,55,launcherText(34),"Copy forwarder to folder",ink);
            labelInRow(355,164,557,30,22,forwarderName,muted);
            int count = folderCount();
            int first = menuSelected/7*7;
            for (int row = first; row < count && row < first+7; ++row) {
                int y = 199+(row-first)*42;
                bool focused = row == menuSelected;
                if (focused) panel(351,y,578,38,10,colors->accent);
                labelInRow(367,y,544,38,22,folderName(row+1),focused ? dark : ink);
            }
            if (!count) labelInRow(355,208,557,36,22,"No custom folders in this launcher.",muted);
            if (status[0]) labelInRow(355,510,557,29,18,status,colors->accent);
            prompts(355,552,557,33,21,count ? "A  Copy here    B  Skip" : "B  Back",muted);
            return;
        }
        label(353, 119, 565, 36, "Forwarder creation", ink);
        const char *name = forwarderName[0] ? forwarderName : "Choose a name";
        const char *target = strrchr(forwarderTarget, '/');
        const char *icon = strrchr(forwarderIcon, '/');
        const char *labels[] = {"Type", forwarderSpecial ? "Loader ExeFS" : "Target NRO",
            "HOME name", "Creator", "Icon", "Address space", "Install Forwarder", "Save NSP"};
        const char *values[] = {forwarderSpecial ? "Special NSP (32-bit loader)" : "Standard NRO",
            target ? target+1 : "Choose file", name, forwarderAuthor[0] ? forwarderAuthor : "Unspecified", icon ? icon+1 :
                forwarderDefaultIcon[0] ? "NRO icon" : "Default icon",
            forwarderSpecial ? "Set by native loader" : addressModes[forwarderAddress], "", ""};
        for (int i = 0; i < ForwarderRows; ++i) {
            int y = 177+i*37;
            bool focused = i == forwarderRow;
            if (focused) panel(351, y, 432, 37, 9, colors->accent);
            labelInRow(367, y, 153, 37, 22, labels[i], focused ? dark : ink);
            labelInRow(521, y, 247, 37, 20, values[i], focused ? dark : muted);
        }
        panel(797, 198, 122, 122, 13, dark);
        if (forwarderPreview) {
            SDL_Rect cover = {800, 201, 116, 116};
            SDL_RenderCopy(renderer, forwarderPreview, NULL, &cover);
        }
        int previewWidth = labelWidth("Icon preview", 18);
        labelInRow(858-previewWidth/2, 326, previewWidth+2, 26, 18, "Icon preview", muted);
        if (status[0]) labelInRow(355, 480, 557, 27, 19, status, colors->accent);
        if (forwarderResult[0]) labelInRow(355, 509, 557, 26, 18, forwarderResult, muted);
        prompts(355, 552, 557, 32, 20, forwarderRow == ForwarderAuthor ?
            "A  Edit creator    Y  Use Zumoly    B  Back" : lastInstalledForwarder ?
            "A  Select    X  Default icon    Y  Copy to folder    B  Back" :
            "A  Select     X  Use default icon     B  Back", muted);
        return;
    }
    if (view == SelectHomebrewForwarder) {
        label(353,119,565,36,"Select the matching HOME forwarder",ink);
        size_t count = homebrewForwarderCount()+1;
        size_t first = homebrewForwarderRow/7*7;
        for (size_t row = first; row < count && row < first+7; ++row) {
            int y = 172+(int)(row-first)*49;
            bool focus = row == homebrewForwarderRow;
            if (focus) panel(351,y,578,43,11,colors->accent);
            size_t index = row ? homebrewForwarderIndex(row-1) : titleCount;
            labelInRow(367,y,365,43,22,index < titleCount ? titles[index].name : "Leave HOME forwarders installed",
                focus ? dark : ink);
            if (index < titleCount) {
                char id[17];
                titleKey(titles[index].id,id);
                labelInRow(730,y,183,43,16,id,focus ? dark : muted);
            }
        }
        prompts(355,552,557,33,21,"A  Select     B  Back",muted);
        return;
    }
    if (view == LaunchShortcut) {
        label(353,119,565,36,"Assign launch shortcut",ink);
        if (shortcutChoosing) {
            char current[600];
            snprintf(current,sizeof(current),"%s  |  Current: %s",launchSlots[menuSelected].label,shortcutAssignment(menuSelected));
            labelInRow(355,161,557,36,21,current,muted);
            labelInRow(355,199,557,31,21,shortcutApps ? "Choose an app or game" : "Choose an Options item",colors->accent);
            size_t count = shortcutApps ? titleCount : OptionFavorite;
            size_t first = shortcutChoice/7*7;
            for (size_t i = first; i < count && i < first+7; ++i) {
                int y = 232+(int)(i-first)*42;
                bool focused = i == shortcutChoice;
                if (focused) panel(351,y,578,37,10,colors->accent);
                labelInRow(367,y,544,37,22,shortcutApps ? titles[i].name : launcherOptionName((int)i),focused ? dark : ink);
            }
            if (!count) labelInRow(355,239,557,37,21,"No apps or games in the catalog.",muted);
            prompts(355,552,557,33,20,shortcutApps ?
                "A  Assign    X  Options items    L/R  Page    B  Back" :
                "A  Assign    X  Apps and games    L/R  Page    B  Back",muted);
            return;
        }
        labelInRow(355,165,557,36,23,shortcutOrigin == Controls ? "Select a slot to remap" : shortcutTarget.name,muted);
        int first = menuSelected/LaunchSlotsPerPage*LaunchSlotsPerPage;
        for (int row = first; row < first+LaunchSlotsPerPage; ++row) {
            int y = 215+(row-first)*51;
            bool focused = row == menuSelected;
            if (focused) panel(351,y,578,46,11,colors->accent);
            char line[600];
            snprintf(line,sizeof(line),"%s   %s",launchSlots[row].label,shortcutAssignment(row));
            labelInRow(367,y,544,46,23,line,focused ? dark : ink);
        }
        labelInRow(355,489,557,33,18,status,colors->accent);
        prompts(355,552,557,33,21,shortcutOrigin == Controls ?
            "L/R  Slot pages    A  Remap    Y  Clear    B  Back" :
            "L/R  Slot pages    A  Assign    Y  Clear    B  Back",muted);
        return;
    }
    if (view == NroActions) {
        label(353,119,565,36,"NRO actions",ink);
        labelInRow(355,165,557,36,24,homebrewUninstall.name,muted);
        const char *actions[] = {"Delete","Change launcher icon","Replace embedded NRO icon","Save icon","Install forwarder","Copy to folder","Assign launch shortcut"};
        for (int row = 0; row < NroActionCount; ++row) {
            int y = 200+row*41;
            if (row == menuSelected) panel(351,y,578,40,11,colors->accent);
            labelInRow(367,y,552,40,24,actions[row],row == menuSelected ? dark : ink);
        }
        labelInRow(355,503,557,31,18,status,colors->accent);
        prompts(355,552,557,33,21,"A  Select    B  Back",muted);
        return;
    }
    if (view == ConfirmHomebrewUninstall) {
        label(353,119,565,36,homebrewFull ? "Remove homebrew and data?" : "Uninstall homebrew?",ink);
        if (homebrewFull) {
            const char *folder = strrchr(homebrewDataFolder, '/')+1;
            char title[NRO_PATH_SIZE+8];
            snprintf(title, sizeof(title), "Folder: %s", folder);
            int size = 29;
            while (size > 16 && labelWidth(title, size) > 557) --size;
            labelInRow(355,173,557,43,size,title,colors->accent);
            labelInRow(355,217,557,30,20,homebrewUninstall.name,ink);
            labelInRow(355,259,557,30,20,"This permanently deletes the app folder and its contents.",warningColor);
            char target[580];
            if (homebrewForwarder) {
                size_t index = catalogTitleIndex(homebrewForwarder);
                char id[17];
                titleKey(homebrewForwarder,id);
                snprintf(target,sizeof(target),"HOME: %s",index < titleCount ? titles[index].name : homebrewUninstall.name);
                labelInRow(355,323,557,22,16,id,muted);
            } else snprintf(target,sizeof(target),"%s",nroTabAction ? "Delete this NRO and its data folder." :
                "No HOME forwarder selected. Press X to choose one.");
            labelInRow(355,295,557,30,20,target,muted);
            confirmationPath(homebrewDataFolder,350);
        } else {
            labelInRow(355,190,557,36,26,homebrewUninstall.name,ink);
            labelInRow(355,270,557,29,20,"This permanently deletes the selected NRO file.",warningColor);
            labelInRow(355,308,557,29,18,"Its launcher shortcuts disappear. HOME forwarders and app data stay.",muted);
            confirmationPath(homebrewUninstall.nroPath,347);
        }
        labelInRow(355,504,557,30,18,status,colors->accent);
        prompts(355,552,557,33,21,homebrewFull ? (nroTabAction ? "A  Delete NRO and data    B  Back" :
            "A  Confirm full removal    X  Choose forwarder    B  Back") :
            (nroTabAction ? "A  NRO only    Y  NRO + data    B  Cancel" : "A  NRO only    Y  Forwarder + data folder    B  Cancel"),muted);
        return;
    }
    if (view == OrphanForwarders) {
        label(353,119,565,36,"Forwarders without NROs",ink);
        size_t first = orphanSelected/7*7;
        for (size_t i = first; i < orphanCount && i < first+7; ++i) {
            size_t index = catalogTitleIndex(orphanIds[i]);
            if (index == titleCount) continue;
            int y = 172+(int)(i-first)*49;
            if (i == orphanSelected) panel(351,y,578,43,11,colors->accent);
            labelInRow(367,y,540,43,22,titles[index].name,i == orphanSelected ? dark : ink);
        }
        if (!orphanCount) labelInRow(355,199,557,31,21,orphanScanning ? "Checking forwarder targets..." :
            "No missing targets found among readable forwarders.",muted);
        labelInRow(355,503,557,29,18,status,colors->accent);
        prompts(355,552,557,33,21,"A  Uninstall forwarder    B  Back",muted);
        return;
    }
    if (view == HomebrewList) {
        label(353, 119, 565, 36, "Homebrew Apps/Games", ink);
        if (homebrewCount) {
            if (homebrewFirstRow >= homebrewCount) homebrewFirstRow = 0;
            if (homebrewSelected < homebrewFirstRow) homebrewFirstRow = homebrewSelected;
            else if (homebrewSelected-homebrewFirstRow >= HomebrewRows)
                homebrewFirstRow = homebrewSelected-HomebrewRows+1;
            size_t start = homebrewFirstRow;
            for (size_t i = start; i < homebrewCount && i < start+HomebrewRows; ++i) {
                int y = 170+(int)(i-start)*43;
                bool focus = i == homebrewSelected;
                if (focus) panel(351, y, 413, 39, 11, colors->accent);
                const Title *app = &homebrewApps[i];
                labelInRow(366, y, 389, 39, 22, focus && homebrewIconId == app->id && homebrewDisplayName[0] ?
                    homebrewDisplayName : app->name, focus ? dark : ink);
            }
            SDL_Rect art = {779, 220, 132, 132};
            panel(art.x, art.y, art.w, art.h, 12, colors->accent);
            if (homebrewIcon && homebrewIconId == homebrewApps[homebrewSelected].id)
                SDL_RenderCopy(renderer, homebrewIcon, NULL, &art);
            else labelInRow(art.x+43, art.y, 58, art.h, 28, "NRO", dark);
            labelInRow(355, 478, 557, 24, 17, homebrewApps[homebrewSelected].nroPath+5, muted);
        }
        const char *message = status[0] ? status :
            homebrewLoading && !homebrewPreviewTask ? (homebrewCount ? "Refreshing /switch..." : "Finding NRO files in /switch...") :
            homebrewScanFailed ? "The SD scan could not finish. Press R to retry." :
            homebrewCount ? "" : "No homebrew NROs found under /switch.";
        labelInRow(355, 512, 557, 29, 18, message, colors->accent);
        prompts(355, 542, 557, 25, 19, "ZL/ZR  Previous / next page", muted);
        prompts(355, 570, 557, 29, 19, "A  Forwarder    X  Add    Y  Uninstall    R  Refresh    -  Missing targets    B  Back", muted);
        return;
    }
    if (view == IconTools || view == NroIconSource || view == ConfirmNroIcon) {
        const char *heading = view == IconTools ? "Icon Save" :
            view == NroIconSource ? "Choose a replacement icon" : "Replace embedded NRO icon?";
        label(353,119,565,36,heading,ink);
        if (view == IconTools) {
            const char *actions[] = {"Save selected game or app icon","Save icon to app/game folder","Extract icon from an NRO","Replace an NRO icon","Search and save online icon"};
            for (int i = 0; i < IconToolCount; ++i) {
                int y = 182+i*47;
                if (i == iconToolRow) panel(351,y,578,46,11,colors->accent);
                labelInRow(367,y,552,46,23,actions[i],i == iconToolRow ? dark : ink);
            }
            size_t index = catalogTitleIndex(iconToolTitle);
            if (index < titleCount) labelInRow(355,425,557,32,21,titles[index].name,muted);
            labelInRow(355,459,557,29,18,"Default export folder   /switch/SwitchLauncher/icons",muted);
        } else {
            labelInRow(355,185,557,36,24,iconToolName,ink);
            confirmationPath(iconToolNro,241);
            if (view == ConfirmNroIcon) {
                labelInRow(355,310,557,29,21,"Author",muted);
                labelInRow(355,343,557,37,24,iconToolCanEditAuthor ?
                    (iconToolAuthor[0] ? iconToolAuthor : "No author set") : "Author metadata unavailable",ink);
                labelInRow(355,412,557,32,18,"A full .bk backup is saved before updating the NRO.",warningColor);
            }
        }
        labelInRow(355,504,557,30,18,iconToolWorking ? "Writing NRO. Keep the SD card inserted." : status,colors->accent);
        if (!iconToolWorking)
            prompts(355,552,557,33,21,view == NroIconSource ? "A  SD card    X  Online    B  Back" :
                view == ConfirmNroIcon ? (iconToolCanEditAuthor ?
                    "A  Save    X  Edit author    Y  Zumoly    B  Cancel" : "A  Replace icon    B  Cancel") :
                "A  Select    B  Back",muted);
        return;
    }
    if (view == OnlineIcons) {
        label(353, 119, 565, 36, "Online", ink);
        labelInRow(355, 159, 557, 29, 22, onlineProviders[onlineProvider], colors->accent);
        if (onlinePreview) {
            SDL_Rect square = {530, 211, 220, 220};
            SDL_RenderCopy(renderer, onlinePreview, NULL, &square);
            labelInRow(355, 444, 557, 33, 21, onlinePage.hits[onlineSelected].title, ink);
        } else {
            int start = (onlineSelected / 7) * 7;
            for (int i = start; i < onlinePage.count && i < start + 7; ++i) {
                int y = 193 + (i-start)*43;
                bool focus = i == onlineSelected;
                if (focus) panel(351, y, 578, 39, 11, colors->accent);
                labelInRow(367, y, 541, 39, 22, onlinePage.hits[i].title, focus ? dark : ink);
            }
        }
        const char *note = onlineBusy ? (onlineDownload ? "Downloading preview..." : "Searching...") :
            status[0] ? status : onlineError[0] ? onlineError : !onlinePage.count ? "Press X to search for artwork." : onlineQuery;
        labelInRow(355, 505, 557, 32, 19, note, colors->accent);
        prompts(355, 541, 557, 28, 19, onlinePreview ? (onlineOrigin == IconTools ? "A  Save image    B  Back to results" : "A  Use icon    Y  Save image    B  Back") :
            "X  Search    A  Preview    L/R  Page    ZR  Source    B  Back", muted);
        if (!onlinePreview && onlineProvider == GOOGLE)
            prompts(355, 567, 557, 23, 17, "Y  Set Serper API key", muted);
        return;
    }
    if (view == UninstallScope) {
        label(353, 119, 565, 36, "Uninstall homebrew forwarder", ink);
        labelInRow(355, 170, 557, 33, 25, titles[moving].name, muted);
        const char *choices[] = {"Remove forwarder only", "Remove forwarder and homebrew folder"};
        for (int i = 0; i < 2; ++i) {
            int y = 248+i*59;
            if (i == uninstallChoice) panel(351, y, 578, 49, 11, colors->accent);
            labelInRow(367, y, 552, 49, 23, choices[i], i == uninstallChoice ? dark : ink);
        }
        labelInRow(355, 510, 557, 33, 18, status, warningColor);
        prompts(355, 552, 557, 33, 21, "A  Select     B  Back", muted);
        return;
    }
    if (view == IconOptions || view == ForwarderIconOptions) {
        label(353, 119, 565, 36, view == IconOptions ? "Change app/game icon" : "Forwarder icon", ink);
        labelInRow(355, 166, 557, 29, 23, view == IconOptions ? iconActionTitle()->name : forwarderName, muted);
        SDL_Texture *texture = view == IconOptions ? titleIcon(RANDOM_ICON_SLOT,iconActionTitle(),false) : forwarderPreview;
        if (texture) {
            int w, h;
            if (!SDL_QueryTexture(texture, NULL, NULL, &w, &h) && w > 0 && h > 0) {
                float scale = 143.0f/(w > h ? w : h);
                SDL_FRect art = {640-w*scale/2, 280-h*scale/2, w*scale, h*scale};
                SDL_RenderCopyF(renderer, texture, NULL, &art);
            }
        }
        const char *actions[] = {"Choose image from SD card","Online","Restore default icon","Save current app icon","Save icon to app/game folder"};
        int count = view == IconOptions ? 5 : 4;
        for (int i = 0; i < count; ++i) {
            int y = 354+i*32;
            bool focus = menuSelected == i;
            if (focus) panel(351,y,578,30,11,colors->accent);
            labelInRow(367,y,540,30,23,view == ForwarderIconOptions && i == 3 ?
                "Browse game/app folder" : actions[i],focus ? dark : ink);
        }
        labelInRow(355, 518, 557, 29, 20, status, colors->accent);
        prompts(355, 552, 557, 33, 21, "A  Select     B  Back", muted);
        return;
    }
    if (view == AlbumOptions) {
        label(353,119,565,36,"Album takeover",ink);
        labelInRow(355,181,557,37,25,albumRestore ? "Restore previous Album handler" : "Use Switch Launcher for Album",ink);
        char handler[160];
        snprintf(handler,sizeof(handler),"%s %s",albumRestore ? "Saved handler:" : "Current handler:",albumOwner);
        labelInRow(355,235,557,30,22,handler,colors->accent);
        labelInRow(355,290,557,30,18,"Uses /hbmenu.nro on standard Atmosphère setups.",muted);
        labelInRow(355,321,557,30,18,"Turn off Sphaira's Replace hbmenu on exit if enabled.",muted);
        labelInRow(355,360,557,30,18,albumAvailable ?
            albumConfirm ? "Press A again to confirm the Album change." :
            "The previous handler is saved for restore." :
            "Album cannot be changed with the current files.",warningColor);
        labelInRow(355,495,557,34,18,status,colors->accent);
        prompts(355,552,557,33,21,albumAvailable ? "A  Select     B  Back" : "B  Back",muted);
        return;
    }
    if (view == ConfirmNsp) {
        label(353, 119, 565, 36, "Install NSP?", ink);
        labelInRow(355, 202, 557, 34, 25, strrchr(nspInstallPath, '/')+1, ink);
        labelInRow(355, 274, 557, 32, 19, "Install a game, update, DLC or forwarder from this NSP.", muted);
        labelInRow(355, 310, 557, 32, 19, "For an unsupported package, press X to open your external installer.", muted);
        const char *installer = configuredInstaller();
        char shortcut[NRO_PATH_SIZE+16];
        snprintf(shortcut, sizeof(shortcut), "X installer: %s", installer ? strrchr(installer, '/')+1 : "DBI (default)");
        labelInRow(355, 411, 557, 32, 22, shortcut, ink);
        labelInRow(355, 356, 557, 32, 19, nspInstallPath+5, muted);
        labelInRow(355, 504, 557, 33, 18, nspInstalling ? "Installing NSP. Keep the SD card inserted." : status, colors->accent);
        if (!nspInstalling) prompts(355, 552, 557, 33, 21, "A  Install    X  Open installer    Y  Change    B  Back", muted);
        return;
    }
    if (view == IconExportFolder || view == NroBrowser || view == IconBrowser || view == ForwarderBrowser || view == UninstallFolder || view == NspBrowser || view == InstallerBrowser || view == IconToolBrowser) {
        if (choosingIcon() && iconFavoritesOpen) {
            drawSdFavoritePicker(true);
            return;
        }
        label(353,119,565,36,view == IconExportFolder ? "Save icon to folder" : view == IconToolBrowser && !browsingIcons ? "Choose an NRO" :
            view == InstallerBrowser ? "Choose an installer NRO" : view == NspBrowser ? "Choose an NSP from the SD card" : view == UninstallFolder ? "Choose the homebrew folder" : browsingIcons ? "Choose icon image" : browsingTemplates ?
            "Choose 32-bit loader ExeFS" : view == ForwarderBrowser ? "Choose target NRO" : "Add NRO from SD card", ink);
        const char *shown = browserPath+5;
        while (strlen(shown) > 39) {
            const char *slash = strchr(shown+1, '/');
            if (!slash) break;
            shown = slash;
        }
        if (view == UninstallFolder) {
            char id[17], hint[540];
            titleKey(titles[moving].id,id);
            const char *target = json_string_value(json_object_get(json_object_get(library,"forwarderPaths"),id));
            for (size_t i = 0; !target && i < homebrewCount; ++i)
                if (forwarderTitleId(homebrewApps[i].nroPath) == titles[moving].id) target = homebrewApps[i].nroPath;
            char folder[NRO_PATH_SIZE];
            if (target && strlen(target) < sizeof(folder)) {
                snprintf(folder,sizeof(folder),"%s",target);
                if (sdParent(folder)) snprintf(hint,sizeof(hint),"Looking for: %s",folder+5);
                else snprintf(hint,sizeof(hint),"App: %s",titles[moving].name);
            } else snprintf(hint,sizeof(hint),"App: %s",titles[moving].name);
            labelInRow(355, 158, 557, 23, 18, hint, colors->accent);
            labelInRow(355, 181, 557, 20, 15, shown, muted);
        } else labelInRow(355, 166, 557, 29, 21, shown, muted);
        bool nroTargets = view == ForwarderBrowser && !browsingIcons && !browsingTemplates;
        bool filenames = nroTargets && option("forwarderNroFilenames");
        bool parent = browserHasParent();
        size_t count = browserCount+(parent ? 1 : 0);
        size_t start = (browserSelected/7)*7;
        for (size_t i = start; i < count && i < start+7; ++i) {
            int y = 198+(int)(i-start)*45;
            bool focus = i == browserSelected;
            if (focus) panel(351, y, 578, 40, 11, colors->accent);
            BrowserItem *item = parent && !i ? NULL : &browserItems[i-(parent ? 1 : 0)];
            if (nroTargets && !filenames && item && !item->directory && !item->display) {
                char target[NRO_PATH_SIZE];
                struct stat info;
                Title app;
                if (joinBrowserPath(target,browserPath,item->name) && !stat(target,&info) &&
                    readNroMetadata(target,item->name,strlen(item->name)-4,info.st_size,NULL,&app,NULL,NULL,NULL,0,true))
                    item->display = strdup(app.name);
                else item->display = strdup(item->name);
            }
            const char *name = item ? (!filenames && item->display ? item->display : item->name) : "..";
            labelInRow(367,y,filenames && item && !item->directory ? 540 : 449,40,24,name,focus ? dark : ink);
            if (!item || item->directory)
                labelInRow(824, y, 87, 40, 17, item ? "Folder" : "Go up", focus ? dark : muted);
            else if (nroTargets && !filenames)
                labelInRow(824, y, 87, 40, 17, strrchr(item->name,'.'), focus ? dark : muted);
        }
        if (!browserCount) label(355, parent ? 248 : 208, 550, 22, (view == UninstallFolder || view == IconExportFolder) ? "No subfolders here." : browsingIcons ? "No JPG or PNG files here." : browsingTemplates ?
            (view == NspBrowser ? "No NSP files or folders here." : "No NSP templates or folders here.") : "No NRO files or folders here.", muted);
        if (status[0]) labelInRow(355, 520, 557, 29, 18, status, colors->accent);
        prompts(355,552,557,33,21,view == IconExportFolder ? "A  Open folder    X  Save here    B  Back" : view == InstallerBrowser ? "A  Open / Select NRO    -  Reset to DBI    B  Back" :
            view == UninstallFolder ? "A  Open    X  Select this folder    B  Back" : browsingIcons ?
            "A  Open / Use image    L/R  Page    ZL  Favorites    B  Back" :
            nroTargets ? (filenames ? "A  Select    Y  Show app titles    B  Back    ZL/ZR  Page" :
                "A  Select    Y  Show filenames    B  Back    ZL/ZR  Page") :
            (view == ForwarderBrowser || view == NspBrowser || view == IconToolBrowser) ? "A  Open / Select file     B  Back     ZL/ZR  Page" :
            "A  Open / Add NRO     B  Back     ZL/ZR  Page", muted);
        return;
    }
    if (view == ConfirmRemove) {
        label(353, 122, 565, 40, "Remove shortcut?", ink);
        label(353, 202, 565, 27, titles[moving].name, ink);
        char scope[240];
        if (tab) snprintf(scope, sizeof(scope), "Remove from %s? It will stay in All.", folderName(tab));
        else snprintf(scope, sizeof(scope), "This removes it from your launcher collection.");
        label(353, 250, 565, 22, scope, muted);
        prompts(355, 552, 557, 33, 23, "A  Remove shortcut       B  Cancel", muted);
        return;
    }
    if (view == BatchTitles || view == ConfirmBatchUninstall) {
        bool confirm = view == ConfirmBatchUninstall;
        label(353,119,565,36,confirm ? "Uninstall selected titles?" :
            batchArchivedOnly ? "Archived titles" : "Batch uninstall",ink);
        char detail[128];
        if (confirm) {
            snprintf(detail,sizeof(detail),"%zu selected HOME titles will be uninstalled.",batchMarkedCount());
            labelInRow(355,211,557,45,24,detail,warningColor);
            labelInRow(355,270,557,34,19,"This removes the selected HOME Menu entries.",muted);
        } else {
            size_t first = batchCursor/6*6, count = batchVisibleCount();
            for (size_t i = first; i < count && i < first+6; ++i) {
                BatchEntry *entry = batchVisibleEntry(i);
                int y = 166+(int)(i-first)*50;
                bool focused = i == batchCursor;
                if (focused) panel(351,y,578,44,10,colors->accent);
                labelInRow(363,y,28,44,20,entry->marked ? "+" : "",focused ? dark : colors->accent);
                labelInRow(393,y,395,44,21,entry->name,focused ? dark : ink);
                const char *state = entry->state == BatchArchived ? "Cloud" : entry->state == BatchGameCard ?
                    "Game card" : entry->state == BatchInstalled ? "Installed" : "";
                labelInRow(797,y,119,44,16,state,focused ? dark : muted);
            }
            if (!count) labelInRow(355,201,557,40,22,batchChecked < batchCount ?
                "Checking storage..." : "No titles in this view.",muted);
            snprintf(detail,sizeof(detail),"%zu selected%s",batchMarkedCount(),batchChecked < batchCount ? "  •  Checking storage" : "");
            labelInRow(355,472,557,29,18,detail,muted);
        }
        if (batchDeleting) snprintf(detail,sizeof(detail),"Processing %zu of %zu selected titles...",
            batchRemoved+batchFailed,batchMarkedCount());
        labelInRow(355,505,557,30,18,batchDeleting ? detail : status,colors->accent);
        if (!batchDeleting) prompts(355,552,557,33,21,confirm ? "A  Confirm uninstall    B  Cancel" :
            "A  Select    X  Archived / All    Y  Review uninstall    B  Back",muted);
        return;
    }
    if (view == ConfirmAutoGenre) {
        char name[120];
        launcherName(activeLauncher(),name,sizeof(name));
        label(353,119,565,36,"Auto-organize by genre?",ink);
        labelInRow(355,184,557,43,27,name,colors->accent);
        labelInRow(355,248,557,37,22,"Create any missing genre folders in this launcher.",ink);
        labelInRow(355,294,557,34,20,"Add game and forwarder shortcuts to those folders.",ink);
        labelInRow(355,340,557,34,18,"Existing folder memberships and standalone NROs are kept.",muted);
        prompts(355,552,557,33,21,"A  Auto-organize    B  Cancel",muted);
        return;
    }
    if (view == ConfirmLauncherDelete || view == ConfirmBulkAdd) {
        bool deleting = view == ConfirmLauncherDelete;
        char name[120], detail[256];
        if (deleting) launcherName(menuSelected+1,name,sizeof(name));
        else snprintf(name,sizeof(name),"%s",folderName(tab));
        label(353,119,565,36,deleting ? "Delete launcher?" : "Add all shortcuts?",ink);
        labelInRow(355,184,557,43,27,name,colors->accent);
        if (deleting) snprintf(detail,sizeof(detail),"Remove this launcher's folders and shortcuts.");
        else snprintf(detail,sizeof(detail),"%zu new shortcuts from %s.",countBulkAdd(),filterNames[filter]);
        labelInRow(355,252,557,37,22,detail,ink);
        labelInRow(355,296,557,34,18,deleting ? "Installed games and apps stay on the console." :
            "Includes the entire category, regardless of your search.",muted);
        labelInRow(355,496,557,34,18,status,colors->accent);
        prompts(355,552,557,33,21,deleting ? "A  Delete launcher    B  Cancel" : "A  Add all    B  Cancel",muted);
        return;
    }
    if (view == ConfirmRandom) {
        const char *heading = tab ? "Launch Random Game from this Folder" : "Launch Random Game";
        int headingWidth = labelWidth(heading, 32);
        labelInRow(640-headingWidth/2, 121, headingWidth+2, 45, 32, heading, ink);

        SDL_Texture *texture = getIcon(RANDOM_ICON_SLOT, moving);
        if (texture) {
            int width, height;
            if (!SDL_QueryTexture(texture, NULL, NULL, &width, &height) && width > 0 && height > 0) {
                float scale = 208.0f/(width > height ? width : height);
                float w = width*scale, h = height*scale;
                SDL_FRect art = {640-w/2, 300-h/2, w, h};
                SDL_RenderCopyF(renderer, texture, NULL, &art);
            }
        } else {
            panel(536, 196, 208, 208, 16, dark);
            int width = labelWidth("NX", 52);
            labelInRow(640-width/2, 196, width+2, 208, 52, "NX", colors->accent);
        }

        char lines[2][520];
        int count = splitCardTitle(titles[moving].name, 548, 28, lines);
        for (int i = 0; i < count; ++i) {
            int width = labelWidth(lines[i], 28);
            labelInRow(640-width/2, 419+i*36, width+2, 36, 28, lines[i], ink);
        }
        const char *actions = "A  Launch       B  Cancel";
        Palette palette = paletteSetting(buttonPaletteKey);
        int actionsWidth = palette == ClassicPalette ? labelWidth(actions, 23) :
            layoutPrompts(0,0,32,23,actions,muted,palette,false);
        prompts(640-actionsWidth/2, 550, actionsWidth+2, 32, 23, actions, muted);
        return;
    }
    if (view == ConfirmUninstall) {
        bool nro = titles[moving].nroPath[0] != 0;
        label(353, 122, 565, 38, uninstallFolder[0] ? "Delete forwarder and folder?" : nro ? "Delete NRO file?" : uninstallIsForwarder ? "Remove forwarder only?" : "Uninstall software?", ink);
        char lines[2][520];
        int count = splitCardTitle(titles[moving].name, 552, 27, lines);
        for (int i = 0; i < count; ++i)
            labelInRow(353, 194+i*33, 552, 33, 27, lines[i], ink);
        label(353, 280, 557, 22, uninstallFolder[0] ? "This permanently deletes the folder and all its files." :
            nro ? "This permanently deletes the selected NRO file." :
            "This deletes the software and its HOME Menu icon.", warningColor);
        label(353, 316, 557, 21, "It will disappear from all launcher folders.", muted);
        if (uninstallFolder[0]) {
            char folderNameLine[NRO_PATH_SIZE+8];
            snprintf(folderNameLine,sizeof(folderNameLine),"Folder: %s",strrchr(uninstallFolder,'/')+1);
            labelInRow(353,342,557,29,22,folderNameLine,colors->accent);
            for (size_t start = 0, row = 0; uninstallFolder[start]; ++row) {
                char line[NRO_PATH_SIZE];
                size_t end = start;
                while (uninstallFolder[end]) {
                    size_t next = end+1;
                    while (((unsigned char)uninstallFolder[next] & 0xc0) == 0x80) ++next;
                    memcpy(line, uninstallFolder+start, next-start);
                    line[next-start] = 0;
                    if (labelWidth(line, 14) > 548 && end > start) break;
                    end = next;
                }
                line[end-start] = 0;
                labelInRow(353, 375+(int)row*18, 552, 18, 14, line, muted);
                start = end;
            }
        } else if (nro) label(353, 352, 557, 19, titles[moving].nroPath, muted);
        else label(353, 352, 557, 19, "Save data is not selected for deletion.", muted);
        if (status[0]) label(353, 490, 557, 20, status, warningColor);
        prompts(355, 552, 557, 33, 23, nro ? "A  Delete NRO       B  Cancel" : "A  Uninstall       B  Cancel", muted);
        return;
    }
    const char *heading = view == Move ? "Move to" : view == CopyShortcut ? "Copy to" :
        view == HomebrewFolder ? "Add homebrew to folder" :
        view == GameOptions ? "Game/App settings" : view == Colors ? "Launcher Colors & Layout" :
        view == Controls ? "Controller layout" : view == Audio ? "Audio" : view == Database ? "Game Database" : view == Launchers ? "Launchers Options" : tab ? folderName(tab) : "Launcher options";
    labelInRow(353,112,565,55,launcherText(38),heading,ink);
    const char *controls[] = {
        option("swapShoulders") ? "Pages ZL/ZR   Folders L/R" : "Pages L/R   Folders ZL/ZR",
        option("swapPlusMinus") ? "Options +   New folder -" : "Options -   New folder +",
        option("swapXStick") ? "Arrange X   Move L3" : "Arrange L3   Move X",
        option("swapXHold") ? "X Actions   Hold X Search" : "X Tap / Hold   Default",
        "All Controls / Shortcuts", "Assign Launch Shortcuts"
    };
    char source[64];
    snprintf(source, sizeof(source), "Music source   %s", musicModes[musicMode()]);
    char volume[64];
    snprintf(volume, sizeof(volume), "Music volume   %d%%", musicVolume());
    const char *audioOptions[] = {
        !audioEnabled("musicEnabled") ? "Music   Off" :
            audioIsMusicPaused() ? "Music   Paused" : "Music   On",
        audioEnabled("effectsEnabled") ? "Sound effects   On" : "Sound effects   Off",
        source, "Next track", "Rescan custom music", volume
    };
    const char *databaseOptions[] = {"Refresh Games List", "Check for New Installs",
        autoCheck() ? "Auto Check: On" : "Auto Check: Off", "Archived titles & batch uninstall"};
    char textSizeLabel[48];
    snprintf(textSizeLabel,sizeof(textSizeLabel),"Text size   %s",textSizeNames[textSizeSetting()]);
    char density[48];
    snprintf(density, sizeof(density), "Icons per page: %d", gridPage());
    char buttonColors[80], storageColors[80], shortcutColors[80], triggerColors[80];
    snprintf(buttonColors, sizeof(buttonColors), "Button colors   %s", paletteNames[paletteSetting(buttonPaletteKey)]);
    snprintf(storageColors, sizeof(storageColors), "SD and NAND colors   %s", paletteNames[paletteSetting(storagePaletteKey)]);
    snprintf(shortcutColors,sizeof(shortcutColors),"Shortcut strip colors   %s",paletteNames[paletteSetting(shortcutPaletteKey)]);
    snprintf(triggerColors,sizeof(triggerColors),"ZL/ZR shortcut colors   %s",paletteNames[shortcutTriggerPalette()]);
    int end = menuCount();
    int rows = 7;
    int height = view == Audio ? 43 : view == GameOptions ? 45 : 52;
    int first = menuSelected / rows * rows;
    int drawn = 0;
    for (int i = first; i < end && drawn < rows; ++i) {
        if (view == GameOptions && !gameActionAvailable(i)) continue;
        int y = 186+drawn++*height;
        bool focus = i == menuSelected;
        if (focus) panel(351, y, 578, height-6, 12, colors->accent);
        char profileName[120];
        const char *name = "";
        if (view == Move) name = i ? folderName(i) : tab ? "Remove from this folder" : "All only";
        else if (view == CopyShortcut || view == HomebrewFolder) name = folderName(i+1);
        else if (view == GameOptions) {
            name = gameActions[i];
        }
        else if (view == Controls) name = controls[i];
        else if (view == Audio) name = audioOptions[i];
        else if (view == Database) name = databaseOptions[i];
        else if (view == Launchers) {
            launcherName(i+1, profileName, sizeof(profileName));
            name = profileName;
            if (i+1 == activeLauncher())
                labelInRow(782, y, 135, height-6, 22, "Selected", focus ? dark : colors->accent);
        }
        else if (view == Colors) {
            if (!i) name = option("artworkCards") ? "Icon Style: Artwork" : "Icon Style: Classic";
            else if (i == 1) name = density;
            else if (i == 2) name = buttonColors;
            else if (i == 3) name = storageColors;
            else if (i == 4) name = textSizeLabel;
            else if (i == 5) name = option("folderSidebar") ? "Folder sidebar   On" : "Folder sidebar   Off";
            else if (i == 6) name = touchEnabled() ? "Touchscreen   On" : "Touchscreen   Off";
            else if (i == ShortcutPaletteRow) name = shortcutColors;
            else if (i == TriggerPaletteRow) name = triggerColors;
            else {
                const Theme *sample = &themes[i-FirstThemeRow];
                name = sample->name;
                panel(823, y+8, 37, 30, 8, sample->surface);
                panel(871, y+8, 37, 30, 8, sample->accent);
            }
        }
        labelInRow(367,y,view == Launchers ? 392 : 530,height-6,launcherText(25),name,focus ? dark : ink);
    }
    if (view == GameOptions)
        label(355, 470, 557, 23, titles[moving].name, muted);
    if (view == CopyShortcut && !folderCount())
        label(355, 224, 557, 23, "Create a folder before copying a shortcut.", muted);
    if (view == Audio) {
        const char *playing = audioTrackName();
        char now[290];
        if (!audioAvailable()) snprintf(now, sizeof(now), "Audio output is unavailable.");
        else if (playing) snprintf(now, sizeof(now), "Playing %s", playing);
        else if (!audioEnabled("musicEnabled")) snprintf(now, sizeof(now), "Music is off.");
        else if (audioIsMusicPaused()) snprintf(now,sizeof(now),"Music is paused.");
        else if (!audioCustomCount() && musicMode() == MusicCustom)
            snprintf(now, sizeof(now), "No tracks found in the custom music folder.");
        else snprintf(now, sizeof(now), "%zu custom tracks found", audioCustomCount());
        label(355, 462, 557, 22, now, ink);
        label(355, 497, 557, 19, "/switch/SwitchLauncher/music     MP3, OGG, WAV", muted);
    }
    if (view == Database) {
        char message[192];
        if (databaseStatus[0]) refreshMessage(message,sizeof(message));
        else snprintf(message,sizeof(message),"%zu entries in the saved list",titleCount);
        labelInRow(355,409,557,28,22,message,ink);
        const char *hints[] = {"Read names, icons and types for every installed title.",
            "Reuse saved details and look for newly installed titles.", "Check for new installs when the launcher opens.",
            "Find archived HOME entries or select titles to uninstall."};
        label(355, 453, 557, 21, hints[menuSelected], muted);
        if (analysisInProgress()) {
            labelInRow(355,484,557,26,18,slowdownWarning,warningColor);
            prompts(355,513,557,24,18,"Hold B  Stop refresh",muted);
        }
    }
    const char *help = view == Audio && menuSelected == 5 ? "Left / Right  Adjust music volume      B  Back" :
        view == Controls ? "A  Select       B  Back" :
        view == Launchers ? "A  Open   X  Rename   Y  Delete   R  New   B  Back   +  Close" : "A  Confirm       B  Back";
    if (status[0]) label(355, 561, 557, 23, status, muted);
    else prompts(355, 552, 557, 33, launcherText(22), help, muted);
}

static bool modalVisible(void)
{
    return view == RecentGames || view == LauncherUpdater || view == IconExportFolder || view == ConfirmAutoGenre || view == UsbMtp || view == LanSettings || view == LaunchShortcut || view == NroActions || view == BatchTitles || view == ConfirmBatchUninstall || view == ConfirmLauncherDelete || view == ConfirmBulkAdd || view == Move || view == Options || view == Colors || view == Controls ||
        view == Audio || view == Database || view == ConfirmRemove || view == Launchers || view == ConfirmRandom || view == NroBrowser || view == IconOptions || view == IconBrowser || view == GameOptions ||
        view == CopyShortcut || view == ConfirmUninstall || view == ForwarderMenu || view == ForwarderBrowser ||
        view == ForwarderIconOptions || view == OnlineIcons || view == UninstallScope || view == UninstallFolder ||
        view == HomebrewList || view == HomebrewFolder || view == NspBrowser || view == ConfirmNsp || view == InstallerBrowser || view == AlbumOptions || view == ConfirmHomebrewUninstall || view == SelectHomebrewForwarder ||
        view == IconTools || view == IconToolBrowser || view == NroIconSource || view == ConfirmNroIcon || view == OrphanForwarders;
}

static char nandSpace[80] = "NAND  Checking space...";
static bool storageSpaceStale = true;
static Uint32 storageSpaceChecked;

static void formatStorageSpace(char *text, size_t size, const char *name, s64 total, s64 freeBytes, bool ok)
{
    const double gib = 1024.0*1024.0*1024.0;
    if (ok && total > 0 && freeBytes >= 0 && freeBytes <= total)
        snprintf(text, size, "%s  %.1f / %.1f GiB free", name, freeBytes/gib, total/gib);
    else snprintf(text, size, "%s  Space unavailable", name);
}

static void updateSdSpace(void)
{
    s64 total = 0, freeBytes = 0;
    FsFileSystem *sd = fsdevGetDeviceFileSystem("sdmc");
    bool ok = sd && R_SUCCEEDED(fsFsGetTotalSpace(sd, "/", &total)) &&
        R_SUCCEEDED(fsFsGetFreeSpace(sd, "/", &freeBytes));
    formatStorageSpace(sdSpace, sizeof(sdSpace), "SD", total, freeBytes, ok);
}

static bool updateStorageSpace(Uint32 now)
{
    if (sdTransferring || nspInstalling || scanning || (homebrewLoading && !homebrewPreviewTask)) return false;
    if (!storageSpaceStale && now-storageSpaceChecked < 30000) return false;
    storageSpaceStale = false;
    storageSpaceChecked = now;
    updateSdSpace();
    s64 total = 0, freeBytes = 0;
    Result rc = nsInitialize();
    if (R_SUCCEEDED(rc)) {
        rc = nsGetStorageSize(NcmStorageId_BuiltInUser, &total, &freeBytes);
        nsExit();
    }
    formatStorageSpace(nandSpace, sizeof(nandSpace), "NAND", total, freeBytes, R_SUCCEEDED(rc));
    return true;
}

static void drawStorageSpace(void)
{
    const char *rows[] = {sdSpace, nandSpace};
    Palette palette = paletteSetting(storagePaletteKey);
    const int right = 1212;
    int width = labelWidth(sdSpace, StorageBadgeTextSize);
    int nandWidth = labelWidth(nandSpace, StorageBadgeTextSize);
    if (nandWidth > width) width = nandWidth;
    width += StorageBadgePadding;
    for (int i = 0; i < 2; ++i) {
        int y = 49+i*31;
        SDL_Color face = paletteFace(palette, i ? 'X' : 'A');
        drawStorageBadge(right,y,width,rows[i],face,palette == ClassicPalette ? muted : ink);
    }
}

static int sdTextSize(void)
{
    json_int_t value = json_integer_value(json_object_get(library,"sdTextSize"));
    return value >= 0 && value < TextSizeCount ? (int)value : 0;
}

static SdSort sdDisplayOrder(void)
{
    json_int_t value = json_integer_value(json_object_get(library,"sdDisplayOrder"));
    return value >= 0 && value < SdSortCount ? (SdSort)value : SdSortAZ;
}

static size_t markedIndex(const char *path)
{
    size_t i = 0;
    while (i < sdMarkedCount && strcasecmp(sdMarked[i].path,path)) ++i;
    return i;
}

static void drawSdPane(int index, int x, int width)
{
    SdPane *pane = &sdPanes[index];
    bool focus = index == sdActive;
    int textOffset = 3*sdTextSize();
    const Theme *colors = theme();
    panel(x,115,width,463,15,focus ? colors->accent : colors->card);
    panel(x+2,117,width-4,459,14,colors->card);
    char path[SD_PATH_SIZE+16];
    snprintf(path,sizeof(path),"%s%s",sdMode == SdSingle ? "" : index ? "Right   " : "Left   ",pane->path+5);
    const char *shown = path;
    while (labelWidth(shown,20+textOffset) > width-34 && strchr(shown+1,'/')) shown = strchr(shown+1,'/');
    labelInRow(x+17,124,width-34,34,20+textOffset,shown,focus ? colors->accent : ink);
    size_t start = (pane->selection/10)*10;
    for (size_t i = start; i < pane->count && i < start+10; ++i) {
        const SdEntry *item = &pane->items[i];
        int y = 165+(int)(i-start)*37;
        bool selectedRow = pane->selection == i;
        if (selectedRow) panel(x+8,y,width-16,34,8,focus ? colors->accent : colors->focus);
        SDL_Color text = selectedRow && focus ? dark : ink;
        SDL_Color detail = selectedRow && focus ? dark : muted;
        char type[48];
        if (item->directory) snprintf(type,sizeof(type),"Folder");
        else if (item->size >= 1024*1024) snprintf(type,sizeof(type),"%.1f MiB",item->size/(1024.0*1024));
        else if (item->size >= 1024) snprintf(type,sizeof(type),"%.1f KiB",item->size/1024.0);
        else snprintf(type,sizeof(type),"%" PRIu64 " B",item->size);
        int detailWidth = labelWidth(type,18+textOffset);
        char itemPath[SD_PATH_SIZE];
        bool checked = sdSendMode ? sdMarkedCount && sdJoin(itemPath,pane->path,item->name) &&
            markedIndex(itemPath) < sdMarkedCount : item->selected;
        const int markWidth = checked ? 29 : 0;
        if (checked) {
            int boxX = x+width-37;
            panel(boxX,y+8,18,18,3,selectedRow && focus ? dark : colors->accent);
            SDL_SetRenderDrawColor(renderer,colors->card.r,colors->card.g,colors->card.b,255);
            SDL_RenderDrawLine(renderer,boxX+4,y+17,boxX+8,y+21);
            SDL_RenderDrawLine(renderer,boxX+8,y+21,boxX+14,y+13);
        }
        labelInRow(x+18,y,width-detailWidth-53-markWidth,34,21+textOffset,item->name,text);
        labelInRow(x+width-19-detailWidth-markWidth,y,detailWidth+2,34,18+textOffset,type,detail);
    }
    if (!pane->count) labelInRow(x+18,184,width-36,36,22+textOffset,"This folder is empty.",muted);
    char summary[56];
    snprintf(summary,sizeof(summary),"%zu / %zu",pane->count ? pane->selection+1 : 0,pane->count);
    labelInRow(x+17,540,width-34,27,18+textOffset,summary,muted);
    if (!sdSendMode && !sdReceivePicker) {
        const char *order = sdSortNames[sdDisplayOrder()];
        int orderWidth = labelWidth(order,18+textOffset);
        labelInRow(x+width-orderWidth-19,540,orderWidth+2,27,18+textOffset,order,muted);
    }
}

static SdMediaType sdMediaType(const SdEntry *entry)
{
    if (entry->directory) return SdMediaNone;
    const char *extension = strrchr(entry->name,'.');
    if (!extension) return SdMediaNone;
    if (!strcasecmp(extension,".pdf")) return SdMediaPdf;
    if (imageExtension(entry->name) || !strcasecmp(extension,".bmp") ||
        !strcasecmp(extension,".gif") || !strcasecmp(extension,".tga")) return SdMediaPhoto;
    static const char *const videos[] = {".mp4",".m4v",".mkv",".mov",".webm",".avi",".mpg",
        ".mpeg",".ts",".m2ts",".wmv",".flv",".3gp",".ogv"};
    for (size_t i = 0; i < sizeof(videos)/sizeof(*videos); ++i)
        if (!strcasecmp(extension,videos[i])) return SdMediaVideo;
    return SdMediaNone;
}

static bool builtInVideo(const char *name)
{
    const char *ext = strrchr(name,'.');
    return ext && (!strcasecmp(ext,".mp4") || !strcasecmp(ext,".m4v") || !strcasecmp(ext,".mov"));
}

static bool sdActionAvailable(const SdPane *pane, int action)
{
    if (action == SdPaste || action == SdNewFolder || action == SdNewFile) return true;
    if (!pane->count) return false;
    const SdEntry *entry = &pane->items[pane->selection];
    if (action == SdPlay || action == SdBrowseVideo) return sdMediaType(entry) == SdMediaVideo;
    if (action != SdFileAction) return true;
    const char *extension = strrchr(entry->name,'.');
    return !entry->directory && (nroExtension(entry->name) ||
        (extension && extension != entry->name && !strcasecmp(extension,".zip")));
}

static int nextSdAction(const SdPane *pane, int row, int direction)
{
    do {
        row = (row+direction+SdActionCount)%SdActionCount;
    } while (!sdActionAvailable(pane,row));
    return row;
}

static void drawSdBrowserMenu(void)
{
    const Theme *colors = theme();
    char setting[64];
    snprintf(setting,sizeof(setting),"Text size   %s",textSizeNames[sdTextSize()]);
    const char *rows[] = {setting,option("sdOverwriteOnCopy") ?
        "Overwrite on copy   On" : "Overwrite on copy   Off","Refresh"};
    panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
    panel(368,228,544,313,22,colors->surface);
    labelInRow(397,251,486,41,29,"SD Explorer Options",ink);
    for (int row = 0; row < SdBrowserSettingCount; ++row) {
        int y = 305+49*row;
        bool focus = sdBrowserSetting == row;
        if (focus) panel(392,y,496,47,10,colors->accent);
        labelInRow(410,y,456,47,23,rows[row],focus ? dark : ink);
    }
    prompts(397,476,486,31,20,"A  Select    B / -  Back",muted);
}

static void drawSdPreview(void)
{
    const Theme *colors = theme();
    panel(32,30,1216,656,26,colors->surface);
    const SdPane *pane = &sdPanes[sdActive];
    char position[56];
    snprintf(position,sizeof(position),"%zu/%zu",pane->count ? pane->selection+1 : 0,pane->count);
    int positionWidth = labelWidth(position,24);
    labelInRow(65,46,1126-positionWidth,45,32+3*sdTextSize(),sdPreviewName,ink);
    labelInRow(1215-positionWidth,46,positionWidth+2,45,24,position,muted);
    char size[80];
    if (sdPreviewMedia == SdMediaPdf && pdfPageCount())
        snprintf(size,sizeof(size),"Page %d of %d   |   Zoom %d%%",sdPdfPage+1,pdfPageCount(),(int)lroundf(100+50*sdPreviewZoom));
    else if (sdPreviewMedia == SdMediaPhoto)
        snprintf(size,sizeof(size),"%" PRIu64 " bytes   |   Zoom %d%%",sdPreviewSize,(int)lroundf(100+50*sdPreviewZoom));
    else snprintf(size,sizeof(size),"%" PRIu64 " bytes",sdPreviewSize);
    labelInRow(65,92,1150,28,20,size,muted);
    if (sdPreviewImage) {
        int w = 0, h = 0;
        if (!SDL_QueryTexture(sdPreviewImage,NULL,NULL,&w,&h) && w && h) {
            float scale = fminf(1120.0f/w,480.0f/h);
            if (scale > 2.0f) scale = 2.0f;
            {
                scale *= 1.0f+0.5f*sdPreviewZoom;
                float maxX = fmaxf(0,(w*scale-1120)/2);
                float maxY = fmaxf(0,(h*scale-480)/2);
                sdPreviewPanX = fmaxf(-maxX,fminf(maxX,sdPreviewPanX));
                sdPreviewPanY = fmaxf(-maxY,fminf(maxY,sdPreviewPanY));
                const SDL_Rect clip = {80,128,1120,480};
                SDL_RenderSetClipRect(renderer,&clip);
                SDL_FRect area = {640-w*scale/2+sdPreviewPanX,368-h*scale/2+sdPreviewPanY,w*scale,h*scale};
                SDL_RenderCopyF(renderer,sdPreviewImage,NULL,&area);
                SDL_RenderSetClipRect(renderer,NULL);
            }
        }
    } else if (sdPreviewMedia == SdMediaVideo) {
        if (videoIsOpen()) {
            const SDL_Rect area = {64,132,1152,468};
            panel(area.x,area.y,area.w,area.h,0,(SDL_Color){0,0,0,255});
            videoDraw(renderer,&area);
        } else {
            labelInRow(65,248,1150,54,launcherText(31),"Video",ink);
            labelInRow(65,313,1150,39,launcherText(21),builtInVideo(sdPreviewName) ?
                "Press A to play this video." : "Press A to open this file in NXMP.",muted);
        }
    } else if (*sdPreviewData || sdTextEditable) {
        const char *line = sdPreviewData;
        for (size_t i = 0; i < sdPreviewTop && *line; ++i) {
            const char *end = strchr(line,'\n');
            line = end ? end+1 : line+strlen(line);
        }
        for (int i = 0; i < 17 && (*line || (sdTextEditable && sdPreviewTop+(size_t)i == sdTextLine)); ++i) {
            if (sdTextEditable && sdPreviewTop+(size_t)i == sdTextLine)
                panel(60,131+i*27,1160,25,6,colors->focus);
            char textLine[4096];
            size_t length = strcspn(line,"\n");
            memcpy(textLine,line,length);
            textLine[length] = 0;
            labelInRow(65,131+i*27,1150,27,20+3*sdTextSize(),textLine,ink);
            line += length;
            if (*line == '\n') ++line;
        }
    } else labelInRow(65,152,1120,37,23,"Preview unavailable for this file.",muted);
    labelInRow(65,608,1150,26,18,videoIsOpen() ? videoStatus() :
        sdPreviewMedia == SdMediaPhoto && touchEnabled() && sdPreviewImage ? "Pinch to zoom   |   Drag to pan" : status,colors->accent);
    const char *controls = videoIsOpen() ? "A  Play / Pause    B  Back to files" :
        sdPreviewMedia == SdMediaVideo ?
        "D-pad / Left stick  Browse media    A  Play    X  Delete    B  Close" :
        sdPreviewMedia == SdMediaPhoto ? (sdPreviewZoom ? "ZL/ZR  Zoom -/+    A  Cycle zoom    L/R  Browse    D-pad  Pan    X  Delete    B  Close" : "ZL/ZR  Zoom -/+    A  Cycle zoom    L/R / D-pad  Browse    X  Delete    B  Close") :
        sdPreviewMedia == SdMediaPdf ? "L/R  Page    ZL/ZR  Zoom -/+    A  Cycle zoom    D-pad  Pan    X  Delete    B  Close" :
        sdTextEditable ? "Up / Down  Select line    X  Edit line    Y  Append line    ZR  Delete    B  Close" :
        *sdPreviewData ? "Up / Down  Scroll    ZR  Delete    B  Close" : "ZR  Delete    B  Close";
    prompts(65,638,1150,29,20,controls,muted);
}

static void drawSdDeleteConfirmation(void)
{
    const Theme *colors = theme();
    panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
    panel(321,103,638,514,23,colors->surface);
    if (sdDeleteCount) {
        char heading[64];
        snprintf(heading,sizeof(heading),"Delete %zu selected items?",sdDeleteCount);
        label(353,119,565,36,heading,ink);
        labelInRow(355,190,557,40,22,"This permanently deletes the selected items.",warningColor);
        confirmationPath(sdPanes[sdActive].path,248);
        prompts(355,552,557,33,21,"A  Delete    B  Cancel",muted);
        return;
    }
    label(353,119,565,36,sdTransfer.directory ? "Delete folder?" : "Delete file?",ink);
    labelInRow(355,190,557,40,22,sdTransfer.directory ?
        "This permanently deletes the folder and all its contents." : "This permanently deletes the file.",warningColor);
    confirmationPath(sdTransfer.source,248);
    prompts(355,552,557,33,21,"A  Delete    B  Cancel",muted);
}

static void drawSdFavoritePicker(bool iconPicker)
{
    const Theme *colors = theme();
    panel(321,103,638,514,23,colors->surface);
    label(353,119,565,36,"Favorite folders",ink);
    size_t count = json_array_size(sdFavorites());
    if (!count) labelInRow(355,190,557,40,22,"Add favorites with R3 in SD Explorer.",muted);
    size_t first = sdFavoriteIndex/SdFavoriteRows*SdFavoriteRows;
    for (size_t i = first; i < count && i < first+SdFavoriteRows; ++i) {
        int y = 168+(int)(i-first)*43;
        bool focused = i == sdFavoriteIndex;
        if (focused) panel(351,y,578,40,11,colors->accent);
        const char *path = json_string_value(json_array_get(sdFavorites(),i));
        bool marked = !iconPicker && sdSendMode && path && markedIndex(path) < sdMarkedCount;
        if (marked) labelInRow(367,y,23,40,23,"+",focused ? dark : colors->accent);
        labelInRow(367+(marked ? 26 : 0),y,544-(marked ? 26 : 0),40,22,
            path ? path : "Unavailable folder",focused ? dark : ink);
    }
    if (status[0]) labelInRow(355,518,557,26,19,status,warningColor);
    prompts(355,552,557,33,21,iconPicker ? "A  Open    L/R  Page    B / ZL  Back" : sdSendMode ?
        "A  Open    X  Send    Y  Mark    ZR  Receivers    B  Back" : "A  Open    X  Remove favorite    B / ZL  Back",muted);
}

static void drawSdManager(void)
{
    const SdPane *pane = &sdPanes[sdActive];
    if (sdPreviewOpen) {
        drawSdPreview();
        if (sdBrowserMenu) drawSdBrowserMenu();
        else if (sdDeleteConfirm) drawSdDeleteConfirmation();
        return;
    }
    const Theme *colors = theme();
    panel(32,30,1216,656,26,colors->surface);
    labelInRow(65,42,800,45,38,sdReceivePicker ? "Choose receive folder" :
        sdSendMode ? "Send Files & Folders" : "SD Card Management",ink);
    const char *receiver = json_string_value(json_object_get(library,"localSendReceiver"));
    const char *alias = json_string_value(json_object_get(library,"localSendReceiverAlias"));
    char subtitle[192];
    if (receiver && alias) snprintf(subtitle,sizeof(subtitle),"%s   %s",alias,receiver);
    else snprintf(subtitle,sizeof(subtitle),"LocalSend receiver   %s",receiver ? receiver : "Choose a receiver with Y");
    labelInRow(65,85,760,24,18,sdReceivePicker ? "Open folders with A. Press X to use the current folder." :
        sdSendMode ? subtitle : sdModeNames[sdMode],muted);
    drawStorageSpace();
    if (sdMode == SdSingle) drawSdPane(0,60,1160);
    else {
        drawSdPane(0,60,574);
        drawSdPane(1,646,574);
    }
    char feedback[180];
    if (sdSending) {
        feedback[0] = 0;
    } else if (sdTransferring) {
        if (sdTransfer.archive)
            snprintf(feedback,sizeof(feedback),"%s   %.1f MiB",
                atomic_load(&sdTransfer.cancel) ? "Cancelling" :
                sdTransfer.archive == SdArchiveExtract ? "Extracting ZIP" : "Compressing ZIP",
                atomic_load(&sdTransfer.copied)/(1024.0*1024));
        else if (sdTransfer.remove) snprintf(feedback,sizeof(feedback),"Deleting item...");
        else if (sdTransfer.move) snprintf(feedback,sizeof(feedback),"Moving item...");
        else snprintf(feedback,sizeof(feedback),"%s  %.1f MiB copied",
            atomic_load(&sdTransfer.cancel) ? "Cancelling" : "Copying",
            atomic_load(&sdTransfer.copied)/(1024.0*1024));
    } else if (*status) snprintf(feedback,sizeof(feedback),"%s",status);
    else if (sdSendMode && sdMarkedCount) snprintf(feedback,sizeof(feedback),"%zu marked for sending.",sdMarkedCount);
    else if (sdSendMode && atomic_load(&lanReceiver.ready) && atomic_load(&lanReceiver.accepting)) {
        uint32_t address = atomic_load(&lanReceiver.ipv4);
        if (address) {
            unsigned char ip[4];
            memcpy(ip,&address,sizeof(ip));
            snprintf(feedback,sizeof(feedback),"Receiving at %u.%u.%u.%u:53317%s",
                ip[0],ip[1],ip[2],ip[3],atomic_load(&lanReceiver.peerRegistered) ? "   |   PC registered" : "");
        } else snprintf(feedback,sizeof(feedback),"Receiver is listening. Check the Switch network connection.");
    }
    else if (sdClipboardCount && !sdSendMode) snprintf(feedback,sizeof(feedback),"%zu ready to %s",
        sdClipboardCount,sdClipboardMove ? "move" : "copy");
    else if (*sdClipboard && !sdSendMode) snprintf(feedback,sizeof(feedback),"%s: %s",
        sdClipboardMove ? "Ready to move" : "Ready to copy",strrchr(sdClipboard,'/')+1);
    else feedback[0] = 0;
    labelInRow(65,582,1150,30,20,feedback,colors->accent);
    if (sdReceivePicker) {
        prompts(65,630,1150,29,21,"A  Open folder    X  Use this folder    B  Up / Back    +  Close",muted);
    } else if (sdSending) {
        prompts(65,632,1150,29,20,"B  Cancel transfer",muted);
    } else if (sdSendMode) {
        prompts(65,618,1150,26,20,"A  Open folder / Send file    X  Send marked    Y  Mark / Unmark    ZR  Receivers",muted);
        prompts(65,650,1150,26,19,"ZL  Favorites    R3  Add favorite    L3  Refresh    B  Up / Back    -  SD Explorer    +  Close",muted);
    } else if (sdTransferring) {
        if (!sdTransfer.move && !sdTransfer.remove)
            prompts(65,632,1150,29,20,sdTransfer.archive ? "B  Cancel archive operation" : "B  Cancel copy",muted);
    } else {
        prompts(65,618,1150,26,20,pane->count && sdMediaType(&pane->items[pane->selection]) == SdMediaVideo ?
            "A  Play video    X / +  Actions    Y  Select    Hold Y  Select all    B  Up / Back" :
            "A  Open    X / +  Actions    Y  Select    Hold Y  Select all    B  Up / Back",muted);
        prompts(65,650,1150,26,19,"Left / Right  Pane    L/R  Page    ZR  View    ZL  Favorites    R3  Add favorite    L3  Sort    -  Options    Hold -  Send",muted);
    }
    if (sdBrowserMenu) {
        drawSdBrowserMenu();
        return;
    }
    if (sdPropertiesOpen) {
        panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
        panel(321,103,638,514,23,colors->surface);
        label(353,119,565,36,sdTransfer.directory ? "Folder properties" : "File properties",ink);
        labelInRow(355,180,557,38,24,strrchr(sdTransfer.source,'/')+1,ink);
        confirmationPath(sdTransfer.source,240);
        if (sdTransferring) labelInRow(355,422,557,33,21,"Calculating size...",colors->accent);
        else if (sdTransfer.ok) {
            uint64_t bytes = atomic_load(&sdTransfer.copied);
            char detail[120];
            snprintf(detail,sizeof(detail),"Size: %" PRIu64 " bytes (%.2f MiB)",bytes,bytes/(1024.0*1024));
            labelInRow(355,422,557,38,25,detail,colors->accent);
        } else labelInRow(355,422,557,38,20,status,warningColor);
        prompts(355,552,557,33,21,sdTransferring ? "B  Cancel size check" : "B  Close",muted);
        return;
    }
    if (sdReplaceConfirm) {
        panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
        panel(328,102,624,500,22,colors->surface);
        label(353,119,565,36,"Replace existing file?",ink);
        labelInRow(355,190,557,40,22,"A file with this name already exists.",warningColor);
        confirmationPath(sdTransfer.destination,248);
        prompts(355,552,557,33,21,"A  Replace    B  Cancel",muted);
        return;
    }
    if (sdDeleteConfirm) {
        drawSdDeleteConfirmation();
        return;
    }
    if (sdSendConfirm) {
        panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
        panel(328,102,624,500,22,colors->surface);
        char heading[80];
        if (sdSendJob.count == 1)
            snprintf(heading,sizeof(heading),"%s",sdSendJob.items[0].folder ? "Send this folder?" : "Send this file?");
        else snprintf(heading,sizeof(heading),"Send %zu files/folders?",sdSendJob.count);
        label(353,119,565,36,heading,ink);
        const char *recipient = json_string_value(json_object_get(library,"localSendReceiverAlias"));
        char destination[190];
        snprintf(destination,sizeof(destination),"To %s%s%s",recipient ? recipient : "",
            recipient ? "   " : "",sdSendJob.address);
        labelInRow(355,175,557,40,23,destination,colors->accent);
        if (sdSendJob.count == 1) confirmationPath(sdSendJob.items[0].path,238);
        else {
            for (size_t i = 0; i < sdSendJob.count && i < 5; ++i)
                labelInRow(355,228+(int)i*35,557,32,22,sdSendJob.items[i].path+5,ink);
            if (sdSendJob.count > 5) {
                char additional[40];
                snprintf(additional,sizeof(additional),"+ %zu more",sdSendJob.count-5);
                labelInRow(355,414,557,27,19,additional,muted);
            }
        }
        for (size_t i = 0; i < sdSendJob.count; ++i) {
            if (!sdSendJob.items[i].folder) continue;
            labelInRow(355,463,557,30,20,"Folders will be sent as ZIP archives.",muted);
            break;
        }
        prompts(355,552,557,33,21,"A  Send    B  Cancel",muted);
        return;
    }
    if (sdReceiversOpen) {
        panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
        panel(321,103,638,514,23,colors->surface);
        label(353,119,565,36,"LocalSend receivers",ink);
        if (sdDiscovering && !sdPeerCount) labelInRow(355,190,557,38,22,"Looking for LocalSend on the network...",muted);
        else if (!sdPeerCount) labelInRow(355,190,557,38,21,
            atomic_load(&lanReceiver.ready) ? "No receivers found. Open LocalSend on the computer." :
            "Discovery unavailable. Enter the computer IP with X.",muted);
        else {
            size_t first = sdReceiverIndex/7*7;
            for (size_t i = first; i < sdPeerCount && i < first+7; ++i) {
                bool focused = i == sdReceiverIndex;
                int y = 170+(int)(i-first)*48;
                const LanPeer *peer = &sdPeers[i];
                if (focused) panel(351,y,578,44,11,colors->accent);
                labelInRow(367,y,542,25,22,peer->alias,focused ? dark : ink);
                char detail[102];
                snprintf(detail,sizeof(detail),"%s%s%s",peer->model,peer->model[0] ? "   " : "",peer->address);
                labelInRow(367,y+23,542,19,17,detail,focused ? dark : muted);
            }
        }
        if (status[0]) labelInRow(355,518,557,26,19,status,warningColor);
        prompts(355,552,557,33,21,"A  Select    R  Refresh    X  Enter IP    B  Back",muted);
        return;
    }
    if (sdFavoritesOpen && !sdSending) {
        panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
        drawSdFavoritePicker(false);
        return;
    }
    if (!sdActionsOpen) return;
    panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
    panel(368,103,544,514,21,colors->surface);
    labelInRow(397,118,486,41,29,"File and folder actions",ink);
    if (pane->count) labelInRow(397,160,486,33,21,pane->items[pane->selection].name,muted);
    int row = 0;
    for (int i = 0; i < SdActionCount; ++i) {
        if (!sdActionAvailable(pane,i)) continue;
        int y = 190+row++*31;
        if (i == sdAction) panel(392,y,496,30,9,colors->accent);
        const char *label = i == SdFileAction && nroExtension(pane->items[pane->selection].name) ?
            "Create forwarder" : sdActionNames[i];
        labelInRow(410,y,456,30,22,label,i == sdAction ? dark : ink);
    }
    prompts(397,566,486,31,20,"A  Select    B  Back",muted);
}

static void drawVersion(void)
{
    const char *version = "v" SWITCH_LAUNCHER_VERSION;
    int width = labelWidth(version,16);
    label(1248-width,695,width+2,16,version,muted);
}

static void drawHeldShortcuts(u64 trigger)
{
    if (!trigger) return;
    const bool left = trigger == HidNpadButton_ZL;
    const char *buttons[8], *actions[8];
    int count = 0;
    for (int slot = left ? 0 : LaunchZrFirstSlot; slot < (left ? LaunchZrFirstSlot : LaunchSlotCount); ++slot) {
        if (!launchSlot(slot)) continue;
        buttons[count] = launchSlots[slot].key+(left ? 0 : 3);
        actions[count++] = shortcutAssignment(slot);
    }
    int assigned = count;
    if (left) {
        buttons[count] = "Up";    actions[count++] = "USB MTP";
        buttons[count] = "Down";  actions[count++] = "Play/Pause";
        buttons[count] = "Left";  actions[count++] = "Prev song";
        buttons[count] = "Right"; actions[count++] = "Next song";
    }
    if (!count) return;

    Palette palette = paletteSetting(shortcutPaletteKey);
    const Theme *colors = theme();
    const int size = 15, gap = 8, prefixWidth = 31, maximum = 820;
    int chipWidths[8], widths[8];
    int total = prefixWidth+gap*count;
    for (int i = 0; i < count; ++i) {
        chipWidths[i] = labelWidth(buttons[i],size)+8;
        widths[i] = chipWidths[i]+5+labelWidth(actions[i],size)+2;
        if (i >= assigned) total += widths[i];
    }
    if (assigned) {
        int limit = (maximum-total)/assigned;
        for (int i = 0; i < assigned; ++i) {
            if (widths[i] > limit) widths[i] = limit;
            total += widths[i];
        }
    }

    int x = (1280-total)/2;
    panel(x-7,690,total+14,25,8,colors->card);
    SDL_Color triggerFace = paletteFace(shortcutTriggerPalette(),'Z');
    drawButtonFace(x,695,prefixWidth,19,shade(triggerFace,dark,72),true);
    drawButtonFace(x,693,prefixWidth,19,triggerFace,false);
    const char *triggerLabel = left ? "ZL" : "ZR";
    int triggerLabelWidth = labelWidth(triggerLabel,size);
    labelInRow(x+(prefixWidth-triggerLabelWidth)/2,690,triggerLabelWidth+2,25,size,triggerLabel,ink);
    x += prefixWidth+gap;
    for (int i = 0; i < count; ++i) {
        char face = buttons[i][1] ? 0 : buttons[i][0];
        int chip = chipWidths[i];
        if (palette != ClassicPalette) panel(x,693,chip,19,5,paletteFace(palette,face));
        labelInRow(x+4,690,chip-7,25,size,buttons[i],
            palette == ClassicPalette ? colors->accent : palette == XboxPalette && face == 'Y' ? dark : ink);
        labelInRow(x+chip+5,690,widths[i]-chip-5,25,size,actions[i],ink);
        x += widths[i]+gap;
    }
}

static void drawFolderSidebar(const Title *title)
{
    const Theme *colors = theme();
    panel(951,199,265,365,18,colors->card);
    labelInRow(969,211,228,40,launcherText(27),"Folders / Apps",ink);
    labelInRow(969,255,228,34,launcherText(21),folderName(tab),muted);
    prompts(969,299,228,30,launcherText(19),option("swapPlusMinus") ? "+  Folder options" : "-  Folder options",ink);
    prompts(969,338,228,30,launcherText(19),"Y  Add apps/games",ink);
    if (!title) return;
    SDL_SetRenderDrawColor(renderer,muted.r,muted.g,muted.b,85);
    SDL_RenderDrawLine(renderer,969,385,1198,385);
    char lines[2][520];
    int size = launcherText(21);
    int count = splitCardTitle(title->name,228,size,lines);
    for (int i = 0; i < count; ++i)
        labelInRow(969,399+i*28,228,28,size,lines[i],ink);
    labelInRow(969,478,228,28,launcherText(19),option("swapXHold") ? "X  App settings" : "Hold X  App settings",ink);
    prompts(969,514,228,30,launcherText(19),"A  Open",ink);
}

static void draw(void)
{
    if (mtpScreenBlack) {
        scrollingTabs = animatingGrid = false;
        SDL_SetRenderDrawColor(renderer,0,0,0,255);
        SDL_RenderClear(renderer);
        return;
    }
    const Theme *colors = theme();
    SDL_Color bg = colors->background;
    SDL_SetRenderDrawColor(renderer, bg.r, bg.g, bg.b, bg.a);
    SDL_RenderClear(renderer);
    if (view == SdManager || (view == ConfirmNsp && nspFromSd)) {
        scrollingTabs = animatingGrid = false;
        drawSdManager();
        if (view == ConfirmNsp) drawModal();
        drawVersion();
        return;
    }
    panel(32, 30, 1216, 656, 26, colors->surface);
    scrollingTabs = false;
    bool inPicker = pickerView();
    if (inPicker) {
        labelInRow(64,35,805,69,launcherText(50),"Installed titles",ink);
        char subtitle[600];
        snprintf(subtitle, sizeof(subtitle), "%s  |  %s", folderName(tab), filterNames[filter]);
        label(64, 133, 1120, 25, subtitle, colors->accent);
    } else {
        char heading[240];
        snprintf(heading, sizeof(heading), "Switch Launcher - %s", tab ? folderName(tab) : sectionNames[librarySection]);
        int size = launcherText(50);
        while (size > 16 && labelWidth(heading, size) > 805) --size;
        labelInRow(64,35,805,69,size,heading,ink);
        tabs();
    }

    drawStorageSpace();

    bool sdIndex = !inPicker && onNroSection();
    int cursor = sdIndex ? nroCursor : inPicker ? pickerSelected : selected;
    size_t count = sdIndex ? nroSectionCount() : inPicker ? pickerCount : visibleCount;
    if (sdIndex && (size_t)cursor >= count) cursor = nroCursor = count ? (int)count-1 : 0;
    size_t pageSize = (size_t)gridPage();
    size_t page = (size_t)cursor / pageSize;
    const size_t *items = inPicker ? picker : visible;
    const char *badgeKey = !inPicker ? membershipBadgeKey() : NULL;
    bool showBadges = badgeKey && !json_is_false(json_object_get(library,badgeKey));
    Uint32 now = SDL_GetTicks();
    animateGrid(inPicker, (int)page, cursor, count ? (sdIndex ? homebrewApps[nroSectionIndex(cursor)].id : titles[items[cursor]].id) : 0, now);
    Uint32 slideAge = now-grid.slideStart;
    Uint32 popAge = now-grid.popStart;
    bool modal = modalVisible();
    bool sliding = !modal && count && grid.slideDistance && slideAge < GRID_SLIDE_MS;
    bool popping = !modal && count && grid.popping && popAge < ICON_POP_MS;
    animatingGrid = sliding || popping;
    int slide = sliding ? (int)(grid.slideDistance*(1.0f-easeInOut(slideAge/(float)GRID_SLIDE_MS))) : 0;
    float pop = popping ? focusPop(popAge) : 0.0f;
    for (size_t i = page * pageSize; i < count && i < (page+1)*pageSize; ++i) {
        const Title *item = sdIndex ? &homebrewApps[nroSectionIndex(i)] : &titles[items[i]];
        Title named;
        if (sdIndex && (int)i == cursor && item->id == homebrewIconId && homebrewDisplayName[0]) {
            named = *item;
            snprintf(named.name,sizeof(named.name),"%s",homebrewDisplayName);
            item = &named;
        }
        MembershipBadge badge = BadgeNone;
        if (inPicker && addedHere(items[i])) badge = BadgeInFolder;
        else if (showBadges) badge = inCustomFolder(items[i]) ? BadgeInFolder : BadgeOutsideFolders;
        tile((int)(i % pageSize),item,sdIndex,badge,(int)i == cursor,slide,pop);
    }
    if (folderSidebarVisible())
        drawFolderSidebar(count ? &titles[items[cursor]] : NULL);
    if (!count) {
        const char *empty = "This view is empty. Press Y to add an installed shortcut.";
        if (*(inPicker ? pickerSearch : librarySearch))
            empty = "No games match this search. Press B to clear it.";
        else if (sdIndex) empty = homebrewLoading ? "Finding NROs on the SD card..." : "No NROs found under /switch." ;
        else if (inPicker) empty = scanning ? "Checking installed titles..." : "No titles match this view. Press X to change the filter.";
        else if (scanning && !titleCount) empty = "Building the installed-title list...";
        labelInRow(65,261,folderSidebarVisible() ? 855 : 1100,48,launcherText(31),empty,muted);
    }
    const int counterSize = launcherText(21);
    int counterLeft = 1207;
    if (count) {
        char pageText[64];
        snprintf(pageText, sizeof(pageText), "Page %zu of %zu", page+1, (count+pageSize-1)/pageSize);
        int width = labelWidth(pageText,counterSize)+2;
        counterLeft -= width;
        labelInRow(counterLeft,576,width,31,counterSize,pageText,muted);
        counterLeft -= 24;
    }
    if (!inPicker) {
        char appText[64];
        snprintf(appText,sizeof(appText),"App %zu of %zu",count ? (size_t)cursor+1 : 0,count);
        int width = labelWidth(appText,counterSize)+2;
        counterLeft -= width;
        labelInRow(counterLeft,576,width,31,counterSize,appText,muted);
    }

    const char *query = inPicker ? pickerSearch : librarySearch;
    char searchNote[248];
    snprintf(searchNote, sizeof(searchNote), "Search: %s     B  Clear search", query);
    const char *note = status[0] ? status : *query ? searchNote : "";
    labelInRow(64,576,counterLeft-84,31,counterSize,note,colors->accent);
    if (view == Library && showRefreshNotice(now)) {
        char message[224];
        refreshMessage(message,sizeof(message));
        if (analysisInProgress() && atomic_load(&scanPhase) == ScanRunning)
            strncat(message,"    |    May slow down    |    Hold B to stop",sizeof(message)-strlen(message)-1);
        int width = labelWidth(message,19);
        if (width > 1114) width = 1114;
        panel((1280-width)/2-12,106,width+24,26,8,colors->card);
        labelInRow((1280-width)/2,106,width+2,26,19,message,colors->accent);
    }
    char footer[256];
    const char *pages = option("swapShoulders") ? "ZL/ZR" : "L/R";
    const char *tabsButtons = option("swapShoulders") ? "L/R" : "ZL/ZR";
    const char *optionsButton = option("swapPlusMinus") ? "+" : "-";
    const char *folderButton = option("swapPlusMinus") ? "-" : "+";
    const char *arrange = option("swapXStick") ? "X" : "L3";
    const char *move = option("swapXStick") ? "L3" : "X";
    bool swapX = option("swapXHold");
    const char *xAction = swapX ? "X" : "Hold X";
    const char *xSearch = swapX ? "Hold X" : "X";
    snprintf(footer, sizeof(footer),
        "A Open   Y Add   Hold Y for Random Game   %s Move   %s Sort   %s Folder   %s Options   %s Tabs   %s Pages   R3 Remove",
        move, arrange, folderButton, optionsButton, tabsButtons, pages);
    if (!inPicker && tab && swapX)
        snprintf(footer,sizeof(footer),"A Open   Y Add   Hold Y Random Game   X Settings   Hold X Search   %s Options   %s Tabs   %s Pages",
            optionsButton,tabsButtons,pages);
    if (!inPicker && !tab)
        snprintf(footer, sizeof(footer),
            "A Open   Y Add   Hold Y for Random Game   %s Search   L3/R3 Sort   %s Folder   %s Options   %s Tabs   %s Pages",
            xSearch,folderButton,optionsButton,tabsButtons,pages);
    if (!inPicker && !tab && librarySection != SectionAll && !sdIndex)
        snprintf(footer,sizeof(footer),"A Open   %s Search   %s Settings   Y %s badges   R3 Copy to   %s Options   %s Tabs   %s Pages",
            xSearch,xAction,showBadges ? "Hide" : "Show",optionsButton,tabsButtons,pages);
    if (inPicker)
        snprintf(footer,sizeof(footer),"A Add   ZL + A %s   L + A Add all   Hold A Remove   + Add NRO   L3 Search   R3 Uninstall   X Filter   Y Change type   B Back   ZL/ZR Pages",
            launchSlot(0) ? "Shortcut" : "Launch");
    if (sdIndex) snprintf(footer,sizeof(footer),"A Open   %s Search   %s NRO actions   %s Tabs   %s Pages   %s Options",
        xSearch,xAction,tabsButtons,pages,optionsButton);
    if (view == Reorder) snprintf(footer, sizeof(footer), "Left / Right  Move folder     A / B  Done");
    if (view == ReorderApps)
        snprintf(footer, sizeof(footer), "D-pad  Move shortcut     %s  Move by page     %s / A / B  Done", pages, arrange);
    prompts(64,624,1152,25,launcherText(22),footer,muted);
    if (view == Library && !tab && librarySection == SectionAll) {
        char tools[192];
        snprintf(tools,sizeof(tools),"Order: %s    %s Assign shortcut    Hold L3  Check for new installs    Hold R3  Refresh database",
            sortNames[allSort()],xAction);
        prompts(64,651,1152,25,19,tools,muted);
    } else if (view == Library && !tab) {
        prompts(64,651,1152,25,19,"Hold L3  Check for new installs    Hold R3  Refresh database",muted);
    } else if (view == Library)
        prompts(64, 651, 1152, 25, 19, visibleCount ?
            (swapX ? "Hold -  Search     X  Game/App settings" : "Hold -  Search     Hold X  Game/App settings") : "Hold -  Search", muted);
    if (modal) {
        scrollingTabs = false;
        drawModal();
    }
    if (modal) prompts(64,689,200,22,16,"+  Close to library",muted);
    if (scanCancelPrompt) {
        panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
        panel(321,211,638,268,23,colors->surface);
        labelInRow(353,228,565,54,launcherText(34),"Stop database refresh?",ink);
        labelInRow(355,294,557,40,22,"The launcher will keep using the saved games list.",muted);
        prompts(355,405,557,35,21,"A  Stop refresh    B  Keep scanning",ink);
    }
    drawVersion();
}

static bool keyboard(const char *heading, const char *guide, const char *initial, char *out, size_t size, unsigned limit)
{
    SwkbdConfig keyboard;
    Result rc = swkbdCreate(&keyboard, 0);
    if (R_FAILED(rc)) {
        snprintf(status, sizeof(status), "Keyboard unavailable (0x%08X).", rc);
        return false;
    }
    swkbdConfigMakePresetDefault(&keyboard);
    swkbdConfigSetHeaderText(&keyboard, heading);
    if (guide) {
        swkbdConfigSetGuideText(&keyboard, guide);
        swkbdConfigSetTextDrawType(&keyboard, SwkbdTextDrawType_Box);
        if (!*initial) swkbdConfigSetInitialCursorPos(&keyboard, 0);
    }
    swkbdConfigSetInitialText(&keyboard, initial);
    swkbdConfigSetStringLenMax(&keyboard, limit);
    swkbdConfigSetStringLenMin(&keyboard, 1);
    audioUpdate(false);
    rc = swkbdShow(&keyboard, out, size);
    swkbdClose(&keyboard);
    return R_SUCCEEDED(rc) && out[0];
}

static void searchGames(bool adding)
{
    char next[sizeof(librarySearch)];
    char *query = adding ? pickerSearch : librarySearch;
    if (!keyboard("Search Games", "Type the Name of the Game or App", query, next, sizeof(next), 48)) return;
    char *start = next;
    while (isspace((unsigned char)*start)) ++start;
    char *end = start+strlen(start);
    while (end > start && isspace((unsigned char)end[-1])) --end;
    *end = 0;
    snprintf(query, sizeof(librarySearch), "%s", start);
    if (adding) {
        pickerSelected = 0;
        rebuildPicker(0);
    } else {
        selected = 0;
        rebuild();
    }
}

static bool editLauncher(int number, bool create)
{
    if (number > MAX_LAUNCHERS) {
        snprintf(status, sizeof(status), "You can create up to %d launchers.", MAX_LAUNCHERS);
        return false;
    }
    char initial[120], name[120];
    launcherName(number, initial, sizeof(initial));
    if (!keyboard(create ? "New launcher" : "Rename launcher", NULL, initial, name, sizeof(name), 28))
        return false;
    json_t *before = json_deep_copy(library);
    if (!before) return commit(NULL, false);
    bool ok = ensureLauncher(number) &&
        !json_object_set_new(launcherProfile(number), "launcherName", json_string(name));
    if (!create) return commit(before, ok);
    selectLauncher(before, number, ok);
    return ok && activeLauncher() == number;
}

static void editFolder(bool renameFolder)
{
    if (!renameFolder && folderCount() >= MAX_FOLDERS) {
        snprintf(status, sizeof(status), "The library can hold up to %d folders.", MAX_FOLDERS);
        return;
    }
    char name[120];
    const char *initial = renameFolder ? folderName(tab) : "";
    if (!keyboard(renameFolder ? "Rename folder" : "Create New Folder", NULL, initial, name, sizeof(name), 28)) return;
    for (int i = 1; i <= folderCount(); ++i) {
        if (renameFolder && i == tab) continue;
        if (!strcasecmp(name, folderName(i))) {
            snprintf(status, sizeof(status), "A folder already uses that name.");
            return;
        }
    }
    json_t *before = json_deep_copy(library);
    if (!before) {
        commit(NULL, false);
        return;
    }
    int result = renameFolder ? json_array_set_new(folders(), tab-1, json_string(name))
        : json_array_append_new(folders(), json_string(name));
    if (commit(before, result == 0) && !renameFolder) {
        tab = folderCount();
        selected = 0;
        rebuild();
    }
}

static int remappedFolder(int index, int from, int to)
{
    if (index == from) return to;
    if (to && index == to) return from;
    return !to && index > from ? index-1 : index;
}

static void remapFolders(int from, int to)
{
    const char *key;
    json_t *value;
    json_object_foreach(entries(), key, value) {
        (void)key;
        if (json_is_integer(value)) {
            json_integer_set(value, remappedFolder((int)json_integer_value(value), from, to));
        } else {
            for (size_t i = json_array_size(value); i > 0; --i) {
                json_t *item = json_array_get(value, i-1);
                int next = remappedFolder((int)json_integer_value(item), from, to);
                if (next) json_integer_set(item, next);
                else json_array_remove(value, i-1);
            }
            if (!json_array_size(value)) json_object_set_new(entries(), key, json_integer(0));
        }
    }
    json_t *favorites = json_object_get(launcherLibrary(), "favorites");
    for (size_t i = json_array_size(favorites); i > 0; --i) {
        value = json_array_get(favorites, i-1);
        int next = remappedFolder((int)json_integer_value(value), from, to);
        if (next) json_integer_set(value, next);
        else json_array_remove(favorites, i-1);
    }
}

static void deleteFolder(void)
{
    json_t *before = json_deep_copy(library);
    if (!before) {
        commit(NULL, false);
        return;
    }
    int previousTab = tab;
    remapFolders(tab, 0);
    bool ok = json_array_remove(folders(), tab-1) == 0;
    tab = 0;
    if (!commit(before, ok)) tab = previousTab;
    else snprintf(status, sizeof(status), "Folder deleted. Its shortcuts are still in All.");
}

static void toggleFavorite(void)
{
    json_t *before = json_deep_copy(library);
    if (!before) {
        commit(NULL, false);
        return;
    }
    json_t *favorites = json_object_get(launcherLibrary(), "favorites");
    if (!json_is_array(favorites)) {
        if (json_object_set_new(launcherLibrary(), "favorites", json_array())) {
            commit(before, false);
            return;
        }
        favorites = json_object_get(launcherLibrary(), "favorites");
    }
    for (size_t i = 0; i < json_array_size(favorites); ++i) {
        if (json_integer_value(json_array_get(favorites, i)) == tab) {
            commit(before, json_array_remove(favorites, i) == 0);
            return;
        }
    }
    if (json_array_size(favorites) >= 3) {
        json_decref(before);
        snprintf(status, sizeof(status), "Three favorite folders are already pinned.");
        return;
    }
    commit(before, json_array_append_new(favorites, json_integer(tab)) == 0);
}

static void reorderFolder(int direction)
{
    int order[MAX_FOLDERS+1];
    int count = folderOrder(order);
    int next = orderedPosition(order, count, tab) + direction;
    if (next <= 0 || next >= count || favorite(order[next]) != favorite(tab)) {
        snprintf(status, sizeof(status), favorite(tab) ? "End of favorite folders." : "End of regular folders.");
        return;
    }
    json_t *before = json_deep_copy(library);
    if (!before) {
        commit(NULL, false);
        return;
    }
    int other = order[next];
    json_t *name = json_incref(json_array_get(folders(), tab-1));
    bool ok = json_array_set(folders(), tab-1, json_array_get(folders(), other-1)) == 0
        && json_array_set(folders(), other-1, name) == 0;
    json_decref(name);
    int previousTab = tab;
    remapFolders(tab, other);
    tab = other;
    if (!commit(before, ok)) tab = previousTab;
}

static int navigate(int cursor, int count, u64 keys)
{
    u64 prevPage = option("swapShoulders") ? HidNpadButton_ZL : HidNpadButton_L;
    u64 nextPage = option("swapShoulders") ? HidNpadButton_ZR : HidNpadButton_R;
    int pageSize = gridPage();
    if (!count) return 0;
    if (keys & HidNpadButton_AnyLeft) --cursor;
    else if (keys & HidNpadButton_AnyRight) ++cursor;
    else if (keys & HidNpadButton_AnyUp) cursor -= cardGrids[gridIndex()].columns;
    else if (keys & HidNpadButton_AnyDown) cursor += cardGrids[gridIndex()].columns;
    else if (keys & prevPage) {
        if (cursor >= pageSize) cursor -= pageSize;
    } else if (keys & nextPage) {
        if ((cursor/pageSize+1)*pageSize < count) cursor += pageSize;
    }
    if (cursor < 0) return 0;
    return cursor < count ? cursor : count-1;
}

static int navigateGrid(int cursor, int count, u64 keys)
{
    if (count <= 0) return 0;
    if ((keys & HidNpadButton_AnyLeft) && cursor == 0) return count-1;
    if ((keys & HidNpadButton_AnyRight) && cursor == count-1) return 0;
    return navigate(cursor, count, keys);
}

static int navigatePicker(int cursor, int count, u64 keys)
{
    int pageSize = gridPage();
    if (count <= 0) return 0;
    if (keys & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight))
        return navigateGrid(cursor, count, keys);
    u64 previous = HidNpadButton_ZL | (option("swapShoulders") ? 0 : HidNpadButton_L);
    u64 next = HidNpadButton_ZR | (option("swapShoulders") ? 0 : HidNpadButton_R);
    if (keys & previous) {
        if (cursor >= pageSize) return cursor-pageSize;
        int last = ((count-1)/pageSize)*pageSize+cursor;
        return last < count ? last : count-1;
    }
    if (keys & next) return (cursor/pageSize+1)*pageSize < count ?
        (cursor+pageSize < count ? cursor+pageSize : count-1) : cursor%pageSize;
    return navigate(cursor, count, keys);
}

static void selectAudioOption(void)
{
    if (menuSelected == 5) return;
    if (menuSelected >= 3) {
        if (menuSelected == 3) audioNext();
        else {
            audioRescan();
            snprintf(status, sizeof(status), "%zu custom tracks found.", audioCustomCount());
        }
        return;
    }
    json_t *before = json_deep_copy(library);
    if (!before) {
        commit(NULL, false);
        return;
    }
    const char *key = menuSelected == 0 ? "musicEnabled" :
        menuSelected == 1 ? "effectsEnabled" : "musicMode";
    json_t *value = menuSelected == 2 ? json_integer((musicMode()+1) % MusicModeCount)
        : json_boolean(!audioEnabled(key));
    if (commit(before, !json_object_set_new(library, key, value))) applyAudioSettings();
}

static bool updateRemoveHold(u64 keys, u64 held, Uint32 now)
{
    static Uint32 pressed;
    static int folder;
    if (view != Picker || !pickerCount || (held & HidNpadButton_L) || !(held & HidNpadButton_A)
        || (keys & ~HidNpadButton_A) || !addedHere(picker[pickerSelected])) {
        pendingRemovalTitle = 0;
        return false;
    }
    u64 current = pickerTitle();
    if (keys & HidNpadButton_A) {
        pendingRemovalTitle = current;
        pressed = now;
        folder = tab;
    }
    if (!pendingRemovalTitle || pendingRemovalTitle != current || folder != tab) {
        pendingRemovalTitle = 0;
        return false;
    }
    if (now-pressed < 650) return false;
    moving = picker[pickerSelected];
    removalOrigin = Picker;
    view = ConfirmRemove;
    pendingRemovalTitle = 0;
    return true;
}

static void *runNspInstall(void *unused)
{
    (void)unused;
    nspInstallOk = installNativeNsp(nspInstallPath, nspInstallMessage, sizeof(nspInstallMessage));
    atomic_store(&nspInstallDone, true);
    return NULL;
}

static void startNspInstall(void)
{
    atomic_store(&nspInstallDone, false);
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        if (!pthread_attr_setstacksize(&attributes, 0x20000))
            nspInstalling = pthread_create(&nspInstallWorker, &attributes, runNspInstall, NULL) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!nspInstalling) snprintf(status, sizeof(status), "Could not start the NSP installer.");
}

static bool finishNspInstall(void)
{
    if (!nspInstalling || !atomic_load(&nspInstallDone)) return false;
    pthread_join(nspInstallWorker, NULL);
    nspInstalling = false;
    snprintf(status, sizeof(status), "%s", nspInstallMessage);
    if (nspInstallOk) {
        storageSpaceStale = true;
        view = nspFromSd ? SdManager : Options;
        nspFromSd = false;
        menuSelected = optionsRow(OptionInstallNsp);
        startRefresh(ScanIncremental, false, 0);
    }
    return true;
}

static bool openNspInstaller(void)
{
    static const char *dbiPaths[] = {"sdmc:/switch/DBI/DBI.nro", "sdmc:/switch/DBI.nro", "sdmc:/DBI.nro"};
    if (!envHasNextLoad()) {
        snprintf(status, sizeof(status), "Open Switch Launcher through hbmenu to start a separate installer.");
        return false;
    }
    const char *path = configuredInstaller();
    if (!path) {
        for (size_t i = 0; i < sizeof(dbiPaths)/sizeof(*dbiPaths); ++i)
            if (validInstallerNro(dbiPaths[i])) {
                path = dbiPaths[i];
                break;
            }
    }
    if (!path || !validInstallerNro(path)) {
        snprintf(status, sizeof(status), "%s", path ? "Installer NRO unavailable. Press Y to choose another." :
            "DBI not found. Press Y to choose an installer NRO.");
        return false;
    }
    char args[NRO_PATH_SIZE+3];
    snprintf(args, sizeof(args), "\"%s\"", path);
    Result rc = envSetNextLoad(path, args);
    if (R_SUCCEEDED(rc)) return true;
    snprintf(status, sizeof(status), "Could not open installer (0x%08X).", rc);
    return false;
}

static bool launchTitleEntry(const Title *title)
{
    if (title->nroPath[0]) {
        if (!envHasNextLoad()) {
            snprintf(status, sizeof(status), "Open Switch Launcher through hbmenu to start standalone NROs.");
            return false;
        }
        if (access(title->nroPath, F_OK)) {
            snprintf(status, sizeof(status), "This NRO is missing. Refresh Games List to update the catalog.");
            return false;
        }
        char args[sizeof(title->nroPath)+3];
        snprintf(args, sizeof(args), "\"%s\"", title->nroPath);
        Result result = envSetNextLoad(title->nroPath, args);
        if (R_SUCCEEDED(result)) return true;
        snprintf(status, sizeof(status), "NRO launch failed (0x%08X).", result);
        return false;
    }
    Result rc = appletRequestLaunchApplication(title->id, NULL);
    if (R_SUCCEEDED(rc)) return true;
    snprintf(status, sizeof(status), "Launch failed (0x%08X). Check that the HOME forwarder is installed.", rc);
    return false;
}

static void openLaunchShortcut(const Title *title)
{
    if (title) shortcutTarget = *title;
    shortcutOrigin = view;
    shortcutChoosing = false;
    menuSelected = 0;
    status[0] = 0;
    view = LaunchShortcut;
}

static bool editLaunchShortcut(int slot, bool clear, int option)
{
    const char *key = launchSlots[slot].key;
    if (clear && !launchSlot(slot)) return false;
    json_t *before = json_deep_copy(library);
    json_t *profile = launcherLibrary();
    json_t *slots = json_object_get(profile,"launchShortcuts");
    bool ok = before && json_is_object(profile);
    if (ok && !json_is_object(slots)) {
        ok = !json_object_set_new(profile,"launchShortcuts",json_object());
        slots = json_object_get(profile,"launchShortcuts");
    }
    if (ok && clear) ok = !json_object_del(slots,key);
    else if (ok && option >= 0)
        ok = !json_object_set_new(slots,key,json_pack("{s:s}","option",optionKeys[option]));
    else if (ok) {
        char id[17];
        titleKey(shortcutTarget.id,id);
        ok = !json_object_set_new(slots,key,json_pack("{s:s,s:s,s:s}",
            "id",id,"name",shortcutTarget.name,"nroPath",shortcutTarget.nroPath));
    }
    if (!commit(before,ok)) return false;
    snprintf(status,sizeof(status),"%s %s.",launchSlots[slot].label,clear ? "cleared" : "assigned");
    return true;
}

static bool openShortcutOption(int option);

static bool launchShortcut(int slot)
{
    const json_t *entry = launchSlot(slot);
    int option = shortcutOption(entry);
    if (option >= 0) return openShortcutOption(option);
    const char *path = json_string_value(json_object_get(entry,"nroPath"));
    const char *id = json_string_value(json_object_get(entry,"id"));
    if (path && *path) {
        Title app = {0};
        if (!strncmp(path,"sdmc:/",6) && nroExtension(path) && strlen(path) < sizeof(app.nroPath)) {
            snprintf(app.nroPath,sizeof(app.nroPath),"%s",path);
            return launchTitleEntry(&app);
        }
    } else if (id && strlen(id) == 16) {
        char *end;
        u64 value = strtoull(id,&end,16);
        if (value && !*end) return launchTitleEntry(&(Title){.id=value});
    }
    snprintf(status,sizeof(status),"%s has no launch shortcut.",launchSlots[slot].label);
    return false;
}

static bool launchTitle(size_t index)
{
    return launchTitleEntry(&titles[index]);
}

static void chooseRandomTitle(void)
{
    bool canLoadNro = envHasNextLoad();
    size_t candidates = 0;
    for (size_t i = 0; i < visibleCount; ++i) {
        size_t index = visible[i];
        if (!canLoadNro && titles[index].nroPath[0]) continue;
        if (randomGet64() % (++candidates) == 0) moving = index;
    }
    if (candidates) view = ConfirmRandom;
    else snprintf(status, sizeof(status), "%s", visibleCount ?
        "Open through hbmenu to launch standalone NROs." : "Add a game before using random launch.");
}

static bool updateRandomHold(u64 keys, u64 held, Uint32 now)
{
    enum { RANDOM_HOLD_MS = 650 };
    static Uint32 pressed;
    if (view != Library || (!tab && librarySection != SectionAll) || (keys & ~HidNpadButton_Y)) {
        randomHoldArmed = false;
        return false;
    }
    if (keys & HidNpadButton_Y) {
        randomHoldArmed = true;
        pressed = now;
        status[0] = 0;
        return true;
    }
    if (!randomHoldArmed) return false;
    if (now-pressed >= RANDOM_HOLD_MS) {
        randomHoldArmed = false;
        chooseRandomTitle();
        return true;
    }
    if (!(held & HidNpadButton_Y)) {
        randomHoldArmed = false;
        view = Picker;
        return true;
    }
    return false;
}

static void cycleAllSort(int direction)
{
    json_t *before = json_deep_copy(library);
    GameSort next = (allSort()+SortCount+direction)%SortCount;
    u64 keep = visibleCount ? titles[visible[selected]].id : 0;
    if (commit(before, before && !json_object_set_new(launcherLibrary(), "allSort", json_integer(next)))) {
        for (size_t i = 0; keep && i < visibleCount; ++i)
            if (titles[visible[i]].id == keep) selected = (int)i;
    }
}

static bool updateLibraryRefreshHold(u64 *keys, u64 held, Uint32 now)
{
    static Uint32 pressed;
    static int section;
    const u64 buttons = HidNpadButton_StickL | HidNpadButton_StickR;
    if (view != Library || tab || (*keys & ~buttons)) {
        pendingRefreshButton = 0;
        return false;
    }
    if (*keys & buttons) {
        pendingRefreshButton = (*keys & HidNpadButton_StickR) ? HidNpadButton_StickR : HidNpadButton_StickL;
        section = librarySection;
        pressed = now;
        return true;
    }
    if (!pendingRefreshButton || section != librarySection) return false;
    if (held & pendingRefreshButton) {
        if (now-pressed < 650) return false;
        bool full = pendingRefreshButton == HidNpadButton_StickR;
        pendingRefreshButton = 0;
        status[0] = 0;
        if (!full && section == SectionNro) {
            if (!homebrewLoading || homebrewPreviewTask) homebrewRefreshRequested = true;
            manualHomebrewRefresh = true;
            if (!scanning) scanNoticeAt = now;
        } else if (scanning) {
            snprintf(status,sizeof(status),"A database scan is already running.");
        } else startRefresh(full ? ScanFull : ScanIncremental,true,0);
        return true;
    }
    *keys = pendingRefreshButton;
    pendingRefreshButton = 0;
    return false;
}

static bool updateScanCancel(u64 *keys, u64 held, Uint32 now)
{
    if (scanCancelPrompt) {
        if (*keys & HidNpadButton_A) {
            if (scanning) {
                int phase = ScanRunning;
                if (!atomic_compare_exchange_strong(&scanPhase,&phase,ScanCanceled))
                    snprintf(status,sizeof(status),"The refresh is already finishing.");
            }
            scanCancelPrompt = false;
        } else if (*keys & HidNpadButton_B) scanCancelPrompt = false;
        return true;
    }
    if ((view != Library && view != Database) || (*keys & ~HidNpadButton_B)) {
        scanBackPending = false;
        return false;
    }
    if (scanning && atomic_load(&scanPhase) == ScanRunning && (*keys & HidNpadButton_B)) {
        scanBackPending = true;
        scanBackPressed = now;
        return true;
    }
    if (!scanBackPending) return false;
    if (!(held & HidNpadButton_B)) {
        scanBackPending = false;
        *keys = HidNpadButton_B;
        return false;
    }
    if (now-scanBackPressed >= 650) {
        scanBackPending = false;
        scanCancelPrompt = scanning && atomic_load(&scanPhase) == ScanRunning;
    }
    return true;
}

static void openGameOptions(void)
{
    moving = visible[selected];
    gameOptionsOrigin = Library;
    menuSelected = membershipBadgeKey() ? GameCopy : GameMove;
    openedFromGameOptions = true;
    view = GameOptions;
}

static bool updateIconHold(u64 *keys, u64 held, Uint32 now)
{
    static Uint32 pressed;
    bool swap = option("swapXHold");
    bool stillHeld = held & HidNpadButton_X;
    if (view == Library && onNroSection() && !(*keys & ~HidNpadButton_X)) {
        size_t index = nroSectionIndex((size_t)nroCursor);
        if (index < homebrewCount && (*keys & HidNpadButton_X)) {
            pendingIconTitle = homebrewApps[index].id;
            pressed = now;
            return true;
        }
        if (index < homebrewCount && pendingIconTitle == homebrewApps[index].id) {
            if ((stillHeld && now-pressed >= 650) || (swap && !stillHeld)) {
                pendingIconTitle = 0;
                if (swap && stillHeld) {
                    searchGames(false);
                    nroCursor = 0;
                    return true;
                }
                nroTabAction = true;
                homebrewUninstall = homebrewApps[index];
                if (homebrewIconId == homebrewUninstall.id && homebrewDisplayName[0])
                    snprintf(homebrewUninstall.name,sizeof(homebrewUninstall.name),"%s",homebrewDisplayName);
                menuSelected = 0;
                view = NroActions;
                return true;
            }
            if (!(held & HidNpadButton_X)) {
                pendingIconTitle = 0;
                *keys = HidNpadButton_X;
            }
            return false;
        }
        pendingIconTitle = 0;
        return false;
    }
    if (view != Library || !visibleCount || (*keys & ~HidNpadButton_X)) {
        pendingIconTitle = 0;
        return false;
    }
    u64 current = titles[visible[selected]].id;
    if (*keys & HidNpadButton_X) {
        pendingIconTitle = current;
        pressed = now;
        return true;
    }
    if (!pendingIconTitle || current != pendingIconTitle) {
        pendingIconTitle = 0;
        return false;
    }
    if ((stillHeld && now-pressed >= 650) || (swap && !stillHeld)) {
        pendingIconTitle = 0;
        status[0] = 0;
        if (swap && stillHeld) searchGames(false);
        else if (!tab && librarySection == SectionAll) openLaunchShortcut(&titles[visible[selected]]);
        else openGameOptions();
        return true;
    }
    if (!(held & HidNpadButton_X)) {
        pendingIconTitle = 0;
        *keys = HidNpadButton_X;
    }
    return false;
}

static bool updateSearchHold(u64 *keys, u64 held, Uint32 now)
{
    static Uint32 pressed;
    if (view != Library || (*keys & ~HidNpadButton_Minus)) {
        searchHoldArmed = false;
        return false;
    }
    if (*keys & HidNpadButton_Minus) {
        searchHoldArmed = true;
        pressed = now;
        return true;
    }
    if (!searchHoldArmed) return false;
    if (now-pressed >= 650) {
        searchHoldArmed = false;
        status[0] = 0;
        searchGames(false);
        return true;
    }
    if (!(held & HidNpadButton_Minus)) {
        searchHoldArmed = false;
        *keys = HidNpadButton_Minus;
    }
    return false;
}

static bool homeRecordAbsent(u64 titleId)
{
    NsApplicationRecord records[64];
    for (s32 offset = 0;;) {
        s32 count = 0;
        if (R_FAILED(nsListApplicationRecord(records, 64, offset, &count))) return false;
        for (s32 i = 0; i < count; ++i) {
            if (records[i].application_id == titleId) return false;
        }
        if (count < 64) return true;
        offset += count;
    }
}

static Result deleteHomeRecord(u64 titleId)
{
    // NS Application Manager command 27 removes the registered HOME entry.
    if (hosversionBefore(3, 0, 0))
        return serviceDispatchIn(nsGetServiceSession_ApplicationManagerInterface(), 27, titleId);
    Service manager;
    Result rc = nsGetApplicationManagerInterface(&manager);
    if (R_SUCCEEDED(rc)) {
        rc = serviceDispatchIn(&manager, 27, titleId);
        serviceClose(&manager);
    }
    return rc;
}

static bool deleteNroFile(const char *path)
{
    if (strncmp(path, "sdmc:/", 6) || strstr(path, "/../") || strstr(path, "/./") ||
        strchr(path, '\\') || !nroExtension(path) ||
        !strcasecmp(path, "sdmc:/switch/hbmenu.nro") ||
        !strcasecmp(path, ALBUM_ROOT) || !strcasecmp(path, ALBUM_BACKUP) ||
        !strcasecmp(path, ALBUM_STAGE) ||
        (ownNroPath && !strcasecmp(path, ownNroPath)) ||
        !strcasecmp(path, LAUNCHER_NRO) ||
        !strcasecmp(path, "sdmc:/switch/SwitchFolders/SwitchFolders.nro")) {
        snprintf(status, sizeof(status), "This NRO is protected.");
        return false;
    }
    if (unlink(path)) {
        snprintf(status, sizeof(status), "Could not delete the NRO file.");
        return false;
    }
    return true;
}

static Result uninstallHomeId(u64 id, Result *homeResult)
{
    if (!id || id == ownTitle) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    Result rc = nsInitialize();
    if (R_SUCCEEDED(rc)) {
        rc = nsDeleteApplicationCompletely(id);
        if (R_SUCCEEDED(rc)) {
            *homeResult = deleteHomeRecord(id);
            if (R_FAILED(*homeResult) && homeRecordAbsent(id)) *homeResult = 0;
        }
        nsExit();
    }
    return rc;
}

static void forgetCatalogTitle(size_t index)
{
    invalidateIcon(titles[index].id);
    memmove(&titles[index], &titles[index+1], (titleCount-index-1)*sizeof(*titles));
    --titleCount;
}

static bool saveUninstalledTitles(void)
{
    bool saved = saveCatalog(titles, titleCount);
    rebuild();
    rebuildPicker(0);
    return saved;
}

static bool uninstallTitle(size_t index)
{
    const Title *item = &titles[index];
    Result homeResult = 0;
    if (scanning && !atomic_load(&scanDone)) {
        snprintf(status, sizeof(status), "Wait for database analysis to finish before uninstalling.");
        return false;
    }
    if (item->nroPath[0]) {
        if (!deleteNroFile(item->nroPath)) return false;
    } else {
        Result rc = uninstallHomeId(item->id, &homeResult);
        if (R_FAILED(rc)) {
            snprintf(status, sizeof(status), "Uninstall failed (0x%08X).", rc);
            return false;
        }
    }
    if (scanning) {
        pthread_join(scanner, NULL);
        scanning = false;
        free(scannedTitles);
        scannedTitles = NULL;
        scannedCount = scanCapacity = 0;
    }
    forgetCatalogTitle(index);
    bool saved = saveUninstalledTitles();
    if (R_FAILED(homeResult))
        snprintf(status, sizeof(status), "Software removed, but the HOME icon may remain (0x%08X).", homeResult);
    else
        snprintf(status, sizeof(status), "%s", saved ? "Software removed." :
            "Software removed. Refresh Games List to update the saved catalog.");
    return true;
}

static void openForwarderBrowser(bool icon)
{
    browsingIcons = icon;
    browsingTemplates = !icon && forwarderSpecial;
    const char *path = icon ? ICON_IMAGE_FOLDER : browsingTemplates ?
        "sdmc:/switch/SwitchLauncher/templates" : "sdmc:/switch";
    if (openBrowserDirectory(path) || openBrowserDirectory("sdmc:/")) view = ForwarderBrowser;
}

static void selectForwarderOption(void)
{
    if (forwarderRow != ForwarderInstall && forwarderRow != ForwarderSave) forwarderResult[0] = 0;
    switch (forwarderRow) {
        case ForwarderType:
            lastInstalledForwarder = 0;
            forwarderSpecial = !forwarderSpecial;
            free(forwarderOnlineJpeg);
            forwarderOnlineJpeg = NULL;
            forwarderAuthor[0] = 0;
            forwarderTarget[0] = forwarderName[0] = forwarderDefaultIcon[0] = forwarderIcon[0] = 0;
            updateForwarderPreview();
            break;
        case ForwarderTarget:
            openForwarderBrowser(false);
            break;
        case ForwarderName: {
            char name[sizeof(forwarderName)];
            if (keyboard("Forwarder HOME name", NULL, forwarderName, name, sizeof(name), 48))
                snprintf(forwarderName, sizeof(forwarderName), "%s", name);
            break;
        }
        case ForwarderAuthor: {
            char author[sizeof(forwarderAuthor)];
            if (keyboard("Creator or publisher", NULL, forwarderAuthor, author, sizeof(author), 60))
                snprintf(forwarderAuthor, sizeof(forwarderAuthor), "%s", author);
            break;
        }
        case ForwarderIcon:
            menuSelected = 0;
            view = ForwarderIconOptions;
            break;
        case ForwarderAddress:
            if (!forwarderSpecial) forwarderAddress = addressSequence[forwarderAddress];
            else snprintf(status, sizeof(status), "Special NSPs keep the loader's original address space.");
            break;
        case ForwarderInstall:
            createForwarder(true);
            break;
        case ForwarderSave:
            createForwarder(false);
            break;
    }
}

static void clearOnlineIcon(void)
{
    if (onlinePreview) SDL_DestroyTexture(onlinePreview);
    onlinePreview = NULL;
    free(onlineImage);
    onlineImage = NULL;
}

static void *runOnlineTask(void *unused)
{
    (void)unused;
    onlineError[0] = 0;
    if (onlineDownload)
        onlineOk = web_image(&onlinePage.hits[onlineSelected], &onlineImage, &onlineImageSize, onlineError);
    else
        onlineOk = web_search(onlineProvider, onlineKey, onlineQuery, onlineRequestOffset, &onlineIncoming, onlineError);
    atomic_store(&onlineDone, true);
    return NULL;
}

static void startOnlineTask(bool download, int offset)
{
    onlineDownload = download;
    onlineRequestOffset = offset;
    atomic_store(&onlineDone, false);
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        if (!pthread_attr_setstacksize(&attributes, 0x20000))
            onlineBusy = pthread_create(&onlineThread, &attributes, runOnlineTask, NULL) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!onlineBusy) snprintf(onlineError, sizeof(onlineError), "Could not start the online request.");
}

static bool finishOnlineTask(void)
{
    if (!onlineBusy || !atomic_load(&onlineDone)) return false;
    pthread_join(onlineThread, NULL);
    onlineBusy = false;
    if (!onlineOk) return true;
    if (!onlineDownload) {
        onlinePage = onlineIncoming;
        onlineOffset = onlineRequestOffset;
        onlineSelected = 0;
        if (!onlinePage.count) snprintf(onlineError, sizeof(onlineError), "No results. Press X to try another search.");
        return true;
    }
    size_t size = 0;
    unsigned char *square = makeForwarderJpeg(onlineImage, (int)onlineImageSize, &size);
    clearOnlineIcon();
    onlineImage = square;
    onlineImageSize = size;
    if (square) onlinePreview = decodeIcon(square, (int)size);
    if (!onlinePreview) {
        clearOnlineIcon();
        snprintf(onlineError, sizeof(onlineError), "Choose another result. This image could not be opened.");
    }
    return true;
}

static bool validOnlineKey(const char *key)
{
    return *key && strlen(key) < KEY_SIZE-1 &&
        key[strspn(key, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")] == 0;
}

static void openOnlineIcons(void)
{
    if (!onlineSocket) onlineSocket = R_SUCCEEDED(socketInitializeDefault());
    if (onlineSocket && !onlineReady) onlineReady = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    if (!onlineReady) {
        snprintf(status, sizeof(status), "Could not initialize the network.");
        return;
    }
    FILE *file = fopen(ONLINE_KEY, "r");
    char key[KEY_SIZE];
    if (file) {
        if (fgets(key, sizeof(key), file)) {
            key[strcspn(key, "\r\n")] = 0;
            if (validOnlineKey(key)) snprintf(onlineKey, sizeof(onlineKey), "%s", key);
        }
        fclose(file);
    }
    onlineOrigin = view;
    snprintf(onlineQuery, sizeof(onlineQuery), "%s", view == IconOptions ? iconActionTitle()->name : view == NroIconSource ? iconToolName : view == IconTools ? "" : forwarderName);
    onlinePage.count = onlinePage.next = onlineOffset = onlineSelected = 0;
    onlineError[0] = 0;
    view = OnlineIcons;
}

static void onlineInput(u64 keys)
{
    if (onlineBusy) return;
    if (keys & HidNpadButton_B) {
        if (onlinePreview) clearOnlineIcon();
        else view = onlineOrigin;
    } else if (onlinePreview) {
        if ((keys & HidNpadButton_Y) || (onlineOrigin == IconTools && (keys & HidNpadButton_A))) {
            exportIcon(onlinePage.hits[onlineSelected].title,onlineImage,(int)onlineImageSize);
            return;
        }
        if (!(keys & HidNpadButton_A)) return;
        if (onlineOrigin == IconOptions) {
            u64 id = iconActionTitle()->id;
            if (!storeCustomIcon(id, onlineImage, onlineImageSize)) {
                snprintf(status, sizeof(status), "Could not save the icon to the SD card.");
                return;
            }
            invalidateIcon(id);
        } else if (onlineOrigin == NroIconSource) {
            clearIconReplacement();
            iconReplacement = onlineImage;
            iconReplacementSize = onlineImageSize;
            onlineImage = NULL;
            clearOnlineIcon();
            confirmIconReplacement();
            return;
        } else {
            unsigned char *copy = malloc(onlineImageSize);
            if (!copy) {
                snprintf(status, sizeof(status), "Could not load the forwarder icon.");
                return;
            }
            memcpy(copy, onlineImage, onlineImageSize);
            free(forwarderOnlineJpeg);
            clearForwarderPreview();
            forwarderOnlineJpeg = copy;
            forwarderOnlineSize = onlineImageSize;
            forwarderJpeg = onlineImage;
            forwarderJpegSize = onlineImageSize;
            forwarderPreview = onlinePreview;
            onlineImage = NULL;
            onlinePreview = NULL;
            forwarderIcon[0] = 0;
        }
        clearOnlineIcon();
        view = onlineOrigin;
        snprintf(status, sizeof(status), "Online icon selected.");
    } else if (keys & HidNpadButton_ZR) {
        onlineProvider = (onlineProvider+1)%3;
        onlinePage.count = onlinePage.next = onlineOffset = onlineSelected = 0;
        onlineError[0] = 0;
    } else if ((keys & HidNpadButton_Y) && onlineProvider == GOOGLE) {
        char key[KEY_SIZE];
        if (keyboard("Google Images API key", "Get your key at serper.dev", NULL, key, sizeof(key), KEY_SIZE-2)) {
            if (!validOnlineKey(key)) {
                snprintf(onlineError, sizeof(onlineError), "Invalid Serper API key.");
                return;
            }
            snprintf(onlineKey, sizeof(onlineKey), "%s", key);
            mkdir("sdmc:/switch/IconCropNX", 0777);
            FILE *file = fopen(ONLINE_KEY, "w");
            bool saved = false;
            if (file) {
                saved = fprintf(file, "%s\n", key) > 0;
                if (fclose(file)) saved = false;
            }
            snprintf(onlineError, sizeof(onlineError), "%s", saved ? "Serper key saved." : "Serper key available for this session.");
        }
    } else if (keys & HidNpadButton_X) {
        if (onlineProvider == GOOGLE && !onlineKey[0]) {
            snprintf(onlineError, sizeof(onlineError), "Press Y to set a Serper API key.");
            return;
        }
        char query[sizeof(onlineQuery)];
        if (keyboard("Search for an icon", NULL, onlineQuery, query, sizeof(query), 120) && query[0]) {
            snprintf(onlineQuery, sizeof(onlineQuery), "%s", query);
            onlinePage.count = onlinePage.next = onlineOffset = onlineSelected = 0;
            startOnlineTask(false, 0);
        }
    } else if ((keys & HidNpadButton_L) && onlineOffset > 0) {
        startOnlineTask(false, onlineOffset >= PAGE_LIMIT ? onlineOffset-PAGE_LIMIT : 0);
    } else if ((keys & HidNpadButton_R) && onlinePage.next > onlineOffset) {
        startOnlineTask(false, onlinePage.next);
    } else if (onlinePage.count) {
        if (keys & HidNpadButton_A) startOnlineTask(true, 0);
        else if (keys & HidNpadButton_AnyUp) onlineSelected = (onlineSelected+onlinePage.count-1)%onlinePage.count;
        else if (keys & HidNpadButton_AnyDown) onlineSelected = (onlineSelected+1)%onlinePage.count;
    }
}

static bool pathWithin(const char *path, const char *folder)
{
    size_t length = strlen(folder);
    return !strncasecmp(path, folder, length) && (path[length] == '/' || !path[length]);
}

static bool canDeleteHomebrewFolder(const char *path)
{
    if (strncasecmp(path, "sdmc:/switch/", 13) || !path[13] || strstr(path, "/../") ||
        strstr(path, "/./") || strstr(path, "//") || strchr(path, '\\') ||
        pathWithin(path, "sdmc:/switch/SwitchLauncher") ||
        pathWithin(path, "sdmc:/switch/SwitchFolders") ||
        (ownNroPath && pathWithin(ownNroPath, path))) return false;
    const char *leaf = strrchr(path, '/')+1;
    if (!strcmp(leaf, ".") || !strcmp(leaf, "..")) return false;
    DIR *directory = opendir(path);
    if (!directory) return false;
    bool found = false;
    struct dirent *entry;
    while (!found && (entry = readdir(directory))) {
        char file[NRO_PATH_SIZE], magic[4];
        if (!nroExtension(entry->d_name) || !joinBrowserPath(file, path, entry->d_name)) continue;
        FILE *nro = fopen(file, "rb");
        if (nro) {
            found = !fseek(nro, 16, SEEK_SET) && fread(magic, 1, sizeof(magic), nro) == sizeof(magic) &&
                !memcmp(magic, "NRO0", sizeof(magic));
            fclose(nro);
        }
    }
    closedir(directory);
    return found;
}

static bool indexHomebrewDirectory(FsFileSystem *fs, const char *path, int depth)
{
    FsDir dir;
    Result rc = fsFsOpenDirectory(fs, path+5, FsDirOpenMode_ReadFiles |
        FsDirOpenMode_NoFileSize | (depth ? FsDirOpenMode_ReadDirs : 0), &dir);
    if (R_FAILED(rc)) return R_MODULE(rc) == 2 && R_DESCRIPTION(rc) == 1;
    FsDirectoryEntry *entries = malloc(32*sizeof(*entries));
    bool ok = entries != NULL;
    s64 count;
    while (ok && !atomic_load(&homebrewCancel)) {
        rc = fsDirRead(&dir, &count, 32, entries);
        if (R_FAILED(rc)) {
            ok = false;
            break;
        }
        if (!count) break;
        for (s64 i = 0; i < count && ok && !atomic_load(&homebrewCancel); ++i) {
            const FsDirectoryEntry *entry = &entries[i];
            if (entry->name[0] == '.') continue;
            char child[NRO_PATH_SIZE];
            if (!joinBrowserPath(child, path, entry->name)) continue;
            if (entry->type == FsDirEntryType_Dir) {
                if (depth) ok = indexHomebrewDirectory(fs, child, depth-1);
                continue;
            }
            if (!nroExtension(entry->name) ||
                !strcasecmp(child, "sdmc:/switch/SwitchLauncher/SwitchLauncher.nro") ||
                !strcasecmp(child, "sdmc:/switch/SwitchFolders/SwitchFolders.nro") ||
                (ownNroPath && !strcasecmp(child, ownNroPath))) continue;
            if (homebrewIncomingCount == homebrewIncomingCapacity) {
                size_t capacity = homebrewIncomingCapacity ? homebrewIncomingCapacity*2 : 32;
                Title *updated = realloc(homebrewIncoming, capacity*sizeof(*updated));
                if (!updated) {
                    ok = false;
                    break;
                }
                homebrewIncoming = updated;
                homebrewIncomingCapacity = capacity;
            }
            Title *app = &homebrewIncoming[homebrewIncomingCount++];
            *app = (Title){.id = nroId(child)};
            snprintf(app->nroPath, sizeof(app->nroPath), "%s", child);
            snprintf(app->name, sizeof(app->name), "%.*s", (int)strlen(entry->name)-4, entry->name);
        }
    }
    free(entries);
    fsDirClose(&dir);
    return ok;
}

static unsigned char *readGridArtwork(const Title *app, int *bytes, bool catalog)
{
    char path[128];
    customIconPath(app->id,path,"img");
    unsigned char *art = readIconBytes(path,CUSTOM_ICON_LIMIT,bytes);
    if (!art) {
        customIconPath(app->id,path,"bak");
        art = readIconBytes(path,CUSTOM_ICON_LIMIT,bytes);
    }
    if (!art && catalog) {
        iconPath(app->id,path,sizeof(path));
        art = readIconBytes(path,0x20000,bytes);
    }
    return art;
}

static bool nativeGridVisible(void)
{
    return (view == Library && !onNroSection()) || view == Picker ||
        view == Reorder || view == ReorderApps;
}

static const Title *nativeGridTitle(size_t slot)
{
    if (!nativeGridVisible()) return NULL;
    bool acquiring = view == Picker;
    size_t count = acquiring ? pickerCount : visibleCount;
    size_t cursor = acquiring ? (size_t)pickerSelected : (size_t)selected;
    size_t page = (size_t)gridPage();
    size_t row = cursor/page*page+slot;
    if (slot >= page || row >= count) return NULL;
    return &titles[acquiring ? picker[row] : visible[row]];
}

static void *runHomebrewTask(void *unused)
{
    (void)unused;
    if (homebrewPreviewTask) {
        int bytes = 0;
        unsigned char *art = homebrewPreviewSlot >= 0 ?
            readGridArtwork(&homebrewPreviewApp,&bytes,nativeGridPreview) : NULL;
        if (homebrewPreviewApp.nroPath[0] && (!nativeGridPreview || !art)) {
            char path[NRO_PATH_SIZE];
            snprintf(path,sizeof(path),"%s",homebrewPreviewApp.nroPath);
            const char *file = strrchr(path,'/')+1;
            struct stat info;
            size_t embeddedBytes = 0;
            if (strlen(file) >= 4 && !stat(path,&info) && S_ISREG(info.st_mode)) {
                readNroMetadata(path,file,strlen(file)-4,(u64)info.st_size,NULL,&homebrewPreviewApp,
                    art ? NULL : &art,art ? NULL : &embeddedBytes,NULL,0,false);
                if (embeddedBytes) bytes = (int)embeddedBytes;
            }
        }
        homebrewPreviewPixels = art ? decodeIconPixels(art,bytes) : (IconPixels){0};
        free(art);
    } else {
        FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
        homebrewIncomingFailed = !fs || !indexHomebrewDirectory(fs, "sdmc:/switch", homebrewQuickScan ? 1 : 3);
        if (homebrewIncomingCount > 1)
            qsort(homebrewIncoming, homebrewIncomingCount, sizeof(*homebrewIncoming), compareTitles);
    }
    atomic_store(&homebrewDone, true);
    return NULL;
}

static bool startHomebrewTask(bool preview)
{
    if (homebrewLoading) return false;
    homebrewPreviewTask = preview;
    previewRevision = iconRevision;
    atomic_store(&homebrewCancel, false);
    atomic_store(&homebrewDone, false);
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        if (!pthread_attr_setstacksize(&attributes, 0x20000))
            homebrewLoading = pthread_create(&homebrewWorker, &attributes, runHomebrewTask, NULL) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!preview && !homebrewLoading) homebrewQuickScan = false;
    return homebrewLoading;
}

static bool updateHomebrew(Uint32 now)
{
    bool changed = homebrewLoading && atomic_load(&homebrewDone) && view != HomebrewFolder;
    if (changed) {
        pthread_join(homebrewWorker, NULL);
        homebrewLoading = false;
        if (homebrewPreviewTask) {
            if (nativeGridPreview) {
                const Title *item = nativeGridTitle((size_t)homebrewPreviewSlot);
                if (item && item->id == homebrewPreviewId && previewRevision == iconRevision) {
                    TileIcon *icon = &icons[homebrewPreviewSlot];
                    if (icon->texture) SDL_DestroyTexture(icon->texture);
                    *icon = (TileIcon){.loaded=true,.titleId=item->id,
                        .texture=uploadIconPixels(&homebrewPreviewPixels)};
                }
            } else if (previewRevision == iconRevision) {
                size_t focus = view == HomebrewList ? homebrewSelected :
                    view == Library && onNroSection() ? nroSectionIndex((size_t)nroCursor) : homebrewCount;
                if (homebrewPreviewSlot >= 0 && view == Library && onNroSection()) {
                    size_t pageSize = (size_t)gridPage();
                    size_t row = (size_t)nroCursor/pageSize*pageSize+(size_t)homebrewPreviewSlot;
                    size_t index = nroSectionIndex(row);
                    if ((size_t)homebrewPreviewSlot < pageSize && index < homebrewCount &&
                        homebrewApps[index].id == homebrewPreviewId) {
                        TileIcon *icon = &icons[homebrewPreviewSlot];
                        if (icon->texture) SDL_DestroyTexture(icon->texture);
                        *icon = (TileIcon){.loaded=true,.titleId=homebrewPreviewId,
                            .texture=uploadIconPixels(&homebrewPreviewPixels)};
                    }
                }
                if (focus < homebrewCount && homebrewApps[focus].id == homebrewPreviewId) {
                    if (homebrewIcon) SDL_DestroyTexture(homebrewIcon);
                    homebrewPreviewIsGrid = view != HomebrewList;
                    homebrewIcon = homebrewPreviewIsGrid ? NULL : uploadIconPixels(&homebrewPreviewPixels);
                    homebrewIconId = homebrewPreviewId;
                    snprintf(homebrewDisplayName,sizeof(homebrewDisplayName),"%s",homebrewPreviewApp.name);
                }
            }
            freeIconPixels(&homebrewPreviewPixels);
        } else {
            homebrewScanFailed = homebrewIncomingFailed;
            if (manualHomebrewRefresh && !homebrewRefreshRequested) {
                manualHomebrewRefresh = false;
                if (!scanning) {
                    atomic_store(&scanPercent,0);
                    snprintf(databaseStatus,sizeof(databaseStatus),"%s",homebrewScanFailed ?
                        "Could not refresh homebrews." : "Homebrew list refreshed.");
                    scanNoticeAt = now;
                }
            }
            homebrewDeepScanPending = homebrewQuickScan && !homebrewScanFailed;
            homebrewQuickScan = false;
            size_t currentIndex = nroSectionIndex((size_t)nroCursor);
            u64 currentId = currentIndex < homebrewCount ? homebrewApps[currentIndex].id : 0;
            u64 selectedId = homebrewCount ? homebrewApps[homebrewSelected].id : 0;
            if (!homebrewScanFailed || !homebrewCount) {
                free(homebrewApps);
                homebrewApps = homebrewIncoming;
                homebrewCount = homebrewIncomingCount;
                homebrewIncoming = NULL;
                homebrewSelected = 0;
                for (size_t i = 0; selectedId && i < homebrewCount; ++i)
                    if (homebrewApps[i].id == selectedId) {
                        homebrewSelected = i;
                        break;
                    }
                nroCursor = 0;
                int row = 0;
                for (size_t i = 0; currentId && i < homebrewCount; ++i) {
                    if (librarySearch[0] && !matchesSearch(homebrewApps[i].name, librarySearch)) continue;
                    if (homebrewApps[i].id == currentId) {
                        nroCursor = row;
                        break;
                    }
                    ++row;
                }
                homebrewIconId = 0;
            }
            free(homebrewIncoming);
            homebrewIncoming = NULL;
            homebrewIncomingCount = homebrewIncomingCapacity = 0;
        }
    }
    if (!homebrewLoading && homebrewRefreshRequested) {
        homebrewRefreshRequested = false;
        homebrewDeepScanPending = false;
        if (!startHomebrewTask(false)) {
            homebrewScanFailed = true;
            if (manualHomebrewRefresh) {
                manualHomebrewRefresh = false;
                if (!scanning) {
                    atomic_store(&scanPercent,0);
                    snprintf(databaseStatus,sizeof(databaseStatus),"Could not start the homebrew scan.");
                    scanNoticeAt = now;
                }
            }
            return true;
        }
    }
    if (!homebrewInitialized && !analysisInProgress()) {
        homebrewInitialized = true;
        homebrewQuickScan = true;
        homebrewScanFailed = !startHomebrewTask(false);
        return changed || homebrewScanFailed;
    }
    if (homebrewLoading || now-homebrewFocusTime < 50) return changed;
    if (view == HomebrewList && homebrewSelected < homebrewCount &&
        (homebrewPreviewIsGrid || homebrewApps[homebrewSelected].id != homebrewIconId)) {
        homebrewPreviewApp = homebrewApps[homebrewSelected];
        homebrewPreviewId = homebrewPreviewApp.id;
        homebrewPreviewSlot = -1;
        nativeGridPreview = false;
        if (!startHomebrewTask(true)) {
            homebrewPreviewIsGrid = false;
            if (homebrewIcon) SDL_DestroyTexture(homebrewIcon);
            homebrewIcon = NULL;
            homebrewDisplayName[0] = 0;
            homebrewIconId = homebrewPreviewId;
        }
    } else if (view == Library && onNroSection()) {
        size_t pageSize = (size_t)gridPage();
        size_t first = (size_t)nroCursor/pageSize*pageSize;
        size_t focusSlot = (size_t)nroCursor%pageSize;
        for (size_t step = 0; step < pageSize; ++step) {
            size_t slot = (focusSlot+step)%pageSize;
            size_t index = nroSectionIndex(first+slot);
            if (index >= homebrewCount) continue;
            u64 id = homebrewApps[index].id;
            if (icons[slot].loaded && icons[slot].titleId == id && (step || homebrewIconId == id)) continue;
            homebrewPreviewApp = homebrewApps[index];
            homebrewPreviewId = id;
            homebrewPreviewSlot = (int)slot;
            nativeGridPreview = false;
            startHomebrewTask(true);
            return changed;
        }
    } else if (nativeGridVisible() && now-tabScrollStart >= 35) {
        size_t pageSize = (size_t)gridPage();
        size_t focus = (size_t)(view == Picker ? pickerSelected : selected)%pageSize;
        for (size_t offset = 0; offset < pageSize; ++offset) {
            size_t slot = (focus+offset)%pageSize;
            const Title *item = nativeGridTitle(slot);
            if (!item || (icons[slot].loaded && icons[slot].titleId == item->id)) continue;
            homebrewPreviewApp = *item;
            homebrewPreviewId = item->id;
            homebrewPreviewSlot = (int)slot;
            nativeGridPreview = true;
            startHomebrewTask(true);
            return changed;
        }
    }
    if (homebrewDeepScanPending && !homebrewLoading && !analysisInProgress() &&
        ((view == Library && onNroSection()) || view == HomebrewList) && now-homebrewFocusTime >= 500) {
        homebrewDeepScanPending = false;
        startHomebrewTask(false);
    }
    return changed;
}

static void forgetHomebrewEntry(void)
{
    const char *path = homebrewUninstall.nroPath;
    for (size_t i = 0; i < homebrewCount; ++i) {
        if (strcasecmp(homebrewApps[i].nroPath, path)) continue;
        memmove(homebrewApps+i, homebrewApps+i+1, (homebrewCount-i-1)*sizeof(*homebrewApps));
        --homebrewCount;
        break;
    }
    if (homebrewSelected >= homebrewCount)
        homebrewSelected = homebrewCount ? homebrewCount-1 : 0;
    if (homebrewIconId == homebrewUninstall.id) {
        if (homebrewIcon) SDL_DestroyTexture(homebrewIcon);
        homebrewIcon = NULL;
        homebrewIconId = 0;
    }
    storageSpaceStale = true;
}

static bool uninstallHomebrew(void)
{
    if (homebrewLoading) {
        snprintf(status, sizeof(status), "Wait for the current SD check to finish.");
        return false;
    }
    const char *path = homebrewUninstall.nroPath;
    if (strncmp(path, "sdmc:/switch/", 13)) {
        snprintf(status, sizeof(status), "Choose an NRO under /switch.");
        return false;
    }
    size_t index = 0;
    while (index < titleCount && strcasecmp(titles[index].nroPath, path)) ++index;
    if (index < titleCount) {
        if (!uninstallTitle(index)) return false;
    } else {
        if (!deleteNroFile(path)) return false;
        snprintf(status, sizeof(status), "Homebrew NRO deleted.");
    }
    forgetHomebrewEntry();
    return true;
}

static bool dedicatedHomebrewFolder(const char *path, const char *folder)
{
    if (!canDeleteHomebrewFolder(folder)) return false;
    struct stat info;
    if (stat(path,&info) || !S_ISREG(info.st_mode)) return false;
    for (size_t i = 0; i < homebrewCount; ++i)
        if (strcasecmp(homebrewApps[i].nroPath,path) &&
            pathWithin(homebrewApps[i].nroPath,folder)) return false;
    for (size_t i = 0; i < titleCount; ++i)
        if (titles[i].nroPath[0] && strcasecmp(titles[i].nroPath,path) &&
            pathWithin(titles[i].nroPath,folder)) return false;
    DIR *dir = opendir(folder);
    if (!dir) return false;
    const char *selectedFile = strrchr(path,'/')+1;
    bool dedicated = true;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (nroExtension(entry->d_name) && strcasecmp(entry->d_name,selectedFile)) {
            dedicated = false;
            break;
        }
    }
    closedir(dir);
    return dedicated;
}

static bool resolveForwarderUninstallFolder(u64 id)
{
    char key[17], raw[NRO_PATH_SIZE], target[NRO_PATH_SIZE], folder[NRO_PATH_SIZE];
    titleKey(id,key);
    const char *path = json_string_value(json_object_get(json_object_get(library,"forwarderPaths"),key));
    for (size_t i = 0; !path && i < homebrewCount; ++i)
        if (forwarderTitleId(homebrewApps[i].nroPath) == id) path = homebrewApps[i].nroPath;
    if (!path && readInstalledForwarderTarget(id,raw,sizeof(raw))) path = raw;
    if (!path) return false;
    while (*path == ' ' || *path == '"') ++path;
    size_t length = strcspn(path,"\"\r\n");
    int written = snprintf(target,sizeof(target),"%s%.*s",*path == '/' ? "sdmc:" : "",(int)length,path);
    if (written < 0 || written >= (int)sizeof(target) || strncasecmp(target,"sdmc:/switch/",13) ||
        !nroExtension(target)) return false;
    snprintf(folder,sizeof(folder),"%s",target);
    if (!sdParent(folder) || !dedicatedHomebrewFolder(target,folder)) return false;
    snprintf(uninstallFolder,sizeof(uninstallFolder),"%s",folder);
    snprintf(uninstallAutoTarget,sizeof(uninstallAutoTarget),"%s",target);
    return true;
}

static void prepareHomebrewCleanup(void)
{
    snprintf(homebrewDataFolder,sizeof(homebrewDataFolder),"%s",homebrewUninstall.nroPath);
    *strrchr(homebrewDataFolder,'/') = 0;
    if (!dedicatedHomebrewFolder(homebrewUninstall.nroPath,homebrewDataFolder)) {
        snprintf(status,sizeof(status),"Full removal requires a dedicated app folder under /switch.");
        return;
    }
    homebrewForwarder = 0;
    homebrewFull = true;
    if (nroTabAction) return;
    u64 id = forwarderTitleId(homebrewUninstall.nroPath);
    size_t index = catalogTitleIndex(id);
    if (index < titleCount && !titles[index].nroPath[0]) homebrewForwarder = id;
    else if (R_SUCCEEDED(nsInitialize())) {
        if (!homeRecordAbsent(id)) homebrewForwarder = id;
        nsExit();
    }
    homebrewFull = true;
}

static bool uninstallHomebrewFull(void)
{
    if (homebrewLoading || scanning) {
        snprintf(status,sizeof(status),"Wait for the current SD or database check to finish.");
        return false;
    }
    FsFileSystem *fs = fsdevGetDeviceFileSystem("sdmc");
    if (!fs || !dedicatedHomebrewFolder(homebrewUninstall.nroPath,homebrewDataFolder)) {
        snprintf(status,sizeof(status),"The app folder changed, is shared, or is unavailable.");
        return false;
    }
    Result homeResult = 0;
    bool catalogChanged = false;
    bool removedForwarder = homebrewForwarder != 0;
    if (homebrewForwarder) {
        Result rc = uninstallHomeId(homebrewForwarder,&homeResult);
        if (R_FAILED(rc)) {
            snprintf(status,sizeof(status),"Forwarder uninstall failed (0x%08X). Folder kept.",rc);
            return false;
        }
        size_t index = catalogTitleIndex(homebrewForwarder);
        if (index < titleCount) {
            forgetCatalogTitle(index);
            catalogChanged = true;
        }
        homebrewForwarder = 0;
    }
    Result rc = fsFsDeleteDirectoryRecursively(fs,homebrewDataFolder+5);
    bool folderDeleted = R_SUCCEEDED(rc);
    bool nroGone = folderDeleted || (access(homebrewUninstall.nroPath,F_OK) != 0 && errno == ENOENT);
    if (nroGone) {
        size_t index = catalogTitleIndex(homebrewUninstall.id);
        if (index < titleCount) {
            forgetCatalogTitle(index);
            catalogChanged = true;
        }
        forgetHomebrewEntry();
    }
    bool saved = !catalogChanged || saveUninstalledTitles();
    if (!folderDeleted) {
        snprintf(status,sizeof(status),"Folder removal failed or was incomplete (0x%08X).",rc);
        return nroGone;
    }
    if (R_FAILED(homeResult))
        snprintf(status,sizeof(status),"App folder removed. The HOME icon may remain (0x%08X).",homeResult);
    else if (!saved)
        snprintf(status,sizeof(status),"App folder removed. Refresh Games List to update the cache.");
    else snprintf(status,sizeof(status),"%s",removedForwarder ?
        "HOME forwarder and app folder removed." : "Homebrew folder removed.");
    return true;
}

static void clearSdPreview(void)
{
    pdfClose();
    if (videoIsOpen()) {
        videoClose();
        audioResumeDevice();
    }
    if (sdPreviewImage) SDL_DestroyTexture(sdPreviewImage);
    sdPreviewImage = NULL;
    sdPreviewZoom = 0;
    sdPreviewPanX = sdPreviewPanY = 0;
    sdPreviewOpen = false;
    sdPreviewMedia = SdMediaNone;
}

static bool setSdPane(SdPane *pane, const char *path, const char *focus)
{
    SdEntry *items = NULL;
    size_t count = 0;
    if (!sdReadFolder(path,&items,&count)) {
        snprintf(status,sizeof(status),"Could not open this SD card folder.");
        return false;
    }
    SdSort order = sdDisplayOrder();
    if (order != SdSortAZ) sdSortEntries(items,count,order);
    free(pane->items);
    pane->items = items;
    pane->count = count;
    pane->selection = 0;
    if (path != pane->path) snprintf(pane->path,sizeof(pane->path),"%s",path);
    for (size_t i = 0; focus && i < count; ++i)
        if (!strcasecmp(items[i].name,focus)) {
            pane->selection = i;
            break;
        }
    return true;
}

static void clearSdClipboard(void)
{
    free(sdClipboardItems);
    sdClipboardItems = NULL;
    sdClipboardCount = 0;
    sdClipboard[0] = 0;
}

static void clearSdDeleteSelection(void)
{
    free(sdDeleteItems);
    sdDeleteItems = NULL;
    sdDeleteCount = 0;
}

static void closeSdManager(void)
{
    clearSdPreview();
    clearSdClipboard();
    clearSdDeleteSelection();
    for (int i = 0; i < 2; ++i) {
        free(sdPanes[i].items);
        sdPanes[i] = (SdPane){0};
    }
    sdBrowserMenu = sdActionsOpen = sdDeleteConfirm = sdPropertiesOpen = sdReplaceConfirm = sdFavoritesOpen = false;
    sdFavoritesFromOptions = false;
    sdReceiversOpen = sdSendConfirm = forwarderFromSd = false;
    sdDiscovering = false;
    view = sdReceivePicker ? LanSettings : Options;
    menuSelected = sdReceivePicker ? LanReceiveFolder : optionsRow(sdSendMode ? OptionSendFiles : OptionSdManager);
    sdSendMode = sdReceivePicker = false;
    sdMarkedCount = 0;
}

static void openSdManager(bool send)
{
    sdActive = sdMode = 0;
    clearSdClipboard();
    if (setSdPane(&sdPanes[0],"sdmc:/",NULL)) {
        sdSendMode = send;
        sdMarkedCount = 0;
        view = SdManager;
        if (send && !lanReceiving) enableLanReceiving();
    }
}

static void cycleSdMode(void)
{
    int next = (sdMode+1)%SdModeCount;
    if (next != SdSingle) {
        const char *path = next == SdMirror ? sdPanes[sdActive].path : "sdmc:/";
        if (!setSdPane(&sdPanes[1],path,NULL)) return;
    } else sdActive = 0;
    sdMode = next;
}

static bool sdProtectedPath(const char *path)
{
    char running[SD_PATH_SIZE];
    if (!ownNroPath || !*ownNroPath) return false;
    int size = ownNroPath[0] == '/' ? snprintf(running,sizeof(running),"sdmc:%s",ownNroPath) :
        snprintf(running,sizeof(running),"%s",ownNroPath);
    return size > 0 && size < (int)sizeof(running) && sdContains(path,running);
}

static void refreshSdPanes(const char *source, const char *destination)
{
    for (int i = 0; i < (sdMode == SdSingle ? 1 : 2); ++i) {
        SdPane *pane = &sdPanes[i];
        char selectedName[SD_ENTRY_NAME], path[SD_PATH_SIZE];
        selectedName[0] = 0;
        if (pane->count) snprintf(selectedName,sizeof(selectedName),"%s",pane->items[pane->selection].name);
        if (source && sdContains(source,pane->path)) {
            int length = snprintf(path,sizeof(path),"%s%s",destination,pane->path+strlen(source));
            if (length < 0 || length >= (int)sizeof(path)) snprintf(path,sizeof(path),"sdmc:/");
        } else memcpy(path,pane->path,sizeof(path));
        if (!setSdPane(pane,path,selectedName)) setSdPane(pane,"sdmc:/",NULL);
    }
}

static bool textPreviewExtension(const char *name)
{
    const char *ext = strrchr(name,'.');
    static const char *textExtensions[] = {".txt",".ini",".json",".cfg",".log",".md",".xml",".csv",".yaml",".yml"};
    if (!ext) return false;
    for (size_t i = 0; i < sizeof(textExtensions)/sizeof(*textExtensions); ++i)
        if (!strcasecmp(ext,textExtensions[i])) return true;
    return false;
}

static bool openSdItem(SdPane *pane)
{
    if (!pane->count) return false;
    const SdEntry *entry = &pane->items[pane->selection];
    char path[SD_PATH_SIZE];
    if (!sdJoin(path,pane->path,entry->name)) {
        snprintf(status,sizeof(status),"This path is too long.");
        return false;
    }
    if (entry->directory) {
        setSdPane(pane,path,NULL);
        return false;
    }
    if (nspExtension(entry->name)) {
        snprintf(nspInstallPath,sizeof(nspInstallPath),"%s",path);
        nspFromSd = true;
        nspBrowserNeedsRestore = false;
        view = ConfirmNsp;
        return false;
    }
    if (nroExtension(entry->name)) {
        if (!envHasNextLoad()) snprintf(status,sizeof(status),"NRO launch is unavailable in this session.");
        else if (!validInstallerNro(path)) snprintf(status,sizeof(status),"This is not a readable Switch NRO.");
        else {
            char args[SD_PATH_SIZE+3];
            snprintf(args,sizeof(args),"\"%s\"",path);
            Result rc = envSetNextLoad(path,args);
            if (R_SUCCEEDED(rc)) return true;
            snprintf(status,sizeof(status),"Could not open the NRO (0x%08X).",rc);
        }
        return false;
    }
    sdPreviewTop = 0;
    sdPreviewData[0] = 0;
    sdPreviewSize = entry->size;
    snprintf(sdPreviewName,sizeof(sdPreviewName),"%s",entry->name);
    sdTextEditable = false;
    sdPreviewMedia = sdMediaType(entry);
    if (sdPreviewMedia == SdMediaPhoto) {
        const char *extension = strrchr(entry->name,'.');
        if (extension && (!strcasecmp(extension,".jpg") || !strcasecmp(extension,".jpeg") || !strcasecmp(extension,".jpe")))
            sdPreviewImage = decodeJpegPreview(path);
        if (!sdPreviewImage) {
            int bytes = 0;
            unsigned char *image = readIconBytes(path,16*1024*1024,&bytes);
            if (image) sdPreviewImage = decodePreview(image,bytes);
            free(image);
        }
        snprintf(status,sizeof(status),"%s",sdPreviewImage ? "" : "Could not decode this image.");
    } else if (sdPreviewMedia == SdMediaPdf) {
        sdPdfPage = sdPreviewZoom = 0;
        sdPreviewPanX = sdPreviewPanY = 0;
        PdfOpenResult result = pdfOpen(path,status,sizeof(status));
        if (result == PdfOpenPassword) {
            SwkbdConfig keyboard;
            if (R_SUCCEEDED(swkbdCreate(&keyboard,0))) {
                char password[256] = "";
                swkbdConfigMakePresetPassword(&keyboard);
                swkbdConfigSetHeaderText(&keyboard,"PDF password");
                swkbdConfigSetStringLenMax(&keyboard,sizeof(password)-1);
                audioUpdate(false);
                bool entered = R_SUCCEEDED(swkbdShow(&keyboard,password,sizeof(password)));
                swkbdClose(&keyboard);
                if (entered && pdfUnlock(password,status,sizeof(status))) result = PdfOpenReady;
                else if (!entered) snprintf(status,sizeof(status),"PDF password required.");
                memset(password,0,sizeof(password));
            } else snprintf(status,sizeof(status),"PDF password required.");
        }
        if (result == PdfOpenReady) sdPreviewImage = pdfRenderPage(sdPdfPage,status,sizeof(status));
    } else if (textPreviewExtension(entry->name)) {
        FILE *file = fopen(path,"rb");
        if (file) {
            size_t bytes = fread(sdPreviewData,1,sizeof(sdPreviewData)-1,file);
            bool complete = fgetc(file) == EOF && !ferror(file);
            fclose(file);
            sdTextEditable = complete && !memchr(sdPreviewData,0,bytes);
            sdTextLine = 0;
            sdTextBytes = bytes;
            memcpy(sdTextOriginal,sdPreviewData,bytes);
            sdTextOriginal[bytes] = 0;
            snprintf(sdTextPath,sizeof(sdTextPath),"%s",path);
            size_t kept = 0;
            for (size_t i = 0; i < bytes; ++i) {
                unsigned char byte = sdPreviewData[i];
                if (byte == '\r') continue;
                sdPreviewData[kept++] = (byte >= ' ' || byte == '\n') ? byte : ' ';
            }
            sdPreviewData[kept] = 0;
        }
    }
    sdPreviewOpen = true;
    return false;
}

static bool confirmSdConflict(const char *destination, bool directory)
{
    struct stat info;
    if (stat(destination,&info)) {
        if (errno == ENOENT) return false;
        snprintf(status,sizeof(status),"Could not check the destination.");
    } else if (directory || !S_ISREG(info.st_mode)) {
        snprintf(status,sizeof(status),"A file or folder with that name already exists.");
    } else if (sdProtectedPath(destination)) {
        snprintf(status,sizeof(status),"The running launcher cannot be replaced.");
    } else {
        sdReplaceConfirm = true;
    }
    return true;
}

static void editSdName(SdPane *pane, bool create)
{
    char name[SD_ENTRY_NAME], source[SD_PATH_SIZE], destination[SD_PATH_SIZE];
    const SdEntry *entry = create ? NULL : &pane->items[pane->selection];
    if (entry && (!sdJoin(source,pane->path,entry->name) || sdProtectedPath(source))) {
        snprintf(status,sizeof(status),"The running launcher cannot be renamed or moved.");
        return;
    }
    if (!keyboard(create ? "Create New Folder" : "Rename file or folder",NULL,
        entry ? entry->name : "",name,sizeof(name),255)) return;
    if (!sdValidName(name)) {
        snprintf(status,sizeof(status),"Enter a valid SD file or folder name.");
        return;
    }
    if (!sdJoin(destination,pane->path,name)) {
        snprintf(status,sizeof(status),"This path is too long.");
        return;
    }
    if (create && mkdir(destination,0777)) {
        snprintf(status,sizeof(status),errno == EEXIST ? "That name already exists." : "Could not create the folder.");
        return;
    }
    if (!create && strcasecmp(source,destination) && confirmSdConflict(destination,entry->directory)) {
        if (sdReplaceConfirm) {
            snprintf(sdTransfer.source,sizeof(sdTransfer.source),"%s",source);
            snprintf(sdTransfer.destination,sizeof(sdTransfer.destination),"%s",destination);
            sdTransfer.directory = sdTransfer.remove = sdTransfer.properties = false;
            sdTransfer.move = true;
            sdTransfer.archive = SdArchiveNone;
            sdReplaceNewText = false;
        }
        return;
    }
    if (!create && !sdRename(source,destination,entry->directory,status)) return;
    if (!create && *sdClipboard && sdContains(source,sdClipboard)) clearSdClipboard();
    refreshSdPanes(create ? NULL : source,destination);
    for (size_t i = 0; i < pane->count; ++i)
        if (!strcasecmp(pane->items[i].name,name)) {
            pane->selection = i;
            break;
        }
    snprintf(status,sizeof(status),"%s",create ? "Folder created." : "Item renamed.");
}

static void launchSdTransfer(void)
{
    sdTransfer.message[0] = 0;
    atomic_store(&sdTransfer.done,false);
    atomic_store(&sdTransfer.cancel,false);
    atomic_store(&sdTransfer.copied,0);
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        if (!pthread_attr_setstacksize(&attributes,0x40000))
            sdTransferring = pthread_create(&sdWorker,&attributes,sdRunTransfer,&sdTransfer) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!sdTransferring) snprintf(status,sizeof(status),"Could not start the SD transfer.");
}

static size_t sdSelectionCount(const SdPane *pane)
{
    size_t count = 0;
    for (size_t i = 0; i < pane->count; ++i) count += pane->items[i].selected;
    return count;
}

static SdEntry *snapshotSdSelection(const SdPane *pane, size_t count)
{
    SdEntry *items = calloc(count,sizeof(*items));
    if (!items) {
        snprintf(status,sizeof(status),"Could not save the file selection.");
        return NULL;
    }
    size_t index = 0;
    for (size_t i = 0; i < pane->count; ++i)
        if (pane->items[i].selected) items[index++] = pane->items[i];
    return items;
}

static void finishSdBatch(bool cancelled)
{
    size_t total = sdBatchDelete ? sdDeleteCount : sdClipboardCount;
    snprintf(status,sizeof(status),"%zu of %zu %s%s.",sdBatchSucceeded,total,
        sdBatchDelete ? "deleted" : sdClipboardMove ? "moved" : "copied",
        cancelled ? " before cancellation" : "");
    if (sdBatchDelete) clearSdDeleteSelection();
    else if (sdClipboardMove) clearSdClipboard();
    sdBatchRunning = false;
    if (sdBatchSucceeded) {
        refreshSdPanes(NULL,NULL);
        storageSpaceStale = true;
    }
}

static void continueSdBatch(void)
{
    const SdEntry *items = sdBatchDelete ? sdDeleteItems : sdClipboardItems;
    const size_t count = sdBatchDelete ? sdDeleteCount : sdClipboardCount;
    const char *root = sdBatchDelete ? sdPanes[sdActive].path : sdClipboard;
    while (sdBatchNext < count) {
        const SdEntry *entry = &items[sdBatchNext++];
        if (!sdJoin(sdTransfer.source,root,entry->name)) continue;
        if ((sdBatchDelete || sdClipboardMove) && sdProtectedPath(sdTransfer.source)) continue;
        sdTransfer.destination[0] = 0;
        bool replace = false;
        if (!sdBatchDelete) {
            struct stat info;
            if (!sdJoin(sdTransfer.destination,sdBatchDestination,entry->name) ||
                sdContains(sdTransfer.source,sdTransfer.destination)) continue;
            if (!stat(sdTransfer.destination,&info)) {
                if (sdClipboardMove || !option("sdOverwriteOnCopy") || entry->directory ||
                    !S_ISREG(info.st_mode) || sdProtectedPath(sdTransfer.destination)) continue;
                replace = true;
            } else if (errno != ENOENT) continue;
        }
        sdTransfer.directory = entry->directory;
        sdTransfer.archive = SdArchiveNone;
        sdTransfer.remove = sdBatchDelete;
        sdTransfer.move = !sdBatchDelete && sdClipboardMove;
        sdTransfer.properties = false;
        sdTransfer.replace = replace;
        launchSdTransfer();
        if (sdTransferring) return;
    }
    finishSdBatch(false);
}

static void startSdBatch(bool deleting)
{
    sdBatchDelete = deleting;
    sdBatchRunning = true;
    sdBatchNext = sdBatchSucceeded = 0;
    continueSdBatch();
}

static void startSdTransfer(SdPane *pane)
{
    if (!*sdClipboard) {
        snprintf(status,sizeof(status),"Choose Copy or Move from Actions first.");
        return;
    }
    if (sdClipboardCount) {
        snprintf(sdBatchDestination,sizeof(sdBatchDestination),"%s",pane->path);
        startSdBatch(false);
        return;
    }
    const char *name = strrchr(sdClipboard,'/')+1;
    if (!sdJoin(sdTransfer.destination,pane->path,name)) {
        snprintf(status,sizeof(status),"The destination path is too long.");
        return;
    }
    if (sdContains(sdClipboard,sdTransfer.destination)) {
        snprintf(status,sizeof(status),"Choose a different destination folder.");
        return;
    }
    snprintf(sdTransfer.source,sizeof(sdTransfer.source),"%s",sdClipboard);
    sdTransfer.directory = sdClipboardFolder;
    sdTransfer.move = sdClipboardMove;
    sdTransfer.archive = SdArchiveNone;
    sdTransfer.remove = sdTransfer.properties = sdTransfer.replace = false;
    sdReplaceNewText = false;
    if (!confirmSdConflict(sdTransfer.destination,sdTransfer.directory)) launchSdTransfer();
    else if (sdReplaceConfirm && !sdTransfer.move && option("sdOverwriteOnCopy")) {
        sdReplaceConfirm = false;
        sdTransfer.replace = true;
        launchSdTransfer();
    }
}

static void startSdArchive(const SdPane *pane, const SdEntry *entry, const char *path, bool extract)
{
    char initial[SD_ENTRY_NAME], name[SD_ENTRY_NAME];
    size_t length = strlen(entry->name);
    int size = extract ? snprintf(initial,sizeof(initial),"%.*s",(int)length-4,entry->name) :
        snprintf(initial,sizeof(initial),"%s.zip",entry->name);
    const char *suggestion = size >= 0 && (size_t)size < sizeof(initial) && sdValidName(initial) ? initial : "";
    if (!keyboard(extract ? "Extract ZIP into folder" : "Create ZIP archive",
        "Enter a name in the active folder.",suggestion,name,sizeof(name),255)) return;
    if (!sdValidName(name)) {
        snprintf(status,sizeof(status),"Enter a valid destination name.");
        return;
    }
    if (!extract) {
        const char *extension = strrchr(name,'.');
        if (!extension || strcasecmp(extension,".zip")) strncat(name,".zip",sizeof(name)-strlen(name)-1);
    }
    if (!sdJoin(sdTransfer.destination,pane->path,name)) {
        snprintf(status,sizeof(status),"Enter a valid destination name.");
        return;
    }
    if (!strcasecmp(path,sdTransfer.destination)) {
        snprintf(status,sizeof(status),"Choose a different destination name.");
        return;
    }
    snprintf(sdTransfer.source,sizeof(sdTransfer.source),"%s",path);
    sdTransfer.directory = entry->directory;
    sdTransfer.move = sdTransfer.remove = sdTransfer.properties = sdTransfer.replace = false;
    sdTransfer.archive = extract ? SdArchiveExtract : SdArchiveCompress;
    sdReplaceNewText = false;
    if (!confirmSdConflict(sdTransfer.destination,extract)) launchSdTransfer();
}

static size_t nextSdMedia(const SdPane *pane, int direction)
{
    size_t index = pane->selection;
    for (size_t i = 1; i < pane->count; ++i) {
        if (direction > 0) index = index+1 == pane->count ? 0 : index+1;
        else index = index ? index-1 : pane->count-1;
        if (sdMediaType(&pane->items[index]) != SdMediaNone) return index;
    }
    return pane->selection;
}

static bool playSdVideo(const SdPane *pane)
{
    static const char *const players[] = {"sdmc:/switch/nxmp/nxmp.nro","sdmc:/switch/nxmp.nro"};
    if (!pane->count || sdMediaType(&pane->items[pane->selection]) != SdMediaVideo) return false;
    if (atomic_load(&lanReceiver.state) == ReceiveBusy) {
        snprintf(status,sizeof(status),"Wait for the incoming transfer before playing a video.");
        return false;
    }
    char path[SD_PATH_SIZE];
    const char *name = pane->items[pane->selection].name;
    if (!sdJoin(path,pane->path,name)) {
        snprintf(status,sizeof(status),"This video path is too long.");
        return false;
    }
    if (builtInVideo(name)) {
        if (!sdPreviewOpen) {
            sdPreviewOpen = true;
            sdPreviewMedia = SdMediaVideo;
            sdPreviewSize = pane->items[pane->selection].size;
            snprintf(sdPreviewName,sizeof(sdPreviewName),"%s",name);
        }
        audioSuspendDevice();
        if (!videoOpen(path,status,sizeof(status))) audioResumeDevice();
        return false;
    }
    if (!envHasNextLoad()) {
        snprintf(status,sizeof(status),"Open Switch Launcher through hbmenu to start NXMP.");
        return false;
    }
    for (size_t i = 0; i < sizeof(players)/sizeof(*players); ++i) {
        if (!validInstallerNro(players[i])) continue;
        char args[SD_PATH_SIZE+64];
        snprintf(args,sizeof(args),"\"%s\" \"%s\"",players[i],path);
        Result result = envSetNextLoad(players[i],args);
        if (R_SUCCEEDED(result)) return true;
        snprintf(status,sizeof(status),"Could not start NXMP (0x%08X).",result);
        return false;
    }
    snprintf(status,sizeof(status),"Install NXMP under /switch/nxmp to play this video.");
    return false;
}

static void askSdDelete(const char *path, bool directory, bool preview)
{
    if (sdProtectedPath(path)) {
        snprintf(status,sizeof(status),"The running launcher cannot be deleted.");
        return;
    }
    snprintf(sdTransfer.source,sizeof(sdTransfer.source),"%s",path);
    sdTransfer.destination[0] = 0;
    sdTransfer.properties = sdTransfer.move = false;
    sdTransfer.directory = directory;
    sdTransfer.remove = true;
    sdTransfer.archive = SdArchiveNone;
    sdDeleteFromPreview = preview;
    sdDeleteConfirm = true;
}

static bool updateSdTransfer(Uint32 now)
{
    if (!sdTransferring) return false;
    if (!atomic_load(&sdTransfer.done)) {
        if (now-sdProgressTick < 150) return false;
        sdProgressTick = now;
        return true;
    }
    pthread_join(sdWorker,NULL);
    sdTransferring = false;
    if (sdBatchRunning) {
        sdBatchSucceeded += sdTransfer.ok;
        if (atomic_load(&sdTransfer.cancel)) finishSdBatch(true);
        else continueSdBatch();
        return true;
    }
    if (!sdTransfer.properties && (sdTransfer.ok || sdTransfer.remove)) {
        refreshSdPanes(sdTransfer.move ? sdTransfer.source : NULL,sdTransfer.destination);
        if ((sdTransfer.move || sdTransfer.remove) && *sdClipboard && sdContains(sdTransfer.source,sdClipboard))
            clearSdClipboard();
        storageSpaceStale = true;
    }
    if (sdTransfer.remove && sdDeleteFromPreview) {
        sdDeleteFromPreview = false;
        SdPane *pane = &sdPanes[sdActive];
        if (pane->count && sdMediaType(&pane->items[pane->selection]) != SdMediaNone)
            openSdItem(pane);
    }
    snprintf(status,sizeof(status),"%s",sdTransfer.message);
    return true;
}

static bool writeSdText(const char *path, const char *text, size_t size, bool create)
{
    char temp[SD_PATH_SIZE+24], backup[SD_PATH_SIZE+24];
    snprintf(temp,sizeof(temp),"%s.launcher.tmp",path);
    snprintf(backup,sizeof(backup),"%s.launcher.bak",path);
    int fd = open(temp,O_WRONLY|O_CREAT|O_EXCL,0666);
    if (fd < 0) return false;
    FILE *file = fdopen(fd,"wb");
    bool ok = file && fwrite(text,1,size,file) == size && !fflush(file) && !fsync(fd);
    if (file) { if (fclose(file)) ok = false; }
    else close(fd);
    bool backedUp = false;
    if (ok && !create && access(backup,F_OK)) {
        backedUp = sdRename(path,backup,false,status);
        ok = backedUp;
    } else if (!create) ok = false;
    if (ok) ok = sdRename(temp,path,false,status);
    if (backedUp && !ok && !sdRename(backup,path,false,status)) {
        snprintf(status,sizeof(status),"Recover the original from the .launcher.bak file.");
    } else if (backedUp && ok) unlink(backup);
    if (!ok) unlink(temp);
    return ok;
}

static void createSdText(SdPane *pane)
{
    char entered[SD_ENTRY_NAME-4], name[SD_ENTRY_NAME], path[SD_PATH_SIZE];
    if (!keyboard("New text file",NULL,"",entered,sizeof(entered),120)) return;
    snprintf(name,sizeof(name),"%s%s",entered,textPreviewExtension(entered) ? "" : ".txt");
    if (!sdValidName(name) || !sdJoin(path,pane->path,name)) {
        snprintf(status,sizeof(status),"Choose a valid filename.");
        return;
    }
    if (confirmSdConflict(path,false)) {
        if (sdReplaceConfirm) {
            snprintf(sdTransfer.destination,sizeof(sdTransfer.destination),"%s",path);
            sdReplaceNewText = true;
        }
        return;
    }
    if (!writeSdText(path,"",0,true)) {
        if (!status[0]) snprintf(status,sizeof(status),"Could not create the text file.");
        return;
    }
    setSdPane(pane,pane->path,name);
    if (pane->count && !strcmp(pane->items[pane->selection].name,name)) openSdItem(pane);
}

static void editSdTextLine(bool append)
{
    const char *start = sdTextOriginal;
    for (size_t i = 0; i < sdTextLine && strchr(start,'\n'); ++i) start = strchr(start,'\n')+1;
    const char *end = start+strcspn(start,"\r\n");
    char line[513] = "", edited[513] = "", next[4096];
    size_t length = (size_t)(end-start);
    if (!append && length >= sizeof(line)) {
        snprintf(status,sizeof(status),"This line is too long for the Switch keyboard.");
        return;
    }
    if (!append) memcpy(line,start,length);
    SwkbdConfig config;
    if (R_FAILED(swkbdCreate(&config,0))) return;
    swkbdConfigMakePresetDefault(&config);
    swkbdConfigSetHeaderText(&config,append ? "Append a line" : "Edit text line");
    swkbdConfigSetInitialText(&config,line);
    swkbdConfigSetStringLenMax(&config,128);
    audioUpdate(false);
    Result rc = swkbdShow(&config,edited,sizeof(edited));
    swkbdClose(&config);
    if (R_FAILED(rc)) return;
    const char *newline = strstr(sdTextOriginal,"\r\n") ? "\r\n" : "\n";
    int bytes = append ? snprintf(next,sizeof(next),"%s%s%s",sdTextOriginal,
            sdTextBytes && sdTextOriginal[sdTextBytes-1] != '\n' ? newline : "",edited) :
        snprintf(next,sizeof(next),"%.*s%s%s",(int)(start-sdTextOriginal),sdTextOriginal,edited,end);
    FILE *current = fopen(sdTextPath,"rb");
    char verified[sizeof(sdTextOriginal)];
    bool unchanged = current && fread(verified,1,sizeof(verified),current) == sdTextBytes &&
        !ferror(current) && !memcmp(verified,sdTextOriginal,sdTextBytes);
    if (current) fclose(current);
    if (!unchanged) {
        snprintf(status,sizeof(status),"File changed on the SD card. Reopen it before saving.");
        return;
    }
    if (bytes < 0 || bytes >= (int)sizeof(next) || !writeSdText(sdTextPath,next,(size_t)bytes,false)) {
        if (!status[0]) snprintf(status,sizeof(status),"Could not save the text file.");
        return;
    }
    refreshSdPanes(NULL,NULL);
    openSdItem(&sdPanes[sdActive]);
    snprintf(status,sizeof(status),"Text file saved.");
}

static void addSdFavorite(const SdPane *pane)
{
    char selected[SD_PATH_SIZE];
    const char *path = pane->path;
    if (pane->count && pane->items[pane->selection].directory) {
        if (!sdJoin(selected,pane->path,pane->items[pane->selection].name)) {
            snprintf(status,sizeof(status),"This folder path is too long.");
            return;
        }
        path = selected;
    }
    json_t *favorites = sdFavorites();
    size_t index;
    json_t *value;
    json_array_foreach(favorites,index,value) {
        const char *saved = json_string_value(value);
        if (saved && !strcasecmp(path,saved)) {
            snprintf(status,sizeof(status),"This folder is already in Favorites.");
            return;
        }
    }
    json_t *before = json_deep_copy(library);
    bool ok = before != NULL;
    if (ok && !json_is_array(favorites)) {
        ok = !json_object_set_new(library,"sdFavorites",json_array());
        favorites = sdFavorites();
    }
    if (ok) ok = !json_array_append_new(favorites,json_string(path));
    if (commit(before,ok)) snprintf(status,sizeof(status),"Folder added to Favorites.");
}

static bool initLanNetwork(void)
{
    if (!onlineSocket) onlineSocket = R_SUCCEEDED(socketInitializeDefault());
    if (onlineSocket && !onlineReady) onlineReady = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    if (!onlineReady) snprintf(status,sizeof(status),"Could not initialize the network.");
    return onlineReady;
}

static void applyReceiveSettings(void)
{
    char endpoint[32] = "";
    const char *saved = json_string_value(json_object_get(library,"localSendReceiver"));
    if (saved) lanSendAddress(saved,endpoint);
    pthread_mutex_lock(&lanReceiver.lock);
    snprintf(lanReceiver.directory,sizeof(lanReceiver.directory),"%s",receiveDirectory());
    snprintf(lanReceiver.peer,sizeof(lanReceiver.peer),"%s",endpoint);
    pthread_mutex_unlock(&lanReceiver.lock);
}

static bool startLanService(void)
{
    if (lanReceiving) return true;
    if (!initLanNetwork()) return false;
    mkdir("sdmc:/switch",0777);
    mkdir("sdmc:/switch/SwitchLauncher",0777);
    applyReceiveSettings();
    atomic_store(&lanReceiver.done,false);
    atomic_store(&lanReceiver.stop,false);
    lanReceiver.error[0] = 0;
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        if (!pthread_attr_setstacksize(&attributes,0x20000))
            lanReceiving = pthread_create(&lanReceiveWorker,&attributes,lanReceiveRun,&lanReceiver) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!lanReceiving) snprintf(status,sizeof(status),"Could not start LocalSend.");
    return lanReceiving;
}

static bool enableLanReceiving(void)
{
    mkdir("sdmc:/switch",0777);
    mkdir("sdmc:/switch/SwitchLauncher",0777);
    const char *directory = receiveDirectory();
    struct stat info;
    if ((mkdir(directory,0777) && errno != EEXIST) || stat(directory,&info) || !S_ISDIR(info.st_mode)) {
        snprintf(status,sizeof(status),"Choose an available receive folder in Transfer settings.");
        return false;
    }
    applyReceiveSettings();
    atomic_store(&lanReceiver.accepting,true);
    if (startLanService()) {
        atomic_store(&lanReceiver.announceNow,true);
        return true;
    }
    atomic_store(&lanReceiver.accepting,false);
    return false;
}

static void showTransferNotice(unsigned count, bool received, Uint32 now)
{
    if (!count) return;
    snprintf(transferNotice,sizeof(transferNotice),"%u %s %s",count,
        count == 1 ? "file/folder" : "files/folders",received ? "received" : "sent");
    transferNoticeAt = now;
    audioNotification(transferSound());
}

static LanPeer currentLanOffer(size_t *count, unsigned *serial)
{
    pthread_mutex_lock(&lanReceiver.lock);
    LanPeer offer = lanReceiver.offer;
    if (count) *count = lanReceiver.offered;
    if (serial) *serial = lanReceiver.offerSerial;
    pthread_mutex_unlock(&lanReceiver.lock);
    return offer;
}

static bool answerLanOffer(unsigned serial, int decision)
{
    pthread_mutex_lock(&lanReceiver.lock);
    int expected = ReceiveOffered;
    bool applied = lanReceiver.offerSerial == serial &&
        atomic_compare_exchange_strong(&lanReceiver.state,&expected,decision);
    pthread_mutex_unlock(&lanReceiver.lock);
    return applied;
}

static bool isTrustedLanSender(const LanPeer *offer)
{
    if (!offer->address[0] || !offer->fingerprint[0]) return false;
    json_t *entry;
    size_t index;
    json_array_foreach(trustedLanSenders(),index,entry) {
        const char *address = json_string_value(json_object_get(entry,"address"));
        const char *fingerprint = json_string_value(json_object_get(entry,"fingerprint"));
        if (address && fingerprint && !strcmp(address,offer->address) &&
            !strcasecmp(fingerprint,offer->fingerprint)) return true;
    }
    return false;
}

static bool trustLanSender(const LanPeer *offer)
{
    if (!offer->address[0] || !offer->fingerprint[0]) return false;
    if (isTrustedLanSender(offer)) return true;
    json_t *before = json_deep_copy(library);
    if (!before) {
        snprintf(status,sizeof(status),"Could not save the trusted sender.");
        return false;
    }
    json_t *list = trustedLanSenders();
    bool ok = true;
    if (!json_is_array(list)) {
        ok = !json_object_set_new(library,"trustedLanSenders",json_array());
        list = trustedLanSenders();
    }
    if (ok) ok = !json_array_append_new(list,json_pack("{s:s,s:s,s:s}",
        "address",offer->address,"alias",offer->alias,"fingerprint",offer->fingerprint));
    return commit(before,ok);
}

static bool updateLanReceive(Uint32 now)
{
    static unsigned lastNotification, lastAddress, lastPeerRevision;
    static bool lastRegistered, lastReady, lastBusy;
    static Uint32 lastProgress;
    unsigned address = atomic_load(&lanReceiver.ipv4);
    bool registered = atomic_load(&lanReceiver.peerRegistered), ready = atomic_load(&lanReceiver.ready);
    bool changed = lastAddress != address || lastRegistered != registered || lastReady != ready;
    lastAddress = address;
    lastRegistered = registered;
    lastReady = ready;
    unsigned revision = atomic_load(&lanReceiver.peerRevision);
    if (lastPeerRevision != revision) {
        pthread_mutex_lock(&lanReceiver.lock);
        sdPeerCount = lanReceiver.peerCount;
        memcpy(sdPeers,lanReceiver.peers,sdPeerCount*sizeof(*sdPeers));
        pthread_mutex_unlock(&lanReceiver.lock);
        lastPeerRevision = revision;
        if (sdReceiverIndex >= sdPeerCount) sdReceiverIndex = 0;
        changed = sdReceiversOpen || changed;
    }
    if (sdDiscovering && now-sdDiscoveryStarted >= 3500) {
        sdDiscovering = false;
        changed = sdReceiversOpen || changed;
    }
    int state = atomic_load(&lanReceiver.state);
    bool busy = state == ReceiveBusy;
    if (busy != lastBusy || (busy && now-lastProgress >= 120)) {
        lastBusy = busy;
        lastProgress = now;
        changed = true;
    }
    bool offered = state == ReceiveOffered;
    if (offered) {
        unsigned serial;
        LanPeer offer = currentLanOffer(NULL,&serial);
        if (!lanOfferVisible || visibleOfferSerial != serial) {
            visibleOfferSerial = serial;
            changed = true;
            if (isTrustedLanSender(&offer) && answerLanOffer(serial,ReceiveAccept)) offered = false;
        }
    }
    if (offered != lanOfferVisible) {
        lanOfferVisible = offered;
        changed = true;
    }
    if (lanReceiving && atomic_load(&lanReceiver.done)) {
        pthread_join(lanReceiveWorker,NULL);
        lanReceiving = false;
        sdDiscovering = false;
        if (lanReceiver.error[0]) snprintf(status,sizeof(status),"%s",lanReceiver.error);
        changed = true;
    }
    unsigned event = atomic_load(&lanReceiver.notification);
    if (event != lastNotification) {
        lastNotification = event;
        showTransferNotice(atomic_load(&lanReceiver.received),true,now);
        storageSpaceStale = true;
        if (view == SdManager && !sdTransferring && !sdSending && !sdPreviewOpen && !sdActionsOpen)
            refreshSdPanes(NULL,NULL);
        changed = true;
    }
    if (transferNotice[0] && now-transferNoticeAt >= 15000) {
        transferNotice[0] = 0;
        changed = true;
    }
    return changed || (transferNotice[0] && now-transferNoticeAt >= 12500);
}

static void drawTransferProgress(int x, int width, const char *activity, uint64_t done, uint64_t total, Uint32 now)
{
    const Theme *colors = theme();
    panel(x,7,width,55,12,colors->card);
    labelInRow(x+15,11,width-104,24,launcherText(19),activity,ink);
    int trackWidth = width-30;
    panel(x+15,42,trackWidth,9,4,colors->background);
    if (total) {
        double fraction = done < total ? (double)done/(double)total : 1.0;
        int filled = (int)(fraction*trackWidth);
        if (filled) panel(x+15,42,filled,9,filled < 8 ? filled/2 : 4,colors->accent);
        char percent[12];
        snprintf(percent,sizeof(percent),"%d%%",(int)(fraction*100));
        labelInRow(x+width-78,11,67,24,launcherText(19),percent,colors->accent);
    } else {
        const int marker = 54;
        int travel = trackWidth-marker;
        int offset = (int)((now/8)%(2u*(unsigned)travel));
        if (offset > travel) offset = 2*travel-offset;
        panel(x+15+offset,42,marker,9,4,colors->accent);
    }
}

static void drawLanOverlay(Uint32 now)
{
    const Theme *colors = theme();
    if (lanOfferVisible) {
        char message[110];
        size_t count;
        LanPeer offer = currentLanOffer(&count,NULL);
        panel(0,0,1280,720,0,(SDL_Color){7,12,19,190});
        panel(328,182,624,316,22,colors->surface);
        labelInRow(355,196,570,49,launcherText(34),"Incoming LocalSend transfer",ink);
        labelInRow(355,249,570,36,launcherText(23),offer.alias,colors->accent);
        snprintf(message,sizeof(message),"%zu %s from %s",count,count == 1 ? "file/folder" : "files/folders",
            offer.address[0] ? offer.address : "the local network");
        labelInRow(355,292,570,36,launcherText(23),message,ink);
        if (offer.fingerprint[0] && offer.address[0])
            labelInRow(355,348,570,31,18,"Trust allows this sender at this IP to send again automatically.",muted);
        if (status[0]) labelInRow(355,390,570,24,18,status,colors->accent);
        prompts(355,441,570,37,launcherText(22),offer.fingerprint[0] && offer.address[0] ?
            "A  Accept    Y  Trust and accept    B  Decline" : "A  Accept    B  Decline",muted);
    }
    bool receiving = atomic_load(&lanReceiver.state) == ReceiveBusy;
    bool active = receiving || sdSending;
    if (sdSending) {
        int phase = atomic_load(&sdSendJob.phase);
        const char *activity = atomic_load(&sdSendJob.cancel) ? "Cancelling send" :
            phase == LanSendPacking ? "Preparing files" :
            phase == LanSendWaiting ? "Waiting for receiver approval" : "Sending files";
        drawTransferProgress(receiving ? 265 : 400,receiving ? 365 : 480,
            activity,atomic_load(&sdSendJob.sent),atomic_load(&sdSendJob.total),now);
    }
    if (receiving) drawTransferProgress(sdSending ? 650 : 400,sdSending ? 365 : 480,
        "Receiving files",atomic_load(&lanReceiver.receivedBytes),atomic_load(&lanReceiver.totalBytes),now);
    if (transferNotice[0]) {
        Uint32 age = now-transferNoticeAt;
        if (age >= 15000) return;
        unsigned opacity = age < 12500 ? 255 : (15000-age)*255/2500;
        SDL_Color background = colors->card, outline = colors->accent, textColor = ink;
        background.a = (Uint8)(opacity*240/255);
        outline.a = textColor.a = (Uint8)opacity;
        int size = launcherText(22);
        int width = labelWidth(transferNotice,size);
        int x = (1280-width)/2;
        int top = active ? 68 : 10;
        panel(x-22,top,width+44,43,12,outline);
        panel(x-20,top+2,width+40,39,11,background);
        labelInRow(x,top+2,width+1,39,size,transferNotice,textColor);
    }
}

static bool saveLanReceiver(const char *endpoint, const char *alias)
{
    json_t *before = json_deep_copy(library);
    bool ok = before && !json_object_set_new(library,"localSendReceiver",json_string(endpoint));
    if (ok && alias) ok = !json_object_set_new(library,"localSendReceiverAlias",json_string(alias));
    else if (ok) json_object_del(library,"localSendReceiverAlias");
    if (!commit(before,ok)) return false;
    applyReceiveSettings();
    return true;
}

static void openLanReceivers(void)
{
    sdReceiversOpen = true;
    if (!startLanService()) return;
    sdDiscoveryStarted = SDL_GetTicks();
    sdDiscovering = true;
    atomic_store(&lanReceiver.announceNow,true);
}

static bool editLanReceiver(void)
{
    const char *current = json_string_value(json_object_get(library,"localSendReceiver"));
    char entered[32], endpoint[32];
    if (!keyboard("Computer IP address","Open LocalSend on the computer. Use IPv4 or IPv4:port.",
        current ? current : "",entered,sizeof(entered),31)) return false;
    if (!lanSendAddress(entered,endpoint)) {
        snprintf(status,sizeof(status),"Enter a valid IPv4 address and optional port.");
        return false;
    }
    return saveLanReceiver(endpoint,NULL);
}

static bool validSendPath(const char *path)
{
    return path && !strncmp(path,"sdmc:/",6) && path[6] && strlen(path) < SD_PATH_SIZE;
}

static void toggleSendMark(const char *path, bool folder)
{
    if (!validSendPath(path)) {
        snprintf(status,sizeof(status),"Choose a file or an individual folder.");
        return;
    }
    size_t index = markedIndex(path);
    if (index < sdMarkedCount) {
        memmove(sdMarked+index,sdMarked+index+1,(sdMarkedCount-index-1)*sizeof(*sdMarked));
        --sdMarkedCount;
    } else if (sdMarkedCount < LanSendLimit) {
        LanSendItem *item = &sdMarked[sdMarkedCount++];
        snprintf(item->path,sizeof(item->path),"%s",path);
        item->folder = folder;
    } else snprintf(status,sizeof(status),"A transfer can contain up to %d selected items.",LanSendLimit);
}

static void requestLanSend(const char *path, bool folder, bool marked)
{
    if (marked ? !sdMarkedCount : !validSendPath(path)) {
        snprintf(status,sizeof(status),"Choose a file or an individual folder to send.");
        return;
    }
    char endpoint[32];
    const char *stored = json_string_value(json_object_get(library,"localSendReceiver"));
    if (!stored || !lanSendAddress(stored,endpoint)) {
        openLanReceivers();
        return;
    }
    sdSendingMarked = marked;
    if (marked) {
        sdSendJob.count = sdMarkedCount;
        memcpy(sdSendJob.items,sdMarked,sdMarkedCount*sizeof(*sdMarked));
    } else {
        sdSendJob.count = 1;
        snprintf(sdSendJob.items[0].path,sizeof(sdSendJob.items[0].path),"%s",path);
        sdSendJob.items[0].folder = folder;
    }
    snprintf(sdSendJob.address,sizeof(sdSendJob.address),"%s",endpoint);
    sdSendConfirm = true;
}

static void startLanSend(void)
{
    if (!initLanNetwork()) return;
    mkdir("sdmc:/config",0777);
    mkdir(CONFIG_DIR,0777);
    snprintf(sdSendJob.staging,sizeof(sdSendJob.staging),"%s/.localsend-XXXXXX",CONFIG_DIR);
    sdSendJob.message[0] = 0;
    atomic_store(&sdSendJob.done,false);
    atomic_store(&sdSendJob.cancel,false);
    atomic_store(&sdSendJob.sent,0);
    atomic_store(&sdSendJob.total,0);
    atomic_store(&sdSendJob.phase,LanSendPacking);
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        if (!pthread_attr_setstacksize(&attributes,0x40000))
            sdSending = pthread_create(&sdSendWorker,&attributes,lanSendRun,&sdSendJob) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!sdSending) snprintf(status,sizeof(status),"Could not start the transfer.");
}

static bool updateLanSend(Uint32 now)
{
    static Uint32 lastProgress;
    if (!sdSending) return false;
    if (!atomic_load(&sdSendJob.done)) {
        if (now-lastProgress < 120) return false;
        lastProgress = now;
        return true;
    }
    pthread_join(sdSendWorker,NULL);
    sdSending = false;
    if (sdSendJob.completed) showTransferNotice((unsigned)sdSendJob.completed,false,now);
    if (sdSendingMarked && sdSendJob.completed == sdSendJob.count) sdMarkedCount = 0;
    snprintf(status,sizeof(status),"%s",sdSendJob.message);
    return true;
}

static void sdFavoritesInput(SdPane *pane, u64 keys)
{
    size_t count = json_array_size(sdFavorites());
    if ((keys & HidNpadButton_B) && sdSendMode && sdMarkedCount) sdMarkedCount = 0;
    else if (keys & (HidNpadButton_B | HidNpadButton_ZL)) {
        if (sdFavoritesFromOptions) {
            closeSdManager();
            menuSelected = optionsRow(OptionSdFavorites);
        } else sdFavoritesOpen = false;
    }
    else if (sdSendMode && (keys & HidNpadButton_ZR)) openLanReceivers();
    else if (sdSendMode && (keys & HidNpadButton_Y) && count)
        toggleSendMark(json_string_value(json_array_get(sdFavorites(),sdFavoriteIndex)),true);
    else if (count && (keys & HidNpadButton_AnyUp))
        sdFavoriteIndex = (sdFavoriteIndex+count-1)%count;
    else if (count && (keys & HidNpadButton_AnyDown))
        sdFavoriteIndex = (sdFavoriteIndex+1)%count;
    else if (count && (keys & HidNpadButton_A)) {
        const char *path = json_string_value(json_array_get(sdFavorites(),sdFavoriteIndex));
        if (!path || strlen(path) >= sizeof(pane->path)) {
            snprintf(status,sizeof(status),"This favorite folder is unavailable.");
        } else if (setSdPane(pane,path,NULL)) {
            sdFavoritesOpen = sdFavoritesFromOptions = false;
        }
    } else if (count && (keys & HidNpadButton_X)) {
        if (sdSendMode) {
            requestLanSend(json_string_value(json_array_get(sdFavorites(),sdFavoriteIndex)),true,sdMarkedCount != 0);
            return;
        }
        json_t *before = json_deep_copy(library);
        if (commit(before,before && !json_array_remove(sdFavorites(),sdFavoriteIndex)) &&
            sdFavoriteIndex+1 == count && sdFavoriteIndex) --sdFavoriteIndex;
    }
}

static void selectAllSdItems(SdPane *pane)
{
    for (size_t i = 0; i < pane->count; ++i) pane->items[i].selected = true;
    snprintf(status,sizeof(status),"%zu selected.",pane->count);
}

static void cycleSdSort(void)
{
    SdSort order = (sdDisplayOrder()+1)%SdSortCount;
    json_t *before = json_deep_copy(library);
    if (!commit(before,before && !json_object_set_new(library,"sdDisplayOrder",json_integer(order))))
        return;
    for (int i = 0; i < (sdMode == SdSingle ? 1 : 2); ++i) {
        SdPane *pane = &sdPanes[i];
        if (!pane->count) continue;
        char name[SD_ENTRY_NAME];
        snprintf(name,sizeof(name),"%s",pane->items[pane->selection].name);
        sdSortEntries(pane->items,pane->count,order);
        for (size_t index = 0; index < pane->count; ++index) {
            if (strcmp(name,pane->items[index].name)) continue;
            pane->selection = index;
            break;
        }
    }
}

static bool sdManagerInput(u64 keys)
{
    SdPane *pane = &sdPanes[sdActive];
    if (sdBrowserMenu) {
        if (keys & (HidNpadButton_B | HidNpadButton_Plus)) sdBrowserMenu = false;
        else if (keys & HidNpadButton_AnyUp)
            sdBrowserSetting = (sdBrowserSetting+SdBrowserSettingCount-1)%SdBrowserSettingCount;
        else if (keys & HidNpadButton_AnyDown)
            sdBrowserSetting = (sdBrowserSetting+1)%SdBrowserSettingCount;
        else if (keys & HidNpadButton_A) {
            if (sdBrowserSetting == SdBrowserRefresh) {
                sdBrowserMenu = false;
                refreshSdPanes(NULL,NULL);
                return false;
            }
            json_t *before = json_deep_copy(library);
            if (sdBrowserSetting == SdBrowserTextSize)
                commit(before,before && !json_object_set_new(library,"sdTextSize",
                    json_integer((sdTextSize()+1)%TextSizeCount)));
            else commit(before,before && !json_object_set_new(library,"sdOverwriteOnCopy",
                json_boolean(!option("sdOverwriteOnCopy"))));
        }
        return false;
    }
    if (sdReceivePicker) {
        if (keys & HidNpadButton_X) {
            json_t *before = json_deep_copy(library);
            if (commit(before,before && !json_object_set_new(library,"receiveDirectory",json_string(pane->path)))) {
                applyReceiveSettings();
                closeSdManager();
                snprintf(status,sizeof(status),"Receive folder saved.");
            }
        } else if (keys & HidNpadButton_B) {
            char path[SD_PATH_SIZE];
            snprintf(path,sizeof(path),"%s",pane->path);
            if (sdParent(path)) setSdPane(pane,path,NULL);
            else closeSdManager();
        } else if (pane->count) {
            if (keys & HidNpadButton_AnyUp) pane->selection = (pane->selection+pane->count-1)%pane->count;
            else if (keys & HidNpadButton_AnyDown) pane->selection = (pane->selection+1)%pane->count;
            else if ((keys & HidNpadButton_A) && pane->items[pane->selection].directory) return openSdItem(pane);
        }
        return false;
    }
    if (sdSending) {
        if (keys & HidNpadButton_B) atomic_store(&sdSendJob.cancel,true);
        return false;
    }
    if (keys & HidNpadButton_Minus) {
        if (!sdTransferring) {
            sdActionsOpen = sdPropertiesOpen = sdDeleteConfirm = sdReplaceConfirm = false;
            clearSdDeleteSelection();
            sdFavoritesOpen = sdReceiversOpen = sdSendConfirm = false;
            sdDiscovering = false;
            clearSdPreview();
            sdSendMode = !sdSendMode;
            if (sdSendMode && !lanReceiving) enableLanReceiving();
        }
        return false;
    }
    if (sdSendConfirm) {
        if (keys & HidNpadButton_B) sdSendConfirm = false;
        else if (keys & HidNpadButton_A) {
            sdSendConfirm = false;
            startLanSend();
        }
        return false;
    }
    if (sdPropertiesOpen) {
        if (keys & HidNpadButton_B) {
            if (sdTransferring) atomic_store(&sdTransfer.cancel,true);
            else sdPropertiesOpen = false;
        }
        return false;
    }
    if (sdTransferring) {
        if (!sdTransfer.move && !sdTransfer.remove && (keys & HidNpadButton_B)) atomic_store(&sdTransfer.cancel,true);
        return false;
    }
    if (sdReplaceConfirm) {
        if (keys & HidNpadButton_B) sdReplaceConfirm = false;
        else if (keys & HidNpadButton_A) {
            sdReplaceConfirm = false;
            if (sdReplaceNewText) {
                const char *path = sdTransfer.destination;
                struct stat info;
                if (!stat(path,&info) && S_ISREG(info.st_mode) && writeSdText(path,"",0,false)) {
                    const char *name = strrchr(path,'/')+1;
                    setSdPane(pane,pane->path,name);
                    if (pane->count && !strcmp(pane->items[pane->selection].name,name)) openSdItem(pane);
                    storageSpaceStale = true;
                } else if (!status[0]) snprintf(status,sizeof(status),"Could not replace the text file.");
            } else {
                sdTransfer.replace = true;
                launchSdTransfer();
            }
        }
        return false;
    }
    if (sdDeleteConfirm) {
        if (keys & HidNpadButton_B) {
            sdDeleteConfirm = sdDeleteFromPreview = false;
            clearSdDeleteSelection();
        }
        else if (keys & HidNpadButton_A) {
            sdDeleteConfirm = false;
            if (sdDeleteCount) {
                startSdBatch(true);
                return false;
            }
            if (sdDeleteFromPreview) {
                if (sdPreviewMedia) pane->selection = nextSdMedia(pane,1);
                clearSdPreview();
            }
            launchSdTransfer();
        }
        return false;
    }
    if (sdPreviewOpen) {
        if (videoIsOpen()) {
            if (keys & (HidNpadButton_B | HidNpadButton_Plus)) clearSdPreview();
            else if (keys & HidNpadButton_A) videoTogglePause();
            return false;
        }
        if (keys & HidNpadButton_B) clearSdPreview();
        else if (((keys & HidNpadButton_ZR) && sdPreviewMedia != SdMediaPhoto && sdPreviewMedia != SdMediaPdf) || (sdPreviewMedia && (keys & HidNpadButton_X))) {
            char path[SD_PATH_SIZE];
            if (pane->count && sdJoin(path,pane->path,pane->items[pane->selection].name))
                askSdDelete(path,false,true);
        } else if ((sdPreviewMedia == SdMediaPdf || sdPreviewMedia == SdMediaPhoto) &&
                   sdPreviewImage && (keys & (HidNpadButton_A | HidNpadButton_ZL | HidNpadButton_ZR))) {
            if (keys & HidNpadButton_A) sdPreviewZoom = sdPreviewZoom >= 4.0f ? 0 : fminf(4.0f,sdPreviewZoom+1.0f);
            else if ((keys & HidNpadButton_ZR) && sdPreviewZoom < 4) sdPreviewZoom = fminf(4.0f,sdPreviewZoom+1.0f);
            else if ((keys & HidNpadButton_ZL) && sdPreviewZoom > 0) sdPreviewZoom = fmaxf(0.0f,sdPreviewZoom-1.0f);
            if (!sdPreviewZoom || (keys & HidNpadButton_A)) sdPreviewPanX = sdPreviewPanY = 0;
        } else if (sdPreviewMedia == SdMediaPdf) {
            if (keys & (HidNpadButton_L | HidNpadButton_R)) {
                int next = sdPdfPage+((keys & HidNpadButton_R) ? 1 : -1);
                if (next >= 0 && next < pdfPageCount()) {
                    SDL_Texture *image = pdfRenderPage(next,status,sizeof(status));
                    if (image) {
                        if (sdPreviewImage) SDL_DestroyTexture(sdPreviewImage);
                        sdPreviewImage = image;
                        sdPdfPage = next;
                        sdPreviewPanX = sdPreviewPanY = 0;
                    }
                }
            } else {
                if (keys & HidNpadButton_AnyLeft) sdPreviewPanX += 80;
                if (keys & HidNpadButton_AnyRight) sdPreviewPanX -= 80;
                if (keys & HidNpadButton_AnyUp) sdPreviewPanY += 80;
                if (keys & HidNpadButton_AnyDown) sdPreviewPanY -= 80;
            }
        } else if (sdPreviewMedia == SdMediaPhoto && sdPreviewZoom && !(keys & (HidNpadButton_L | HidNpadButton_R))) {
            if (keys & HidNpadButton_AnyLeft) sdPreviewPanX += 80;
            if (keys & HidNpadButton_AnyRight) sdPreviewPanX -= 80;
            if (keys & HidNpadButton_AnyUp) sdPreviewPanY += 80;
            if (keys & HidNpadButton_AnyDown) sdPreviewPanY -= 80;
        } else if (sdPreviewMedia) {
            if ((keys & HidNpadButton_A) && sdPreviewMedia == SdMediaVideo) return playSdVideo(pane);
            int direction = keys & (HidNpadButton_AnyLeft | HidNpadButton_AnyUp | HidNpadButton_L) ? -1 :
                keys & (HidNpadButton_AnyRight | HidNpadButton_AnyDown | HidNpadButton_R) ? 1 : 0;
            if (direction) {
                size_t next = nextSdMedia(pane,direction);
                if (next != pane->selection) {
                    pane->selection = next;
                    clearSdPreview();
                    return openSdItem(pane);
                }
            }
        } else if ((keys & HidNpadButton_X) && sdTextEditable) editSdTextLine(false);
        else if ((keys & HidNpadButton_Y) && sdTextEditable) editSdTextLine(true);
        else if ((keys & HidNpadButton_AnyUp) && sdTextEditable) {
            if (sdTextLine) --sdTextLine;
            if (sdTextLine < sdPreviewTop) sdPreviewTop = sdTextLine;
        } else if ((keys & HidNpadButton_AnyUp) && sdPreviewTop) --sdPreviewTop;
        else if (keys & HidNpadButton_AnyDown) {
            size_t lines = 0;
            for (const char *p = sdPreviewData; *p; ++p) if (*p == '\n') ++lines;
            if (sdTextEditable) {
                if (sdTextLine < lines) ++sdTextLine;
                if (sdTextLine >= sdPreviewTop+17) ++sdPreviewTop;
            } else if (sdPreviewTop+16 < lines) ++sdPreviewTop;
        }
        return false;
    }
    if (sdReceiversOpen) {
        if (keys & HidNpadButton_B) {
            sdReceiversOpen = false;
            sdDiscovering = false;
        } else if (keys & HidNpadButton_X) {
            if (editLanReceiver()) {
                sdReceiversOpen = false;
                sdDiscovering = false;
            }
        } else if (keys & HidNpadButton_R) openLanReceivers();
        else if (sdPeerCount) {
            if (keys & HidNpadButton_AnyUp) sdReceiverIndex = (sdReceiverIndex+sdPeerCount-1)%sdPeerCount;
            else if (keys & HidNpadButton_AnyDown) sdReceiverIndex = (sdReceiverIndex+1)%sdPeerCount;
            else if (keys & HidNpadButton_A) {
                const LanPeer *peer = &sdPeers[sdReceiverIndex];
                if (saveLanReceiver(peer->address,peer->alias)) sdReceiversOpen = false;
            }
        }
        return false;
    }
    if (sdFavoritesOpen) {
        sdFavoritesInput(pane,keys);
        return false;
    }
    if (sdActionsOpen) {
        if (keys & HidNpadButton_B) sdActionsOpen = false;
        else if (keys & HidNpadButton_AnyUp) sdAction = nextSdAction(pane,sdAction,-1);
        else if (keys & HidNpadButton_AnyDown) sdAction = nextSdAction(pane,sdAction,1);
        else if (keys & HidNpadButton_A) {
            sdActionsOpen = false;
            if (sdAction == SdPlay) return playSdVideo(pane);
            if (sdAction == SdBrowseVideo) return openSdItem(pane);
            if (sdAction == SdPaste) startSdTransfer(pane);
            else if (sdAction == SdSelectAll) selectAllSdItems(pane);
            else if (sdAction == SdNewFolder) editSdName(pane,true);
            else if (sdAction == SdNewFile) createSdText(pane);
            else if (sdAction == SdRename) editSdName(pane,false);
            else if ((sdAction == SdCopy || sdAction == SdMove || sdAction == SdDelete) &&
                sdSelectionCount(pane)) {
                size_t count = sdSelectionCount(pane);
                SdEntry *snapshot = snapshotSdSelection(pane,count);
                if (!snapshot) return false;
                if (sdAction == SdDelete) {
                    clearSdDeleteSelection();
                    sdDeleteItems = snapshot;
                    sdDeleteCount = count;
                    sdDeleteFromPreview = false;
                    sdDeleteConfirm = true;
                } else {
                    clearSdClipboard();
                    sdClipboardItems = snapshot;
                    sdClipboardCount = count;
                    sdClipboardMove = sdAction == SdMove;
                    snprintf(sdClipboard,sizeof(sdClipboard),"%s",pane->path);
                }
            } else {
                const SdEntry *entry = &pane->items[pane->selection];
                char path[SD_PATH_SIZE];
                if (!sdJoin(path,pane->path,entry->name)) snprintf(status,sizeof(status),"This path is too long.");
                else if (sdAction == SdFileAction && nroExtension(entry->name)) {
                    browsingIcons = browsingTemplates = forwarderSpecial = false;
                    selectForwarderFile(path,entry->name);
                    if (view == ForwarderMenu) {
                        forwarderFromSd = true;
                        forwarderFromNroTab = forwarderFromHomebrew = false;
                        forwarderRow = ForwarderName;
                    }
                } else if (sdAction == SdZip || sdAction == SdFileAction)
                    startSdArchive(pane,entry,path,sdAction == SdFileAction);
                else if ((sdAction == SdMove || sdAction == SdDelete) && sdProtectedPath(path))
                    snprintf(status,sizeof(status),"The running launcher cannot be moved or deleted.");
                else if (sdAction == SdProperties) {
                    snprintf(sdTransfer.source,sizeof(sdTransfer.source),"%s",path);
                    sdTransfer.directory = entry->directory;
                    sdTransfer.remove = sdTransfer.move = false;
                    sdTransfer.properties = sdPropertiesOpen = true;
                    sdTransfer.archive = SdArchiveNone;
                    sdTransfer.ok = false;
                    launchSdTransfer();
                } else if (sdAction == SdDelete) {
                    askSdDelete(path,entry->directory,false);
                } else {
                    clearSdClipboard();
                    snprintf(sdClipboard,sizeof(sdClipboard),"%s",path);
                    sdClipboardFolder = entry->directory;
                    sdClipboardMove = sdAction == SdMove;
                }
            }
        }
        return false;
    }
    if (keys & HidNpadButton_B) {
        if (sdSendMode && sdMarkedCount) {
            sdMarkedCount = 0;
            return false;
        }
        if (!sdSendMode && sdSelectionCount(pane)) {
            for (size_t i = 0; i < pane->count; ++i) pane->items[i].selected = false;
            return false;
        }
        char path[SD_PATH_SIZE], name[SD_ENTRY_NAME];
        snprintf(path,sizeof(path),"%s",pane->path);
        snprintf(name,sizeof(name),"%s",strrchr(path,'/')+1);
        if (sdParent(path)) setSdPane(pane,path,name);
        else closeSdManager();
    } else if (keys & HidNpadButton_ZR) {
        if (sdSendMode) openLanReceivers();
        else cycleSdMode();
    }
    else if ((keys & (HidNpadButton_Left | HidNpadButton_StickLLeft)) && sdMode != SdSingle) sdActive = 0;
    else if ((keys & (HidNpadButton_Right | HidNpadButton_StickLRight)) && sdMode != SdSingle) sdActive = 1;
    else if ((keys & HidNpadButton_L) && pane->count)
        pane->selection = pane->selection >= 10 ? pane->selection-10 : 0;
    else if ((keys & HidNpadButton_R) && pane->count)
        pane->selection = pane->selection+10 < pane->count ? pane->selection+10 : pane->count-1;
    else if (keys & HidNpadButton_StickL) {
        if (sdSendMode) refreshSdPanes(NULL,NULL);
        else cycleSdSort();
    }
    else if (keys & HidNpadButton_ZL) {
        sdFavoriteIndex = 0;
        sdFavoritesOpen = true;
    } else if (keys & HidNpadButton_StickR) addSdFavorite(pane);
    else if (sdSendMode && (keys & (HidNpadButton_X | HidNpadButton_Y | HidNpadButton_A))) {
        if ((keys & HidNpadButton_X) && sdMarkedCount) {
            requestLanSend(NULL,false,true);
        } else if (pane->count) {
            const SdEntry *entry = &pane->items[pane->selection];
            if ((keys & HidNpadButton_A) && entry->directory) return openSdItem(pane);
            char path[SD_PATH_SIZE];
            if (sdJoin(path,pane->path,entry->name)) {
                if (keys & HidNpadButton_Y) toggleSendMark(path,entry->directory);
                else requestLanSend(path,entry->directory,false);
            } else snprintf(status,sizeof(status),"This path is too long.");
        }
    } else if ((keys & HidNpadButton_Y) && pane->count)
        pane->items[pane->selection].selected = !pane->items[pane->selection].selected;
    else if (keys & HidNpadButton_X) {
        sdAction = nextSdAction(pane,SdActionCount-1,1);
        sdActionsOpen = true;
    }
    else if (pane->count) {
        if (keys & HidNpadButton_AnyUp) pane->selection = (pane->selection+pane->count-1)%pane->count;
        else if (keys & HidNpadButton_AnyDown) pane->selection = (pane->selection+1)%pane->count;
        else if (keys & HidNpadButton_A) {
            if (sdMediaType(&pane->items[pane->selection]) == SdMediaVideo)
                return playSdVideo(pane);
            return openSdItem(pane);
        }
    }
    return false;
}

static void *scanOrphanForwarders(void *unused)
{
    (void)unused;
    orphanResultCount = 0;
    for (size_t i = 0; i < orphanCandidateCount && !atomic_load(&orphanCancel); ++i) {
        const OrphanCandidate *candidate = &orphanCandidates[i];
        const char *path = candidate->path;
        char raw[NRO_PATH_SIZE], normalized[NRO_PATH_SIZE];
        if (!*path) {
            if (!readInstalledForwarderTarget(candidate->id,raw,sizeof(raw))) continue;
            const char *part = raw;
            while (*part == ' ' || *part == '"') ++part;
            size_t length = strcspn(part,"\"\r\n");
            int count = snprintf(normalized,sizeof(normalized),"%s%.*s",*part == '/' ? "sdmc:" : "",(int)length,part);
            if (count < 0 || count >= (int)sizeof(normalized) || strncmp(normalized,"sdmc:/",6) ||
                !nroExtension(normalized)) continue;
            path = normalized;
        }
        if (access(path,F_OK) && errno == ENOENT) orphanIds[orphanResultCount++] = candidate->id;
    }
    atomic_store(&orphanDone,true);
    return NULL;
}

static bool finishOrphanScan(void)
{
    if (!orphanScanning || !atomic_load(&orphanDone)) return false;
    pthread_join(orphanWorker,NULL);
    orphanScanning = false;
    orphanCount = orphanResultCount;
    free(orphanCandidates);
    orphanCandidates = NULL;
    return true;
}

static void openOrphanForwarders(void)
{
    view = OrphanForwarders;
    if (orphanScanning) return;
    free(orphanIds);
    orphanIds = NULL;
    orphanCount = orphanSelected = orphanCandidateCount = 0;
    if (!titleCount) return;
    orphanIds = malloc(titleCount*sizeof(*orphanIds));
    orphanCandidates = malloc(titleCount*sizeof(*orphanCandidates));
    if (!orphanIds || !orphanCandidates) {
        free(orphanCandidates);
        orphanCandidates = NULL;
        snprintf(status,sizeof(status),"Could not allocate the missing-target list.");
        return;
    }
    json_t *paths = json_object_get(library,"forwarderPaths");
    for (size_t i = 0; i < titleCount; ++i) {
        if (titles[i].nroPath[0] || titles[i].id == ownTitle) continue;
        char id[17];
        titleKey(titles[i].id,id);
        const char *path = json_string_value(json_object_get(paths,id));
        bool tracked = path && !strncmp(path,"sdmc:/",6) && strlen(path) < NRO_PATH_SIZE &&
            forwarderTitleId(path) == titles[i].id;
        if (!tracked && !isForwarder(i)) continue;
        OrphanCandidate *entry = &orphanCandidates[orphanCandidateCount++];
        entry->id = titles[i].id;
        snprintf(entry->path,sizeof(entry->path),"%s",tracked ? path : "");
    }
    atomic_store(&orphanDone,false);
    atomic_store(&orphanCancel,false);
    pthread_attr_t attrs;
    if (!pthread_attr_init(&attrs)) {
        if (!pthread_attr_setstacksize(&attrs,0x20000))
            orphanScanning = pthread_create(&orphanWorker,&attrs,scanOrphanForwarders,NULL) == 0;
        pthread_attr_destroy(&attrs);
    }
    if (!orphanScanning) {
        free(orphanCandidates);
        orphanCandidates = NULL;
        snprintf(status,sizeof(status),"Could not start the missing-target check.");
    }
}

static const char *automaticGenre(size_t index)
{
    static const struct { const char *folder; const char *words[17]; } rules[] = {
        {"Emulators", {"retroarch","ppsspp","melonds","mgba","mupen","duckstation","flycast","yuzu","dolphin","scummvm","fceumm","snes9x","yabasanshiro","retroarch"}},
        {"Apps", {"file manager","switch launcher","homebrew menu","sphaira","dbi","tinwoo","goldleaf","edizon","checkpoint","jk sav","jksv","daybreak","icon crop","app store","theme installer"}},
        {"Racing", {"mario kart","racing","racer","asphalt","need for speed","burnout","grid autosport","hot wheels","wreckfest","trackmania"}},
        {"Sports", {"fifa","ea sports","nba","football","tennis","golf","baseball","skiing","basketball","rocket league","wrestling","sports"}},
        {"Fighting", {"street fighter","mortal kombat","smash bros","tekken","king of fighters","guilty gear","blazblue","fighters","fighting","xenoverse"}},
        {"Shooters", {"splatoon","doom","quake","borderlands","bioshock","call of duty","sniper","wolfenstein","timesplitters","metro redux"}},
        {"Role-playing", {"pokemon","pokémon","final fantasy","dragon quest","xenoblade","persona","octopath","ys vi","skyrim","witcher","shin megami","atelier","chronicles"}},
        {"Puzzle", {"tetris","puyo","picross","puzzle","sudoku","baba is you","lumines"}},
        {"Platformers", {"super mario","sonic","kirby","donkey kong","rayman","celeste","meat boy","yoshi","crash bandicoot","shovel knight"}},
        {"Strategy & Simulation", {"civilization","age of empires","fire emblem","advance wars","stardew valley","animal crossing","cities","two point","farming simulator","strategy","simulation"}},
        {"Action & Adventure", {"zelda","metroid","resident evil","assassin","batman","tomb raider","bayonetta","devil may cry","monster hunter","adventure","hollow knight"}}
    };
    for (size_t i = 0; i < sizeof(rules)/sizeof(*rules); ++i)
        for (size_t j = 0; j < sizeof(rules[i].words)/sizeof(*rules[i].words) && rules[i].words[j]; ++j)
            if (matchesSearch(titles[index].name,rules[i].words[j])) return rules[i].folder;
    return isForwarder(index) || titles[index].nroPath[0] ? "Other Homebrew" : "Other Games";
}

static void organizeGenres(void)
{
    if (!titleCount) {
        snprintf(status,sizeof(status),"No titles in the current games list.");
        return;
    }
    json_t *before = json_deep_copy(library);
    bool ok = before != NULL;
    int created = 0;
    size_t added = 0;
    for (size_t i = 0; ok && i < titleCount; ++i) {
        if (titles[i].nroPath[0]) continue;
        const char *genre = automaticGenre(i);
        int folder = 1, count = folderCount();
        for (; folder <= count; ++folder)
            if (!strcasecmp(folderName(folder),genre)) break;
        if (folder > count) {
            if (count >= MAX_FOLDERS) {
                commit(before,false);
                snprintf(status,sizeof(status),"Need more folder slots. No changes were saved.");
                return;
            }
            ok = !json_array_append_new(folders(),json_string(genre));
            if (!ok) break;
            ++created;
        }
        if (includesFolder(shortcutFolders(i),folder)) continue;
        ok = addFolderMembership(i,folder);
        if (ok) ++added;
    }
    if (ok && !added && !created) {
        json_decref(before);
        snprintf(status,sizeof(status),"Genre folders are already up to date.");
        return;
    }
    if (commit(before,ok))
        snprintf(status,sizeof(status),"Created %d folders. Added %zu titles.",created,added);
}

static BatchState readBatchState(u64 id)
{
    bool installed = false;
    if (R_FAILED(nsIsAnyApplicationEntityInstalled(id,&installed))) return BatchUnknown;
    for (s32 offset = 0;;) {
        NsApplicationContentMetaStatus records[8];
        s32 count = 0;
        if (R_FAILED(nsListApplicationContentMetaStatus(id,offset,records,8,&count)) ||
            count < 0 || count > 8) return installed ? BatchInstalled : BatchUnknown;
        for (s32 i = 0; i < count; ++i)
            if (records[i].storageID == NcmStorageId_GameCard && !installed) return BatchGameCard;
        if (count < 8) break;
        offset += count;
    }
    return installed ? BatchInstalled : BatchArchived;
}

static void closeBatch(void)
{
    if (batchNs) nsExit();
    batchNs = false;
    free(batchEntries);
    batchEntries = NULL;
    batchCount = batchCursor = batchChecked = 0;
}

static void openBatch(void)
{
    closeBatch();
    view = BatchTitles;
    batchArchivedOnly = true;
    batchNs = R_SUCCEEDED(nsInitialize());
    if (!batchNs) {
        snprintf(status,sizeof(status),"Could not read HOME Menu titles.");
        return;
    }
    size_t capacity = 0;
    for (s32 offset = 0;;) {
        NsApplicationRecord records[64];
        s32 count = 0;
        if (R_FAILED(nsListApplicationRecord(records,64,offset,&count)) || count < 0 || count > 64) {
            snprintf(status,sizeof(status),"Could not finish reading HOME Menu titles.");
            break;
        }
        for (s32 i = 0; i < count; ++i) {
            u64 id = records[i].application_id;
            if (!id || id == ownTitle) continue;
            if (batchCount == capacity) {
                size_t next = capacity ? capacity*2 : 64;
                BatchEntry *list = realloc(batchEntries,next*sizeof(*list));
                if (!list) {
                    snprintf(status,sizeof(status),"Not enough memory to list more titles.");
                    return;
                }
                batchEntries = list;
                capacity = next;
            }
            BatchEntry *entry = &batchEntries[batchCount++];
            *entry = (BatchEntry){.id=id};
            size_t index = catalogTitleIndex(id);
            if (index < titleCount) snprintf(entry->name,sizeof(entry->name),"%s",titles[index].name);
            else titleKey(id,entry->name);
        }
        if (count < 64) break;
        offset += count;
    }
}

static bool updateBatch(void)
{
    if (!batchNs) return false;
    if (!batchDeleting && batchChecked < batchCount && view == BatchTitles) {
        BatchEntry *entry = &batchEntries[batchChecked++];
        entry->state = readBatchState(entry->id);
        char hex[17];
        titleKey(entry->id,hex);
        if (!strcmp(entry->name,hex)) {
            NsApplicationControlData *data = malloc(sizeof(*data));
            u64 bytes = 0;
            NacpLanguageEntry *language = NULL;
            if (data && R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_CacheOnly,
                entry->id,data,sizeof(*data),&bytes)) && bytes >= sizeof(data->nacp) &&
                R_SUCCEEDED(nacpGetLanguageEntry(&data->nacp,&language)) && language && language->name[0])
                snprintf(entry->name,sizeof(entry->name),"%.*s",(int)sizeof(language->name),language->name);
            free(data);
        }
        return true;
    }
    if (!batchDeleting) return false;
    while (batchWork < batchCount && !batchEntries[batchWork].marked) ++batchWork;
    if (batchWork < batchCount) {
        BatchEntry *entry = &batchEntries[batchWork++];
        Result rc, homeResult = 0;
        BatchState current = readBatchState(entry->id);
        if (entry->state == BatchArchived && current != BatchArchived) {
            entry->state = current;
            ++batchFailed;
            return true;
        }
        if (current == BatchArchived) {
            rc = deleteHomeRecord(entry->id);
            if (R_FAILED(rc) && homeRecordAbsent(entry->id)) rc = 0;
        } else rc = uninstallHomeId(entry->id,&homeResult);
        entry->removed = R_SUCCEEDED(rc);
        if (entry->removed) {
            ++batchRemoved;
            if (R_FAILED(homeResult)) ++batchWarnings;
        } else ++batchFailed;
        return true;
    }
    size_t kept = 0, checked = 0;
    bool changed = false;
    for (size_t i = 0; i < batchCount; ++i) {
        if (!batchEntries[i].removed) {
            if (i < batchChecked) ++checked;
            batchEntries[kept++] = batchEntries[i];
            continue;
        }
        size_t index = catalogTitleIndex(batchEntries[i].id);
        if (index < titleCount) {
            forgetCatalogTitle(index);
            changed = true;
        }
    }
    bool saved = !changed || saveUninstalledTitles();
    batchCount = kept;
    batchChecked = checked;
    batchCursor = 0;
    batchDeleting = false;
    storageSpaceStale = true;
    view = BatchTitles;
    snprintf(status,sizeof(status),"Removed %zu. Failed %zu.%s%s",batchRemoved,batchFailed,
        batchWarnings ? " Some HOME icons may remain." : "",saved ? "" : " Cache save failed.");
    return true;
}

static void queueLauncherUpdate(bool apply, bool downgrade)
{
    if (launcherUpdateBusy || launcherUpdate.installed) return;
    if (!apply && !launcherUpdateSetup(&launcherUpdate,ownNroPath)) {
        snprintf(status,sizeof(status),"Could not create the Update folder.");
        return;
    }
    if (apply) {
        audioUpdate(false);
        audioNext();
        if (!mediaUnmountAssets()) {
            snprintf(status,sizeof(status),"Could not release the launcher file for updating.");
            return;
        }
    }
    launcherUpdate.applying = apply;
    launcherUpdate.allowDowngrade = downgrade;
    launcherDowngradeConfirm = launcherUpdateDeleteConfirm = false;
    atomic_store(&launcherUpdate.done,false);
    pthread_attr_t attributes;
    if (!pthread_attr_init(&attributes)) {
        if (!pthread_attr_setstacksize(&attributes,0x20000))
            launcherUpdateBusy = pthread_create(&launcherUpdateThread,&attributes,launcherUpdateRun,&launcherUpdate) == 0;
        pthread_attr_destroy(&attributes);
    }
    if (!launcherUpdateBusy) {
        if (apply) mediaMountAssets();
        snprintf(status,sizeof(status),"Could not start the updater.");
    }
}

static bool finishLauncherUpdate(void)
{
    if (!launcherUpdateBusy || !atomic_load(&launcherUpdate.done)) return false;
    pthread_join(launcherUpdateThread,NULL);
    launcherUpdateBusy = false;
    if (launcherUpdate.applying) mediaMountAssets();
    snprintf(status,sizeof(status),"%s",launcherUpdate.message);
    return true;
}

static bool fileTransferActive(void)
{
    return (launcherUpdateBusy && launcherUpdate.applying) || sdTransferring || sdSending || nspInstalling || mtpActive ||
        atomic_load(&lanReceiver.state) == ReceiveBusy;
}

static void protectTransferFromSleep(bool active)
{
    static bool activePreviously, changedAutoSleep;
    if (active == activePreviously) return;
    activePreviously = active;
    if (active) {
        bool autoSleepDisabled;
        if (R_SUCCEEDED(appletIsAutoSleepDisabled(&autoSleepDisabled)) && !autoSleepDisabled)
            changedAutoSleep = R_SUCCEEDED(appletSetAutoSleepDisabled(true));
    } else if (changedAutoSleep && R_SUCCEEDED(appletSetAutoSleepDisabled(false))) {
        changedAutoSleep = false;
    }
}

static void toggleBrowsingMusic(void)
{
    if (audioEnabled("musicEnabled")) {
        audioToggleMusicPause();
    } else {
        json_t *before = json_deep_copy(library);
        if (commit(before,before && !json_object_set_new(library,"musicEnabled",json_true())))
            applyAudioSettings();
    }
}

static void stopUsbMtp(void)
{
    if (!mtpActive) return;
    mtpStop();
    mtpActive = mtpScreenBlack = false;
    if (mtpRestoreReceive) atomic_store(&lanReceiver.accepting,true);
    storageSpaceStale = true;
}

static void openUsbMtp(void)
{
    if (mtpActive) return;
    if (launcherUpdateBusy || sdSending || sdTransferring || nspInstalling || batchDeleting || iconToolWorking || scanning ||
        atomic_load(&lanReceiver.state) != ReceiveListening) {
        snprintf(status,sizeof(status),"Wait for the current operation to finish.");
        return;
    }
    mtpRestoreReceive = atomic_exchange(&lanReceiver.accepting,false);
    updateSdSpace();
    mtpSetOverwrite(option("mtpOverwrite"));
    if (!mtpStart()) {
        if (mtpRestoreReceive) atomic_store(&lanReceiver.accepting,true);
        snprintf(status,sizeof(status),"Could not open the USB device. Close any other USB mode and retry.");
        return;
    }
    mtpActive = true;
    mtpReturnView = view;
    view = UsbMtp;
}

static void showLibraryTab(int folder, int section)
{
    tab = folder;
    librarySection = section;
    nroCursor = selected = 0;
    if (onNroSection() && !homebrewInitialized) {
        homebrewInitialized = true;
        homebrewQuickScan = true;
        homebrewScanFailed = !startHomebrewTask(false);
    }
    rebuild();
}

static bool confirmDelete;

static void loadRecentGames(void)
{
    status[0] = 0;
    if (R_FAILED(nsInitialize())) {
        snprintf(status,sizeof(status),"Horizon application records are unavailable.");
        return;
    }

    RecentGame *games = NULL;
    size_t count = 0, capacity = 0;
    NsApplicationControlData *data = NULL;
    bool ok = true;
    for (s32 offset = 0; ok;) {
        NsApplicationRecord records[64];
        s32 found = 0;
        Result result = nsListApplicationRecord(records,64,offset,&found);
        if (R_FAILED(result) || found < 0 || found > 64) {
            ok = false;
            break;
        }
        if (!found) break;
        if (count+(size_t)found > capacity) {
            capacity = count+(size_t)found;
            RecentGame *grown = realloc(games,capacity*sizeof(*games));
            if (!grown) {
                ok = false;
                break;
            }
            games = grown;
        }
        for (s32 i = 0; i < found; ++i) {
            u64 id = records[i].application_id;
            if (!id) continue;
            RecentGame *game = &games[count++];
            game->id = id;
            size_t catalogIndex = catalogTitleIndex(id);
            if (catalogIndex < titleCount) {
                snprintf(game->name,sizeof(game->name),"%s",titles[catalogIndex].name);
                continue;
            }
            if (!data) data = malloc(sizeof(*data));
            u64 bytes = 0;
            NacpLanguageEntry *language = NULL;
            if (data && R_SUCCEEDED(nsGetApplicationControlData(NsApplicationControlSource_CacheOnly,id,data,sizeof(*data),&bytes)) &&
                bytes >= sizeof(data->nacp) && R_SUCCEEDED(nacpGetLanguageEntry(&data->nacp,&language)) &&
                language && language->name[0])
                snprintf(game->name,sizeof(game->name),"%.*s",(int)sizeof(language->name),language->name);
            else titleKey(id,game->name);
        }
        offset += found;
        if (found < 64) break;
    }
    free(data);
    nsExit();
    if (!ok) {
        free(games);
        snprintf(status,sizeof(status),"Could not read the HOME Menu list.");
        return;
    }

    u64 selectedId = recentCount ? recentGames[recentRow].id : 0;
    free(recentGames);
    recentGames = games;
    clearRecentIcons();
    recentCount = count;
    recentRow = 0;
    for (size_t i = 0; selectedId && i < count; ++i) {
        if (games[i].id != selectedId) continue;
        recentRow = i;
        break;
    }
}

static bool openLauncherOption(int option)
{
    switch (option) {
        case OptionGame:
            if (visibleCount) openGameOptions();
            return false;
        case OptionColors: {
            view = Colors;
            menuSelected = 0;
            return false;
        }
        case OptionControls:
            controlsGuideOpen = false;
            view = Controls;
            menuSelected = 0;
            return false;
        case OptionAudio:
            view = Audio;
            menuSelected = 0;
            return false;
        case OptionDatabase:
            view = Database;
            menuSelected = 0;
            return false;
        case OptionHomebrew:
            view = HomebrewList;
            homebrewFirstRow = 0;
            homebrewFocusTime = SDL_GetTicks();
            if (!homebrewInitialized) {
                homebrewInitialized = true;
                homebrewQuickScan = true;
                homebrewScanFailed = !startHomebrewTask(false);
            }
            return false;
        case OptionRecentGames:
            loadRecentGames();
            view = RecentGames;
            return false;
        case OptionAutoGenre:
            view = ConfirmAutoGenre;
            return false;
        case OptionSdManager:
            openSdManager(false);
            return false;
        case OptionSdFavorites:
            openSdManager(false);
            if (view == SdManager) {
                sdFavoriteIndex = 0;
                sdFavoritesOpen = sdFavoritesFromOptions = true;
            }
            return false;
        case OptionSendFiles:
            openSdManager(true);
            return false;
        case OptionLauncherUpdate:
            view = LauncherUpdater;
            launcherDowngradeConfirm = launcherUpdateDeleteConfirm = false;
            launcherBackupsOpen = launcherBackupDeleteConfirm = false;
            queueLauncherUpdate(false,false);
            return false;
        case OptionUsbMtp:
            openUsbMtp();
            return false;
        case OptionLanSettings:
            view = LanSettings;
            lanTrustList = false;
            menuSelected = 0;
            return false;
        case OptionIconTools:
            iconToolTitle = visibleCount ? titles[visible[selected]].id : 0;
            iconToolRow = SaveSelectedIcon;
            view = IconTools;
            return false;
        case OptionAlbum:
            refreshAlbumOptions();
            albumConfirm = false;
            view = AlbumOptions;
            return false;
        case OptionInstallNsp:
            nspFromSd = false;
            browsingIcons = false;
            browsingTemplates = true;
            if (openBrowserDirectory("sdmc:/switch/SwitchLauncher/forwarders") ||
                openBrowserDirectory("sdmc:/")) {
                status[0] = 0;
                nspBrowserNeedsRestore = false;
                view = NspBrowser;
            }
            return false;
        case OptionForwarder:
            forwarderFromHomebrew = false;
            forwarderCopyOpen = false;
            view = ForwarderMenu;
            forwarderRow = forwarderTarget[0] ? ForwarderInstall : ForwarderType;
            if (!forwarderPreview) updateForwarderPreview();
            return false;
        case OptionSearch:
            searchGames(false);
            break;
        case OptionLaunchers:
            view = Launchers;
            menuSelected = activeLauncher()-1;
            return false;
        case OptionFavorite:
            toggleFavorite();
            break;
        case OptionReorder:
            view = Reorder;
            return false;
        case OptionRename:
            editFolder(true);
            break;
        case OptionDelete:
            if (!confirmDelete) {
                confirmDelete = true;
                snprintf(status, sizeof(status), "A again to delete. Shortcuts stay in All.");
                return false;
            }
            deleteFolder();
            break;
    }
    view = Library;
    return false;
}

static bool openShortcutOption(int option)
{
    if (onlineBusy) {
        snprintf(status,sizeof(status),"Wait for the current operation before opening an option.");
        return false;
    }
    if (view == OnlineIcons) clearOnlineIcon();
    if (view == ConfirmNroIcon) clearIconReplacement();
    if (view == BatchTitles || view == ConfirmBatchUninstall) closeBatch();
    if (view == SdManager || forwarderFromSd || (view == ConfirmNsp && nspFromSd)) closeSdManager();
    iconFavoritesOpen = false;
    forwarderCopyOpen = false;
    nspFromSd = nspBrowserNeedsRestore = false;
    confirmDelete = optionsReordering = false;
    view = Options;
    menuSelected = optionsRow(option);
    status[0] = 0;
    return openLauncherOption(option);
}

static bool input(u64 keys)
{
    if (view == RecentGames && !(keys & HidNpadButton_Plus)) {
        bool horizontal = option("recentGamesHorizontal");
        size_t pageSize = horizontal ? RecentGameStrip : RecentGamePage;
        if (keys & HidNpadButton_B) {
            view = Options;
            menuSelected = optionsRow(OptionRecentGames);
            status[0] = 0;
        } else if (keys & HidNpadButton_StickR) loadRecentGames();
        else if ((keys & HidNpadButton_X) && recentCount) {
            size_t index = catalogTitleIndex(recentGames[recentRow].id);
            if (index < titleCount) {
                moving = index;
                gameOptionsOrigin = RecentGames;
                openedFromGameOptions = true;
                menuSelected = GameCopy;
                status[0] = 0;
                view = GameOptions;
            } else snprintf(status,sizeof(status),"Refresh the games database to use actions for this title.");
        }
        else if (keys & HidNpadButton_Y) {
            json_t *before = json_deep_copy(library);
            commit(before,before && !json_object_set_new(library,"recentGamesHorizontal",json_boolean(!horizontal)));
        }
        else if (recentCount) {
            if (keys & HidNpadButton_A)
                return launchTitleEntry(&(Title){.id=recentGames[recentRow].id});
            if (keys & (horizontal ? HidNpadButton_AnyLeft : HidNpadButton_AnyUp))
                recentRow = (recentRow+recentCount-1)%recentCount;
            else if (keys & (horizontal ? HidNpadButton_AnyRight : HidNpadButton_AnyDown))
                recentRow = (recentRow+1)%recentCount;
            else if (keys & HidNpadButton_L) recentRow = recentRow >= pageSize ? recentRow-pageSize : 0;
            else if (keys & HidNpadButton_R)
                recentRow = recentRow+pageSize < recentCount ? recentRow+pageSize : recentCount-1;
        }
        return false;
    }
    if (!keys) return false;
    u64 arrange = option("swapXStick") ? HidNpadButton_X : HidNpadButton_StickL;
    u64 move = option("swapXStick") ? HidNpadButton_StickL : HidNpadButton_X;
    status[0] = 0;
    if (view == LauncherUpdater) {
        if (launcherUpdateBusy) return false;
        if (launcherBackupsOpen && !(keys & HidNpadButton_Plus)) {
            if (launcherBackupDeleteConfirm) {
                if (keys & HidNpadButton_B) launcherBackupDeleteConfirm = false;
                else if (keys & HidNpadButton_A) {
                    launcherBackupDeleteConfirm = false;
                    if (launcherUpdateDeleteBackup(&launcherUpdate,launcherBackups[launcherBackupRow].name)) {
                        --launcherBackupCount;
                        memmove(launcherBackups+launcherBackupRow,launcherBackups+launcherBackupRow+1,
                            (launcherBackupCount-launcherBackupRow)*sizeof(*launcherBackups));
                        if (launcherBackupRow && launcherBackupRow == launcherBackupCount) --launcherBackupRow;
                        snprintf(status,sizeof(status),"Backup deleted.");
                    } else snprintf(status,sizeof(status),"Could not delete this backup.");
                }
            } else if (keys & HidNpadButton_B) {
                launcherBackupsOpen = false;
                status[0] = 0;
            } else if (launcherBackupCount) {
                if (keys & HidNpadButton_Y) launcherBackupDeleteConfirm = true;
                else if (keys & HidNpadButton_AnyUp)
                    launcherBackupRow = (launcherBackupRow+launcherBackupCount-1)%launcherBackupCount;
                else if (keys & HidNpadButton_AnyDown)
                    launcherBackupRow = (launcherBackupRow+1)%launcherBackupCount;
            }
            return false;
        }
        if (keys & HidNpadButton_Plus) {
            launcherDowngradeConfirm = launcherUpdateDeleteConfirm = false;
            launcherBackupsOpen = launcherBackupDeleteConfirm = false;
            view = Library;
        } else if (keys & HidNpadButton_B) {
            if (launcherDowngradeConfirm || launcherUpdateDeleteConfirm)
                launcherDowngradeConfirm = launcherUpdateDeleteConfirm = false;
            else {
                view = Options;
                menuSelected = optionsRow(OptionLauncherUpdate);
            }
        } else if (launcherUpdateDeleteConfirm) {
            if (keys & HidNpadButton_A) {
                launcherUpdateDeleteConfirm = false;
                char parent[SD_PATH_SIZE];
                snprintf(parent,sizeof(parent),"%s",launcherUpdate.candidate);
                if (sdParent(parent) && !strcasecmp(parent,launcherUpdate.directory) &&
                    !unlink(launcherUpdate.candidate)) queueLauncherUpdate(false,false);
                else snprintf(status,sizeof(status),"Could not delete the update file.");
            }
        } else if ((keys & HidNpadButton_X) && !launcherDowngradeConfirm) {
            free(launcherBackups);
            launcherBackups = NULL;
            launcherBackupCount = launcherBackupRow = 0;
            launcherBackupsOpen = true;
            status[0] = 0;
            if (!launcherUpdateListBackups(&launcherUpdate,&launcherBackups,&launcherBackupCount))
                snprintf(status,sizeof(status),"Could not read the launcher backup folder.");
        } else if ((keys & HidNpadButton_Y) && !launcherDowngradeConfirm &&
            launcherUpdate.candidate[0] && !launcherUpdate.installed) {
            launcherUpdateDeleteConfirm = true;
        } else if ((keys & HidNpadButton_R) && !launcherDowngradeConfirm) queueLauncherUpdate(false,false);
        else if ((keys & HidNpadButton_A) && launcherUpdate.installed) {
            if (fileTransferActive() || iconToolWorking || batchDeleting) {
                snprintf(status,sizeof(status),"Wait for the current operation before reopening.");
                return false;
            }
            if (!envHasNextLoad()) return true;
            char args[SD_PATH_SIZE+3];
            snprintf(args,sizeof(args),"\"%s\"",launcherUpdate.target);
            Result result = envSetNextLoad(launcherUpdate.target,args);
            if (R_SUCCEEDED(result)) return true;
            snprintf(status,sizeof(status),"Could not reopen the launcher (0x%08X).",result);
        }
        else if ((keys & HidNpadButton_A) && !launcherUpdate.installed &&
            (launcherUpdate.comparison == UpdateNewer || launcherUpdate.comparison == UpdateOlder)) {
            if (launcherUpdate.comparison == UpdateOlder && !launcherDowngradeConfirm)
                launcherDowngradeConfirm = true;
            else if (fileTransferActive() || iconToolWorking || batchDeleting)
                snprintf(status,sizeof(status),"Wait for the current operation to finish.");
            else queueLauncherUpdate(true,launcherDowngradeConfirm);
        }
        return false;
    }
    if (view == UsbMtp) {
        if (keys & HidNpadButton_Y) {
            mtpScreenBlack = !mtpScreenBlack;
            return false;
        }
        if (mtpScreenBlack) return false;
        if (keys & HidNpadButton_L) {
            json_int_t count = sizeof(mtpBadgeColors)/sizeof(*mtpBadgeColors);
            json_int_t color = json_integer_value(json_object_get(library,"mtpBadgeColor")) % count;
            json_t *before = json_deep_copy(library);
            commit(before,before && !json_object_set_new(library,"mtpBadgeColor",json_integer((color+count+1)%count)));
        }
        if (keys & HidNpadButton_X) {
            bool enabled = !option("mtpOverwrite");
            json_t *before = json_deep_copy(library);
            if (commit(before,before && !json_object_set_new(library,"mtpOverwrite",json_boolean(enabled))))
                mtpSetOverwrite(enabled);
        }
        if (keys & (HidNpadButton_B | HidNpadButton_Plus)) {
            MtpStatus usb = mtpStatus();
            if (usb.connected && usb.transferring)
                snprintf(status,sizeof(status),"Let the current USB transfer finish first.");
            else {
                stopUsbMtp();
                view = keys & HidNpadButton_Plus ? Library : mtpReturnView;
                if (mtpReturnView == SdManager && !sdPreviewOpen && !sdActionsOpen)
                    refreshSdPanes(NULL,NULL);
            }
        }
        return false;
    }
    if ((keys & HidNpadButton_Plus) &&
        (modalVisible() || view == SdManager || view == Reorder || view == ReorderApps)) {
        if (nspInstalling || batchDeleting || iconToolWorking || sdTransferring || sdSending || onlineBusy) {
            snprintf(status,sizeof(status),"Wait for the current operation to finish.");
            return false;
        }
        if (view == OnlineIcons) clearOnlineIcon();
        if (view == ConfirmNroIcon) clearIconReplacement();
        if (view == BatchTitles || view == ConfirmBatchUninstall) closeBatch();
        if (view == SdManager || forwarderFromSd || (view == ConfirmNsp && nspFromSd)) closeSdManager();
        iconFavoritesOpen = false;
        forwarderCopyOpen = false;
        nspFromSd = nspBrowserNeedsRestore = false;
        confirmDelete = optionsReordering = false;
        view = Library;
        return false;
    }
    if (view == ConfirmBatchUninstall) {
        if (batchDeleting) return false;
        if (keys & HidNpadButton_B) view = BatchTitles;
        else if (keys & HidNpadButton_A) {
            applyRefresh();
            if (scanning) snprintf(status,sizeof(status),"Wait for the database check to finish.");
            else {
                batchWork = batchRemoved = batchFailed = batchWarnings = 0;
                batchDeleting = true;
            }
        }
        return false;
    }
    if (view == BatchTitles) {
        size_t count = batchVisibleCount();
        if (keys & HidNpadButton_B) {
            closeBatch();
            menuSelected = 3;
            view = Database;
        } else if (keys & HidNpadButton_X) {
            batchArchivedOnly = !batchArchivedOnly;
            batchCursor = 0;
        } else if (count && (keys & HidNpadButton_AnyUp)) batchCursor = (batchCursor+count-1)%count;
        else if (count && (keys & HidNpadButton_AnyDown)) batchCursor = (batchCursor+1)%count;
        else if (count && (keys & HidNpadButton_A)) {
            BatchEntry *entry = batchVisibleEntry(batchCursor);
            entry->marked = !entry->marked;
        } else if ((keys & HidNpadButton_Y) && batchMarkedCount()) view = ConfirmBatchUninstall;
        return false;
    }
    if (view == ConfirmLauncherDelete) {
        if (keys & HidNpadButton_B) view = Launchers;
        else if ((keys & HidNpadButton_A) && deleteLauncher(menuSelected+1)) view = Launchers;
        return false;
    }
    if (view == ConfirmAutoGenre) {
        if (keys & (HidNpadButton_A | HidNpadButton_B)) {
            view = Options;
            menuSelected = optionsRow(OptionAutoGenre);
            if (!(keys & HidNpadButton_B)) organizeGenres();
        }
        return false;
    }
    if (view == ConfirmBulkAdd) {
        if ((keys & HidNpadButton_B) || ((keys & HidNpadButton_A) && bulkAddShortcuts())) view = Picker;
        return false;
    }
    if (view == SdManager) return sdManagerInput(keys);
    if (view == LanSettings) {
        if (lanTrustList) {
            size_t count = json_array_size(trustedLanSenders());
            if (keys & HidNpadButton_B) lanTrustList = false;
            else if (count && (keys & HidNpadButton_AnyUp)) lanTrustIndex = (lanTrustIndex+count-1)%count;
            else if (count && (keys & HidNpadButton_AnyDown)) lanTrustIndex = (lanTrustIndex+1)%count;
            else if (count && (keys & HidNpadButton_X)) {
                json_t *before = json_deep_copy(library);
                if (commit(before,before && !json_array_remove(trustedLanSenders(),lanTrustIndex)) &&
                    lanTrustIndex+1 == count && lanTrustIndex) --lanTrustIndex;
            }
            return false;
        }
        if (keys & HidNpadButton_B) {
            view = Options;
            menuSelected = optionsRow(OptionLanSettings);
        } else if (keys & HidNpadButton_AnyUp) menuSelected = (menuSelected+LanSettingsCount-1)%LanSettingsCount;
        else if (keys & HidNpadButton_AnyDown) menuSelected = (menuSelected+1)%LanSettingsCount;
        else if (keys & HidNpadButton_X) audioNotification(transferSound());
        else if (keys & HidNpadButton_A) {
            if (menuSelected == LanReceiveFolder) {
                openSdManager(false);
                if (view == SdManager) {
                    sdReceivePicker = true;
                    if (strcmp(receiveDirectory(),RECEIVED_DEFAULT))
                        setSdPane(&sdPanes[0],receiveDirectory(),NULL);
                }
            } else if (menuSelected == LanNotifySound) {
                json_t *before = json_deep_copy(library);
                if (commit(before,before && !json_object_set_new(library,"transferSound",
                    json_integer((transferSound()+1)%NotificationCount)))) audioNotification(transferSound());
            } else if (menuSelected == LanTrustedSenders) {
                lanTrustList = true;
                lanTrustIndex = 0;
            } else if (lanReceiving && atomic_load(&lanReceiver.accepting)) {
                if (atomic_load(&lanReceiver.state) == ReceiveBusy)
                    snprintf(status,sizeof(status),"Wait for the incoming transfer to finish.");
                else atomic_store(&lanReceiver.accepting,false);
            } else enableLanReceiving();
        }
        return false;
    }
    if (view == OrphanForwarders) {
        if (keys & HidNpadButton_B) view = HomebrewList;
        else if (orphanCount && (keys & HidNpadButton_AnyUp))
            orphanSelected = (orphanSelected+orphanCount-1)%orphanCount;
        else if (orphanCount && (keys & HidNpadButton_AnyDown))
            orphanSelected = (orphanSelected+1)%orphanCount;
        else if (orphanCount && (keys & HidNpadButton_A)) {
            moving = catalogTitleIndex(orphanIds[orphanSelected]);
            if (moving < titleCount) {
                uninstallFromOrphans = true;
                uninstallFromPicker = false;
                uninstallIsForwarder = true;
                uninstallFolder[0] = 0;
                view = ConfirmUninstall;
            }
        }
        return false;
    }
    if (view == IconTools) {
        if (keys & HidNpadButton_B) {
            view = Options;
            menuSelected = optionsRow(OptionIconTools);
        } else if (keys & HidNpadButton_AnyUp) iconToolRow = (iconToolRow+IconToolCount-1)%IconToolCount;
        else if (keys & HidNpadButton_AnyDown) iconToolRow = (iconToolRow+1)%IconToolCount;
        else if (keys & HidNpadButton_A) {
            if (iconToolRow == SaveSelectedIcon || iconToolRow == SaveSelectedIconToFolder)
                saveSelectedIcon(iconToolRow == SaveSelectedIconToFolder);
            else if (iconToolRow == SearchOnlineIcon) openOnlineIcons();
            else {
                browsingIcons = browsingTemplates = false;
                if (openBrowserDirectory("sdmc:/switch") || openBrowserDirectory("sdmc:/")) view = IconToolBrowser;
            }
        }
        return false;
    }
    if (view == NroIconSource) {
        if (keys & HidNpadButton_B) view = nroTabAction ? NroActions : IconTools;
        else if (keys & HidNpadButton_X) openOnlineIcons();
        else if (keys & HidNpadButton_A) {
            browsingIcons = true;
            browsingTemplates = false;
            if (openBrowserDirectory(ICON_IMAGE_FOLDER) || openBrowserDirectory("sdmc:/")) view = IconToolBrowser;
        }
        return false;
    }
    if (view == ConfirmNroIcon) {
        if (iconToolWorking) return false;
        if (keys & HidNpadButton_B) {
            clearIconReplacement();
            view = NroIconSource;
        } else if (keys & HidNpadButton_A) startIconReplacement();
        else if (iconToolCanEditAuthor && (keys & HidNpadButton_Y)) {
            snprintf(iconToolAuthor,sizeof(iconToolAuthor),"Zumoly");
            iconToolAuthorEdited = true;
        } else if (iconToolCanEditAuthor && (keys & HidNpadButton_X)) {
            char author[NRO_AUTHOR_SIZE];
            if (keyboard("NRO author",NULL,iconToolAuthor,author,sizeof(author),NRO_AUTHOR_SIZE-1)) {
                snprintf(iconToolAuthor,sizeof(iconToolAuthor),"%s",author);
                iconToolAuthorEdited = true;
            }
        }
        return false;
    }
    if (view == SelectHomebrewForwarder) {
        size_t count = homebrewForwarderCount()+1;
        if (keys & HidNpadButton_B) view = ConfirmHomebrewUninstall;
        else if (keys & HidNpadButton_AnyUp) homebrewForwarderRow = (homebrewForwarderRow+count-1)%count;
        else if (keys & HidNpadButton_AnyDown) homebrewForwarderRow = (homebrewForwarderRow+1)%count;
        else if (keys & HidNpadButton_A) {
            size_t index = homebrewForwarderRow ? homebrewForwarderIndex(homebrewForwarderRow-1) : titleCount;
            homebrewForwarder = index < titleCount ? titles[index].id : 0;
            view = ConfirmHomebrewUninstall;
        }
        return false;
    }
    if (view == LaunchShortcut) {
        if (shortcutChoosing) {
            size_t count = shortcutApps ? titleCount : OptionFavorite;
            if (keys & HidNpadButton_B) shortcutChoosing = false;
            else if (keys & HidNpadButton_X) {
                shortcutApps = !shortcutApps;
                shortcutChoice = 0;
                const json_t *entry = launchSlot(menuSelected);
                int option = shortcutOption(entry);
                if (!shortcutApps && option >= 0) shortcutChoice = (size_t)option;
                if (shortcutApps) {
                    const char *id = json_string_value(json_object_get(entry,"id"));
                    for (size_t i = 0; id && i < titleCount; ++i) {
                        char candidate[17];
                        titleKey(titles[i].id,candidate);
                        if (strcmp(candidate,id)) continue;
                        shortcutChoice = i;
                        break;
                    }
                }
            } else if (count) {
                if (keys & HidNpadButton_AnyUp) shortcutChoice = (shortcutChoice+count-1)%count;
                else if (keys & HidNpadButton_AnyDown) shortcutChoice = (shortcutChoice+1)%count;
                else if (keys & HidNpadButton_L) shortcutChoice = shortcutChoice >= 7 ? shortcutChoice-7 : 0;
                else if (keys & HidNpadButton_R) shortcutChoice = shortcutChoice+7 < count ? shortcutChoice+7 : count-1;
                else if (keys & HidNpadButton_A) {
                    if (shortcutApps) shortcutTarget = titles[shortcutChoice];
                    if (editLaunchShortcut(menuSelected,false,shortcutApps ? -1 : (int)shortcutChoice))
                        shortcutChoosing = false;
                }
            }
            return false;
        }
        if (keys & HidNpadButton_B) {
            view = shortcutOrigin;
            menuSelected = view == NroActions ? NroLaunchShortcut : view == GameOptions ? GameLaunchShortcut :
                view == Controls ? ControlsShortcutsRow : 0;
            status[0] = 0;
        } else if (keys & HidNpadButton_AnyUp) menuSelected = (menuSelected+LaunchSlotCount-1)%LaunchSlotCount;
        else if (keys & HidNpadButton_AnyDown) menuSelected = (menuSelected+1)%LaunchSlotCount;
        else if (keys & (HidNpadButton_L | HidNpadButton_AnyLeft))
            menuSelected = (menuSelected+LaunchSlotCount-LaunchSlotsPerPage)%LaunchSlotCount;
        else if (keys & (HidNpadButton_R | HidNpadButton_AnyRight))
            menuSelected = (menuSelected+LaunchSlotsPerPage)%LaunchSlotCount;
        else if ((keys & HidNpadButton_A) && shortcutOrigin == Controls) {
            int option = shortcutOption(launchSlot(menuSelected));
            shortcutChoice = option >= 0 ? (size_t)option : 0;
            shortcutApps = false;
            shortcutChoosing = true;
        } else if (keys & (HidNpadButton_A | HidNpadButton_Y))
            editLaunchShortcut(menuSelected,!(keys & HidNpadButton_A),-1);
        return false;
    }
    if (view == NroActions) {
        if (keys & HidNpadButton_B) {
            nroTabAction = false;
            view = Library;
        } else if (keys & HidNpadButton_AnyUp) menuSelected = (menuSelected+NroActionCount-1)%NroActionCount;
        else if (keys & HidNpadButton_AnyDown) menuSelected = (menuSelected+1)%NroActionCount;
        else if (keys & HidNpadButton_A) {
            if (!menuSelected) {
                homebrewFull = false;
                view = ConfirmHomebrewUninstall;
            } else if (menuSelected == 1) {
                menuSelected = 0;
                view = IconOptions;
            } else if (menuSelected == 2) {
                if (!strcasecmp(homebrewUninstall.nroPath,"sdmc:/switch/hbmenu.nro"))
                    snprintf(status,sizeof(status),"This NRO is protected.");
                else {
                    snprintf(iconToolNro,sizeof(iconToolNro),"%s",homebrewUninstall.nroPath);
                    snprintf(iconToolName,sizeof(iconToolName),"%.*s",(int)sizeof(iconToolName)-1,homebrewUninstall.name);
                    view = NroIconSource;
                }
            } else if (menuSelected == 3) exportTitleIcon(&homebrewUninstall);
            else if (menuSelected == 5) {
                if (!folderCount()) snprintf(status,sizeof(status),"Create a custom folder first.");
                else {
                    menuSelected = 0;
                    view = HomebrewFolder;
                }
            } else if (menuSelected == NroLaunchShortcut) openLaunchShortcut(&homebrewUninstall);
            else {
                browsingIcons = false;
                forwarderSpecial = false;
                selectForwarderFile(homebrewUninstall.nroPath,strrchr(homebrewUninstall.nroPath,'/')+1);
                if (view == ForwarderMenu) forwarderFromNroTab = true;
            }
        }
        return false;
    }
    if (view == ConfirmHomebrewUninstall) {
        if (keys & HidNpadButton_B) {
            if (homebrewFull) homebrewFull = false;
            else view = nroTabAction ? NroActions : HomebrewList;
        } else if ((keys & HidNpadButton_Y) && !homebrewFull) prepareHomebrewCleanup();
        else if ((keys & HidNpadButton_X) && homebrewFull && !nroTabAction) {
            homebrewForwarderRow = 0;
            view = SelectHomebrewForwarder;
        } else if ((keys & HidNpadButton_A) && (homebrewFull ? uninstallHomebrewFull() : uninstallHomebrew()))
        {
            view = nroTabAction ? Library : HomebrewList;
            nroTabAction = false;
        }
        return false;
    }
    if (view == HomebrewList) {
        if (keys & HidNpadButton_B) {
            view = Options;
            menuSelected = optionsRow(OptionHomebrew);
        } else if (keys & HidNpadButton_Minus) openOrphanForwarders();
        else if (keys & HidNpadButton_R) {
            if (!homebrewLoading || homebrewPreviewTask) homebrewRefreshRequested = true;
        } else if (homebrewCount) {
            homebrewFocusTime = SDL_GetTicks();
            if (keys & HidNpadButton_AnyUp) homebrewSelected = (homebrewSelected+homebrewCount-1)%homebrewCount;
            else if (keys & HidNpadButton_AnyDown) homebrewSelected = (homebrewSelected+1)%homebrewCount;
            else if (keys & (HidNpadButton_ZL | HidNpadButton_ZR)) {
                size_t pages = (homebrewCount+HomebrewRows-1)/HomebrewRows;
                size_t page = homebrewSelected/HomebrewRows;
                page = (page+((keys & HidNpadButton_ZR) ? 1 : pages-1))%pages;
                homebrewFirstRow = homebrewSelected = page*HomebrewRows;
            }
            else if (keys & HidNpadButton_L) homebrewSelected = homebrewSelected >= HomebrewRows ? homebrewSelected-HomebrewRows : 0;
            else if (keys & HidNpadButton_Y) {
                nroTabAction = false;
                homebrewFull = false;
                homebrewUninstall = homebrewApps[homebrewSelected];
                if (homebrewIconId == homebrewUninstall.id && homebrewDisplayName[0])
                    snprintf(homebrewUninstall.name, sizeof(homebrewUninstall.name), "%s", homebrewDisplayName);
                view = ConfirmHomebrewUninstall;
            }
            else if (keys & HidNpadButton_X) {
                if (!folderCount()) snprintf(status, sizeof(status), "Create a folder in this launcher first.");
                else {
                    menuSelected = tab ? tab-1 : 0;
                    nroTabAction = false;
                    view = HomebrewFolder;
                }
            } else if (keys & HidNpadButton_A) {
                const Title *app = &homebrewApps[homebrewSelected];
                browsingIcons = false;
                forwarderSpecial = false;
                selectForwarderFile(app->nroPath, strrchr(app->nroPath, '/')+1);
                if (view == ForwarderMenu) forwarderFromHomebrew = true;
            }
        }
        return false;
    }
    if (view == HomebrewFolder) {
        if (keys & HidNpadButton_B) {
            view = nroTabAction ? NroActions : HomebrewList;
            if (nroTabAction) menuSelected = 5;
        }
        else if (keys & HidNpadButton_AnyUp) menuSelected = (menuSelected+folderCount()-1)%folderCount();
        else if (keys & HidNpadButton_AnyDown) menuSelected = (menuSelected+1)%folderCount();
        else if (keys & HidNpadButton_A) {
            const Title *app = nroTabAction ? &homebrewUninstall : &homebrewApps[homebrewSelected];
            struct stat info;
            if (stat(app->nroPath, &info) || !S_ISREG(info.st_mode))
                snprintf(status, sizeof(status), "This NRO is unavailable. Go back and refresh.");
            else if (addNroShortcut(app->nroPath, strrchr(app->nroPath, '/')+1, menuSelected+1)) {
                view = nroTabAction ? NroActions : HomebrewList;
                if (nroTabAction) menuSelected = 5;
            }
        }
        return false;
    }
    if (view == ForwarderMenu) {
        if (forwarderCopyOpen) {
            int count = folderCount();
            if (keys & HidNpadButton_B) forwarderCopyOpen = false;
            else if (count) {
                if (keys & HidNpadButton_AnyUp) menuSelected = (menuSelected+count-1)%count;
                else if (keys & HidNpadButton_AnyDown) menuSelected = (menuSelected+1)%count;
                else if (keys & HidNpadButton_A) {
                    json_t *before = json_deep_copy(library);
                    if (commit(before,before && addTitleIdToFolder(lastInstalledForwarder,menuSelected+1))) {
                        snprintf(status,sizeof(status),"Forwarder copied to %s.",folderName(menuSelected+1));
                        forwarderCopyOpen = false;
                    }
                }
            }
            return false;
        }
        if (keys & HidNpadButton_B) {
            view = forwarderFromSd ? SdManager : forwarderFromNroTab ? NroActions :
                forwarderFromHomebrew ? HomebrewList : Options;
            forwarderFromHomebrew = forwarderFromNroTab = forwarderFromSd = false;
            menuSelected = view == NroActions ? 4 : view == Options ? optionsRow(OptionForwarder) : 0;
        } else if (keys & HidNpadButton_AnyUp) forwarderRow = (forwarderRow+ForwarderRows-1)%ForwarderRows;
        else if (keys & HidNpadButton_AnyDown) forwarderRow = (forwarderRow+1)%ForwarderRows;
        else if (keys & HidNpadButton_A) selectForwarderOption();
        else if ((keys & HidNpadButton_Y) && forwarderRow == ForwarderAuthor) {
            snprintf(forwarderAuthor,sizeof(forwarderAuthor),"Zumoly");
            forwarderResult[0] = 0;
        } else if ((keys & HidNpadButton_Y) && lastInstalledForwarder) {
            menuSelected = tab ? tab-1 : 0;
            forwarderCopyOpen = true;
        } else if (keys & HidNpadButton_X) {
            free(forwarderOnlineJpeg);
            forwarderOnlineJpeg = NULL;
            forwarderIcon[0] = 0;
            updateForwarderPreview();
            snprintf(status, sizeof(status), "Using the default icon.");
        }
        return false;
    }
    if (view == OnlineIcons) {
        onlineInput(keys);
        return false;
    }
    if (view == UninstallScope) {
        if (keys & HidNpadButton_B) {
            view = uninstallFromPicker ? Picker : GameOptions;
            menuSelected = GameUninstall;
        } else if (keys & (HidNpadButton_AnyUp | HidNpadButton_AnyDown)) uninstallChoice = !uninstallChoice;
        else if (keys & HidNpadButton_A) {
            uninstallFolder[0] = 0;
            uninstallAutoTarget[0] = 0;
            if (!uninstallChoice || resolveForwarderUninstallFolder(titles[moving].id))
                view = ConfirmUninstall;
            else {
                browsingIcons = browsingTemplates = false;
                view = UninstallFolder;
                if (!openBrowserDirectory("sdmc:/switch")) view = UninstallScope;
            }
        }
        return false;
    }
    if (view == ConfirmUninstall) {
        if (keys & HidNpadButton_B) {
            view = uninstallFromOrphans ? OrphanForwarders :
                uninstallIsForwarder ? (uninstallFolder[0] && !uninstallAutoTarget[0] ? UninstallFolder : UninstallScope) :
                uninstallFromPicker ? Picker : GameOptions;
            menuSelected = GameUninstall;
        } else if (keys & HidNpadButton_A) {
            FsFileSystem *fs = NULL;
            if (uninstallFolder[0] && (!(uninstallAutoTarget[0] ?
                dedicatedHomebrewFolder(uninstallAutoTarget,uninstallFolder) : canDeleteHomebrewFolder(uninstallFolder)) ||
                !(fs = fsdevGetDeviceFileSystem("sdmc")))) {
                snprintf(status, sizeof(status), "The selected homebrew folder is unavailable or protected.");
                return false;
            }
            if (uninstallTitle(moving)) {
                storageSpaceStale = true;
                if (uninstallFromOrphans) openOrphanForwarders();
                else if (uninstallFromPicker) view = Picker;
                else if (gameOptionsOrigin == RecentGames) {
                    char result[sizeof(status)];
                    snprintf(result,sizeof(result),"%s",status);
                    loadRecentGames();
                    if (result[0]) snprintf(status,sizeof(status),"%s",result);
                    view = RecentGames;
                } else view = Library;
                if (fs) {
                    Result rc = fsFsDeleteDirectoryRecursively(fs, uninstallFolder+5);
                    if (R_FAILED(rc))
                        snprintf(status, sizeof(status), "Folder deletion failed or was incomplete (0x%08X).", rc);
                    else if (!strstr(status, "HOME icon"))
                        snprintf(status, sizeof(status), "Forwarder and homebrew folder deleted.");
                }
            }
        }
        return false;
    }
    if (view == GameOptions) {
        if (keys & HidNpadButton_B) view = gameOptionsOrigin;
        else if (keys & (HidNpadButton_AnyUp | HidNpadButton_AnyDown)) {
            int step = keys & HidNpadButton_AnyUp ? -1 : 1;
            do {
                menuSelected = (menuSelected+GameActionCount+step)%GameActionCount;
            } while (!gameActionAvailable(menuSelected));
        }
        else if ((keys & HidNpadButton_A) && gameActionAvailable(menuSelected)) {
            switch (menuSelected) {
                case GameMove:
                    if (!tab && librarySection != SectionAll) {
                        snprintf(status,sizeof(status),"Move to is available from All or a custom folder.");
                        break;
                    }
                    menuSelected = tab ? tab : membership(moving);
                    view = Move;
                    break;
                case GameCopy:
                    menuSelected = 0;
                    view = CopyShortcut;
                    break;
                case GameRemove:
                    if (!tab && librarySection != SectionAll) {
                        snprintf(status,sizeof(status),"This section lists titles automatically.");
                        break;
                    }
                    removalOrigin = GameOptions;
                    view = ConfirmRemove;
                    break;
                case GameIcon:
                    menuSelected = 0;
                    view = IconOptions;
                    break;
                case GameLaunchShortcut:
                    openLaunchShortcut(&titles[moving]);
                    break;
                case GameUninstall:
                    uninstallFromOrphans = false;
                    uninstallFromPicker = false;
                    uninstallFolder[0] = 0;
                    uninstallChoice = 0;
                    uninstallIsForwarder = !titles[moving].nroPath[0] && isForwarder(moving);
                    view = uninstallIsForwarder ? UninstallScope : ConfirmUninstall;
                    break;
            }
        }
        return false;
    }
    if (view == IconOptions || view == ForwarderIconOptions) {
        int count = view == IconOptions ? 5 : 4;
        if (keys & HidNpadButton_B) {
            if (view == ForwarderIconOptions) view = ForwarderMenu;
            else {
                view = nroTabAction ? NroActions : openedFromGameOptions ? GameOptions : Library;
                menuSelected = nroTabAction ? 1 : GameIcon;
            }
        }
        else if (keys & HidNpadButton_AnyUp) menuSelected = (menuSelected+count-1)%count;
        else if (keys & HidNpadButton_AnyDown) menuSelected = (menuSelected+1)%count;
        else if (keys & HidNpadButton_A) {
            if (view == IconOptions && menuSelected == 3) exportTitleIcon(iconActionTitle());
            else if (view == IconOptions && menuSelected == 4) openIconExportFolder(iconActionTitle());
            else if (view == ForwarderIconOptions && menuSelected == 3) {
                char folder[NRO_PATH_SIZE];
                int length = snprintf(folder,sizeof(folder),"%s%s",
                    forwarderTarget[0] == '/' ? "sdmc:" : "",forwarderTarget);
                if (length < 0 || length >= (int)sizeof(folder) || strncmp(folder,"sdmc:/",6) || !sdParent(folder)) {
                    snprintf(status,sizeof(status),"Choose the forwarder target first.");
                } else {
                    browsingIcons = true;
                    browsingTemplates = false;
                    if (openBrowserDirectory(folder)) view = ForwarderBrowser;
                }
            }
            else if (menuSelected == 1) openOnlineIcons();
            else if (menuSelected == 2) {
                if (view == IconOptions) restoreIcon();
                else {
                    free(forwarderOnlineJpeg);
                    forwarderOnlineJpeg = NULL;
                    forwarderIcon[0] = 0;
                    updateForwarderPreview();
                    snprintf(status, sizeof(status), "Using the default icon.");
                }
            } else if (view == ForwarderIconOptions) openForwarderBrowser(true);
            else {
                mkdir("sdmc:/switch", 0777);
                mkdir("sdmc:/switch/SwitchLauncher", 0777);
                mkdir(ICON_IMAGE_FOLDER, 0777);
                browsingIcons = true;
                browsingTemplates = false;
                if (openBrowserDirectory(ICON_IMAGE_FOLDER) || openBrowserDirectory("sdmc:/"))
                    view = IconBrowser;
            }
        }
        return false;
    }
    if (view == AlbumOptions) {
        if (keys & HidNpadButton_B) {
            if (albumConfirm) albumConfirm = false;
            else {
                view = Options;
                menuSelected = optionsRow(OptionAlbum);
            }
        } else if ((keys & HidNpadButton_A) && albumAvailable) {
            if (albumConfirm) {
                albumConfirm = false;
                changeAlbumHandler();
            } else albumConfirm = true;
        }
        return false;
    }
    if (view == ConfirmNsp) {
        if (nspInstalling) return false;
        if (keys & HidNpadButton_B) {
            if (nspFromSd) {
                nspFromSd = false;
                nspBrowserNeedsRestore = false;
                view = SdManager;
                return false;
            }
            if (nspBrowserNeedsRestore) {
                char folder[NRO_PATH_SIZE];
                snprintf(folder, sizeof(folder), "%s", nspInstallPath);
                char *slash = strrchr(folder, '/');
                if (slash == folder+5) slash[1] = 0;
                else *slash = 0;
                browsingTemplates = true;
                if (!openBrowserDirectory(folder) && !openBrowserDirectory("sdmc:/")) {
                    view = Options;
                    menuSelected = optionsRow(OptionInstallNsp);
                    return false;
                }
                size_t count = browserCount+(browserHasParent() ? 1 : 0);
                if (nspBrowserSelection < count) browserSelected = nspBrowserSelection;
                nspBrowserNeedsRestore = false;
            }
            view = NspBrowser;
        } else if (keys & HidNpadButton_X) return openNspInstaller();
        else if (keys & HidNpadButton_Y) {
            if (!nspBrowserNeedsRestore) nspBrowserSelection = browserSelected;
            browsingIcons = browsingTemplates = false;
            if (openBrowserDirectory("sdmc:/switch") || openBrowserDirectory("sdmc:/")) {
                nspBrowserNeedsRestore = true;
                status[0] = 0;
                view = InstallerBrowser;
            } else browsingTemplates = true;
        }
        else if (keys & HidNpadButton_A) {
            applyRefresh();
            if (scanning) snprintf(status, sizeof(status), "Wait for database analysis before installing.");
            else startNspInstall();
        }
        return false;
    }
    if (view == IconExportFolder || view == NroBrowser || view == IconBrowser || view == ForwarderBrowser || view == UninstallFolder || view == NspBrowser || view == InstallerBrowser || view == IconToolBrowser) {
        size_t count = browserCount+(browserHasParent() ? 1 : 0);
        bool iconPicker = choosingIcon();
        if (iconPicker && iconFavoritesOpen) {
            size_t favorites = json_array_size(sdFavorites());
            if (keys & (HidNpadButton_B | HidNpadButton_ZL)) iconFavoritesOpen = false;
            else if (favorites) {
                if (keys & HidNpadButton_A) {
                    const char *path = json_string_value(json_array_get(sdFavorites(),sdFavoriteIndex));
                    if (path && openBrowserDirectory(path)) iconFavoritesOpen = false;
                    else snprintf(status,sizeof(status),"Could not open this favorite folder.");
                } else if (keys & HidNpadButton_AnyUp) sdFavoriteIndex = (sdFavoriteIndex+favorites-1)%favorites;
                else if (keys & HidNpadButton_AnyDown) sdFavoriteIndex = (sdFavoriteIndex+1)%favorites;
                else if (keys & HidNpadButton_L)
                    sdFavoriteIndex = sdFavoriteIndex >= SdFavoriteRows ? sdFavoriteIndex-SdFavoriteRows : 0;
                else if (keys & HidNpadButton_R)
                    sdFavoriteIndex = sdFavoriteIndex+SdFavoriteRows < favorites ? sdFavoriteIndex+SdFavoriteRows : favorites-1;
            }
            return false;
        }
        if (iconPicker && (keys & HidNpadButton_ZL)) {
            sdFavoriteIndex = 0;
            iconFavoritesOpen = true;
            status[0] = 0;
            return false;
        }
        if (keys & HidNpadButton_B) {
            if (view == NspBrowser) menuSelected = optionsRow(OptionInstallNsp);
            view = view == IconExportFolder ? iconExportOrigin : view == IconToolBrowser ? (browsingIcons ? NroIconSource : IconTools) :
                view == InstallerBrowser ? ConfirmNsp : view == NspBrowser ? Options : view == IconBrowser ? IconOptions :
                view == ForwarderBrowser ? (browsingIcons ? ForwarderIconOptions : ForwarderMenu) :
                view == UninstallFolder ? UninstallScope : Picker;
        }
        else if ((keys & HidNpadButton_Y) && view == ForwarderBrowser && !browsingIcons && !browsingTemplates) {
            json_t *before = json_deep_copy(library);
            commit(before,before && !json_object_set_new(library,"forwarderNroFilenames",
                json_boolean(!option("forwarderNroFilenames"))));
        }
        else if ((keys & HidNpadButton_Minus) && view == InstallerBrowser) {
            if (!configuredInstaller() || saveInstaller("")) view = ConfirmNsp;
        }
        else if ((keys & HidNpadButton_X) && view == IconExportFolder) {
            exportTitleIconTo(&iconExportTitle,browserPath);
            view = iconExportOrigin;
        }
        else if ((keys & HidNpadButton_X) && view == UninstallFolder) {
            if (!canDeleteHomebrewFolder(browserPath))
                snprintf(status, sizeof(status), "Choose an app folder containing a Switch NRO.");
            else {
                snprintf(uninstallFolder, sizeof(uninstallFolder), "%s", browserPath);
                view = ConfirmUninstall;
            }
        } else if ((keys & HidNpadButton_A) && count) selectBrowserItem();
        else if ((keys & HidNpadButton_AnyUp) && count)
            browserSelected = browserSelected ? browserSelected-1 : count-1;
        else if ((keys & HidNpadButton_AnyDown) && count)
            browserSelected = (browserSelected+1)%count;
        else if ((keys & (iconPicker ? HidNpadButton_L : HidNpadButton_ZL)) && count)
            browserSelected = browserSelected >= 7 ? browserSelected-7 : 0;
        else if ((keys & (iconPicker ? HidNpadButton_R : HidNpadButton_ZR)) && count)
            browserSelected = browserSelected+7 < count ? browserSelected+7 : count-1;
        return false;
    }
    if (view == ConfirmRandom) {
        if (keys & HidNpadButton_B) view = Library;
        else if (keys & HidNpadButton_A) {
            view = Library;
            return launchTitle(moving);
        }
        return false;
    }
    if (view == ConfirmRemove) {
        if (keys & HidNpadButton_B) {
            view = removalOrigin;
            if (view == GameOptions) menuSelected = GameRemove;
        } else if (keys & HidNpadButton_A) {
            int destination = tab ? 0 : -1;
            if (transferShortcut(moving, tab, destination, false))
                snprintf(status, sizeof(status), "Shortcut removed from %s.",
                    destination == 0 ? folderName(tab) : "Switch Launcher");
            view = removalOrigin == Picker ? Picker : Library;
        }
        return false;
    }
    if (view == ReorderApps) {
        if (keys & (arrange | HidNpadButton_A | HidNpadButton_B)) view = Library;
        else reorderApps(navigate(selected, (int)visibleCount, keys));
        return false;
    }
    if (view == Reorder) {
        if (keys & (HidNpadButton_B | HidNpadButton_A)) view = Library;
        else if (keys & HidNpadButton_AnyLeft) reorderFolder(-1);
        else if (keys & HidNpadButton_AnyRight) reorderFolder(1);
        return false;
    }
    if (view == Options) {
        int count = menuCount();
        if (menuSelected >= count) menuSelected = count-1;
        if (rearrangeOptions(keys)) {
            confirmDelete = false;
            return false;
        }
        if (tab && (keys & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight))) {
            if ((keys & HidNpadButton_AnyRight) && menuSelected < OptionFavorite) menuSelected = OptionFavorite;
            else if ((keys & HidNpadButton_AnyLeft) && menuSelected >= OptionFavorite) menuSelected = 0;
            confirmDelete = false;
            return false;
        }
    }
    if (view == Controls && controlsGuideOpen) {
        if (keys & HidNpadButton_B) controlsGuideOpen = false;
        else if (keys & (HidNpadButton_AnyLeft | HidNpadButton_L))
            controlsGuidePage = (controlsGuidePage+ControlsGuidePages-1)%ControlsGuidePages;
        else if (keys & (HidNpadButton_AnyRight | HidNpadButton_R))
            controlsGuidePage = (controlsGuidePage+1)%ControlsGuidePages;
        return false;
    }
    if (view == Move || view == CopyShortcut || view == Options || view == Colors || view == Controls || view == Audio || view == Database || view == Launchers) {
        if (keys & HidNpadButton_B) {
            if ((view == Move || view == CopyShortcut) && openedFromGameOptions) {
                menuSelected = view == Move ? GameMove : GameCopy;
                view = GameOptions;
            } else if (view == Controls || view == Colors || view == Audio || view == Database || view == Launchers) {
                menuSelected = optionsRow(view == Controls ? OptionControls : view == Audio ? OptionAudio :
                    view == Database ? OptionDatabase : view == Launchers ? OptionLaunchers : OptionColors);
                view = Options;
            } else view = Library;
            return false;
        }
        if (view == Audio && menuSelected == 5) {
            int volume = musicVolume();
            if (keys & HidNpadButton_AnyLeft) setMusicVolume(volume >= 10 ? volume-10 : 0);
            else if (keys & HidNpadButton_AnyRight) setMusicVolume(volume <= 90 ? volume+10 : 100);
            if (keys & (HidNpadButton_AnyLeft | HidNpadButton_AnyRight | HidNpadButton_A)) return false;
        }
        int count = menuCount();
        if (!count) return false;
        if (keys & HidNpadButton_AnyUp) {
            menuSelected = (menuSelected + count - 1) % count;
            confirmDelete = false;
        }
        if (keys & HidNpadButton_AnyDown) {
            menuSelected = (menuSelected + 1) % count;
            confirmDelete = false;
        }
        if (view == Launchers && (keys & HidNpadButton_Y)) {
            if (launcherCount() > 1) view = ConfirmLauncherDelete;
            else snprintf(status,sizeof(status),"Keep at least one launcher.");
            return false;
        }
        if (view == Launchers && (keys & HidNpadButton_X)) {
            editLauncher(menuSelected+1, false);
            return false;
        }
        if (view == Launchers && (keys & HidNpadButton_R)) {
            if (editLauncher(launcherCount()+1, true)) view = Library;
            return false;
        }
        if (!(keys & HidNpadButton_A)) return false;
        if (view == Move || view == CopyShortcut) {
            bool copy = view == CopyShortcut;
            int to = copy ? menuSelected+1 : menuSelected;
            int from = tab ? tab : (!copy && !to ? -1 : membership(moving));
            if (transferShortcut(moving, from, to, copy))
                snprintf(status, sizeof(status), "%s to %s.", copy ? "Shortcut copied" : "Shortcut moved", folderName(to));
            if (copy && openedFromGameOptions && gameOptionsOrigin == RecentGames) {
                view = RecentGames;
                return false;
            }
        } else if (view == Audio) {
            selectAudioOption();
            return false;
        } else if (view == Launchers) {
            switchLauncher(menuSelected+1);
        } else if (view == Database) {
            if (menuSelected == 3) {
                openBatch();
                return false;
            }
            if (menuSelected == 2) {
                json_t *before = json_deep_copy(library);
                commit(before, before && !json_object_set_new(library, "autoCheckInstalls",
                    json_boolean(!autoCheck())));
            } else if (scanning) {
                snprintf(status, sizeof(status), "A games list scan is already running.");
            } else {
                startRefresh(menuSelected ? ScanIncremental : ScanFull, true, 0);
            }
            return false;
        } else if (view == Controls) {
            if (menuSelected == ControlsShortcutsRow) {
                openLaunchShortcut(NULL);
                return false;
            }
            if (menuSelected == ControlsGuideRow) {
                controlsGuidePage = 0;
                controlsGuideOpen = true;
                return false;
            }
            const char *controlKeys[] = {"swapShoulders", "swapPlusMinus", "swapXStick", "swapXHold"};
            const char *key = controlKeys[menuSelected];
            json_t *before = json_deep_copy(library);
            commit(before, before && !json_object_set_new(library, key, json_boolean(!option(key))));
            return false;
        } else if (view == Colors) {
            json_t *before = json_deep_copy(library);
            if (!menuSelected) {
                commit(before, before && !json_object_set_new(library, "artworkCards",
                    json_boolean(!option("artworkCards"))));
                return false;
            }
            if (menuSelected == 1) {
                commit(before, before && !json_object_set_new(library, "cardGrid",
                    json_integer((gridIndex()+1)%GRID_COUNT)));
                return false;
            }
            if (menuSelected == 2 || menuSelected == 3 || menuSelected == ShortcutPaletteRow ||
                menuSelected == TriggerPaletteRow) {
                const char *key = menuSelected == TriggerPaletteRow ? triggerPaletteKey :
                    menuSelected == ShortcutPaletteRow ? shortcutPaletteKey :
                    menuSelected == 2 ? buttonPaletteKey : storagePaletteKey;
                Palette current = menuSelected == TriggerPaletteRow ? shortcutTriggerPalette() : paletteSetting(key);
                commit(before, before && !json_object_set_new(library, key,
                    json_integer((current+1)%PaletteCount)));
                return false;
            }
            if (menuSelected == 4) {
                commit(before,before && !json_object_set_new(library,"textSize",
                    json_integer((textSizeSetting()+1)%TextSizeCount)));
                return false;
            }
            if (menuSelected == 5) {
                commit(before,before && !json_object_set_new(library,"folderSidebar",
                    json_boolean(!option("folderSidebar"))));
                return false;
            }
            if (menuSelected == 6) {
                commit(before,before && !json_object_set_new(library,"touchEnabled",
                    json_boolean(!touchEnabled())));
                return false;
            }
            commit(before, before && !json_object_set_new(library, "theme", json_integer(menuSelected-FirstThemeRow)));
        } else {
            return openLauncherOption(optionAt(menuSelected));
        }
        view = Library;
        return false;
    }

    if (view == Picker) {
        if (keys & HidNpadButton_B) {
            if (pickerSearch[0]) {
                pickerSearch[0] = 0;
                pickerSelected = 0;
                rebuildPicker(0);
            } else view = Library;
        } else if ((keys & HidNpadButton_StickR) && pickerCount) {
            moving = picker[pickerSelected];
            uninstallFromOrphans = false;
            uninstallFromPicker = true;
            uninstallFolder[0] = 0;
            uninstallChoice = 0;
            uninstallIsForwarder = !titles[moving].nroPath[0] && isForwarder(moving);
            view = uninstallIsForwarder ? UninstallScope : ConfirmUninstall;
        } else if (keys & HidNpadButton_StickL) {
            searchGames(true);
        } else if (keys & HidNpadButton_Plus) {
            const char *path = (browsingIcons || browsingTemplates) ? "sdmc:/switch" : browserPath;
            browsingIcons = browsingTemplates = false;
            if (openBrowserDirectory(path) || openBrowserDirectory("sdmc:/")) view = NroBrowser;
        } else if (keys & HidNpadButton_X) {
            filter = (filter+1) % FilterCount;
            pickerSelected = 0;
            rebuildPicker(0);
        } else if ((keys & HidNpadButton_Y) && pickerCount) {
            if (!titles[picker[pickerSelected]].nroPath[0]) overrideType(picker[pickerSelected]);
            else snprintf(status, sizeof(status), "This is a standalone SD card NRO.");
        } else if ((keys & HidNpadButton_A) && pickerCount) {
            size_t index = picker[pickerSelected];
            if (addedHere(index)) snprintf(status, sizeof(status), "Hold A to remove this shortcut from %s.", folderName(tab));
            else if (transferShortcut(index, 0, tab, true))
                snprintf(status, sizeof(status), "Shortcut saved in %s.", folderName(tab));
        } else {
            pickerSelected = navigatePicker(pickerSelected, (int)pickerCount, keys);
        }
        return false;
    }

    u64 prevTab = option("swapShoulders") ? HidNpadButton_L : HidNpadButton_ZL;
    u64 nextTab = option("swapShoulders") ? HidNpadButton_R : HidNpadButton_ZR;
    u64 newFolder = option("swapPlusMinus") ? HidNpadButton_Minus : HidNpadButton_Plus;
    u64 optionsButton = option("swapPlusMinus") ? HidNpadButton_Plus : HidNpadButton_Minus;

    if (keys & HidNpadButton_B) {
        if (librarySearch[0]) {
            librarySearch[0] = 0;
            selected = 0;
            rebuild();
            return false;
        }
        if (!tab && librarySection == SectionAll) return true;
        librarySection = SectionAll;
        tab = selected = 0;
        rebuild();
    } else if (keys & (prevTab | nextTab)) {
        int order[MAX_FOLDERS+1];
        int count = folderOrder(order);
        int total = count+SectionCount-1;
        int position = tab ? orderedPosition(order,count,tab)+SectionCount-1 : librarySection;
        int next = (position+total+((keys & nextTab) ? 1 : -1))%total;
        showLibraryTab(next < SectionCount ? 0 : order[next-SectionCount+1],
            next < SectionCount ? next : SectionAll);
    } else if (keys & newFolder) {
        editFolder(false);
    } else if (keys & optionsButton) {
        menuSelected = 0;
        confirmDelete = false;
        view = Options;
    } else if (onNroSection()) {
        size_t count = nroSectionCount();
        if ((size_t)nroCursor >= count) nroCursor = count ? (int)count-1 : 0;
        if (keys & HidNpadButton_X) {
            searchGames(false);
            nroCursor = 0;
        } else if (count && (keys & HidNpadButton_A))
            return launchTitleEntry(&homebrewApps[nroSectionIndex(nroCursor)]);
        else nroCursor = navigateGrid(nroCursor,(int)count,keys);
    } else if ((keys & HidNpadButton_Y) && membershipBadgeKey()) {
        const char *key = membershipBadgeKey();
        bool hidden = json_is_false(json_object_get(library,key));
        json_t *before = json_deep_copy(library);
        commit(before,before && !json_object_set_new(library,key,json_boolean(hidden)));
    } else if (!tab && (keys & HidNpadButton_X)) {
        searchGames(false);
    } else if (membershipBadgeKey() && (keys & HidNpadButton_StickR) && visibleCount) {
        moving = visible[selected];
        menuSelected = 0;
        openedFromGameOptions = false;
        view = CopyShortcut;
    } else if (!tab && librarySection == SectionAll && (keys & (HidNpadButton_StickL | HidNpadButton_StickR))) {
        cycleAllSort((keys & HidNpadButton_StickR) ? 1 : -1);
    } else if ((keys & move) && visibleCount && (tab || librarySection == SectionAll)) {
        moving = visible[selected];
        openedFromGameOptions = false;
        menuSelected = tab ? tab : membership(moving);
        view = Move;
    } else if ((keys & arrange) && visibleCount > 1 && !membershipBadgeKey()) {
        if (tab || allSort() == SortCustom) view = ReorderApps;
        else snprintf(status, sizeof(status), "Use Custom order to rearrange games in All.");
    } else if ((keys & HidNpadButton_StickR) && visibleCount) {
        moving = visible[selected];
        removalOrigin = Library;
        view = ConfirmRemove;
    } else if ((keys & HidNpadButton_A) && visibleCount) {
        return launchTitle(visible[selected]);
    } else {
        selected = navigateGrid(selected, (int)visibleCount, keys);
    }
    return false;
}

typedef struct {
    u64 direction;
    Uint32 next;
} NavigationRepeat;

static u64 repeatNavigation(NavigationRepeat *repeat, u64 keys, u64 held, Uint32 now)
{
    const u64 directions[] = {HidNpadButton_AnyLeft, HidNpadButton_AnyRight,
        HidNpadButton_AnyUp, HidNpadButton_AnyDown};
    u64 direction = 0;
    for (size_t i = 0; i < sizeof(directions)/sizeof(*directions); ++i) {
        if (held & directions[i]) {
            direction = directions[i];
            break;
        }
    }
    if (direction != repeat->direction || (keys & direction)) {
        repeat->direction = direction;
        repeat->next = now+300;
        return keys;
    }
    if (direction && !keys && (int32_t)(now-repeat->next) >= 0) {
        repeat->next = now+85;
        return direction;
    }
    return keys;
}

static bool launcherHasFocus(void)
{
    AppletFocusState focus = appletGetFocusState();
    return focus != AppletFocusState_Background && focus != AppletFocusState_OutOfFocus;
}

static bool pollAppletMessages(void)
{
    u32 message;
    while (R_SUCCEEDED(appletGetMessage(&message))) {
        if (!appletProcessMessage(message)) return false;
    }
    return true;
}

static void onAppletLifecycle(AppletHookType hook, void *context)
{
    bool *redraw = context;
    if (hook == AppletHookType_OnFocusState || hook == AppletHookType_OnResume ||
        hook == AppletHookType_OnOperationMode) *redraw = true;
}

typedef struct {
    u32 id;
    int x, y, endX, endY;
} GridTouchFinger;

typedef struct {
    GridTouchFinger fingers[2];
    unsigned count;
    bool valid, overlap;
    View origin;
} GridTouch;

typedef struct {
    unsigned count;
    u32 ids[2];
    float x, y, distance;
} PictureTouch;

static bool pictureTouchInput(PictureTouch *gesture, const HidTouchScreenState *touch)
{
    unsigned count = touch->count;
    if (!count || count > 2) {
        *gesture = (PictureTouch){0};
        return false;
    }

    const HidTouchState *first = &touch->touches[0];
    if (!gesture->count && (first->x < 80 || first->x >= 1200 ||
                            first->y < 128 || first->y >= 608))
        return false;

    PictureTouch next = {.count=count,.ids={first->finger_id},.x=first->x,.y=first->y};
    if (count == 2) {
        const HidTouchState *second = &touch->touches[1];
        next.ids[1] = second->finger_id;
        next.x = (next.x+second->x)*0.5f;
        next.y = (next.y+second->y)*0.5f;
        next.distance = hypotf((float)first->x-second->x,(float)first->y-second->y);
    }

    bool sameContacts = gesture->count == count &&
        ((gesture->ids[0] == next.ids[0] && (count == 1 || gesture->ids[1] == next.ids[1])) ||
         (count == 2 && gesture->ids[0] == next.ids[1] && gesture->ids[1] == next.ids[0]));
    bool changed = false;
    if (sameContacts && count == 2 && gesture->distance >= 8 && next.distance >= 8) {
        float previousScale = 1.0f+0.5f*sdPreviewZoom;
        float scale = fmaxf(1.0f,fminf(3.0f,previousScale*next.distance/gesture->distance));
        float ratio = scale/previousScale;
        if (scale != previousScale || next.x != gesture->x || next.y != gesture->y) {
            sdPreviewZoom = 2.0f*(scale-1.0f);
            sdPreviewPanX = next.x-640.0f+(sdPreviewPanX+640.0f-gesture->x)*ratio;
            sdPreviewPanY = next.y-368.0f+(sdPreviewPanY+368.0f-gesture->y)*ratio;
            if (scale == 1.0f) sdPreviewPanX = sdPreviewPanY = 0;
            changed = true;
        }
    } else if (sameContacts && count == 1 && sdPreviewZoom > 0 &&
               (next.x != gesture->x || next.y != gesture->y)) {
        sdPreviewPanX += next.x-gesture->x;
        sdPreviewPanY += next.y-gesture->y;
        changed = true;
    }
    *gesture = next;
    return changed;
}

static bool tapLibrary(int x, int y, u64 *keys)
{
    SDL_Point point = {x,y};
    for (size_t i = 0; i < drawnTabCount; ++i) {
        const LibraryTab *item = &drawnTabs[i];
        if (!SDL_PointInRect(&point,&item->rect)) continue;
        if (item->folder != tab || item->section != librarySection)
            showLibraryTab(item->folder,item->section);
        return true;
    }
    if (animatingGrid || x < 64 || y < 204) return false;
    const CardGrid *layout = &cardGrids[gridIndex()];
    int stepX = folderSidebarVisible() ? 880/layout->columns : layout->stepX;
    int dx = x-64, dy = y-204;
    int column = dx/stepX, row = dy/layout->stepY;
    if (column >= layout->columns || row >= layout->rows ||
        dx%stepX >= stepX-15 || dy%layout->stepY >= layout->stepY-16) return false;
    bool nro = onNroSection();
    int *cursor = nro ? &nroCursor : &selected;
    size_t index = (size_t)(*cursor/gridPage()*gridPage()+row*layout->columns+column);
    if (index >= (nro ? nroSectionCount() : visibleCount)) return false;
    if ((size_t)*cursor == index) *keys |= HidNpadButton_A;
    else *cursor = (int)index;
    return true;
}

static bool gridTouchInput(GridTouch *gesture, const HidTouchScreenState *touch, bool wasDown, u64 *keys)
{
    if (touch->count && !wasDown) {
        *gesture = (GridTouch){.valid=(view == Library || view == Picker),.origin=view};
    }
    if (!gesture->valid) return false;
    if (view != gesture->origin || *keys || touch->count > 2 || lanOfferVisible) {
        gesture->valid = false;
        return false;
    }
    if (touch->count) {
        if (touch->count == 2) gesture->overlap = true;
        for (int i = 0; i < touch->count; ++i) {
            const HidTouchState *sample = &touch->touches[i];
            unsigned finger = 0;
            while (finger < gesture->count && gesture->fingers[finger].id != sample->finger_id) ++finger;
            if (finger == gesture->count) {
                if (finger == 2) {
                    gesture->valid = false;
                    return false;
                }
                gesture->fingers[finger] = (GridTouchFinger){.id=sample->finger_id,.x=sample->x,.y=sample->y};
                ++gesture->count;
            }
            gesture->fingers[finger].endX = sample->x;
            gesture->fingers[finger].endY = sample->y;
        }
        return false;
    }
    gesture->valid = false;
    if (!gesture->count) return false;
    const GridTouchFinger *first = &gesture->fingers[0];
    int dx = first->endX-first->x, dy = first->endY-first->y;
    if (gesture->count == 2) {
        const GridTouchFinger *second = &gesture->fingers[1];
        int otherX = second->endX-second->x, otherY = second->endY-second->y;
        if (view == Library && gesture->overlap && abs(dx) >= 70 && abs(otherX) >= 70 &&
            (dx < 0) == (otherX < 0) && abs(dx) > abs(dy) && abs(otherX) > abs(otherY)) {
            bool next = dx < 0;
            *keys |= option("swapShoulders") ? (next ? HidNpadButton_R : HidNpadButton_L) :
                (next ? HidNpadButton_ZR : HidNpadButton_ZL);
        }
    } else {
        int travel = abs(dx) >= abs(dy) ? dx : dy;
        if (abs(travel) >= 76) {
            bool next = travel < 0;
            *keys |= view == Picker || option("swapShoulders") ?
                (next ? HidNpadButton_ZR : HidNpadButton_ZL) :
                (next ? HidNpadButton_R : HidNpadButton_L);
        } else if (abs(travel) < 24 && view == Library) {
            return tapLibrary(first->x,first->y,keys);
        }
    }
    return false;
}

int main(int argc, char **argv)
{
    ownNroPath = argc > 0 ? argv[0] : NULL;
    PadState pad;
    hidInitializeTouchScreen();
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    if (SDL_Init(SDL_INIT_VIDEO) < 0) return EXIT_FAILURE;
    SDL_Window *window = SDL_CreateWindow("Switch Launcher", 0, 0, 1280, 720, 0);
    renderer = window ? SDL_CreateRenderer(window, -1,
        SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : NULL;
    if (window && !renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer || !mediaInit(renderer)) {
        if (renderer) {
            mediaClose();
            SDL_DestroyRenderer(renderer);
        }
        if (window) SDL_DestroyWindow(window);
        SDL_Quit();
        consoleInit(NULL);
        puts("Switch Launcher could not initialize its display. Press B to exit.");
        while (appletMainLoop()) {
            padUpdate(&pad);
            if (padGetButtonsDown(&pad) & HidNpadButton_B) break;
            consoleUpdate(NULL);
        }
        consoleExit(NULL);
        return EXIT_FAILURE;
    }
    SDL_RendererInfo rendererInfo;
    bool vsync = SDL_GetRendererInfo(renderer, &rendererInfo) == 0 &&
        (rendererInfo.flags & SDL_RENDERER_PRESENTVSYNC);
    const Uint64 timerFrequency = SDL_GetPerformanceFrequency();
    SDL_RenderSetLogicalSize(renderer, 1280, 720);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    migrateConfigDirectory();
    launcherUpdateSetup(&launcherUpdate,ownNroPath);
    library = load();
    svcGetInfo(&ownTitle, InfoType_ProgramId, CUR_PROCESS_HANDLE, 0);
    titles = loadCatalog(&titleCount);
    visible = titleCount ? malloc(titleCount * sizeof(*visible)) : NULL;
    picker = titleCount ? malloc(titleCount * sizeof(*picker)) : NULL;
    if (!library || (titleCount && (!visible || !picker))) {
        titleCount = 0;
        snprintf(status, sizeof(status), "Could not allocate the title library.");
    } else if (autoCheck()) {
        startRefresh(ScanIncremental, false, 0);
    }
    rebuild();
    rebuildPicker(0);
    tabScrollStart = SDL_GetTicks();
    AppletType type = appletGetAppletType();
    if (type == AppletType_Application)
        appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleepNotify);
    bool lifecycleChanged = false, foreground = true;
    AppletHookCookie lifecycleHook = {0};
    appletHook(&lifecycleHook, onAppletLifecycle, &lifecycleChanged);
    audioInit();
    applyAudioSettings();
    char shownTrack[256] = "";
    bool dirty = true, shownAnalysis = false, shownRefreshNotice = false;
    int shownScanPercent = -1;
    NavigationRepeat repeat = {0};
    bool zlPending = false, zrPending = false, sdTouchDown = false;
    GridTouch gridTouch = {0};
    PictureTouch pictureTouch = {0};
    bool sdRowTouch = false, sdRowOpen = false, sdRowMark = false;
    Uint32 sdRowStart = 0;
    unsigned sdFinger = 0;
    int sdTouchX = 0, sdTouchY = 0;
    bool minusPending = false, selectPending = false, mtpDisconnectHeld = false;
    Uint32 minusStart = 0, selectStart = 0;
    u64 shownShortcutTrigger = 0;
    while (pollAppletMessages()) {
        if (!launcherHasFocus()) {
            if (videoIsOpen()) videoUpdate(renderer,false);
            if (foreground) audioUpdate(false);
            foreground = false;
            pendingRemovalTitle = pendingIconTitle = pendingRefreshButton = 0;
            scanBackPending = false;
            searchHoldArmed = false;
            repeat = (NavigationRepeat){0};
            zlPending = zrPending = minusPending = selectPending = mtpDisconnectHeld = false;
            gridTouch.valid = false;
            pictureTouch = (PictureTouch){0};
            sdRowTouch = false;
            randomHoldArmed = false;
            svcSleepThread(16000000);
            continue;
        }
        if (!foreground || lifecycleChanged) {
            foreground = true;
            lifecycleChanged = false;
            pendingRemovalTitle = pendingIconTitle = pendingRefreshButton = 0;
            scanBackPending = false;
            searchHoldArmed = false;
            repeat = (NavigationRepeat){0};
            zlPending = zrPending = minusPending = selectPending = mtpDisconnectHeld = false;
            randomHoldArmed = false;
            padUpdate(&pad);
            tabScrollStart = SDL_GetTicks();
            storageSpaceStale = true;
            dirty = true;
        }
        Uint64 frameStart = SDL_GetPerformanceCounter();
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_WINDOWEVENT) dirty = true;
        }
        padUpdate(&pad);
        u64 keys = padGetButtonsDown(&pad);
        Uint32 now = SDL_GetTicks();
        int previousTab = tab, previousSection = librarySection, previousNroCursor = nroCursor;
        u64 held = padGetButtons(&pad);
        u64 shortcutTrigger = (held & HidNpadButton_ZL) ? HidNpadButton_ZL : held & HidNpadButton_ZR;
        if (shortcutTrigger != shownShortcutTrigger) {
            shownShortcutTrigger = shortcutTrigger;
            dirty = true;
        }
        if (finishOnlineTask()) dirty = true;
        if (finishOrphanScan()) dirty = true;
        if (updateBatch()) dirty = true;
        if (finishIconReplacement()) dirty = true;
        if (updateSdTransfer(now)) dirty = true;
        if (updateLanSend(now)) dirty = true;
        if (updateLanReceive(now)) dirty = true;
        if (mtpActive && !mtpScreenBlack && now-mtpLastDraw >= 200) {
            mtpLastDraw = now;
            dirty = true;
        }
        if (finishNspInstall()) dirty = true;
        if (finishLauncherUpdate()) dirty = true;
        if (!mtpActive && updateStorageSpace(now)) dirty = true;
        if (!mtpActive && now != tabScrollStart && updateHomebrew(now)) dirty = true;
        protectTransferFromSleep(fileTransferActive() || videoIsPlaying());
        const u64 shortcutDirections = HidNpadButton_Left | HidNpadButton_Right |
            HidNpadButton_Down | HidNpadButton_Up;
        const u64 bothTriggers = HidNpadButton_ZL | HidNpadButton_ZR;
        if (view == UsbMtp && (held & bothTriggers) == bothTriggers) {
            if (!mtpDisconnectHeld) {
                mtpDisconnectHeld = true;
                if (padIsNpadActive(&pad,HidNpadIdType_No1)) {
                    Result rc = hidDisconnectNpad(HidNpadIdType_No1);
                    snprintf(status,sizeof(status),R_SUCCEEDED(rc) ?
                        "External controller disconnected." : "Controller disconnect failed (0x%08X).",rc);
                } else snprintf(status,sizeof(status),"No external controller connected.");
                dirty = true;
            }
        }
        if (mtpDisconnectHeld) {
            zlPending = zrPending = false;
            keys &= ~bothTriggers;
            if (!(held & bothTriggers) || view != UsbMtp) mtpDisconnectHeld = false;
            held &= ~bothTriggers;
        }
        if (keys & HidNpadButton_ZL) zlPending = true;
        if (held & HidNpadButton_ZL) {
            keys &= ~HidNpadButton_ZL;
            if (held & shortcutDirections) {
                if (keys & HidNpadButton_Up) {
                    if (!lanOfferVisible && !videoIsOpen()) openUsbMtp();
                    keys = HidNpadButton_Up;
                } else if (keys & HidNpadButton_Left) audioPrevious();
                else if (keys & HidNpadButton_Right) audioNext();
                else if (keys & HidNpadButton_Down) toggleBrowsingMusic();
                if (keys & shortcutDirections) {
                    zlPending = false;
                    dirty = true;
                }
                keys &= ~shortcutDirections;
                held &= ~shortcutDirections;
            }
        } else if (zlPending) {
            keys |= HidNpadButton_ZL;
            zlPending = false;
        }
        if (keys & HidNpadButton_ZR) zrPending = true;
        if (held & HidNpadButton_ZR) keys &= ~HidNpadButton_ZR;
        else if (zrPending) {
            keys |= HidNpadButton_ZR;
            zrPending = false;
        }
        const bool explorer = view == SdManager && !sdSendMode && !sdReceivePicker;
        bool canOpenExplorerOptions = explorer && !sdTransferring && !sdDeleteConfirm &&
            !sdReplaceConfirm && !sdPropertiesOpen && !sdFavoritesOpen;
        if (canOpenExplorerOptions && (keys & HidNpadButton_Minus)) {
            minusPending = true;
            minusStart = now;
        }
        if (minusPending) {
            keys &= ~HidNpadButton_Minus;
            if (!canOpenExplorerOptions) minusPending = false;
            else if (now-minusStart >= 600) {
                sdBrowserMenu = false;
                keys |= HidNpadButton_Minus;
                minusPending = false;
            } else if (!(held & HidNpadButton_Minus)) {
                sdActionsOpen = false;
                sdBrowserMenu = !sdBrowserMenu;
                dirty = true;
                minusPending = false;
            }
        }
        const bool fileList = explorer && !sdActionsOpen && !sdBrowserMenu && !sdPreviewOpen &&
            !sdTransferring && !sdPropertiesOpen && !sdFavoritesOpen && !sdDeleteConfirm && !sdReplaceConfirm;
        if (fileList && (keys & HidNpadButton_Plus))
            keys = (keys & ~HidNpadButton_Plus) | HidNpadButton_X;
        if (fileList && (keys & HidNpadButton_Y)) {
            selectPending = true;
            selectStart = now;
        }
        if (selectPending) {
            keys &= ~HidNpadButton_Y;
            if (!fileList || keys) selectPending = false;
            else if (now-selectStart >= 600) {
                selectAllSdItems(&sdPanes[sdActive]);
                selectPending = false;
                dirty = true;
            } else if (!(held & HidNpadButton_Y)) {
                keys |= HidNpadButton_Y;
                selectPending = false;
            }
        }
        HidTouchScreenState touch = {0};
        hidGetTouchScreenStates(&touch,1);
        if (explorer && sdPreviewOpen && sdPreviewMedia == SdMediaPhoto && sdPreviewImage &&
            !sdBrowserMenu && !sdDeleteConfirm && !sdActionsOpen && !sdReplaceConfirm &&
            touchEnabled() && !keys && !lanOfferVisible) {
            if (pictureTouchInput(&pictureTouch,&touch)) dirty = true;
        } else pictureTouch = (PictureTouch){0};
        if (touchEnabled()) {
            if (gridTouchInput(&gridTouch,&touch,sdTouchDown,&keys)) dirty = true;
        } else gridTouch.valid = false;
        if (sdRowTouch) {
            if (!fileList || !touchEnabled() || keys || lanOfferVisible || touch.count > 1 ||
                (touch.count == 1 && (touch.touches[0].finger_id != sdFinger ||
                    abs((int)touch.touches[0].x-sdTouchX) > 16 ||
                    abs((int)touch.touches[0].y-sdTouchY) > 16))) {
                sdRowTouch = false;
            } else if (now-sdRowStart >= 600) {
                keys |= HidNpadButton_X;
                sdRowTouch = false;
            } else if (!touch.count) {
                if (sdRowMark) keys |= HidNpadButton_Y;
                else if (sdRowOpen) keys |= HidNpadButton_A;
                sdRowTouch = false;
            }
        }
        if (touch.count == 1 && !sdTouchDown && touchEnabled() && !keys && !lanOfferVisible) {
            unsigned x = touch.touches[0].x, y = touch.touches[0].y;
            if (explorer && sdBrowserMenu && x >= 392 && x < 888 &&
                y >= 305 && y < 305+49*SdBrowserSettingCount) {
                sdBrowserSetting = (int)(y-305)/49;
                keys |= HidNpadButton_A;
            } else if (explorer && sdActionsOpen && x >= 392 && x < 888 && y >= 190 && y < 550) {
                int row = (y-190)/31;
                for (int action = 0; action < SdActionCount; ++action) {
                    if (!sdActionAvailable(&sdPanes[sdActive],action)) continue;
                    if (row-- != 0) continue;
                    sdAction = action;
                    keys |= HidNpadButton_A;
                    break;
                }
            } else if (view == Colors && x >= 351 && x < 929 && y >= 186 && y < 550) {
                int row = menuSelected/7*7+(y-186)/52;
                if (row < menuCount()) {
                    if (menuSelected == row) keys |= HidNpadButton_A;
                    else menuSelected = row;
                    dirty = true;
                }
            } else if (fileList && x >= 60 && x < 1220 && y >= 165 && y < 535) {
                int index = sdMode != SdSingle && x >= 646;
                SdPane *pane = &sdPanes[index];
                size_t row = pane->selection/10*10+(y-165)/37;
                if (row < pane->count && (sdMode == SdSingle || x < 634 || x >= 646) &&
                    (y-165)%37 < 34) {
                    sdRowTouch = true;
                    sdRowOpen = sdActive == index && pane->selection == row;
                    sdRowMark = x >= (index || sdMode == SdSingle ? 1174u : 588u);
                    sdRowStart = now;
                    sdFinger = touch.touches[0].finger_id;
                    sdTouchX = (int)x;
                    sdTouchY = (int)y;
                    sdActive = index;
                    pane->selection = row;
                    dirty = true;
                }
            } else if (explorer && sdPreviewOpen && !sdBrowserMenu && !sdDeleteConfirm &&
                sdPreviewMedia == SdMediaVideo && x >= 65 && x < 1215 && y >= 130 && y < 603) {
                keys |= HidNpadButton_A;
            }
        }
        sdTouchDown = touch.count != 0;
        bool zrShortcuts = (held & HidNpadButton_ZR) && !(held & HidNpadButton_ZL);
        u64 dpadPressed = keys & shortcutDirections;
        if (view != Reorder && view != ReorderApps)
            keys = repeatNavigation(&repeat,keys,zrShortcuts ? held & ~shortcutDirections : held,now);
        else repeat = (NavigationRepeat){0};
        if (zrShortcuts) keys = (keys & ~shortcutDirections) | dpadPressed;
        u64 launchButtons = HidNpadButton_A | HidNpadButton_B | HidNpadButton_X | HidNpadButton_Y;
        if (zrShortcuts) launchButtons |= shortcutDirections;
        if (lanOfferVisible && keys) {
            zlPending = zrPending = false;
            pendingIconTitle = pendingRefreshButton = pendingRemovalTitle = 0;
            randomHoldArmed = searchHoldArmed = false;
            scanBackPending = false;
            int decision = keys & HidNpadButton_B ? ReceiveDecline :
                keys & HidNpadButton_A ? ReceiveAccept : ReceiveOffered;
            if (decision == ReceiveOffered && (keys & HidNpadButton_Y)) {
                unsigned serial;
                LanPeer offer = currentLanOffer(NULL,&serial);
                if (serial == visibleOfferSerial && trustLanSender(&offer)) decision = ReceiveAccept;
            }
            if (decision != ReceiveOffered) {
                if (answerLanOffer(visibleOfferSerial,decision)) lanOfferVisible = false;
            }
            dirty = true;
        } else if ((scanCancelPrompt || !(held & (HidNpadButton_ZL | HidNpadButton_ZR))) &&
            updateScanCancel(&keys,held,now)) {
            dirty = true;
        } else if ((held & (HidNpadButton_ZL | HidNpadButton_ZR)) && (keys & launchButtons)) {
            zlPending = zrPending = false;
            pendingIconTitle = pendingRefreshButton = pendingRemovalTitle = 0;
            randomHoldArmed = searchHoldArmed = false;
            if (fileTransferActive() || batchDeleting || iconToolWorking) {
                snprintf(status,sizeof(status),"Wait for the current operation before launching an app.");
            } else {
                int first = zrShortcuts ? LaunchZrFirstSlot : 0;
                int end = zrShortcuts ? LaunchSlotCount : LaunchZrFirstSlot;
                for (int slot = first; slot < end; ++slot) {
                    if (!(keys & launchSlots[slot].button)) continue;
                    bool launched;
                    if (slot == 0 && view == Picker && !launchSlot(slot) && pickerCount)
                        launched = launchTitle(picker[pickerSelected]);
                    else launched = launchShortcut(slot);
                    if (launched) goto exitLauncher;
                    break;
                }
            }
            dirty = true;
        } else if (view == Picker && (held & HidNpadButton_L) && (keys & HidNpadButton_A)) {
            pendingRemovalTitle = 0;
            if (tab && countBulkAdd()) view = ConfirmBulkAdd;
            else snprintf(status,sizeof(status),"%s",tab ? "All titles in this category are already added." : "Open Add Games from a folder first.");
            dirty = true;
        } else if (updateRemoveHold(keys, held, now) || updateRandomHold(keys, held, now) ||
            updateIconHold(&keys, held, now) || updateLibraryRefreshHold(&keys, held, now) ||
            updateSearchHold(&keys, held, now)) dirty = true;
        else if (input(keys)) break;
        protectTransferFromSleep(fileTransferActive() || videoIsPlaying());
        if (previousTab != tab || previousSection != librarySection) tabScrollStart = now;
        if (previousNroCursor != nroCursor || previousSection != librarySection) homebrewFocusTime = now;
        if (keys) {
            const u64 navigation = HidNpadButton_AnyLeft | HidNpadButton_AnyRight |
                HidNpadButton_AnyUp | HidNpadButton_AnyDown | HidNpadButton_L |
                HidNpadButton_R | HidNpadButton_ZL | HidNpadButton_ZR;
            UiSound sound = keys & HidNpadButton_B ? SoundBack :
                keys & navigation ? SoundMove : SoundConfirm;
            audioSound(sound);
        }
        if (videoIsOpen()) {
            if (videoUpdate(renderer,true)) dirty = true;
        } else audioUpdate(!(launcherUpdateBusy && launcherUpdate.applying));
        if (view == Audio) {
            const char *playing = audioTrackName();
            if (!playing) playing = "";
            if (strcmp(shownTrack, playing)) {
                snprintf(shownTrack, sizeof(shownTrack), "%s", playing);
                dirty = true;
            }
        }
        if (applyRefresh()) dirty = true;
        bool analyzing = analysisInProgress();
        if (shownAnalysis != analyzing) {
            shownAnalysis = analyzing;
            dirty = true;
        }
        bool refreshNotice = showRefreshNotice(now);
        int percent = analyzing ? atomic_load(&scanPercent) : -1;
        if (shownRefreshNotice != refreshNotice || shownScanPercent != percent) {
            shownRefreshNotice = refreshNotice;
            shownScanPercent = percent;
            dirty = true;
        }
        if (dirty || keys || scrollingTabs || animatingGrid) {
            if (!pollAppletMessages()) break;
            if (!launcherHasFocus() || lifecycleChanged) continue;
            draw();
            if (!mtpScreenBlack) {
                if (!lanOfferVisible) drawHeldShortcuts(shortcutTrigger);
                drawLanOverlay(now);
            }
            // A HOME or resume message can arrive while the frame is built.
            if (!pollAppletMessages()) break;
            if (!launcherHasFocus() || lifecycleChanged) continue;
            SDL_RenderPresent(renderer);
            dirty = false;
            // VSync already paces presentation. Only the fallback needs a timer.
            if (!vsync && timerFrequency) {
                Uint64 elapsed = SDL_GetPerformanceCounter()-frameStart;
                Uint64 frameTicks = timerFrequency/60;
                if (elapsed < frameTicks)
                    svcSleepThread((frameTicks-elapsed)*1000000000ULL/timerFrequency);
            }
        } else {
            svcSleepThread(4000000);
        }
    }
exitLauncher:
    stopUsbMtp();
    closeBatch();
    appletUnhook(&lifecycleHook);
    videoClose();
    audioClose();
    releaseBrowserItems(browserItems, browserCount);
    for (int i = 0; i < ICON_SLOTS; ++i)
        if (icons[i].texture) SDL_DestroyTexture(icons[i].texture);
    if (scanning) {
        atomic_store(&scanPhase,ScanCanceled);
        pthread_join(scanner, NULL);
    }
    free(scannedTitles);
    free(visible);
    free(picker);
    free(titles);
    if (orphanScanning) {
        atomic_store(&orphanCancel,true);
        pthread_join(orphanWorker,NULL);
    }
    free(orphanCandidates);
    free(orphanIds);
    json_decref(library);
    if (homebrewLoading) {
        atomic_store(&homebrewCancel, true);
        pthread_join(homebrewWorker, NULL);
    }
    free(homebrewApps);
    free(homebrewIncoming);
    freeIconPixels(&homebrewPreviewPixels);
    if (homebrewIcon) SDL_DestroyTexture(homebrewIcon);
    if (nspInstalling) pthread_join(nspInstallWorker, NULL);
    if (sdTransferring) {
        atomic_store(&sdTransfer.cancel,true);
        pthread_join(sdWorker,NULL);
    }
    clearSdPreview();
    clearSdClipboard();
    clearSdDeleteSelection();
    for (int i = 0; i < 2; ++i) free(sdPanes[i].items);
    if (iconToolWorking) pthread_join(iconToolWorker,NULL);
    clearIconReplacement();
    if (onlineBusy) pthread_join(onlineThread, NULL);
    clearOnlineIcon();
    web_cleanup();
    if (sdSending) {
        atomic_store(&sdSendJob.cancel,true);
        pthread_join(sdSendWorker,NULL);
    }
    if (lanReceiving) {
        atomic_store(&lanReceiver.stop,true);
        pthread_join(lanReceiveWorker,NULL);
    }
    if (launcherUpdateBusy) pthread_join(launcherUpdateThread,NULL);
    free(launcherBackups);
    free(recentGames);
    clearRecentIcons();
    protectTransferFromSleep(false);
    if (onlineReady) curl_global_cleanup();
    if (onlineSocket) socketExit();
    free(forwarderOnlineJpeg);
    clearForwarderPreview();
    mediaClose();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}







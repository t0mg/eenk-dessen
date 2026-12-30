// eenk-dessen — English UI strings (reference and fallback table).
// Enforced complete at compile time.
#include "I18nTables.h"

namespace eenk_dsn {
namespace {

using i18n::detail::Entry;

// clang-format off
constexpr Entry kEntries[] = {
    // ── Common buttons, battery, and hints ────────────────────────────────────
    {StrId::BATTERY_CHARGING_FMT, "CHRG %d%%"},
    {StrId::BTN_BACK, "Back"},
    {StrId::BTN_CANCEL, "Cancel"},
    {StrId::BTN_CONFIRM, "Confirm"},
    {StrId::BTN_OK, "OK"},
    {StrId::BTN_RETRY, "Retry"},
    {StrId::BTN_REWIND, "Rewind"},
    {StrId::BTN_RESTART, "Restart"},
    {StrId::HINT_HELP, "Back\nClose\n\n"},
    {StrId::HINT_SETTINGS, "Back\nToggle\nUp\nDown"},
    {StrId::HINT_LIB_EMPTY, "Exit\nCatalog\n\n"},
    {StrId::HINT_LIB, "Exit\nOpen\nUp\nDown"},
    {StrId::HINT_MENU, "Back\nSelect\nUp\nDown"},
    {StrId::HINT_STORY_MENU, "Resume\nSelect\nUp\nDown"},
    {StrId::HINT_PLAYER_MORE, "Back\nNext Pg\nPrev\nNext"},
    {StrId::HINT_PLAYER_CHOOSE, "Back\nSelect\nPrev\nNext"},
    {StrId::HINT_PLAYER_END, "Back\nMenu\nPrev\nNext"},
    {StrId::HINT_CONFIRM, "Cancel\nSelect\nLeft\nRight"},
    {StrId::HINT_CHAPTERS, "Back\nRewind\nUp\nDown"},
    {StrId::HINT_STATUS_BACK, "Back\n\n\n"},
    {StrId::HINT_STATUS_CANCEL, "Cancel\n\n\n"},
    {StrId::HINT_NOTICE_RETRY, "Back\nSelect\nLeft\nRight"},
    {StrId::HINT_NOTICE_OK, "Back\nOK\n\n"},
    {StrId::HINT_CAT_LIST, "Back\nDetails\nUp\nDown"},
    {StrId::HINT_CAT_DETAIL_INSTALL, "Back\nInstall\nUp\nDown"},
    {StrId::HINT_CAT_DETAIL_REINSTALL, "Back\nReinstall\nUp\nDown"},
    {StrId::HINT_CAT_DETAIL_EXTERNAL, "Back\n\nUp\nDown"},

    // ── Story Library ─────────────────────────────────────────────────────────
    {StrId::LIB_COUNT_ONE_FMT, "%u story"},
    {StrId::LIB_COUNT_MANY_FMT, "%u stories"},
    {StrId::LIB_EMPTY_TITLE, "No stories yet"},
    {StrId::LIB_EMPTY_HELP, "Browse the Story Catalog over Wi-Fi, or upload .eenk files in CrossPoint's File Manager."},
    {StrId::LIB_EMPTY_CTA, "Browse Story Catalog"},
    {StrId::LIB_IN_PROGRESS, "In progress"},
    {StrId::LIB_MENU_TITLE, "Menu"},
    {StrId::LIB_MENU_CATALOG, "Story Catalog"},
    {StrId::LIB_MENU_SETTINGS, "Settings"},
    {StrId::LIB_MENU_ABOUT_HELP, "About & Help"},
    {StrId::STORY_FALLBACK_NAME, "Story"},

    // ── Settings modal ────────────────────────────────────────────────────────
    {StrId::SET_TITLE, "Settings"},
    {StrId::SET_USE_STORY_FONT, "Use story font"},
    {StrId::SET_DEFAULT_FONT, "Default font"},
    {StrId::SET_FONT_SIZE, "Font size"},
    {StrId::SET_YES, "Yes"},
    {StrId::SET_NO, "No"},
    {StrId::SET_FONT_READER, "Reader"},
    {StrId::SET_FONT_SANS, "Sans"},
    {StrId::SET_FONT_SERIF, "Serif"},
    {StrId::SET_SIZE_SMALL, "Small"},
    {StrId::SET_SIZE_MEDIUM, "Medium"},
    {StrId::SET_SIZE_LARGE, "Large"},
    {StrId::SET_LOADING_FONT, "Loading font..."},

    // ── About & Help modal ────────────────────────────────────────────────────
    {StrId::HELP_TITLE, "About & Help"},
    {StrId::HELP_P1, "eenk plays Ink interactive fiction stories on your e-reader."},
    {StrId::HELP_P2, "Install stories from the built-in Story Catalog over Wi-Fi, or upload .eenk packages in CrossPoint's File Manager."},
    {StrId::HELP_P3, "Browse more stories or write your own with eenky:"},

    // ── Story player & modals ─────────────────────────────────────────────────
    {StrId::STORY_RESUMING_SHORT, "Resuming..."},
    {StrId::STORY_LOADING_SHORT, "Loading..."},
    {StrId::STORY_RESUMING, "Resuming story..."},
    {StrId::STORY_LOADING, "Loading story..."},
    {StrId::STORY_ERR_READ, "Could not read story file."},
    {StrId::STORY_ERR_INVALID, "Invalid or incompatible Ink story."},
    {StrId::STORY_ERR_RUNTIME, "Story runtime error"},
    {StrId::STORY_ERR_OPEN, "Failed to open story"},
    {StrId::STORY_THE_END, "-- The End --"},
    {StrId::STORY_MENU_TITLE, "Story Menu"},
    {StrId::STORY_MENU_RESUME, "Resume Story"},
    {StrId::STORY_MENU_REWIND_LAST, "Rewind to last checkpoint"},
    {StrId::STORY_MENU_REWIND_TO, "Rewind to..."},
    {StrId::STORY_MENU_RESTART, "Restart Story"},
    {StrId::STORY_MENU_SETTINGS, "Settings"},
    {StrId::STORY_MENU_BACK_TO_LIB, "Back to Library"},
    {StrId::CONFIRM_REWIND_TITLE, "Confirm Rewind"},
    {StrId::CONFIRM_REWIND_LAST_MSG, "Rewind to the last checkpoint?\n\nCurrent progress will be lost."},
    {StrId::CONFIRM_REWIND_TO_FMT, "Rewind to \"%s\"?\n\nProgress after this point will be lost."},
    {StrId::CONFIRM_RESTART_TITLE, "Confirm Restart"},
    {StrId::CONFIRM_RESTART_MSG, "Restart story from the beginning?\n\nProgress and checkpoints will be lost."},

    // ── Built-in Story Catalog ────────────────────────────────────────────────
    {StrId::CAT_TITLE, "Story Catalog"},
    {StrId::CAT_DETAIL_TITLE, "Story Details"},
    {StrId::CAT_WIFI_HEADER, "Wi-Fi"},
    {StrId::CAT_WIFI_CONNECTING, "Connecting to Wi-Fi..."},
    {StrId::CAT_WIFI_CONNECTING_SUB, "Using your saved CrossPoint Wi-Fi network."},
    {StrId::CAT_NO_WIFI_HEADER, "No Wi-Fi Saved"},
    {StrId::CAT_NO_WIFI_TITLE, "No Wi-Fi network configured"},
    {StrId::CAT_NO_WIFI_DETAIL, "Connect to Wi-Fi in CrossPoint Settings first, or upload .eenk files via File Manager."},
    {StrId::CAT_WIFI_ERR_HEADER, "Wi-Fi Error"},
    {StrId::CAT_WIFI_ERR_TITLE, "Could not connect to Wi-Fi"},
    {StrId::CAT_WIFI_ERR_DETAIL, "Check your router or Wi-Fi settings and try again."},
    {StrId::CAT_LOADING, "Loading story catalog..."},
    {StrId::CAT_LOADING_SUB, "Fetching official eenk stories..."},
    {StrId::CAT_ERR_HEADER, "Catalog Error"},
    {StrId::CAT_ERR_TITLE, "Could not load catalog"},
    {StrId::CAT_ERR_NET_FMT, "Network request failed (error %d)."},
    {StrId::CAT_ERR_HTTP_FMT, "Server returned HTTP %d."},
    {StrId::CAT_ERR_PARSE, "Could not parse catalog response."},
    {StrId::CAT_NO_DESC, "No description available."},
    {StrId::CAT_BY_AUTHOR_FMT, "by %s"},
    {StrId::CAT_BADGE_INSTALLED, "Installed"},
    {StrId::CAT_STATUS_INSTALLED_SD, "Installed on SD card"},
    {StrId::CAT_STATUS_FREE_FILES_FMT, "Free download (%u files)"},
    {StrId::CAT_STATUS_FREE_EENK, "Free download (.eenk package)"},
    {StrId::CAT_STATUS_CONVERT_EENKY, "Convert on computer with eenky"},
    {StrId::CAT_CARD_INSTALL_FILES_FMT, "Install (%u files)"},
    {StrId::CAT_CARD_INSTALL_EENK, "Install (.eenk)"},
    {StrId::CAT_CARD_CONVERT_EENKY, "Convert with eenky"},
    {StrId::CAT_BTN_INSTALL, "Install Story"},
    {StrId::CAT_BTN_REINSTALL, "Reinstall Story"},
    {StrId::CAT_EXTERNAL_INFO, "Convert locally with eenky on your computer, then upload the .eenk via File Manager."},
    {StrId::CAT_INSTALLING, "Installing"},
    {StrId::CAT_DL_FILE_FMT, "Downloading %s (%d / %d)..."},
    {StrId::CAT_DL_EENK, "Downloading .eenk package..."},
    {StrId::CAT_UNPACKING_EENK, "Unpacking .eenk archive..."},
    {StrId::CAT_SAVING_FILE_FMT, "Saving %s (%d / %d)..."},
    {StrId::CAT_INSTALLED_HEADER, "Installed"},
    {StrId::CAT_INSTALLED_DETAIL, "Ready to play in your Library."},
    {StrId::CAT_INSTALL_FAIL_HEADER, "Install Failed"},
    {StrId::CAT_INSTALL_FAIL_GENERIC, "Could not install story."},
    {StrId::CAT_ERR_DENIED, "Access denied by server (HTTP 401/403)."},
    {StrId::CAT_ERR_TOO_BIG, "File is too large for this device."},
    {StrId::CAT_ERR_UNAVAILABLE, "Network or storage unavailable."},
    {StrId::CAT_ERR_INVALID_URL, "Invalid download URL or destination."},
    {StrId::CAT_ERR_DL_FAILED, "Download failed (check Wi-Fi connection)."},
    {StrId::CAT_ERR_MISSING_BIN, "Catalog entry is missing a .bin story file."},
    {StrId::CAT_ERR_INVALID_BIN, "Downloaded story binary is invalid."},
    {StrId::CAT_ERR_READ_ARCHIVE, "Could not read downloaded .eenk archive."},
    {StrId::CAT_ERR_UNPACK_FAILED, "Failed to unpack .eenk archive."},
    {StrId::CAT_ERR_WRITE_FILE_FMT, "Could not write %s to SD card."},
    {StrId::UNTITLED_STORY, "Untitled Story"},

    // ── Z-machine parser player ───────────────────────────────────────────────
    {StrId::Z_TAB_MOVE, "MOVE"},
    {StrId::Z_TAB_ACTIONS, "ACT"},
    {StrId::Z_TAB_WORDS, "WORDS"},
    {StrId::Z_TAB_HISTORY, "HIST"},
    {StrId::Z_BTN_CONTINUE, "CONTINUE"},
    {StrId::Z_CHAR_PROMPT, "PRESS A KEY TO CONTINUE"},
    {StrId::Z_PROMPT_PLACEHOLDER, "Tap or type..."},
    {StrId::Z_KB_PROMPT, "Enter command"},
    {StrId::Z_MENU_UNDO, "Undo Last Turn"},
    {StrId::Z_MENU_SCORE_TURNS_FMT, "Score %d · %d turns"},
    {StrId::Z_NOTE_UNDID, "[Undid previous turn]"},
    {StrId::Z_NOTE_RESUMED, "[Resumed saved game]"},
    {StrId::Z_TOUCH_REQUIRED_TITLE, "Touch Required"},
    {StrId::Z_TOUCH_REQUIRED_MSG, "Z-machine parser stories require a touchscreen device."},
    {StrId::CAT_STATUS_FREE_ZCODE, "Free download (Z-Machine)"},
    {StrId::CAT_CARD_INSTALL_ZCODE, "Install (Z-Code)"},
};
// clang-format on

constexpr i18n::detail::Table kTable = i18n::detail::buildTable(kEntries);
static_assert(i18n::detail::noDuplicates(kEntries), "duplicate string id");
static_assert(i18n::detail::isComplete(kTable),
              "English is the fallback table: every StrId needs an entry");

}  // namespace

const i18n::detail::Table& i18n::detail::tableEn() { return kTable; }

}  // namespace eenk_dsn

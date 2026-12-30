// eenk-dessen — Chaînes d'interface en français.
//
// Terminologie alignée avec eenk/src/i18n/lang_fr.cpp.
// Les chaînes *_FMT conservent exactement les mêmes spécificateurs printf que
// lang_en.cpp. Les apostrophes restent en ASCII simple.
#include "I18nTables.h"

#define EENK_FR_NBSP "\u00A0"

namespace eenk_dsn {
namespace {

using i18n::detail::Entry;

// clang-format off
constexpr Entry kEntries[] = {
    // ── Boutons communs, batterie et raccourcis ───────────────────────────────
    {StrId::BATTERY_CHARGING_FMT, "CHG %d%%"},
    {StrId::BTN_BACK, "Retour"},
    {StrId::BTN_CANCEL, "Annuler"},
    {StrId::BTN_CONFIRM, "Valider"},
    {StrId::BTN_OK, "OK"},
    {StrId::BTN_RETRY, "Réessayer"},
    {StrId::BTN_REWIND, "Revenir"},
    {StrId::BTN_RESTART, "Recommencer"},
    {StrId::HINT_HELP, "Retour\nFermer\n\n"},
    {StrId::HINT_SETTINGS, "Retour\nRégler\nHaut\nBas"},
    {StrId::HINT_LIB_EMPTY, "Quitter\nCatalogue\n\n"},
    {StrId::HINT_LIB, "Quitter\nOuvrir\nHaut\nBas"},
    {StrId::HINT_MENU, "Retour\nChoisir\nHaut\nBas"},
    {StrId::HINT_STORY_MENU, "Reprendre\nChoisir\nHaut\nBas"},
    {StrId::HINT_PLAYER_MORE, "Retour\nPage suiv.\nPréc.\nSuiv."},
    {StrId::HINT_PLAYER_CHOOSE, "Retour\nChoisir\nPréc.\nSuiv."},
    {StrId::HINT_PLAYER_END, "Retour\nMenu\nPréc.\nSuiv."},
    {StrId::HINT_CONFIRM, "Annuler\nChoisir\nGauche\nDroite"},
    {StrId::HINT_CHAPTERS, "Retour\nRevenir\nHaut\nBas"},
    {StrId::HINT_STATUS_BACK, "Retour\n\n\n"},
    {StrId::HINT_STATUS_CANCEL, "Annuler\n\n\n"},
    {StrId::HINT_NOTICE_RETRY, "Retour\nChoisir\nGauche\nDroite"},
    {StrId::HINT_NOTICE_OK, "Retour\nOK\n\n"},
    {StrId::HINT_CAT_LIST, "Retour\nDétails\nHaut\nBas"},
    {StrId::HINT_CAT_DETAIL_INSTALL, "Retour\nInstaller\nHaut\nBas"},
    {StrId::HINT_CAT_DETAIL_REINSTALL, "Retour\nRéinstaller\nHaut\nBas"},
    {StrId::HINT_CAT_DETAIL_EXTERNAL, "Retour\n\nHaut\nBas"},

    // ── Bibliothèque ──────────────────────────────────────────────────────────
    {StrId::LIB_COUNT_ONE_FMT, "%u histoire"},
    {StrId::LIB_COUNT_MANY_FMT, "%u histoires"},
    {StrId::LIB_EMPTY_TITLE, "Aucune histoire"},
    {StrId::LIB_EMPTY_HELP, "Parcourez le catalogue en Wi-Fi ou envoyez des fichiers .eenk dans le gestionnaire de fichiers de CrossPoint."},
    {StrId::LIB_EMPTY_CTA, "Parcourir le catalogue"},
    {StrId::LIB_IN_PROGRESS, "En cours"},
    {StrId::LIB_MENU_TITLE, "Menu"},
    {StrId::LIB_MENU_CATALOG, "Catalogue d'histoires"},
    {StrId::LIB_MENU_SETTINGS, "Paramètres"},
    {StrId::LIB_MENU_ABOUT_HELP, "À propos & aide"},
    {StrId::STORY_FALLBACK_NAME, "Histoire"},

    // ── Paramètres ────────────────────────────────────────────────────────────
    {StrId::SET_TITLE, "Paramètres"},
    {StrId::SET_USE_STORY_FONT, "Police de l'histoire"},
    {StrId::SET_DEFAULT_FONT, "Police par défaut"},
    {StrId::SET_FONT_SIZE, "Taille du texte"},
    {StrId::SET_YES, "Oui"},
    {StrId::SET_NO, "Non"},
    {StrId::SET_FONT_READER, "Lecteur"},
    {StrId::SET_FONT_SANS, "Sans"},
    {StrId::SET_FONT_SERIF, "Serif"},
    {StrId::SET_SIZE_SMALL, "Petite"},
    {StrId::SET_SIZE_MEDIUM, "Moyenne"},
    {StrId::SET_SIZE_LARGE, "Grande"},
    {StrId::SET_LOADING_FONT, "Chargement de la police..."},

    // ── À propos & aide ───────────────────────────────────────────────────────
    {StrId::HELP_TITLE, "À propos & aide"},
    {StrId::HELP_P1, "eenk lit les fictions interactives Ink sur votre liseuse."},
    {StrId::HELP_P2, "Installez des histoires depuis le catalogue intégré en Wi-Fi, ou envoyez des paquets .eenk via le gestionnaire de fichiers de CrossPoint."},
    {StrId::HELP_P3, "Découvrez plus d'histoires ou créez les vôtres avec eenky" EENK_FR_NBSP ":"},

    // ── Lecteur d'histoires & menus ───────────────────────────────────────────
    {StrId::STORY_RESUMING_SHORT, "Reprise..."},
    {StrId::STORY_LOADING_SHORT, "Chargement..."},
    {StrId::STORY_RESUMING, "Reprise de l'histoire..."},
    {StrId::STORY_LOADING, "Chargement..."},
    {StrId::STORY_ERR_READ, "Impossible de lire l'histoire."},
    {StrId::STORY_ERR_INVALID, "Histoire Ink invalide ou incompatible."},
    {StrId::STORY_ERR_RUNTIME, "Erreur d'exécution de l'histoire"},
    {StrId::STORY_ERR_OPEN, "Impossible d'ouvrir l'histoire"},
    {StrId::STORY_THE_END, "-- Fin --"},
    {StrId::STORY_MENU_TITLE, "Menu"},
    {StrId::STORY_MENU_RESUME, "Reprendre l'histoire"},
    {StrId::STORY_MENU_REWIND_LAST, "Dernier point de sauvegarde"},
    {StrId::STORY_MENU_REWIND_TO, "Revenir à..."},
    {StrId::STORY_MENU_RESTART, "Recommencer l'histoire"},
    {StrId::STORY_MENU_SETTINGS, "Paramètres"},
    {StrId::STORY_MENU_BACK_TO_LIB, "Retour à la bibliothèque"},
    {StrId::CONFIRM_REWIND_TITLE, "Revenir en arrière"},
    {StrId::CONFIRM_REWIND_LAST_MSG, "Revenir au dernier point de sauvegarde" EENK_FR_NBSP "?\n\nLa progression actuelle sera perdue."},
    {StrId::CONFIRM_REWIND_TO_FMT, "Revenir à «" EENK_FR_NBSP "%s" EENK_FR_NBSP "»" EENK_FR_NBSP "?\n\nLa progression après ce point sera perdue."},
    {StrId::CONFIRM_RESTART_TITLE, "Recommencer"},
    {StrId::CONFIRM_RESTART_MSG, "Recommencer l'histoire depuis le début" EENK_FR_NBSP "?\n\nLa progression et les points de sauvegarde seront perdus."},

    // ── Catalogue intégré ─────────────────────────────────────────────────────
    {StrId::CAT_TITLE, "Catalogue d'histoires"},
    {StrId::CAT_DETAIL_TITLE, "Détails de l'histoire"},
    {StrId::CAT_WIFI_HEADER, "Wi-Fi"},
    {StrId::CAT_WIFI_CONNECTING, "Connexion au Wi-Fi..."},
    {StrId::CAT_WIFI_CONNECTING_SUB, "Utilisation du réseau Wi-Fi enregistré dans CrossPoint."},
    {StrId::CAT_NO_WIFI_HEADER, "Aucun Wi-Fi"},
    {StrId::CAT_NO_WIFI_TITLE, "Aucun réseau Wi-Fi configuré"},
    {StrId::CAT_NO_WIFI_DETAIL, "Connectez-vous au Wi-Fi dans les paramètres de CrossPoint, ou envoyez des fichiers .eenk via le gestionnaire de fichiers."},
    {StrId::CAT_WIFI_ERR_HEADER, "Erreur Wi-Fi"},
    {StrId::CAT_WIFI_ERR_TITLE, "Connexion au Wi-Fi impossible"},
    {StrId::CAT_WIFI_ERR_DETAIL, "Vérifiez votre routeur ou vos réglages Wi-Fi et réessayez."},
    {StrId::CAT_LOADING, "Chargement du catalogue..."},
    {StrId::CAT_LOADING_SUB, "Récupération des histoires eenk..."},
    {StrId::CAT_ERR_HEADER, "Erreur du catalogue"},
    {StrId::CAT_ERR_TITLE, "Impossible de charger le catalogue"},
    {StrId::CAT_ERR_NET_FMT, "Échec de la requête réseau (erreur %d)."},
    {StrId::CAT_ERR_HTTP_FMT, "Le serveur a renvoyé HTTP %d."},
    {StrId::CAT_ERR_PARSE, "Impossible de lire la réponse du catalogue."},
    {StrId::CAT_NO_DESC, "Aucune description disponible."},
    {StrId::CAT_BY_AUTHOR_FMT, "par %s"},
    {StrId::CAT_BADGE_INSTALLED, "Installée"},
    {StrId::CAT_STATUS_INSTALLED_SD, "Installée sur la carte SD"},
    {StrId::CAT_STATUS_FREE_FILES_FMT, "Gratuit (%u fichiers)"},
    {StrId::CAT_STATUS_FREE_EENK, "Gratuit (paquet .eenk)"},
    {StrId::CAT_STATUS_CONVERT_EENKY, "À convertir sur ordinateur avec eenky"},
    {StrId::CAT_CARD_INSTALL_FILES_FMT, "Installer (%u fichiers)"},
    {StrId::CAT_CARD_INSTALL_EENK, "Installer (.eenk)"},
    {StrId::CAT_CARD_CONVERT_EENKY, "Convertir avec eenky"},
    {StrId::CAT_BTN_INSTALL, "Installer l'histoire"},
    {StrId::CAT_BTN_REINSTALL, "Réinstaller l'histoire"},
    {StrId::CAT_EXTERNAL_INFO, "Convertissez localement avec eenky sur votre ordinateur, puis envoyez le .eenk via le gestionnaire de fichiers."},
    {StrId::CAT_INSTALLING, "Installation"},
    {StrId::CAT_DL_FILE_FMT, "Téléchargement de %s (%d / %d)..."},
    {StrId::CAT_DL_EENK, "Téléchargement du paquet .eenk..."},
    {StrId::CAT_UNPACKING_EENK, "Extraction de l'archive .eenk..."},
    {StrId::CAT_SAVING_FILE_FMT, "Enregistrement de %s (%d / %d)..."},
    {StrId::CAT_INSTALLED_HEADER, "Installée"},
    {StrId::CAT_INSTALLED_DETAIL, "Prête à jouer dans votre bibliothèque."},
    {StrId::CAT_INSTALL_FAIL_HEADER, "Échec de l'installation"},
    {StrId::CAT_INSTALL_FAIL_GENERIC, "Impossible d'installer l'histoire."},
    {StrId::CAT_ERR_DENIED, "Accès refusé par le serveur (HTTP 401/403)."},
    {StrId::CAT_ERR_TOO_BIG, "Fichier trop volumineux pour cet appareil."},
    {StrId::CAT_ERR_UNAVAILABLE, "Réseau ou stockage indisponible."},
    {StrId::CAT_ERR_INVALID_URL, "URL ou destination de téléchargement invalide."},
    {StrId::CAT_ERR_DL_FAILED, "Échec du téléchargement (vérifiez le Wi-Fi)."},
    {StrId::CAT_ERR_MISSING_BIN, "Fichier .bin absent dans le catalogue."},
    {StrId::CAT_ERR_INVALID_BIN, "Le fichier d'histoire téléchargé est invalide."},
    {StrId::CAT_ERR_READ_ARCHIVE, "Impossible de lire l'archive .eenk téléchargée."},
    {StrId::CAT_ERR_UNPACK_FAILED, "Échec de l'extraction de l'archive .eenk."},
    {StrId::CAT_ERR_WRITE_FILE_FMT, "Impossible d'écrire %s sur la carte SD."},
    {StrId::UNTITLED_STORY, "Histoire sans titre"},

    // ── Z-machine parser player ───────────────────────────────────────────────
    {StrId::Z_TAB_MOVE, "ALLER"},
    {StrId::Z_TAB_ACTIONS, "ACT"},
    {StrId::Z_TAB_WORDS, "MOTS"},
    {StrId::Z_TAB_HISTORY, "HIST"},
    {StrId::Z_BTN_CONTINUE, "CONTINUER"},
    {StrId::Z_CHAR_PROMPT, "APPUYEZ POUR CONTINUER"},
    {StrId::Z_PROMPT_PLACEHOLDER, "Toucher ou écrire..."},
    {StrId::Z_KB_PROMPT, "Entrer une commande"},
    {StrId::Z_MENU_UNDO, "Annuler le tour"},
    {StrId::Z_MENU_SCORE_TURNS_FMT, "Score %d · %d tours"},
    {StrId::Z_NOTE_UNDID, "[Tour précédent annulé]"},
    {StrId::Z_NOTE_RESUMED, "[Partie reprise]"},
    {StrId::Z_TOUCH_REQUIRED_TITLE, "Écran tactile requis"},
    {StrId::Z_TOUCH_REQUIRED_MSG, "Les histoires Z-machine nécessitent un appareil tactile."},
    {StrId::CAT_STATUS_FREE_ZCODE, "Gratuit (Z-Machine)"},
    {StrId::CAT_CARD_INSTALL_ZCODE, "Installer (Z-Code)"},
};
// clang-format on

constexpr i18n::detail::Table kTable = i18n::detail::buildTable(kEntries);
static_assert(i18n::detail::noDuplicates(kEntries), "duplicate string id");

}  // namespace

const i18n::detail::Table& i18n::detail::tableFr() { return kTable; }

}  // namespace eenk_dsn

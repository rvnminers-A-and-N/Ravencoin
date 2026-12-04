// Copyright (c) 2011-2016 The Bitcoin Core developers
// Copyright (c) 2017-2021 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_GUICONSTANTS_H
#define RAVEN_QT_GUICONSTANTS_H

/* Milliseconds between model updates */
static const int MODEL_UPDATE_DELAY = 250;

/* AskPassphraseDialog -- Maximum passphrase length */
static const int MAX_PASSPHRASE_SIZE = 1024;

/* RavenGUI -- Size of icons in status bar */
static const int STATUSBAR_ICONSIZE = 16;

static const bool DEFAULT_SPLASHSCREEN = true;

/* The dark mode is on. Text has a contrast of at least 4.5 to what it is on in both modes, see the contrast tests. */
extern bool darkModeEnabled;

/* Invalid field background style */
#define STYLE_INVALID "background:#FF8080; color: black; border: 1px solid lightgray; padding: 0px;"
#define STYLE_VALID "border: 1px solid lightgray; padding: 0px;"

/* Transaction list -- unconfirmed transaction */
#define COLOR_UNCONFIRMED (darkModeEnabled ? QColor("#b8b8b8") : QColor("#666666"))
/* Transaction list -- negative amount */
#define COLOR_NEGATIVE (darkModeEnabled ? QColor("#ff9a9a") : QColor("#cc0000"))
/* Transaction list -- bare address (without label) */
#define COLOR_BAREADDRESS (darkModeEnabled ? QColor("#b8b8b8") : QColor("#666666"))
/* Transaction list -- TX status decoration - open until date */
#define COLOR_TX_STATUS_OPENUNTILDATE (darkModeEnabled ? QColor("#9a9aff") : QColor(64, 64, 255))
/* Transaction list -- TX status decoration - danger, tx needs attention */
#define COLOR_TX_STATUS_DANGER (darkModeEnabled ? QColor("#f0a8a8") : QColor("#a83232"))
/* Transaction list -- TX status decoration - default color */
#define COLOR_BLACK QColor(0, 0, 0)
/* Widget Background color - default color */
#define COLOR_WHITE QColor(255, 255, 255)

#define COLOR_WALLETFRAME_SHADOW QColor(0,0,0,71)

/* Color of warnings next to a field */
#define COLOR_WARNING (darkModeEnabled ? QColor("#ff9a9a") : QColor("#b71c1c"))
/* Color of the unit in the status bar, and of the menu with the units */
#define COLOR_UNIT (darkModeEnabled ? QColor("#f7a35a") : QColor("#b8371f"))
/* Color of numbers that went up, and of values that will change */
#define COLOR_POSITIVE (darkModeEnabled ? QColor("#6fdc6f") : QColor("#007000"))

/* Color of labels */
#define COLOR_LABELS (darkModeEnabled ? QColor("#9db0f0") : QColor("#4960ad"))

/** LIGHT MODE */
/* Background color, very light gray */
#define COLOR_BACKGROUND_LIGHT QColor("#fbfbfe")
/* Ravencoin dark orange */
#define COLOR_DARK_ORANGE QColor("#f05239")
/* Ravencoin light orange */
#define COLOR_LIGHT_ORANGE QColor("#f79433")
/* Ravencoin dark blue */
#define COLOR_DARK_BLUE QColor("#384192")
/* Ravencoin light blue */
#define COLOR_LIGHT_BLUE QColor("#4560b8")
/* Ravencoin asset text */
#define COLOR_ASSET_TEXT QColor(255, 255, 255)
/* Ravencoin shadow color - light mode */
#define COLOR_SHADOW_LIGHT QColor("#e1e6f3")
/* Toolbar not selected text color */
#define COLOR_TOOLBAR_NOT_SELECTED_TEXT QColor("#dfe6ff")
/* Toolbar selected text color */
#define COLOR_TOOLBAR_SELECTED_TEXT COLOR_WHITE
/* Toolbar text color below the pointer */
#define COLOR_TOOLBAR_HOVER_TEXT QColor("#ffe0b8")
#define COLOR_TOOLBAR_HOVER_TEXT_DARK_MODE QColor("#f7a35a")
/* Text on the orange cards of the assets that this wallet controls */
#define COLOR_ADMIN_CARD_TEXT COLOR_BLACK
/* Send entries background color */
#define COLOR_SENDENTRIES_BACKGROUND QColor("#fbfbfe")


/** DARK MODE */
/* Widget background color, dark mode */
#define COLOR_WIDGET_BACKGROUND_DARK QColor("#1c2535")
/* Ravencoin shadow color - dark mode */
#define COLOR_SHADOW_DARK QColor("#0c1b3d")
/* Ravencoin Light blue - dark mode - dark mode */
#define COLOR_LIGHT_BLUE_DARK QColor("#1e2636")
/* Ravencoin Dark blue - dark mode - dark mode */
#define COLOR_DARK_BLUE_DARK QColor("#0b1018")
/* Pricing widget background color */
#define COLOR_PRICING_WIDGET QColor("#161e2d")
/* Ravencoin dark mode administrator background color */
#define COLOR_ADMIN_CARD_DARK COLOR_BLACK
/* Ravencoin dark mode regular asset background color */
#define COLOR_REGULAR_CARD_DARK_BLUE_DARK_MODE QColor("#06132a")
/* Ravencoin dark mode regular asset background color */
#define COLOR_REGULAR_CARD_LIGHT_BLUE_DARK_MODE QColor("#0e1b3b")
/* Toolbar not selected text color */
#define COLOR_TOOLBAR_NOT_SELECTED_TEXT_DARK_MODE QColor("#8b9ee0")
/* Toolbar selected text color */
#define COLOR_TOOLBAR_SELECTED_TEXT_DARK_MODE QColor("#c5ccdf")
/* Send entries background color dark mode */
#define COLOR_SENDENTRIES_BACKGROUND_DARK QColor("#1c2535")


/* Ravencoin label color as a string */
#define STRING_LABEL_COLOR QString("color: %1").arg(COLOR_LABELS.name())
#define STRING_LABEL_COLOR_WARNING QString("color: %1").arg(COLOR_WARNING.name())








/* Tooltips longer than this (in characters) are converted into rich text,
   so that they can be word-wrapped.
 */
static const int TOOLTIP_WRAP_THRESHOLD = 80;

/* Maximum allowed URI length */
static const int MAX_URI_LENGTH = 255;

/* QRCodeDialog -- size of exported QR Code image */
#define QR_IMAGE_SIZE 300

/* Number of frames in spinner animation */
#define SPINNER_FRAMES 36

#define QAPP_ORG_NAME "Raven"
#define QAPP_ORG_DOMAIN "raven.org"
#define QAPP_APP_NAME_DEFAULT "Raven-Qt"
#define QAPP_APP_NAME_TESTNET "Raven-Qt-testnet"
#define QAPP_APP_NAME_DEVNET "Raven-Qt-devnet"

/* Default third party browser urls */
#define DEFAULT_THIRD_PARTY_BROWSERS "https://api.ravencoin.org/tx/%s|https://rvn.cryptoscope.io/tx/?txid=%s|https://blockbook.ravencoin.org/tx/%s|https://explorer.mangofarmassets.com/tx/%s|https://www.assetsexplorer.com/tx/%s|https://explorer.ravenland.org/tx/%s"

/* Default IPFS viewer */
#define DEFAULT_IPFS_VIEWER "https://ipfs.io/ipfs/%s"

/* The web site that tells the newest version, see the network options. For the market price see pricefeed.h. */
#define RELEASE_HOST "api.github.com"

#endif // RAVEN_QT_GUICONSTANTS_H

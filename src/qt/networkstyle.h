// Copyright (c) 2014 The Bitcoin Core developers
// Copyright (c) 2017-2019 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_NETWORKSTYLE_H
#define RAVEN_QT_NETWORKSTYLE_H

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QString>

class QLabel;
class QWidget;

/** The colours of a network: the one table that the icons, the strip, the tool bar, the splash screen and the
 *  About box read. doc/network-colors.md lists the same values for the other programs (Android, Sisyphus). */
struct NetworkColors
{
    const char *networkId;
    int iconHueShift;             //!< degrees round the colour wheel from the mainnet icon
    int iconSaturationReduction;  //!< of 255
    const char *stripLight;       //!< background of the strip with white text, light mode (at least 4.5:1)
    const char *stripDark;        //!< the same in dark mode
    const char *toolbarTopLight;  //!< the tool bar gradient, light mode
    const char *toolbarBottomLight;
    const char *toolbarTopDark;   //!< the tool bar gradient, dark mode
    const char *toolbarBottomDark;
};

/* Coin network-specific GUI style information */
class NetworkStyle
{
public:
    /** Get style associated with provided BIP70 network id, or 0 if not known */
    static const NetworkStyle *instantiate(const QString &networkId);

    const QString &getAppName() const { return appName; }
    const QIcon &getAppIcon() const { return appIcon; }
    const QIcon &getSplashIcon() const { return splashIcon; }
    const QIcon &getTrayAndWindowIcon() const { return trayAndWindowIcon; }
    const QString &getTitleAddText() const { return titleAddText; }

    /** The colours of a network id, or null for mainnet and ids that aren't known */
    static const NetworkColors *colorsFor(const QString &networkId);
    /** Every row of the table, for the tests and the documentation */
    static const NetworkColors *colorTable(unsigned &count);

    /** Null on mainnet */
    const NetworkColors *getColors() const { return colors; }
    bool isMainNetwork() const { return !colors; }
    /** "Testnet", "Regtest", "Devnet"; empty on mainnet */
    QString getNetworkName() const;
    /** "Testnet: coins have no value"; empty on mainnet */
    QString getNoValueText() const;
    QColor getStripColor(bool darkMode) const;
    static QColor getStripTextColor() { return QColor(255, 255, 255); }
    /** The tool bar gradient of this network, or the given colours on mainnet */
    QColor getToolbarTop(bool darkMode, const QColor &mainColor) const;
    QColor getToolbarBottom(bool darkMode, const QColor &mainColor) const;
    /** A strip with the network's name and that its coins have no value, in its colour; null on mainnet */
    QLabel *makeStrip(bool darkMode, QWidget *parent) const;

    /** The icon of mainnet turned by a hue shift and less saturated, as the icons of the networks are made */
    static QPixmap shiftedPixmap(const QPixmap &pixmap, int hueShift, int saturationReduction);

private:
    friend class NetworkStyleTests;
    NetworkStyle(const QString &networkId, const QString &appName, const char *titleAddText);

    QString networkId;
    const NetworkColors *colors;

    QString appName;
    QIcon appIcon;
    QIcon splashIcon;
    QIcon trayAndWindowIcon;
    QString titleAddText;
};

#endif // RAVEN_QT_NETWORKSTYLE_H

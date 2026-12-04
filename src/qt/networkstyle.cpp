// Copyright (c) 2014-2016 The Bitcoin Core developers
// Copyright (c) 2017-2019 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "networkstyle.h"

#include "guiconstants.h"

#include <QApplication>
#include <QLabel>

static const struct {
    const char *networkId;
    const char *appName;
    const int iconColorHueShift;            // not read: the colours are in network_colors below
    const int iconColorSaturationReduction; // not read
    const char *titleAddText;
} network_styles[] = {
    {"main", QAPP_APP_NAME_DEFAULT, 0, 0, ""},
    {"test", QAPP_APP_NAME_TESTNET, 70, 30, QT_TRANSLATE_NOOP("SplashScreen", "[testnet]")},
    {"regtest", QAPP_APP_NAME_TESTNET, 160, 30, "[regtest]"}
};
static const unsigned network_styles_count = sizeof(network_styles)/sizeof(*network_styles);

/** The colours of the networks, evenly round the wheel from mainnet: testnet 90, regtest 180, devnet 270 degrees.
 *  Regtest is at 225 rather than 180: turned by 180 the orange of the raven lands on 190, the cyan of Evrmore's
 *  mainnet icon. The strip and tool bar colours meet 4.5:1 against their text (networkstyletests checks it).
 *  doc/network-colors.md has the same table. Mainnet has no row: its colours are the ones of the style. */
static const NetworkColors network_colors[] = {
    // id, hue shift, saturation reduction, strip light, strip dark, tool bar light top/bottom, dark top/bottom
    {"test", 90, 30, "#3d8017", "#345f1c", "#a43d88", "#92387a", "#361e30", "#180b15"},
    {"regtest", 225, 30, "#2235c3", "#222c77", "#4a6e29", "#4a6d2a", "#2a361e", "#11180b"},
    {"devnet", 270, 30, "#8822c3", "#582277", "#2b723d", "#2b713e", "#1e3624", "#0b180e"},
};
static const unsigned network_colors_count = sizeof(network_colors)/sizeof(*network_colors);

const NetworkColors *NetworkStyle::colorsFor(const QString &networkId)
{
    for (unsigned x = 0; x < network_colors_count; ++x)
        if (networkId == network_colors[x].networkId)
            return &network_colors[x];
    return nullptr;
}

const NetworkColors *NetworkStyle::colorTable(unsigned &count)
{
    count = network_colors_count;
    return network_colors;
}

QPixmap NetworkStyle::shiftedPixmap(const QPixmap &source, int hueShift, int saturationReduction)
{
    if (hueShift == 0 && saturationReduction == 0)
        return source;
    QImage img = source.toImage().convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < img.height(); y++) {
        QRgb *scL = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < img.width(); x++) {
            // QColor::getHsl doesn't return the alpha value
            const int a = qAlpha(scL[x]);
            QColor col(scL[x]);
            int h, s, l;
            col.getHsl(&h, &s, &l);
            if (h >= 0) // -1 for greys, which stay as they are
                h = (h + hueShift) % 360;
            if (s > saturationReduction)
                s -= saturationReduction;
            col.setHsl(h, s, l, a);
            scL[x] = col.rgba();
        }
    }
    return QPixmap::fromImage(img);
}

// titleAddText needs to be const char* for tr()
NetworkStyle::NetworkStyle(const QString &_networkId, const QString &_appName, const char *_titleAddText):
    appName(_appName),
    titleAddText(qApp->translate("SplashScreen", _titleAddText)),
    networkId(_networkId),
    colors(colorsFor(_networkId))
{
    QPixmap pixmap(":/icons/raven");
    if (colors)
        pixmap = shiftedPixmap(pixmap, colors->iconHueShift, colors->iconSaturationReduction);

    splashIcon          = QIcon(pixmap.scaled(QSize(310,310),Qt::KeepAspectRatio,Qt::SmoothTransformation));
    appIcon             = QIcon(pixmap);
    trayAndWindowIcon   = QIcon(pixmap.scaled(QSize(256,256)));
}

QString NetworkStyle::getNetworkName() const
{
    if (!colors)
        return QString();
    if (networkId == "test")
        return qApp->translate("NetworkStyle", "Testnet");
    if (networkId == "regtest")
        return qApp->translate("NetworkStyle", "Regtest");
    if (networkId == "devnet")
        return qApp->translate("NetworkStyle", "Devnet");
    return networkId;
}

QString NetworkStyle::getNoValueText() const
{
    if (!colors)
        return QString();
    return qApp->translate("NetworkStyle", "%1: coins have no value").arg(getNetworkName());
}

QColor NetworkStyle::getStripColor(bool darkMode) const
{
    if (!colors)
        return QColor();
    return QColor(darkMode ? colors->stripDark : colors->stripLight);
}

QColor NetworkStyle::getToolbarTop(bool darkMode, const QColor &mainColor) const
{
    if (!colors)
        return mainColor;
    return QColor(darkMode ? colors->toolbarTopDark : colors->toolbarTopLight);
}

QColor NetworkStyle::getToolbarBottom(bool darkMode, const QColor &mainColor) const
{
    if (!colors)
        return mainColor;
    return QColor(darkMode ? colors->toolbarBottomDark : colors->toolbarBottomLight);
}

QLabel *NetworkStyle::makeStrip(bool darkMode, QWidget *parent) const
{
    if (!colors)
        return nullptr;
    QLabel *strip = new QLabel(getNoValueText(), parent);
    strip->setObjectName("networkStrip");
    strip->setAccessibleName(getNoValueText());
    strip->setAlignment(Qt::AlignCenter);
    strip->setContentsMargins(6, 4, 6, 4);
    QFont font = strip->font();
    font.setBold(true);
    strip->setFont(font);
    strip->setAutoFillBackground(true);
    QPalette palette = strip->palette();
    palette.setColor(QPalette::Window, getStripColor(darkMode));
    palette.setColor(QPalette::WindowText, getStripTextColor());
    strip->setPalette(palette);
    // style sheets of the parents win over the palette
    strip->setStyleSheet(QString("QLabel#networkStrip { background-color: %1; color: %2; }").arg(getStripColor(darkMode).name(), getStripTextColor().name()));
    return strip;
}

const NetworkStyle *NetworkStyle::instantiate(const QString &networkId)
{
    for (unsigned x=0; x<network_styles_count; ++x)
    {
        if (networkId == network_styles[x].networkId)
        {
            return new NetworkStyle(
                    network_styles[x].networkId,
                    network_styles[x].appName,
                    network_styles[x].titleAddText);
        }
    }
    return 0;
}

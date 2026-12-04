// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "networkstyletests.h"

#include "qt/darkstyle.h"
#include "qt/guiconstants.h"
#include "qt/networkstyle.h"
#include "qt/platformstyle.h"
#include "qt/ravengui.h"
#include "qt/splashscreen.h"
#include "qt/utilitydialog.h"

#include <QApplication>
#include <QDir>
#include <QLabel>
#include <QSettings>
#include <QStyle>

#include <algorithm>
#include <cmath>
#include <memory>

namespace {

const char *const ICON = ":/icons/raven";
/** The hues of the other chain's mainnet icon: Evrmore's cyan */
const int OTHER_MAINNET_HUES[] = {190};
const char *const NETWORKS[] = {"main", "test", "regtest", "devnet"};

double Luminance(const QColor &color)
{
    auto channel = [](double c) { return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    return 0.2126 * channel(color.redF()) + 0.7152 * channel(color.greenF()) + 0.0722 * channel(color.blueF());
}

double Contrast(const QColor &a, const QColor &b)
{
    const double la = Luminance(a), lb = Luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

int HueDistance(int a, int b)
{
    const int d = std::abs(a - b) % 360;
    return std::min(d, 360 - d);
}

void SetMode(bool fDark)
{
    darkModeEnabled = fDark;
    if (fDark)
        QApplication::setStyle(new DarkStyle);
    else
        QApplication::setStyle("fusion");
    QPalette palette = QApplication::style()->standardPalette();
    if (fDark)
        DarkStyle().polish(palette);
    QApplication::setPalette(palette);
}

QString ScreenshotDir()
{
    const QString dir = QString::fromLocal8Bit(qgetenv("NETWORK_SCREENSHOTS"));
    if (!dir.isEmpty())
        QDir().mkpath(dir);
    return dir;
}

} // namespace

const NetworkStyle *NetworkStyleTests::instantiate(const QString &networkId)
{
    if (const NetworkStyle *style = NetworkStyle::instantiate(networkId))
        return style;
    return new NetworkStyle(networkId, QString("Raven-Qt-") + networkId, "[devnet]");
}

void NetworkStyleTests::initTestCase()
{
    Q_INIT_RESOURCE(raven);
}

void NetworkStyleTests::tableTest()
{
    unsigned count = 0;
    const NetworkColors *table = NetworkStyle::colorTable(count);
    QCOMPARE(count, 3u);
    QCOMPARE(NetworkStyle::colorsFor("main"), (const NetworkColors *)nullptr);
    QCOMPARE(NetworkStyle::colorsFor("nonsense"), (const NetworkColors *)nullptr);
    // evenly round the wheel; regtest is turned on to 225 so that it isn't the other chain's mainnet (see the table)
    const int shifts[] = {90, 225, 270};
    const char *const ids[] = {"test", "regtest", "devnet"};
    for (unsigned i = 0; i < count; i++) {
        QCOMPARE(QString(table[i].networkId), QString(ids[i]));
        QCOMPARE(table[i].iconHueShift, shifts[i]);
        QCOMPARE(table[i].iconSaturationReduction, 30);
        QCOMPARE(NetworkStyle::colorsFor(ids[i]), &table[i]);
        for (const char *color : {table[i].stripLight, table[i].stripDark, table[i].toolbarTopLight, table[i].toolbarBottomLight, table[i].toolbarTopDark, table[i].toolbarBottomDark})
            QVERIFY2(QColor(color).isValid(), color);
    }
    std::unique_ptr<const NetworkStyle> main(NetworkStyle::instantiate("main"));
    QVERIFY(main->isMainNetwork());
    QVERIFY(main->getNoValueText().isEmpty());
    QCOMPARE(main->getToolbarTop(false, QColor("#123456")), QColor("#123456"));
    for (const char *id : ids) {
        std::unique_ptr<const NetworkStyle> style(instantiate(id));
        QVERIFY(!style->isMainNetwork());
        QVERIFY(style->getNoValueText().contains("coins have no value"));
        QVERIFY(style->getNoValueText().startsWith(style->getNetworkName()));
    }
}

void NetworkStyleTests::contrastTest()
{
    unsigned count = 0;
    const NetworkColors *table = NetworkStyle::colorTable(count);
    for (unsigned i = 0; i < count; i++) {
        const QString id = table[i].networkId;
        for (const char *strip : {table[i].stripLight, table[i].stripDark}) {
            const double contrast = Contrast(QColor(strip), NetworkStyle::getStripTextColor());
            QVERIFY2(contrast >= 4.5, qPrintable(QString("%1 strip %2: %3").arg(id, strip).arg(contrast)));
        }
        for (const char *background : {table[i].toolbarTopLight, table[i].toolbarBottomLight}) {
            for (const QColor &text : {COLOR_TOOLBAR_NOT_SELECTED_TEXT, COLOR_TOOLBAR_SELECTED_TEXT, COLOR_TOOLBAR_HOVER_TEXT}) {
                const double contrast = Contrast(QColor(background), text);
                QVERIFY2(contrast >= 4.5, qPrintable(QString("%1 tool bar %2 / %3: %4").arg(id, background, text.name()).arg(contrast)));
            }
        }
        for (const char *background : {table[i].toolbarTopDark, table[i].toolbarBottomDark}) {
            for (const QColor &text : {COLOR_TOOLBAR_NOT_SELECTED_TEXT_DARK_MODE, COLOR_TOOLBAR_SELECTED_TEXT_DARK_MODE, COLOR_TOOLBAR_HOVER_TEXT_DARK_MODE}) {
                const double contrast = Contrast(QColor(background), text);
                QVERIFY2(contrast >= 4.5, qPrintable(QString("%1 dark tool bar %2 / %3: %4").arg(id, background, text.name()).arg(contrast)));
            }
        }
    }
}

void NetworkStyleTests::iconTest()
{
    // The icon of no network may look like the other chain's mainnet: few coloured pixels near its hues
    const QPixmap source = QPixmap(ICON).scaled(128, 128);
    QVERIFY(!source.isNull());
    auto nearOther = [](const QImage &image) {
        int coloured = 0, near = 0;
        for (int y = 0; y < image.height(); y++) {
            for (int x = 0; x < image.width(); x++) {
                const QRgb pixel = image.pixel(x, y);
                if (qAlpha(pixel) < 200)
                    continue;
                int h, s, l;
                QColor(pixel).getHsl(&h, &s, &l);
                if (h < 0 || s < 64 || l < 26 || l > 235)
                    continue;
                coloured++;
                for (int hue : OTHER_MAINNET_HUES) {
                    if (HueDistance(h, hue) <= 20) {
                        near++;
                        break;
                    }
                }
            }
        }
        return coloured ? double(near) / coloured : 0.0;
    };
    unsigned count = 0;
    const NetworkColors *table = NetworkStyle::colorTable(count);
    for (unsigned i = 0; i < count; i++) {
        std::unique_ptr<const NetworkStyle> style(instantiate(table[i].networkId));
        const QImage icon = style->getAppIcon().pixmap(QSize(128, 128)).toImage();
        const double share = nearOther(icon);
        QVERIFY2(share < 0.1, qPrintable(QString("%1: %2 of the icon near the other chain's mainnet").arg(table[i].networkId).arg(share)));
    }
    // The check tells: half a turn would have put the icon on the other chain's mainnet
    QVERIFY(nearOther(NetworkStyle::shiftedPixmap(source, 180, 30).toImage()) > 0.1);
    // and every network's icon is another
    for (unsigned i = 0; i < count; i++) {
        std::unique_ptr<const NetworkStyle> a(instantiate(table[i].networkId));
        std::unique_ptr<const NetworkStyle> main(NetworkStyle::instantiate("main"));
        QVERIFY(a->getAppIcon().pixmap(QSize(64, 64)).toImage() != main->getAppIcon().pixmap(QSize(64, 64)).toImage());
    }
}

void NetworkStyleTests::stripTest()
{
    for (bool fDark : {false, true}) {
        for (const char *id : NETWORKS) {
            std::unique_ptr<const NetworkStyle> style(instantiate(id));
            std::unique_ptr<QLabel> strip(style->makeStrip(fDark, nullptr));
            if (style->isMainNetwork()) {
                QVERIFY(!strip);
                continue;
            }
            QVERIFY(strip);
            QCOMPARE(strip->objectName(), QString("networkStrip"));
            QCOMPARE(strip->text(), style->getNoValueText());
            QCOMPARE(strip->accessibleName(), style->getNoValueText());
            strip->resize(400, 30);
            const QImage image = strip->grab().toImage();
            QCOMPARE(QColor(image.pixel(2, 2)), style->getStripColor(fDark));
        }
    }
}

void NetworkStyleTests::windowTest()
{
    const QString dir = ScreenshotDir();
    QSettings().setValue("fCheckUpdates", false);
    for (bool fDark : {false, true}) {
        SetMode(fDark);
        std::unique_ptr<const PlatformStyle> platform(PlatformStyle::instantiate("other"));
        for (const char *id : NETWORKS) {
            std::unique_ptr<const NetworkStyle> style(instantiate(id));
            const QString prefix = QString("%1/%2-%3-").arg(dir, fDark ? "dark" : "light", id);
            {
                // the main window: the strip on top, the tool bar in the network's colours
                RavenGUI window(platform.get(), style.get());
                window.resize(1024, 640);
                window.show();
                QTest::qWait(50);
                QLabel *strip = window.findChild<QLabel *>("networkStrip");
                QCOMPARE(!strip, style->isMainNetwork());
                if (strip) {
                    QVERIFY(strip->isVisible());
                    QVERIFY(strip->mapTo(&window, QPoint(0, 0)).y() < 40); // on top, under the menu bar
                    QCOMPARE(strip->width(), window.centralWidget()->width());
                    const QImage image = window.grab().toImage();
                    const QPoint corner = strip->mapTo(&window, QPoint(2, 2));
                    QCOMPARE(QColor(image.pixel(corner)), style->getStripColor(fDark));
                }
                const QColor top = style->getToolbarTop(fDark, platform->LightBlueColor());
                bool fToolbar = false;
                for (QWidget *widget : window.findChildren<QWidget *>())
                    fToolbar |= widget->styleSheet().contains(top.name());
                QVERIFY2(fToolbar, qPrintable(top.name()));
                QVERIFY(window.windowTitle().contains(style->getTitleAddText()));
                if (!dir.isEmpty())
                    QVERIFY(window.grab().save(prefix + "window.png"));
                window.hide();
            }
            {
                HelpMessageDialog about(nullptr, true);
                about.showNetwork(style.get());
                QCOMPARE(!about.findChild<QLabel *>("networkStrip"), style->isMainNetwork());
                QLabel *logo = about.findChild<QLabel *>("aboutLogo");
                if (logo && logo->pixmap() && !style->isMainNetwork())
                    QCOMPARE(logo->pixmap()->toImage(), style->getAppIcon().pixmap(logo->pixmap()->size()).toImage());
                if (!dir.isEmpty()) {
                    about.show();
                    QTest::qWait(30);
                    QVERIFY(about.grab().save(prefix + "about.png"));
                }
            }
            if (!fDark) {
                // the splash screen is always light
                SplashScreen splash(style.get());
                const QImage image = splash.grab().toImage();
                if (!style->isMainNetwork())
                    QCOMPARE(QColor(image.pixel(image.width() / 2, 2)), style->getStripColor(false));
                else
                    QVERIFY(QColor(image.pixel(image.width() / 2, 2)).lightness() > 230);
                if (!dir.isEmpty())
                    QVERIFY(image.save(prefix + "splash.png"));
            }
        }
    }
    qApp->setStyleSheet(QString());
    SetMode(false);
}

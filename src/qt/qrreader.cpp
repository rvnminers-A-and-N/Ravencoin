// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "qrreader.h"

#include "guiutil.h"
#include "platformstyle.h"

extern "C" {
#include "quirc/quirc.h"
}

#include <QGuiApplication>
#include <QIcon>
#include <QImageReader>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QToolButton>

#include <cstring>
#include <memory>

/** Largest side that is decoded; bigger pictures are scaled down first (quirc's memory grows with the area) */
static const int QR_MAX_SIDE = 4000;

QStringList QrReader::decode(const QImage& picture)
{
    QStringList texts;
    if (picture.isNull())
        return texts;
    QImage image = picture;
    if (image.width() > QR_MAX_SIDE || image.height() > QR_MAX_SIDE)
        image = image.scaled(QR_MAX_SIDE, QR_MAX_SIDE, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    // Transparent pixels read as white, as a code on a page
    QImage flat(image.size(), QImage::Format_RGB32);
    flat.fill(Qt::white);
    {
        QPainter painter(&flat);
        painter.drawImage(0, 0, image);
    }
    const QImage gray = flat.convertToFormat(QImage::Format_Grayscale8);

    std::unique_ptr<struct quirc, void (*)(struct quirc*)> decoder(quirc_new(), quirc_destroy);
    if (!decoder || quirc_resize(decoder.get(), gray.width(), gray.height()) < 0)
        return texts;
    int width = 0, height = 0;
    uint8_t* buffer = quirc_begin(decoder.get(), &width, &height);
    for (int y = 0; y < height; y++)
        memcpy(buffer + (size_t)y * width, gray.constScanLine(y), width);
    quirc_end(decoder.get());

    const int count = quirc_count(decoder.get());
    for (int i = 0; i < count; i++) {
        struct quirc_code code;
        struct quirc_data data;
        quirc_extract(decoder.get(), i, &code);
        quirc_decode_error_t error = quirc_decode(&code, &data);
        if (error == QUIRC_ERROR_DATA_ECC) {
            // Seen in a mirror, as some cameras show it
            quirc_flip(&code);
            error = quirc_decode(&code, &data);
        }
        if (error != QUIRC_SUCCESS)
            continue;
        const QString text = QString::fromUtf8(reinterpret_cast<const char*>(data.payload), data.payload_len);
        if (!text.isEmpty() && !texts.contains(text))
            texts.append(text);
    }
    return texts;
}

QImage QrReader::grabScreens()
{
    const QList<QScreen*> screens = QGuiApplication::screens();
    QRect all;
    for (QScreen* screen : screens)
        all |= screen->geometry();
    if (all.isEmpty())
        return QImage();
    QImage image(all.size(), QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    for (QScreen* screen : screens) {
        const QPixmap shot = screen->grabWindow(0);
        painter.drawPixmap(screen->geometry().topLeft() - all.topLeft(), shot);
    }
    return image;
}

QIcon QrReader::icon(const PlatformStyle* platformStyle)
{
    QPixmap pixmap(32, 32);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    const QColor colour = platformStyle ? platformStyle->SingleColor() : QColor(Qt::black);
    painter.setPen(Qt::NoPen);
    for (const QPoint& corner : {QPoint(2, 2), QPoint(19, 2), QPoint(2, 19)}) {
        painter.setBrush(colour);
        painter.drawRect(QRect(corner, QSize(11, 11)));
        painter.setBrush(Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_Clear);
        painter.drawRect(QRect(corner + QPoint(2, 2), QSize(7, 7)));
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setBrush(colour);
        painter.drawRect(QRect(corner + QPoint(4, 4), QSize(3, 3)));
    }
    painter.setBrush(colour);
    for (const QPoint& dot : {QPoint(20, 20), QPoint(26, 20), QPoint(23, 23), QPoint(20, 26), QPoint(26, 26), QPoint(16, 8), QPoint(8, 16)})
        painter.drawRect(QRect(dot, QSize(3, 3)));
    return QIcon(pixmap);
}

QString QrReader::use(const QImage& image, const std::function<bool(const QString&)>& accept)
{
    if (image.isNull())
        return tr("The picture can't be read.");
    const QStringList texts = decode(image);
    if (texts.isEmpty())
        return tr("No QR code was found in the picture. A sharp, upright picture where the code is at least 100 pixels wide works best.");
    for (const QString& text : texts) {
        if (accept(text))
            return QString();
    }
    return tr("The QR code holds no address or payment request of this network:\n%1").arg(texts.first().left(200));
}

QToolButton* QrReader::button(const PlatformStyle* platformStyle, QWidget* parent, const std::function<bool(const QString&)>& accept)
{
    QToolButton* button = new QToolButton(parent);
    button->setObjectName("qrReadButton");
    button->setIcon(icon(platformStyle));
    button->setIconSize(QSize(22, 22));
    button->setToolTip(tr("Read a QR code from a picture file or from the screen"));
    button->setAccessibleName(tr("Read a QR code"));
    button->setPopupMode(QToolButton::InstantPopup);
    QMenu* menu = new QMenu(button);
    QAction* fromFile = menu->addAction(tr("From a picture file..."));
    fromFile->setObjectName("qrFromFile");
    QAction* fromScreen = menu->addAction(tr("From the screen"));
    fromScreen->setObjectName("qrFromScreen");
    button->setMenu(menu);

    const auto show = [button](const QString& message) {
        if (!message.isEmpty())
            QMessageBox::information(button->window(), tr("Read a QR code"), message);
    };
    QObject::connect(fromFile, &QAction::triggered, button, [button, accept, show]() {
        QStringList formats;
        for (const QByteArray& format : QImageReader::supportedImageFormats())
            formats.append("*." + QString::fromLatin1(format));
        const QString file = GUIUtil::getOpenFileName(button->window(), tr("Read a QR code"), QString(),
                                                      tr("Pictures (%1)").arg(formats.join(' ')), nullptr);
        if (file.isEmpty())
            return;
        QImageReader reader(file);
        reader.setAutoTransform(true);
        show(use(reader.read(), accept));
    });
    QObject::connect(fromScreen, &QAction::triggered, button, [accept, show]() {
        show(use(grabScreens(), accept));
    });
    return button;
}

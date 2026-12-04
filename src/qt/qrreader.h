// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_QRREADER_H
#define RAVEN_QT_QRREADER_H

#include <functional>

#include <QImage>
#include <QObject>
#include <QStringList>

class PlatformStyle;
class QToolButton;
class QWidget;

/** Reads QR codes from a picture: a file, or what the screens show (no camera). Decoding is done by quirc (src/quirc, ISC licence). */
class QrReader : public QObject
{
    Q_OBJECT

public:
    /** The text of every QR code in the picture, in the order quirc finds them */
    static QStringList decode(const QImage& image);

    /** One picture of all screens, side by side as they are arranged */
    static QImage grabScreens();

    /** A picture of three finder squares in the colour of the platform's icons */
    static QIcon icon(const PlatformStyle* platformStyle);

    /**
     * A tool button with a menu: "From a picture file..." and "From the screen". The text of the first code that
     * `accept` takes is given to it; when no code is found or none is taken, the button says why in a message box.
     * `accept` returns false for text it can't use.
     */
    static QToolButton* button(const PlatformStyle* platformStyle, QWidget* parent, const std::function<bool(const QString&)>& accept);

    /** What the button does with a picture; public for the tests. Returns the message shown, empty when a code was taken. */
    static QString use(const QImage& image, const std::function<bool(const QString&)>& accept);
};

#endif // RAVEN_QT_QRREADER_H

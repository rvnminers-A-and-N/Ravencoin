// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_SWEEPDIALOG_H
#define RAVEN_QT_SWEEPDIALOG_H

#include "corepsbtbackend.h"

#include <QDialog>
#include <QMap>
#include <QString>

#include <functional>

class AssetWorker;
class PlatformStyle;
class UniValue;

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
class QPushButton;
QT_END_NAMESPACE

/** What sweepprivkey sent, or would send */
struct SweepResult
{
    QString txid;                   //!< empty for a preview
    QString address;                //!< empty for a preview to a new address
    int inputs = 0;
    qint64 amount = 0;
    qint64 fee = 0;
    QMap<QString, qint64> assets;
    QMap<QString, QString> skipped; //!< asset -> why it stays
    int remaining = 0;
    bool fPreview = false;
};

class SweepBackend
{
public:
    virtual ~SweepBackend() {}
    virtual bool sweep(const QString& key, const QString& address, bool fPreview, SweepResult& result, QString& error) = 0;
};

class CoreSweepBackend : public SweepBackend
{
public:
    explicit CoreSweepBackend(const CoreCaller& caller);
    bool sweep(const QString& key, const QString& address, bool fPreview, SweepResult& result, QString& error) override;
    static SweepResult fromResult(const UniValue& value);

private:
    CoreCaller call;
};

/**
 * Sweep a private key, like that of a paper wallet: everything it holds, coins and assets, goes to this wallet in one transaction
 * and the key is not kept. A preview first says what would be sent and the fee (sweepprivkey with preview).
 */
class SweepDialog : public QDialog
{
    Q_OBJECT

public:
    SweepDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    ~SweepDialog();
    void setBackend(SweepBackend* backend);
    void setCoinFormatter(const std::function<QString(qint64)>& formatter) { coinFormatter = formatter; }
    bool isWorking() const;

public Q_SLOTS:
    void previewClicked();
    void sweepClicked();
    void inputChanged();

private:
    void run(bool fPreview);
    QString describe(const SweepResult& result) const;
    QString coins(qint64 amount) const;

    SweepBackend* backend = nullptr;
    AssetWorker* worker;
    std::function<QString(qint64)> coinFormatter;
    QString previewed;              //!< key and address of the preview that is shown
    QLineEdit* key;
    QLineEdit* address;
    QLabel* preview;
    QLabel* result;
    QPushButton* buttonPreview;
    QPushButton* buttonSweep;
};

#endif // RAVEN_QT_SWEEPDIALOG_H

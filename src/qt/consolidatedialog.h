// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_CONSOLIDATEDIALOG_H
#define RAVEN_QT_CONSOLIDATEDIALOG_H

#include "corepsbtbackend.h"

#include <QDialog>
#include <QList>
#include <QString>

#include <functional>

class AssetWorker;
class PlatformStyle;
class UniValue;

QT_BEGIN_NAMESPACE
class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
QT_END_NAMESPACE

/** What to merge: the arguments of consolidateutxos */
struct ConsolidateRequest
{
    QString address;
    int minCoins = 2;
    int maxBatches = 1;
    qint64 maxAmount = -1;          //!< -1: no limit
    bool fOtherAddresses = false;

    bool operator==(const ConsolidateRequest& o) const
    {
        return address == o.address && minCoins == o.minCoins && maxBatches == o.maxBatches && maxAmount == o.maxAmount && fOtherAddresses == o.fOtherAddresses;
    }
    bool operator!=(const ConsolidateRequest& o) const { return !(*this == o); }
};

/** What consolidateutxos sent, or would send */
struct ConsolidateResult
{
    struct Batch {
        QString txid;               //!< empty for a preview
        int inputs = 0;
        qint64 amount = 0;
        qint64 fee = 0;
    };
    QList<Batch> batches;
    int remaining = 0;
    bool fPreview = false;

    int inputs() const;
    qint64 fee() const;
};

class ConsolidateBackend
{
public:
    virtual ~ConsolidateBackend() {}
    virtual bool consolidate(const ConsolidateRequest& request, bool fPreview, ConsolidateResult& result, QString& error) = 0;
    /** The address of this wallet that holds the most coins, and how many (none: false) */
    virtual bool busiestAddress(QString& address, int& coins, QString& error) = 0;
};

class CoreConsolidateBackend : public ConsolidateBackend
{
public:
    explicit CoreConsolidateBackend(const CoreCaller& caller);
    bool consolidate(const ConsolidateRequest& request, bool fPreview, ConsolidateResult& result, QString& error) override;
    bool busiestAddress(QString& address, int& coins, QString& error) override;
    static ConsolidateResult fromResult(const UniValue& value);
    static UniValue params(const ConsolidateRequest& request, bool fPreview);

private:
    CoreCaller call;
};

/**
 * Merge many small coins into few (consolidateutxos), as miners and pools need: a preview says how many transactions, coins and
 * what fee, and only what was previewed is sent.
 */
class ConsolidateDialog : public QDialog
{
    Q_OBJECT

public:
    ConsolidateDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    void setBackend(ConsolidateBackend* backend);
    void setCoinFormatter(const std::function<QString(qint64)>& formatter) { coinFormatter = formatter; }
    /** Whole coins, the unit of the parsing of "at most"; tests set it */
    void setAmountParser(const std::function<bool(const QString&, qint64&)>& parser) { amountParser = parser; }
    bool isWorking() const;
    bool currentRequest(ConsolidateRequest& request, QString& error) const;

public Q_SLOTS:
    void previewClicked();
    void mergeClicked();
    void inputChanged();

private:
    void run(bool fPreview);
    QString describe(const ConsolidateResult& result) const;
    QString coins(qint64 amount) const;

    ConsolidateBackend* backend = nullptr;
    AssetWorker* worker;
    std::function<QString(qint64)> coinFormatter;
    std::function<bool(const QString&, qint64&)> amountParser;
    bool fPreviewed = false;
    bool fInputWarning = false;     //!< the result shows what is wrong with the input
    ConsolidateRequest previewed;
    QLineEdit* address;
    QSpinBox* minCoins;
    QSpinBox* maxBatches;
    QLineEdit* maxAmount;
    QCheckBox* otherAddresses;
    QLabel* preview;
    QLabel* result;
    QPushButton* buttonPreview;
    QPushButton* buttonMerge;
};

#endif // RAVEN_QT_CONSOLIDATEDIALOG_H

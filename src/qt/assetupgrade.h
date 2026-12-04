// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_ASSETUPGRADE_H
#define RAVEN_QT_ASSETUPGRADE_H

#include <QDialog>
#include <QObject>
#include <QString>

class PlatformStyle;

QT_BEGIN_NAMESPACE
class QLabel;
QT_END_NAMESPACE

/** How far the activation of the next asset rules is, on this network. */
struct AssetUpgradeState
{
    enum Stage {
        Unknown,    //!< the chain isn't loaded yet
        Unplanned,  //!< this version has no date for it
        Waiting,    //!< the date has not come
        Signalling,
        LockedIn,
        Active,
        Failed
    };

    Stage stage = Unknown;
    bool fSyncing = false;
    qint64 startTime = 0;   //!< when signalling starts
    int count = 0;          //!< blocks of this window that signal
    int elapsed = 0;        //!< blocks of this window
    int period = 0;         //!< blocks of a window
    int threshold = 0;      //!< blocks that have to signal
    int height = 0;         //!< the last block
    int activeHeight = 0;   //!< the first block with the rules, if it is known

    bool isActive() const { return stage == Active; }
    bool operator==(const AssetUpgradeState& other) const
    {
        return stage == other.stage && fSyncing == other.fSyncing && startTime == other.startTime && count == other.count && elapsed == other.elapsed &&
               period == other.period && threshold == other.threshold && height == other.height && activeHeight == other.activeHeight;
    }
    bool operator!=(const AssetUpgradeState& other) const { return !(*this == other); }
};

/** What the entries that need the next asset rules depend on, see RewardsBackend. */
class AssetUpgradeBackend : public QObject
{
    Q_OBJECT

public:
    explicit AssetUpgradeBackend(QObject* parent = nullptr) : QObject(parent) {}

    virtual AssetUpgradeState state() const = 0;

Q_SIGNALS:
    void stateChanged();
    /** The entries are to be shown or hidden */
    void activeChanged(bool fActive);
};

/** Tells what the next asset rules bring, and whether this network has them. It is always there, in the help menu. */
class AssetUpgradeDialog : public QDialog
{
    Q_OBJECT

public:
    AssetUpgradeDialog(AssetUpgradeBackend* backend, QWidget* parent = nullptr);

    /** In words */
    static QString stateText(const AssetUpgradeState& state);

private Q_SLOTS:
    void update();

private:
    AssetUpgradeBackend* backend;
    QLabel* labelState;
};

#endif // RAVEN_QT_ASSETUPGRADE_H

// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TOKENWARNINGS_H
#define RAVEN_QT_TOKENWARNINGS_H

#include <QList>
#include <QString>
#include <QStringList>

class WalletModel;

/** What somebody who gets a token gets with it. */
struct TokenControl
{
    struct Vault
    {
        QString name;           //!< label or address
        int required = 1;
        int tokens = 1;
        QStringList contents;   //!< amounts with their names
    };

    QString token;
    QList<Vault> vaults;        //!< with something in them
    QString mineable;           //!< asset whose owner's share goes to the holder of the token; empty if there is none
    QString mineableShare;      //!< of a payout
    qint64 mineableBacklog = 0; //!< payouts

    bool isEmpty() const { return vaults.isEmpty() && mineable.isEmpty(); }
};

/** Warnings before a token is sent, or offered to somebody in exchange. Empty if it controls nothing. */
QStringList TokenWarningTexts(const QList<TokenControl>& controls);

/** Before a tag or a freeze is put on an address: what that means if it is a vault. Empty if it isn't one. */
QString VaultTagWarning(const QString& address);

/** As far as this wallet knows: vaults that it watches. Takes locks for a moment. */
QList<TokenControl> FindTokenControls(const WalletModel* walletModel, const QStringList& tokens);

#endif // RAVEN_QT_TOKENWARNINGS_H

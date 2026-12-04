// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_ADDRESSREUSE_H
#define RAVEN_QT_ADDRESSREUSE_H

#include <QString>

class CWallet;

/** Warnings when an address of this wallet is given out again: everyone who sees the chain can link the payments to it. */
namespace AddressReuse {
/** Transactions of this wallet (not conflicted) that paid the address */
int paymentsTo(const CWallet* wallet, const QString& address);
/** The warning for a payment request to an address that has been paid that many times, empty if never */
QString requestWarning(int payments);
/** The tooltip of "reuse an existing receiving address" */
QString reuseTip();
}

#endif // RAVEN_QT_ADDRESSREUSE_H

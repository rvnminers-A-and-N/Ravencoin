// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "addressreuse.h"

#include "base58.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QObject>

namespace AddressReuse {

int paymentsTo(const CWallet* wallet, const QString& address)
{
    if (!wallet)
        return 0;
    const CTxDestination dest = DecodeDestination(address.toStdString());
    if (!IsValidDestination(dest))
        return 0;
    const CScript script = GetScriptForDestination(dest);
    int payments = 0;
    LOCK2(cs_main, wallet->cs_wallet);
    for (const auto& item : wallet->mapWallet) {
        const CWalletTx& wtx = item.second;
        if (wtx.GetDepthInMainChain() < 0)
            continue;
        for (const CTxOut& out : wtx.tx->vout) {
            if (out.scriptPubKey == script) {
                payments++;
                break;
            }
        }
    }
    return payments;
}

QString requestWarning(int payments)
{
    if (payments <= 0)
        return QString();
    const QString paid = payments == 1 ? QObject::tr("This address has been paid once already.") : QObject::tr("This address has been paid %1 times already.").arg(payments);
    return paid + " " + QObject::tr("Everyone who sees the chain can tell that these payments go to the same wallet; a new address for "
                                    "each payment keeps them apart.");
}

QString reuseTip()
{
    return QObject::tr("Use an address that was given out before. Payments to the same address can be linked by everyone "
                       "who sees the chain; a new address for each payment is more private.");
}

} // namespace AddressReuse

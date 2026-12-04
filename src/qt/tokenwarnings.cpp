// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "tokenwarnings.h"

#include "assetamount.h"
#include "corecall.h"
#include "walletmodel.h"

#include "assets/assets.h"
#include "assets/mineable.h"
#include "base58.h"
#include "script/standard.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QObject>

#include <map>

static const int MAX_LISTED = 5;

QStringList TokenWarningTexts(const QList<TokenControl>& controls)
{
    QStringList texts;
    for (const TokenControl& control : controls) {
        for (const TokenControl::Vault& vault : control.vaults) {
            QString contents = QStringList(vault.contents.mid(0, MAX_LISTED)).join(", ");
            if (vault.contents.size() > MAX_LISTED)
                contents += ", ...";
            if (vault.required <= 1)
                texts << QObject::tr("%1 opens the token-controlled address %2, which holds %3. Whoever gets the token can take all of it.").arg(control.token, vault.name, contents);
            else
                texts << QObject::tr("%1 is one of %2 tokens for the token-controlled address %3, which holds %4; %5 of them open it. Whoever gets the token takes your place.").arg(control.token).arg(vault.tokens).arg(vault.name, contents).arg(vault.required);
        }
        if (!control.mineable.isEmpty())
            texts << QObject::tr("The owner's share of %1 (%2 of every payout) goes to whoever holds %3. From the next block on it would go to the new holder, the backlog of %4 payouts included.").arg(control.mineable, control.mineableShare, control.token).arg(control.mineableBacklog);
    }
    return texts;
}

QString VaultTagWarning(const QString& address)
{
    const CTxDestination dest = DecodeDestination(address.toStdString());
    if (!boost::get<CAssetAuthID>(&dest))
        return QString();
    return QObject::tr("This address is token-controlled. A tag or a freeze is about the token-controlled address, not about the people who hold its tokens: they can change without a new check.");
}

QList<TokenControl> FindTokenControls(const WalletModel* walletModel, const QStringList& tokens)
{
    QList<TokenControl> controls;
    CWallet* pwallet = walletModel ? const_cast<WalletModel*>(walletModel)->getWallet() : nullptr;
    if (!pwallet)
        return controls;

    LOCK2(cs_main, pwallet->cs_wallet);
    if (!AreAssetsV2Deployed())
        return controls;

    std::map<uint160, CAssetAuthPreimage> mapNaming; // vaults that name one of the tokens
    const AssetAuthPreimageMap mapPreimages = pwallet->GetAssetAuthPreimages();
    for (const auto& item : mapPreimages) {
        CAssetAuthPreimage preimage;
        std::string strError;
        if (!AssetAuthPreimageStrictFromRaw(item.second, preimage, strError))
            continue;
        for (const std::string& name : preimage.vOwnerAssetNames) {
            if (tokens.contains(QString::fromStdString(name)))
                mapNaming[item.first] = preimage;
        }
    }

    std::map<uint160, std::map<std::string, CAmount> > mapContents;
    for (const auto& entry : pwallet->mapWallet) {
        if (mapNaming.empty())
            break;
        for (unsigned int i = 0; i < entry.second.tx->vout.size(); i++) {
            const CTxOut& out = entry.second.tx->vout[i];
            uint160 hash;
            if (!out.scriptPubKey.IsAssetAuthScript() || !AssetAuthHashFromScript(out.scriptPubKey, hash) || !mapNaming.count(hash) ||
                !pwallet->IsAssetAuthOutput(entry.second, i) || pwallet->IsSpent(entry.first, i))
                continue;
            std::string name;
            CAmount nAmount = 0;
            if (out.scriptPubKey.IsAnyAssetScript() && GetAssetInfoFromScript(out.scriptPubKey, name, nAmount))
                mapContents[hash][name] += nAmount;
            else
                mapContents[hash][""] += out.nValue;
        }
    }

    for (const QString& token : tokens) {
        TokenControl control;
        control.token = token;
        for (const auto& item : mapNaming) {
            bool fNamed = false;
            for (const std::string& name : item.second.vOwnerAssetNames)
                fNamed = fNamed || QString::fromStdString(name) == token;
            if (!fNamed || mapContents[item.first].empty())
                continue;
            TokenControl::Vault vault;
            const CTxDestination dest = CAssetAuthID(item.first);
            const auto book = pwallet->mapAddressBook.find(dest);
            vault.name = QString::fromStdString(book != pwallet->mapAddressBook.end() && !book->second.name.empty() ? book->second.name : EncodeDestination(dest));
            vault.required = item.second.nRequired;
            vault.tokens = item.second.vOwnerAssetNames.size();
            for (const auto& content : mapContents[item.first]) {
                CNewAsset asset;
                const int units = IsAssetNameAnOwner(content.first) ? OWNER_UNITS : passets && passets->GetAssetMetaDataIfExists(content.first, asset) ? asset.units : MAX_UNIT;
                vault.contents << (content.first.empty() ? FormatCoins(walletModel, content.second) : AssetAmount::format(content.second, units, true) + " " + QString::fromStdString(content.first));
            }
            control.vaults.append(vault);
        }
        const std::string name = token.toStdString();
        CMineableSchedule schedule;
        if (IsAssetNameAnOwner(name) && mineableRegistry.Get("&" + name.substr(0, name.size() - 1), schedule) && schedule.asset.nFundAmount > 0 && !schedule.IsComplete()) {
            control.mineable = QString::fromStdString(schedule.asset.strName);
            control.mineableShare = AssetAmount::format(schedule.asset.nFundAmount, schedule.asset.nUnits, true);
            control.mineableBacklog = schedule.Backlog(chainActive.Height() + 1);
        }
        if (!control.isEmpty())
            controls.append(control);
    }
    return controls;
}

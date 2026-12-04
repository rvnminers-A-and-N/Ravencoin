// Copyright (c) 2011-2016 The Bitcoin Core developers
// Copyright (c) 2017-2020 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assettablemodel.h"
#include "assetrecord.h"

#include "guiconstants.h"
#include "guiutil.h"
#include "walletmodel.h"
#include "wallet/wallet.h"

#include "core_io.h"

#include "amount.h"
#include "assets/assets.h"
#include "validation.h"
#include "platformstyle.h"

#include <QDebug>
#include <QStringList>

#ifdef ENABLE_WALLET
/** Units of assets that blocks of this wallet claimed (mineable assets) and that have not matured yet,
 *  with the blocks until the first of them matures. They are not in GetAllMyAssetBalances. */
static std::map<std::string, std::pair<CAmount, int>> ImmatureAssetBalances(CWallet* pwallet)
{
    AssertLockHeld(cs_main);
    AssertLockHeld(pwallet->cs_wallet);
    std::map<std::string, std::pair<CAmount, int>> result;
    for (const auto& entry : pwallet->mapWallet) {
        const CWalletTx& wtx = entry.second;
        if (!wtx.IsCoinBase())
            continue;
        const int nToMaturity = wtx.GetBlocksToMaturity();
        if (nToMaturity <= 0 || !wtx.IsInMainChain())
            continue;
        for (const CTxOut& txout : wtx.tx->vout) {
            std::string strName;
            CAmount nAmount;
            if (!(pwallet->IsMine(txout) & ISMINE_SPENDABLE) || !GetAssetInfoFromScript(txout.scriptPubKey, strName, nAmount))
                continue;
            auto& balance = result[strName];
            balance.first += nAmount;
            balance.second = balance.second == 0 ? nToMaturity : std::min(balance.second, nToMaturity);
        }
    }
    return result;
}
#endif



class AssetTablePriv {
public:
    AssetTablePriv(AssetTableModel *_parent) :
            parent(_parent)
    {
    }

    AssetTableModel *parent;

    QList<AssetRecord> cachedBalances;

    // loads all current balances into cache
#ifdef ENABLE_WALLET
    void refreshWallet() {
        qDebug() << "AssetTablePriv::refreshWallet";
        auto currentActiveAssetCache = GetCurrentAssetCache();
        if (currentActiveAssetCache) {
            {
                // The wallet of this model: each wallet has its own list
                CWallet* const pwallet = parent->walletModel ? parent->walletModel->getWallet() : nullptr;
                if (!pwallet)
                    return;
                LOCK2(cs_main, pwallet->cs_wallet);
                std::map<std::string, CAmount> balances;
                std::map<std::string, std::vector<COutput> > outputs;
                if (!GetAllMyAssetBalances(pwallet, outputs, balances)) {
                    qWarning("AssetTablePriv::refreshWallet: Error retrieving asset balances");
                    return;
                }
                QList<AssetRecord> refreshedBalances;
                std::set<std::string> setAssetsToSkip;
                auto bal = balances.begin();
                for (; bal != balances.end(); bal++) {
                    // retrieve units for asset
                    uint8_t units = OWNER_UNITS;
                    bool fIsAdministrator = true;
                    std::string ipfsHash = "";

                    if (setAssetsToSkip.count(bal->first))
                        continue;

                    if (!IsAssetNameAnOwner(bal->first)) {
                        // Asset is not an administrator asset
                        CNewAsset assetData;
                        if (!currentActiveAssetCache->GetAssetMetaDataIfExists(bal->first, assetData)) {
                            // Not known yet, for example while its issue is unconfirmed. Show the others.
                            qDebug() << "AssetTablePriv::refreshWallet: No asset data for" << QString::fromStdString(bal->first);
                            continue;
                        }
                        units = assetData.units;
                        ipfsHash = assetData.strIPFSHash;
                        // If we have the administrator asset, add it to the skip listå
                        const std::string owner_name = GetAssetOwnerName(bal->first);
                        if (balances.count(owner_name)) {
                            setAssetsToSkip.insert(owner_name);
                        } else {
                            fIsAdministrator = false;
                        }
                    } else {
                        // Asset is an administrator asset, if we own assets that is administrators, skip this balance
                        std::string name = bal->first;
                        name.pop_back();
                        if (balances.count(name) || balances.count("$" + name)) {
                            setAssetsToSkip.insert(bal->first);
                            continue;
                        }
                    }
                    int64_t assetTime = 0;
                    const auto outputsIt = outputs.find(bal->first);
                    if (outputsIt != outputs.end()) {
                        for (const auto& txout : outputsIt->second) {
                            if (txout.tx && (assetTime == 0 || txout.tx->GetTxTime() < assetTime))
                                assetTime = txout.tx->GetTxTime();
                        }
                    }
                    refreshedBalances.append(AssetRecord(bal->first, bal->second, units, fIsAdministrator, EncodeAssetData(ipfsHash), assetTime));
                }
                // Mined units that are not spendable yet: next to the balance, or alone while none matured
                for (const auto& immature : ImmatureAssetBalances(pwallet)) {
                    AssetRecord* record = nullptr;
                    for (AssetRecord& existing : refreshedBalances) {
                        if (existing.name == immature.first)
                            record = &existing;
                    }
                    if (!record) {
                        CNewAsset assetData;
                        if (!currentActiveAssetCache->GetAssetMetaDataIfExists(immature.first, assetData))
                            continue;
                        refreshedBalances.append(AssetRecord(immature.first, 0, assetData.units, false, EncodeAssetData(assetData.strIPFSHash), 0));
                        record = &refreshedBalances.last();
                    }
                    record->immature = immature.second.first;
                    record->nMaturesIn = immature.second.second;
                }
                cachedBalances = refreshedBalances;
            }
        }
    }
#endif


    int size() {
        return cachedBalances.size();
    }

    AssetRecord *index(int idx) {
        if (idx >= 0 && idx < cachedBalances.size()) {
            return &cachedBalances[idx];
        }
        return 0;
    }

};

AssetTableModel::AssetTableModel(WalletModel *parent) :
        QAbstractTableModel(parent),
        walletModel(parent),
        priv(new AssetTablePriv(this))
{
    columns << tr("Name") << tr("Quantity");
#ifdef ENABLE_WALLET
    priv->refreshWallet();
#endif
};

AssetTableModel::~AssetTableModel()
{
    delete priv;
};

void AssetTableModel::checkBalanceChanged() {
    qDebug() << "AssetTableModel::CheckBalanceChanged";
    // TODO: optimize by 1) updating cache incrementally; and 2) emitting more specific dataChanged signals
    Q_EMIT layoutAboutToBeChanged();
#ifdef ENABLE_WALLET
    priv->refreshWallet();
#endif
    Q_EMIT dataChanged(index(0, 0, QModelIndex()), index(priv->size(), columns.length()-1, QModelIndex()));
    Q_EMIT layoutChanged();
}

int AssetTableModel::rowCount(const QModelIndex &parent) const
{
    Q_UNUSED(parent);
    return priv->size();
}

int AssetTableModel::columnCount(const QModelIndex &parent) const
{
    Q_UNUSED(parent);
    return 2;
}

QVariant AssetTableModel::data(const QModelIndex &index, int role) const
{
    Q_UNUSED(role);
    if(!index.isValid())
        return QVariant();
    AssetRecord *rec = static_cast<AssetRecord*>(index.internalPointer());

    switch (role)
    {
        case AmountRole:
            return (unsigned long long) rec->quantity;
        case AssetNameRole:
            return QString::fromStdString(rec->name);
        case FormattedAmountRole:
            return QString::fromStdString(rec->formattedQuantity());
        case ImmatureRole:
            return (qlonglong) rec->immature;
        case FormattedAmountWithImmatureRole:
            return formatWithImmature(rec);
        case AdministratorRole:
            return rec->fIsAdministrator;
        case AssetIPFSHashRole:
            return QString::fromStdString(rec->ipfshash);
        case AssetDateRole:
            return static_cast<qlonglong>(rec->nTime);
        case AssetIPFSHashDecorationRole:
        {
            if (index.column() == Quantity)
                return QVariant();

            if (rec->ipfshash.size() == 0)
                return QVariant();

            QPixmap pixmap;

            if (darkModeEnabled)
                pixmap = QPixmap::fromImage(QImage(":/icons/external_link_dark"));
            else
                pixmap = QPixmap::fromImage(QImage(":/icons/external_link"));

            return pixmap;
        }
        case Qt::DecorationRole:
        {
            if (index.column() == Quantity)
                return QVariant();

            if (!rec->fIsAdministrator)
                QVariant();

            QPixmap pixmap;

            if (darkModeEnabled)
                pixmap = QPixmap::fromImage(QImage(":/icons/asset_administrator_dark"));
            else
                pixmap = QPixmap::fromImage(QImage(":/icons/asset_administrator"));

            return pixmap;
        }
        case Qt::DisplayRole: {
            if (index.column() == Name)
                return QString::fromStdString(rec->name);
            else if (index.column() == Quantity)
                return formatWithImmature(rec);
        }
        case Qt::ToolTipRole:
            return formatTooltip(rec);
        case Qt::TextAlignmentRole:
        {
            if (index.column() == Quantity) {
                return Qt::AlignRight + Qt::AlignVCenter;
            }
        }
        default:
            return QVariant();
    }
}

QVariant AssetTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role == Qt::DisplayRole)
    {
        if (orientation == Qt::Horizontal) {
            if (section < columns.size())
                return columns.at(section);
        } else {
            return section;
        }
    } else if (role == Qt::SizeHintRole) {
        if (orientation == Qt::Vertical)
            return QSize(30, 50);
    } else if (role == Qt::TextAlignmentRole) {
        if (orientation == Qt::Vertical)
            return Qt::AlignLeft + Qt::AlignVCenter;

        return Qt::AlignHCenter + Qt::AlignVCenter;
    }

    return QVariant();
}

QModelIndex AssetTableModel::index(int row, int column, const QModelIndex &parent) const
{
    Q_UNUSED(parent);
    AssetRecord *data = priv->index(row);
    if(data)
    {
        QModelIndex idx = createIndex(row, column, priv->index(row));
        return idx;
    }

    return QModelIndex();
}

QString AssetTableModel::formatTooltip(const AssetRecord *rec) const
{
    QString tooltip = formatAssetName(rec) + QString("\n") + formatAssetQuantity(rec) + QString("\n") + formatAssetData(rec);
    if (rec->immature > 0)
        tooltip += QString("\n") + tr("%1 more mined, not spendable yet; the first matures in %n block(s).", "", rec->nMaturesIn)
                                        .arg(QString::fromStdString(rec->formattedImmature()));
    return tooltip;
}

QString AssetTableModel::formatWithImmature(const AssetRecord *rec)
{
    const QString amount = QString::fromStdString(rec->formattedQuantity());
    if (rec->immature <= 0)
        return amount;
    return tr("%1 + %2 immature").arg(amount, QString::fromStdString(rec->formattedImmature()));
}

QString AssetTableModel::formatAssetName(const AssetRecord *wtx) const
{
    return QString::fromStdString(wtx->name);
}

QString AssetTableModel::formatAssetQuantity(const AssetRecord *wtx) const
{
    return QString::fromStdString(wtx->formattedQuantity());
}

QString AssetTableModel::formatAssetData(const AssetRecord *wtx) const
{
    return QString::fromStdString(wtx->ipfshash);
}
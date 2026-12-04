// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "corenamesbackend.h"

#include "assetworker.h"
#include "clientmodel.h"
#include "corecall.h"
#include "walletmodel.h"

#include "assets/assets.h"
#include "assets/names.h"
#include "base58.h"
#include "core_io.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QDateTime>

CoreNamesBackend::CoreNamesBackend(QObject* parent) :
    NamesBackend(parent),
    clientModel(nullptr),
    walletModel(nullptr),
    worker(new AssetWorker(this)),
    reader(new AssetWorker(this)),
    resolver(new AssetWorker(this)),
    fReload(false)
{
}

CoreNamesBackend::~CoreNamesBackend()
{
    delete worker; // before what they use
    delete reader;
    delete resolver;
}

CWallet* CoreNamesBackend::wallet() const
{
    return walletModel ? walletModel->getWallet() : nullptr;
}

void CoreNamesBackend::setClientModel(ClientModel* _clientModel)
{
    if (clientModel)
        disconnect(clientModel, 0, this, 0);
    clientModel = _clientModel;
    if (clientModel)
        connect(clientModel, SIGNAL(numBlocksChanged(int,QDateTime,double,bool)), this, SLOT(changed()));
}

void CoreNamesBackend::setWalletModel(WalletModel* _walletModel)
{
    if (walletModel)
        disconnect(walletModel, 0, this, 0);
    walletModel = _walletModel;
    cachedNames.clear();
    if (walletModel)
        connect(walletModel, SIGNAL(transactionsChanged()), this, SLOT(changed()));
    changed();
}

QString CoreNamesBackend::suffix() const
{
    return QString::fromStdString(names::NameSuffix());
}

QStringList CoreNamesBackend::knownNames() const
{
    QStringList list;
    CWallet* pwallet = wallet();
    if (!pwallet)
        return list;
    TRY_LOCK(pwallet->cs_wallet, lock);
    if (!lock)
        return list;
    for (const auto& item : pwallet->mapAddressBook) {
        std::string canonical, err;
        if (item.second.purpose == "send" && names::ParseName(item.second.name, canonical, err) && !list.contains(QString::fromStdString(canonical)))
            list.append(QString::fromStdString(canonical));
    }
    return list;
}

NameInfo CoreNamesBackend::infoFromJSON(const UniValue& obj)
{
    NameInfo info;
    auto str = [&obj](const char* key) {
        const UniValue& v = find_value(obj, key);
        return v.isStr() ? QString::fromStdString(v.get_str()) : QString();
    };
    info.name = str("name");
    info.ownerToken = str("owner_token");
    info.address = str("address");
    info.holder = str("holder");
    info.source = str("source");
    info.recordStatus = str("record_status");
    info.recordDetail = str("record_detail");
    const UniValue& conf = find_value(obj, "confirmations");
    if (conf.isNum())
        info.confirmations = conf.get_int();
    info.fPendingMove = find_value(obj, "pending_move").isTrue();
    info.fMine = find_value(obj, "holder_is_mine").isTrue();
    const UniValue& record = find_value(obj, "record");
    if (record.isObject()) {
        info.fRecord = true;
        const UniValue& a = find_value(record, "address");
        if (a.isStr())
            info.recordAddress = QString::fromStdString(a.get_str());
        const UniValue& x = find_value(record, "xaddr");
        if (x.isObject()) {
            for (const std::string& chain : x.getKeys())
                info.recordOther.insert(QString::fromStdString(chain), QString::fromStdString(x[chain].get_str()));
        }
        const UniValue& h = find_value(record, "ipfs_hash");
        const UniValue& t = find_value(record, "txid");
        if (h.isStr())
            info.recordHash = QString::fromStdString(h.get_str());
        else if (t.isStr())
            info.recordHash = QString::fromStdString(t.get_str());
    }
    const UniValue& c = find_value(obj, "confusable_with");
    if (c.isArray()) {
        for (size_t i = 0; i < c.size(); i++)
            info.confusables.append(QString::fromStdString(c[i].get_str()));
    }
    const UniValue& w = find_value(obj, "warnings");
    if (w.isArray()) {
        for (size_t i = 0; i < w.size(); i++)
            info.warnings.append(QString::fromStdString(w[i].get_str()));
    }
    return info;
}

UniValue CoreNamesBackend::recordToJSON(const NameRecordDraft& record)
{
    UniValue obj(UniValue::VOBJ);
    if (!record.address.isEmpty())
        obj.pushKV("address", record.address.toStdString());
    if (!record.other.isEmpty()) {
        UniValue x(UniValue::VOBJ);
        for (auto it = record.other.constBegin(); it != record.other.constEnd(); ++it)
            x.pushKV(it.key().toStdString(), it.value().toStdString());
        obj.pushKV("xaddr", x);
    }
    if (!record.hash.isEmpty()) {
        const std::string hash = record.hash.toStdString();
        obj.pushKV(hash.size() == 64 && IsHex(hash) ? "txid" : "ipfs_hash", hash);
    }
    return obj;
}

bool CoreNamesBackend::resolveNow(const QString& text, NameInfo& info, QString& error) const
{
    UniValue params(UniValue::VARR);
    params.push_back(text.trimmed().toStdString());
    UniValue result;
    if (!CoreCall(wallet(), "resolvename", params, result, error))
        return false;
    info = infoFromJSON(result);
    return true;
}

void CoreNamesBackend::startResolve(const QString& text)
{
    if (resolver->isWorking()) {
        nextResolve = text;
        return;
    }
    runResolve(text);
}

void CoreNamesBackend::runResolve(const QString& text)
{
    nextResolve.clear();
    resolver->start([this, text]() -> AssetWorker::Result {
        NameInfo info;
        QString error;
        resolveNow(text, info, error);
        return [this, text, info, error]() {
            Q_EMIT resolved(text, info, error);
            if (!nextResolve.isEmpty())
                runResolve(nextResolve);
        };
    });
}

bool CoreNamesBackend::checkAvailable(const QString& name, QString& canonical, bool& fFree, QStringList& lookAlikes, QString& error) const
{
    std::string strCanonical, strError;
    if (!names::ParseName(name.toStdString(), strCanonical, strError)) {
        error = QString::fromStdString(strError);
        return false;
    }
    canonical = QString::fromStdString(strCanonical);
    LOCK(cs_main);
    if (!passets) {
        error = tr("The asset database is not available.");
        return false;
    }
    CNewAsset asset;
    fFree = !passets->GetAssetMetaDataIfExists(strCanonical, asset);
    bool fTruncated = false;
    lookAlikes.clear();
    for (const std::string& n : names::FindConfusableNames(strCanonical, fTruncated))
        lookAlikes.append(QString::fromStdString(n));
    return true;
}

qint64 CoreNamesBackend::registerCost(const QString& name) const
{
    std::string canonical, err;
    if (!names::ParseName(name.toStdString(), canonical, err))
        return 0;
    return canonical.find('/') == std::string::npos ? GetBurnAmount(AssetType::ROOT) : GetBurnAmount(AssetType::SUB);
}

int CoreNamesBackend::recordSize(const NameRecordDraft& record, QString& error) const
{
    names::NameRecord r;
    if (!record.address.isEmpty()) {
        if (!IsValidDestinationString(record.address.toStdString())) {
            error = tr("Not an address of this network.");
            return -1;
        }
        r.fHasAddress = true;
        r.address = record.address.toStdString();
    }
    for (auto it = record.other.constBegin(); it != record.other.constEnd(); ++it)
        r.xaddr[it.key().toStdString()] = it.value().toStdString();
    r.hash = record.hash.toStdString();
    std::vector<unsigned char> data;
    std::string strError;
    if (!names::EncodeRecord(r, data, strError)) {
        error = QString::fromStdString(strError);
        return -1;
    }
    return (int)data.size();
}

bool CoreNamesBackend::isAddress(const QString& text) const
{
    return IsValidDestinationString(text.trimmed().toStdString());
}

QString CoreNamesBackend::newAddress()
{
    UniValue result;
    QString error;
    if (!CoreCall(wallet(), "getnewaddress", UniValue(UniValue::VARR), result, error) || !result.isStr())
        return QString();
    return QString::fromStdString(result.get_str());
}

bool CoreNamesBackend::startAction(const QString& action, const QString& name, const std::string& method, const UniValue& params)
{
    CWallet* pwallet = wallet();
    if (!pwallet || worker->isWorking())
        return false;
    return worker->start([this, pwallet, action, name, method, params]() -> AssetWorker::Result {
        UniValue result;
        QString error;
        QString txid;
        if (CoreCall(pwallet, method, params, result, error)) {
            if (result.isStr())
                txid = QString::fromStdString(result.get_str());
            else if (result.isArray() && result.size() > 0 && result[0].isStr())
                txid = QString::fromStdString(result[0].get_str());
        }
        return [this, action, name, txid, error]() {
            Q_EMIT done(action, name, txid, error);
            refresh();
        };
    });
}

bool CoreNamesBackend::startRegister(const QString& name, const QString& toAddress)
{
    UniValue params(UniValue::VARR);
    params.push_back(name.toStdString());
    params.push_back(toAddress.toStdString());
    return startAction("register", name, "registername", params);
}

bool CoreNamesBackend::startSetRecord(const QString& name, const NameRecordDraft& record)
{
    UniValue params(UniValue::VARR);
    params.push_back(name.toStdString());
    params.push_back(recordToJSON(record));
    return startAction("record", name, "setnamerecord", params);
}

bool CoreNamesBackend::startTransfer(const QString& name, const QString& toAddress, bool withAsset)
{
    CWallet* pwallet = wallet();
    if (!pwallet || worker->isWorking())
        return false;
    return worker->start([this, pwallet, name, toAddress, withAsset]() -> AssetWorker::Result {
        QString error, txid;
        UniValue result;
        UniValue params(UniValue::VARR);
        params.push_back((name + "!").toStdString());
        params.push_back(1);
        params.push_back(toAddress.toStdString());
        if (CoreCall(pwallet, "transfer", params, result, error) && result.isArray() && result.size() > 0) {
            txid = QString::fromStdString(result[0].get_str());
            if (withAsset) {
                // The name asset itself, if this wallet holds it; nothing depends on it
                CAmount balance = 0;
                {
                    LOCK2(cs_main, pwallet->cs_wallet);
                    std::map<std::string, std::vector<COutput> > mapAssetCoins;
                    pwallet->AvailableAssets(mapAssetCoins, true, nullptr);
                    for (const COutput& out : mapAssetCoins[name.toStdString()]) {
                        std::string assetName;
                        CAmount amount = 0;
                        if (GetAssetInfoFromScript(out.tx->tx->vout[out.i].scriptPubKey, assetName, amount))
                            balance += amount;
                    }
                }
                if (balance > 0) {
                    UniValue p2(UniValue::VARR);
                    p2.push_back(name.toStdString());
                    p2.push_back(ValueFromAmount(balance));
                    p2.push_back(toAddress.toStdString());
                    QString error2;
                    if (!CoreCall(pwallet, "transfer", p2, result, error2))
                        error = tr("The owner token was sent (%1); the name asset was not: %2").arg(txid, error2);
                }
            }
        }
        return [this, name, txid, error]() {
            Q_EMIT done("transfer", name, txid, error);
            refresh();
        };
    });
}

bool CoreNamesBackend::isWorking() const
{
    return worker->isWorking();
}

std::shared_ptr<void> CoreNamesBackend::unlockWallet()
{
    return UnlockWalletModel(walletModel);
}

QString CoreNamesBackend::formatCoins(qint64 amount) const
{
    return FormatCoins(walletModel, amount);
}

void CoreNamesBackend::changed()
{
    refresh();
}

void CoreNamesBackend::refresh()
{
    CWallet* pwallet = wallet();
    if (!pwallet)
        return;
    if (reader->isWorking()) {
        fReload = true;
        return;
    }
    fReload = false;
    reader->start([this, pwallet]() -> AssetWorker::Result {
        QList<NameInfo> list;
        UniValue result;
        QString error;
        if (CoreCall(pwallet, "listnames", UniValue(UniValue::VARR), result, error) && result.isArray()) {
            for (size_t i = 0; i < result.size(); i++) {
                if (find_value(result[i], "error").isNull())
                    list.append(infoFromJSON(result[i]));
            }
        }
        return [this, list]() {
            cachedNames = list;
            Q_EMIT namesChanged();
            if (fReload)
                refresh();
        };
    });
}

// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "watchonlydialog.h"

#include "addresslistdialog.h"
#include "hardwarewalletdialog.h"
#include "assetworker.h"
#include "assetwidgets.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"
#include "psbtdialog.h"

#include "base58.h"
#include "chainparams.h"
#include "pubkey.h"
#include "utilstrencodings.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTableView>
#include <QVBoxLayout>

#include <univalue.h>

using namespace AssetWidgets;

CoreWatchOnlyBackend::CoreWatchOnlyBackend(AddressListBackend* addresses, const CoreCaller& caller) : list(addresses), call(caller)
{
}

QList<WalletAddressEntry> CoreWatchOnlyBackend::addresses()
{
    QList<WalletAddressEntry> result;
    for (const WalletAddressEntry& entry : list->addresses())
        if (entry.fWatchOnly)
            result << entry;
    return result;
}

bool CoreWatchOnlyBackend::setLabel(const QString& address, const QString& label, QString& error)
{
    return list->setLabel(address, label, error);
}

QString XpubWatch::toSetting() const
{
    // the label last: it may hold the separator
    return QStringList({xpub, QString::number(gap), QString::number(receive), QString::number(change),
                        QString::number(usedReceive), QString::number(usedChange), label}).join('|');
}

bool XpubWatch::fromSetting(const QString& text, XpubWatch& watch)
{
    const QStringList parts = text.split('|');
    if (parts.size() < 7 || parts[0].isEmpty())
        return false;
    watch.xpub = parts[0];
    watch.gap = qMax(1, parts[1].toInt());
    watch.receive = parts[2].toInt();
    watch.change = parts[3].toInt();
    watch.usedReceive = parts[4].toInt();
    watch.usedChange = parts[5].toInt();
    watch.label = parts.mid(6).join('|');
    return true;
}

static bool DecodeXpub(const QString& text, CExtPubKey& key)
{
    std::vector<unsigned char> data;
    const std::vector<unsigned char>& prefix = GetParams().Base58Prefix(CChainParams::EXT_PUBLIC_KEY);
    if (!DeviceKeys::decodeBase58Check(text, data) || data.size() != prefix.size() + BIP32_EXTKEY_SIZE ||
        !std::equal(prefix.begin(), prefix.end(), data.begin()))
        return false;
    key.Decode(data.data() + prefix.size());
    return key.pubkey.IsFullyValid();
}

QStringList CoreWatchOnlyBackend::deriveAddresses(const QString& xpub, int chain, int from, int to, QStringList* pubkeys)
{
    QStringList result;
    CExtPubKey account, branch;
    if (!DecodeXpub(xpub, account) || !account.Derive(branch, chain))
        return result;
    for (int i = from; i < to; i++) {
        CExtPubKey child;
        if (!branch.Derive(child, i))
            return QStringList();
        result << QString::fromStdString(EncodeDestination(child.pubkey.GetID()));
        if (pubkeys)
            *pubkeys << QString::fromStdString(HexStr(child.pubkey));
    }
    return result;
}

UniValue CoreWatchOnlyBackend::importRequests(const QStringList& addresses, const QStringList& pubkeys, bool fChange, const QString& label)
{
    UniValue requests(UniValue::VARR);
    for (int i = 0; i < addresses.size(); i++) {
        UniValue request(UniValue::VOBJ), script(UniValue::VOBJ), keys(UniValue::VARR);
        script.pushKV("address", addresses[i].toStdString());
        request.pushKV("scriptPubKey", script);
        if (i < pubkeys.size())
            keys.push_back(pubkeys[i].toStdString());
        request.pushKV("pubkeys", keys);
        request.pushKV("timestamp", 0);
        request.pushKV("watchonly", UniValue(true));
        if (fChange)
            request.pushKV("internal", UniValue(true));
        else if (!label.trimmed().isEmpty())
            request.pushKV("label", label.trimmed().toStdString());
        requests.push_back(request);
    }
    return requests;
}

bool CoreWatchOnlyBackend::isXpub(const QString& text) const
{
    CExtPubKey key;
    return DecodeXpub(text, key);
}

bool CoreWatchOnlyBackend::watchXpub(XpubWatch& watch, bool fRescan, QString& error)
{
    if (!isXpub(watch.xpub)) {
        error = QObject::tr("Not an xpub of this chain");
        return false;
    }
    watch.gap = qMax(1, watch.gap);
    // The more of its addresses are used, the further ahead to look; a wallet with thousands of payments is a few passes
    for (int pass = 0; pass < 1000; pass++) {
        // Which of the imported addresses were paid
        QMap<QString, QPair<int, int> > index;
        for (int chain = 0; chain < 2; chain++) {
            const QStringList addresses = deriveAddresses(watch.xpub, chain, 0, chain ? watch.change : watch.receive);
            for (int i = 0; i < addresses.size(); i++)
                index[addresses[i]] = qMakePair(chain, i);
        }
        for (const WalletAddressEntry& entry : list->addresses()) {
            auto it = index.constFind(entry.address);
            if (it == index.constEnd() || !entry.isUsed())
                continue;
            int& used = it.value().first ? watch.usedChange : watch.usedReceive;
            used = qMax(used, it.value().second + 1);
        }
        const int receive = qMax(watch.receive, watch.usedReceive + watch.gap);
        const int change = qMax(watch.change, watch.usedChange + watch.gap);
        if (receive == watch.receive && change == watch.change)
            return true;
        UniValue requests(UniValue::VARR);
        for (int chain = 0; chain < 2; chain++) {
            QStringList pubkeys;
            const QStringList addresses = deriveAddresses(watch.xpub, chain, chain ? watch.change : watch.receive, chain ? change : receive, &pubkeys);
            const UniValue part = importRequests(addresses, pubkeys, chain == 1, watch.label);
            for (size_t i = 0; i < part.size(); i++)
                requests.push_back(part[i]);
        }
        UniValue options(UniValue::VOBJ), params(UniValue::VARR), reply;
        options.pushKV("rescan", UniValue(false));
        params.push_back(requests);
        params.push_back(options);
        if (!call("importmulti", params, reply, error))
            return false;
        for (size_t i = 0; reply.isArray() && i < reply.size(); i++) {
            const UniValue& failure = find_value(find_value(reply[i], "error"), "message");
            // one imported before, or with its key in this wallet, is followed already
            if (!find_value(reply[i], "success").isTrue() && failure.isStr() && failure.get_str().find("already") == std::string::npos) {
                error = QString::fromStdString(failure.get_str());
                return false;
            }
        }
        watch.receive = receive;
        watch.change = change;
        if (!fRescan)
            return true;
        if (!call("rescanblockchain", UniValue(UniValue::VARR), reply, error))
            return false;
    }
    return true;
}

bool CoreWatchOnlyBackend::isAddress(const QString& text) const
{
    return IsValidDestination(DecodeDestination(text.trimmed().toStdString()));
}

UniValue CoreWatchOnlyBackend::importCall(const QString& what, const QString& label, bool fRescan, bool fAddress, std::string& method)
{
    const std::string text = what.trimmed().toStdString();
    UniValue params(UniValue::VARR);
    params.push_back(text);
    params.push_back(label.trimmed().toStdString());
    params.push_back(UniValue(fRescan));
    const bool fPubKey = !fAddress && IsHex(text) && ((text.size() == 66 && (text.substr(0, 2) == "02" || text.substr(0, 2) == "03")) || (text.size() == 130 && text.substr(0, 2) == "04"));
    if (fPubKey) {
        method = "importpubkey";
    } else {
        method = "importaddress";
        params.push_back(UniValue(!fAddress));   // a script: its P2SH address too
    }
    return params;
}

bool CoreWatchOnlyBackend::importWatch(const QString& what, const QString& label, bool fRescan, QString& error)
{
    const bool fAddress = isAddress(what);
    if (!fAddress && !IsHex(what.trimmed().toStdString())) {
        error = QObject::tr("Not an address, an xpub, a public key or a script of this chain");
        return false;
    }
    std::string method;
    const UniValue params = importCall(what, label, fRescan, fAddress, method);
    UniValue reply;
    return call(method, params, reply, error);
}

bool CoreWatchOnlyBackend::removeWatch(const QString& address, QString& error)
{
    UniValue params(UniValue::VARR);
    params.push_back(address.toStdString());
    UniValue reply;
    return call("removewatchonly", params, reply, error);
}

WatchOnlyDialog::WatchOnlyDialog(const PlatformStyle* platformStyle, QWidget* parent) :
    QDialog(parent),
    worker(new AssetWorker(this)),
    model(new WalletAddressModel(this)),
    proxy(new WalletAddressFilter(this))
{
    setObjectName("watchOnlyDialog");
    setWindowTitle(tr("Watch-only addresses"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("watchIntro", this);
    intro->setText(tr("Follow an address without its keys: its coins and assets show in this wallet as watch-only, and Send can make "
                      "an unsigned transaction from them for the wallet or device that has the keys. An xpub brings all the addresses "
                      "of an account: its receiving and change addresses, as many as are used and a gap of unused ones."));
    layout->addWidget(intro);

    QGroupBox* box = new QGroupBox(tr("Watch a new address"), this);
    QFormLayout* form = new QFormLayout(box);
    input = line("watchInput", tr("Address, xpub, public key or script in hex"), box);
    label = line("watchLabel", tr("Optional"), box, false);
    rescan = new QCheckBox(tr("&Look for its past payments (rescans the chain, can take long)"), box);
    rescan->setObjectName("watchRescan");
    rescan->setChecked(true);
    addRow(form, tr("&Address or key:"), input);
    addRow(form, tr("La&bel:"), label);
    gap = new QSpinBox(box);
    gap->setObjectName("watchGap");
    gap->setRange(1, 1000);
    gap->setValue(20);
    gap->setToolTip(tr("For an xpub: how many unused addresses to follow past the last used one, on each chain (Electrum: 20)"));
    addRow(form, tr("&Gap limit (xpub):"), gap);
    form->addRow(QString(), rescan);
    buttonImport = button("buttonImportWatch", tr("Wa&tch"), tr("Add it to this wallet as watch-only"), box);
    form->addRow(QString(), buttonImport);
    layout->addWidget(box);

    proxy->setSourceModel(model);
    proxy->setKind(WalletAddressFilter::WatchOnly);
    table = new QTableView(this);
    table->setObjectName("watchTable");
    table->setAccessibleName(tr("Watch-only addresses"));
    table->setModel(proxy);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setStretchLastSection(true);
    table->setSortingEnabled(true);
    for (int column : {WalletAddressModel::Type, WalletAddressModel::Received, WalletAddressModel::Path})
        table->hideColumn(column);
    layout->addWidget(table, 1);
    totals = text("watchTotals", this);
    layout->addWidget(totals);
    xpubs = text("watchXpubs", this);
    layout->addWidget(xpubs);
    result = text("watchResult", this);
    layout->addWidget(result);

    QHBoxLayout* buttons = new QHBoxLayout();
    buttonRemove = button("buttonRemoveWatch", tr("&Remove"), tr("Stop watching the selected address"), this);
    QPushButton* close = button("buttonCloseWatch", tr("Close"), tr("Close this window"), this);
    if (platformStyle->getImagesOnButtons())
        buttonRemove->setIcon(platformStyle->SingleColorIcon(":/icons/remove"));
    buttonExtend = button("buttonExtendXpubs", tr("Check xpubs for &new addresses"),
                          tr("Follow more addresses of the watched xpubs if the last ones were used, and look for their payments"), this);
    buttons->addWidget(buttonRemove);
    buttons->addWidget(buttonExtend);
    buttons->addStretch();
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(input, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(buttonImport, SIGNAL(clicked()), this, SLOT(importClicked()));
    connect(buttonRemove, SIGNAL(clicked()), this, SLOT(removeClicked()));
    connect(buttonExtend, SIGNAL(clicked()), this, SLOT(extendClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    connect(table->selectionModel(), &QItemSelectionModel::selectionChanged, this, &WatchOnlyDialog::inputChanged);
    resize(860, 560);
    inputChanged();
}

void WatchOnlyDialog::setBackend(WatchOnlyBackend* _backend)
{
    backend = _backend;
    refresh();
}

void WatchOnlyDialog::setCoinFormatter(const std::function<QString(qint64)>& formatter)
{
    coinFormatter = formatter;
    model->setCoinFormatter(formatter);
}

void WatchOnlyDialog::setSettingsGroup(const QString& group)
{
    settingsGroup = group;
    showXpubs();
    inputChanged();
}

QList<XpubWatch> WatchOnlyDialog::savedXpubs() const
{
    QList<XpubWatch> result;
    if (settingsGroup.isEmpty())
        return result;
    QSettings settings;
    for (const QString& text : settings.value(settingsGroup + "/watchXpubs").toStringList()) {
        XpubWatch watch;
        if (XpubWatch::fromSetting(text, watch))
            result << watch;
    }
    return result;
}

void WatchOnlyDialog::saveXpub(const XpubWatch& watch)
{
    if (settingsGroup.isEmpty())
        return;
    QStringList list;
    bool fFound = false;
    for (const XpubWatch& saved : savedXpubs()) {
        const bool fSame = saved.xpub == watch.xpub;
        list << (fSame ? watch : saved).toSetting();
        fFound |= fSame;
    }
    if (!fFound)
        list << watch.toSetting();
    QSettings settings;
    settings.setValue(settingsGroup + "/watchXpubs", list);
    showXpubs();
}

void WatchOnlyDialog::showXpubs()
{
    QStringList lines;
    for (const XpubWatch& w : savedXpubs()) {
        lines << tr("%1...%2%3: %4 receiving addresses (%5 used) and %6 change addresses (%7 used), gap %8")
                     .arg(w.xpub.left(12), w.xpub.right(6), w.label.isEmpty() ? QString() : " (" + w.label + ")")
                     .arg(w.receive).arg(w.usedReceive).arg(w.change).arg(w.usedChange).arg(w.gap);
    }
    xpubs->setText(lines.isEmpty() ? QString() : tr("Watched xpubs:") + "\n" + lines.join("\n"));
    xpubs->setVisible(!lines.isEmpty());
}

bool WatchOnlyDialog::isWorking() const
{
    return worker->isWorking();
}

QString WatchOnlyDialog::selectedAddress() const
{
    const QModelIndexList rows = table->selectionModel()->selectedRows(WalletAddressModel::Address);
    return rows.isEmpty() ? QString() : rows.first().data().toString();
}

void WatchOnlyDialog::refresh()
{
    if (!backend)
        return;
    model->setEntries(backend->addresses());
    table->resizeColumnsToContents();
    qint64 coins = 0;
    QMap<QString, qint64> assets;
    for (const WalletAddressEntry& e : model->entries()) {
        coins += e.balance;
        for (auto it = e.assets.constBegin(); it != e.assets.constEnd(); ++it)
            assets[it.key()] += it.value();
    }
    const QString coinText = coinFormatter ? coinFormatter(coins) : PsbtDialog::formatAsset(coins);
    totals->setText(model->entries().isEmpty() ? tr("No address is watched.") :
                    assets.isEmpty() ? tr("Watched: %1").arg(coinText) : tr("Watched: %1; assets: %2").arg(coinText, WalletAddressModel::assetsText(assets)));
    inputChanged();
}

void WatchOnlyDialog::inputChanged()
{
    const bool fIdle = backend && !worker->isWorking();
    buttonImport->setEnabled(fIdle && !input->text().trimmed().isEmpty());
    buttonRemove->setEnabled(fIdle && !selectedAddress().isEmpty());
    buttonExtend->setEnabled(fIdle && !savedXpubs().isEmpty());
    buttonExtend->setVisible(!settingsGroup.isEmpty());
    const bool fXpub = backend && backend->isXpub(input->text());
    gap->setEnabled(fXpub || input->text().trimmed().isEmpty());
}

void WatchOnlyDialog::importClicked()
{
    if (!backend || worker->isWorking())
        return;
    const QString what = input->text().trimmed();
    const QString name = label->text().trimmed();
    const bool fRescan = rescan->isChecked();
    if (backend->isXpub(what)) {
        XpubWatch watch;
        for (const XpubWatch& saved : savedXpubs())
            if (saved.xpub == what)
                watch = saved;
        watch.xpub = what;
        watch.label = name;
        watch.gap = gap->value();
        runXpubs(QList<XpubWatch>({watch}), fRescan);
        return;
    }
    WatchOnlyBackend* b = backend;
    result->setStyleSheet(QString());
    result->setText(fRescan ? tr("Importing and looking for past payments...") : tr("Importing..."));
    worker->start([b, what, name, fRescan, this]() -> AssetWorker::Result {
        QString error;
        const bool fOk = b->importWatch(what, name, fRescan, error);
        return [this, fOk, error, fRescan]() {
            if (!fOk) {
                result->setText(tr("Not imported: %1").arg(error));
                result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
            } else {
                result->setText(fRescan ? tr("Watching it now; past payments are counted.") : tr("Watching it now. Payments before now are only counted after a rescan."));
                input->clear();
                label->clear();
            }
            refresh();
        };
    });
    inputChanged();
}

void WatchOnlyDialog::extendClicked()
{
    runXpubs(savedXpubs(), true);
}

void WatchOnlyDialog::runXpubs(const QList<XpubWatch>& watches, bool fRescan)
{
    if (!backend || worker->isWorking() || watches.isEmpty())
        return;
    WatchOnlyBackend* b = backend;
    result->setStyleSheet(QString());
    result->setText(fRescan ? tr("Importing the addresses and looking for their payments...") : tr("Importing the addresses..."));
    worker->start([b, watches, fRescan, this]() -> AssetWorker::Result {
        QList<XpubWatch> done;
        QString error;
        int added = 0;
        for (XpubWatch watch : watches) {
            const int before = watch.receive + watch.change;
            if (!b->watchXpub(watch, fRescan, error))
                break;
            added += watch.receive + watch.change - before;
            done << watch;
        }
        return [this, done, error, added, fRescan]() {
            for (const XpubWatch& watch : done)
                saveXpub(watch);
            if (!error.isEmpty()) {
                result->setText(tr("Not imported: %1").arg(error));
                result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
            } else {
                result->setText(added == 0 ? tr("No new addresses: the last ones followed are unused.") :
                                fRescan ? tr("Watching %n more address(es); past payments are counted.", "", added) :
                                          tr("Watching %n more address(es). Payments before now are only counted after a rescan, and "
                                             "addresses past the gap are only followed once those are found.", "", added));
                input->clear();
                label->clear();
            }
            refresh();
        };
    });
    inputChanged();
}

void WatchOnlyDialog::removeClicked()
{
    const QString address = selectedAddress();
    if (!backend || address.isEmpty())
        return;
    QMessageBox box(QMessageBox::Question, tr("Stop watching"), tr("Stop watching %1?").arg(address), QMessageBox::Yes | QMessageBox::Cancel, this);
    box.setObjectName("watchRemoveQuestion");
    box.setInformativeText(tr("Its transactions stay in the list until the wallet is rescanned; its coins no longer count."));
    box.setDefaultButton(QMessageBox::Cancel);
    if (box.exec() != QMessageBox::Yes)
        return;
    QString error;
    if (!backend->removeWatch(address, error)) {
        result->setText(tr("Not removed: %1").arg(error));
        result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
        return;
    }
    result->setStyleSheet(QString());
    result->setText(tr("No longer watched."));
    refresh();
}

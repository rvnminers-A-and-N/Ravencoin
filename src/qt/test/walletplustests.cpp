// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "walletplustests.h"

#include "assettesthelpers.h"

#include "qt/addresslistdialog.h"
#include "qt/addressreuse.h"
#include "qt/receiverequestdialog.h"
#include "qt/consolidatedialog.h"
#include "qt/corepsbtbackend.h"
#include "qt/corewalletinfo.h"
#include "qt/cpfpdialog.h"
#include "qt/eciesdialog.h"
#include "qt/guiutil.h"
#include "qt/hardwarewalletdialog.h"
#include "qt/invoicesdialog.h"
#include "qt/multisigdialog.h"
#include "qt/optionsdialog.h"
#include "qt/optionsmodel.h"
#include "qt/labelsdialog.h"
#include "qt/receivecoinsdialog.h"
#include "qt/recentrequeststablemodel.h"
#include "assets/assets.h"
#include "base58.h"
#include "clientversion.h"
#include "key.h"
#include "pubkey.h"
#include "utilstrencodings.h"
#include "util.h"
#include "validation.h"
#include "streams.h"
#include "test/test_raven.h"
#include "qt/psbtdialog.h"
#include "qt/seedcheckdialog.h"
#include "qt/sendcoinsdialog.h"
#include "qt/sweepdialog.h"
#include "qt/taglookupdialog.h"
#include "qt/transactiondetail.h"
#include "qt/uniquebatchdialog.h"
#include "qt/watchonlydialog.h"
#include "qt/qrreader.h"
#include "qt/tokenaddressopdialog.h"
#include "qt/walletmanagerdialog.h"
#include "qt/watchonlydialog.h"
#include "base58.h"
#include "qt/sendcoinsentry.h"
#include "qt/sendassetsentry.h"
#include "qt/assettablemodel.h"
#include "qt/assetrecord.h"
#include "qt/platformstyle.h"
#include "qt/ravenamountfield.h"

#include <univalue.h>

#include <cmath>
#include <functional>
#include <memory>

#include <QClipboard>
#include <QComboBox>
#include <QListWidget>
#include <QSpinBox>
#include <QSettings>
#include <QFile>
#include <QTemporaryDir>
#include <QDoubleSpinBox>
#include <QInputDialog>
#include <QTableView>
#include <QMutex>
#include <QPlainTextEdit>
#include <QTableWidget>
#include <QPainter>
#include <QToolButton>
#include <QMenu>
#include <QLineEdit>

using namespace AssetTest;

namespace {

UniValue Json(const char* text)
{
    UniValue value;
    if (!value.read(text))
        qFatal("bad json: %s", text);
    return value;
}

/** Runs until the worker of a dialog is done */
template <typename T> bool waitFor(T* dialog)
{
    for (int i = 0; i < 400 && dialog->isWorking(); i++)
        QTest::qWait(10);
    QTest::qWait(10);
    return !dialog->isWorking();
}

// ---------------------------------------------------------------- PSBT

/** A PSBT is a word here; each step adds to it */
class FakePsbt : public PsbtBackend
{
public:
    QMutex mutex;
    QStringList calls;
    QMap<QString, PsbtInfo> infos;
    QString failSign, failBroadcast;
    QList<PsbtRecipient> created;

    static PsbtInfo Info(int signable, const QString& next)
    {
        PsbtInfo info;
        info.txid = "aa11";
        PsbtInput in;
        in.outpoint = "bb22:0";
        in.address = "RmineAddress";
        in.amount = 50 * UNIT;
        in.fMine = true;
        in.fFinal = next == "extractor";
        in.next = next;
        if (signable)
            in.missing << "1 signature";
        info.inputs << in;
        PsbtInput asset;
        asset.outpoint = "cc33:1";
        asset.address = "RotherAddress";
        asset.amount = 0;
        asset.asset = "GOLD";
        asset.assetAmount = 10 * UNIT;
        asset.fFinal = next == "extractor" || next == "finalizer";
        info.inputs << asset;
        PsbtOutput pay;
        pay.vout = 0;
        pay.address = "RtheirAddress";
        pay.amount = 25 * UNIT;
        pay.type = "coin";
        info.outputs << pay;
        PsbtOutput gold;
        gold.vout = 1;
        gold.address = "RmineAddress";
        gold.type = "transfer";
        gold.asset = "GOLD";
        gold.assetAmount = 10 * UNIT;
        gold.fMine = true;
        info.outputs << gold;
        PsbtOutput change;
        change.vout = 2;
        change.address = "RchangeAddress";
        change.amount = 2499000000LL;
        change.change = "wallet";
        change.type = "coin";
        info.outputs << change;
        info.fee = UNIT / 100;
        info.feeRate = UNIT / 200;
        info.size = 400;
        info.next = next;
        info.fComplete = next == "extractor";
        info.signable = signable;
        info.fWalletKnown = true;
        info.walletCoins = -25 * UNIT - UNIT / 100;
        info.walletAssets["GOLD"] = 10 * UNIT;
        info.warnings << "Input 1: the PSBT only claims what the output to spend is";
        return info;
    }

    FakePsbt()
    {
        infos["cHNidP8unsigned"] = Info(1, "signer");
        infos["cHNidP8unsigned+mine"] = Info(0, "signer");
        infos["cHNidP8unsigned+mine+theirs"] = Info(0, "finalizer");
        infos["cHNidP8unsigned+mine+theirs+final"] = Info(0, "extractor");
        PsbtInfo other = Info(1, "signer");
        other.fThisChain = false;
        other.fChainKnown = true;
        infos["cHNidP8otherchain"] = other;
    }

    void note(const QString& call)
    {
        QMutexLocker lock(&mutex);
        calls << call;
    }

    bool analyse(const QString& psbt, PsbtInfo& info, QString& error) override
    {
        note("analyse " + psbt);
        if (!infos.contains(psbt)) {
            error = "TX decode failed";
            return false;
        }
        info = infos[psbt];
        return true;
    }
    bool sign(const QString& psbt, QString& result, bool& fSigned, QString& error) override
    {
        note("sign " + psbt);
        if (!failSign.isEmpty()) {
            error = failSign;
            return false;
        }
        fSigned = !psbt.contains("+mine");
        result = fSigned ? psbt + "+mine" : psbt;
        return true;
    }
    bool combine(const QStringList& psbts, QString& result, QString& error) override
    {
        note("combine " + psbts.join(" "));
        if (psbts.size() != 2 || psbts[1] != "cHNidP8unsigned+theirs") {
            error = "PSBTs not compatible (different transactions)";
            return false;
        }
        result = psbts[0] + "+theirs";
        return true;
    }
    bool finalize(const QString& psbt, QString& result, QString& hex, QString& error) override
    {
        note("finalize " + psbt);
        result = psbt.endsWith("+final") ? psbt : psbt + "+final";
        hex = psbt.contains("+theirs") ? "0200beef" : QString();
        if (!psbt.contains("+theirs"))
            result = psbt;
        return true;
    }
    bool broadcast(const QString& hex, QString& txid, QString& error) override
    {
        note("broadcast " + hex);
        if (!failBroadcast.isEmpty()) {
            error = failBroadcast;
            return false;
        }
        txid = "aa11";
        return true;
    }
    bool create(const QList<PsbtRecipient>& recipients, const PsbtFunding& funding, QString& psbt, qint64& fee, QString& error) override
    {
        note("create");
        created = recipients;
        psbt = "cHNidP8unsigned";
        fee = UNIT / 100;
        return true;
    }
    bool canSign() const override { return true; }
};

struct PsbtTest {
    FakePsbt backend;
    PsbtDialog dialog;
    Widgets w;
    PsbtTest() : dialog(style()), w(&dialog)
    {
        dialog.setBackend(&backend);
    }
    void load(const QString& psbt)
    {
        dialog.setPsbt(psbt);
        QVERIFY(waitFor(&dialog));
    }
    QString table(const char* name) const
    {
        QTableWidget* t = w.find<QTableWidget>(name);
        QStringList rows;
        for (int r = 0; r < t->rowCount(); r++) {
            QStringList cells;
            for (int c = 0; c < t->columnCount(); c++)
                cells << (t->item(r, c) ? t->item(r, c)->text() : QString());
            rows << cells.join(" | ");
        }
        return rows.join("\n");
    }
};

// ---------------------------------------------------------------- Addresses

class FakeAddresses : public AddressListBackend
{
public:
    QList<WalletAddressEntry> list;
    QString failLabel;

    static WalletAddressEntry Entry(const QString& address, const QString& label, bool fChange, int txs, qint64 balance, const QMap<QString, qint64>& assets = {})
    {
        WalletAddressEntry e;
        e.address = address;
        e.label = label;
        e.fChange = fChange;
        e.transactions = txs;
        e.received = txs ? balance + UNIT : 0;
        e.balance = balance;
        e.assets = assets;
        e.path = QString("m/44'/175'/0'/%1/%2").arg(fChange ? 1 : 0).arg(address.size());
        return e;
    }
    FakeAddresses()
    {
        list << Entry("RreceiveUsed", "Shop", false, 3, 12 * UNIT, {{"GOLD", 10 * UNIT}});
        list << Entry("RreceiveEmpty", "", false, 1, 0);
        list << Entry("RreceiveNew", "Invoice 7", false, 0, 0);
        list << Entry("RchangeOne", "", true, 1, 3 * UNIT);
        list << Entry("RchangeSpent", "", true, 2, 0, {{"SILVER", UNIT / 2}});
        WalletAddressEntry watch = Entry("RwatchCold", "Cold storage", false, 1, 100 * UNIT);
        watch.fWatchOnly = true;
        watch.path.clear();
        list << watch;
    }
    QList<WalletAddressEntry> addresses() override { return list; }
    bool setLabel(const QString& address, const QString& label, QString& error) override
    {
        if (!failLabel.isEmpty()) {
            error = failLabel;
            return false;
        }
        for (WalletAddressEntry& e : list)
            if (e.address == address)
                e.label = label;
        return true;
    }
};

struct AddressTest {
    FakeAddresses backend;
    AddressListDialog dialog;
    Widgets w;
    AddressTest() : dialog(style()), w(&dialog) { dialog.setBackend(&backend); }
    QStringList shown() const
    {
        QStringList list;
        const QAbstractItemModel* m = dialog.view()->model();
        for (int row = 0; row < m->rowCount(); row++)
            list << m->index(row, WalletAddressModel::Address).data().toString();
        list.sort();
        return list;
    }
};

class FakeWalletInfo : public WalletInfoBackend
{
public:
    WalletInfoData data;
    QString error;
    bool info(WalletInfoData& result, QString& message) override
    {
        result = data;
        message = error;
        return error.isEmpty();
    }
};

class FakeTxDetail : public TransactionDetailBackend
{
public:
    static TxDetail Detail()
    {
        TxDetail d;
        d.txid = "77aa";
        d.hex = "0200000001aa";
        d.size = 410;
        d.fee = 451000;
        d.confirmations = 3;
        TxDetailInput coin;
        coin.outpoint = "11bb:0";
        coin.address = "RmineAddress";
        coin.amount = 50 * UNIT;
        coin.fMine = true;
        d.inputs << coin;
        TxDetailInput asset;
        asset.outpoint = "22cc:1";
        asset.address = "RmineAddress";
        asset.amount = 0;
        asset.asset = "GOLD";
        asset.assetAmount = 100 * UNIT;
        asset.fMine = true;
        d.inputs << asset;
        TxDetailInput unknown;
        unknown.outpoint = "33dd:7";
        d.inputs << unknown;
        TxDetailOutput pay;
        pay.n = 0;
        pay.address = "RtheirAddress";
        pay.amount = 10 * UNIT;
        pay.type = "payment";
        d.outputs << pay;
        TxDetailOutput gold;
        gold.n = 1;
        gold.address = "RtheirAddress";
        gold.type = "transfer";
        gold.asset = "GOLD";
        gold.assetAmount = 40 * UNIT;
        d.outputs << gold;
        TxDetailOutput change;
        change.n = 2;
        change.address = "RchangeAddress";
        change.amount = 3999549000LL;
        change.type = "payment";
        change.fMine = change.fChange = true;
        d.outputs << change;
        TxDetailOutput data;
        data.n = 3;
        data.type = "data";
        d.outputs << data;
        return d;
    }
    bool detail(const QString& txid, TxDetail& result, QString& error) override
    {
        if (txid != "77aa") {
            error = "The transaction is not in this wallet";
            return false;
        }
        result = Detail();
        return true;
    }
};

class FakeInvoices : public InvoiceBackend
{
public:
    QList<Invoice> list;
    QList<Invoice> invoices() override { return list; }
    bool save(Invoice& invoice, QString& error) override
    {
        invoice.id = list.size() + 1;
        list.prepend(invoice);
        return true;
    }
    bool remove(const Invoice& invoice) override
    {
        for (int i = 0; i < list.size(); i++)
            if (list[i].id == invoice.id)
                list.removeAt(i--);
        return true;
    }
};

class FakeWatch : public WatchOnlyBackend
{
public:
    QList<WalletAddressEntry> list;
    QStringList calls;
    QString fail;
    QList<WalletAddressEntry> addresses() override { return list; }
    bool setLabel(const QString&, const QString&, QString&) override { return true; }
    bool isAddress(const QString& text) const override { return text.startsWith("R"); }
    bool importWatch(const QString& what, const QString& label, bool fRescan, QString& error) override
    {
        calls << QString("import %1 %2 %3").arg(what, label).arg(fRescan);
        if (!fail.isEmpty()) {
            error = fail;
            return false;
        }
        WalletAddressEntry e = FakeAddresses::Entry(what, label, false, fRescan ? 2 : 0, fRescan ? 5 * UNIT : 0, fRescan ? QMap<QString, qint64>{{"GOLD", 3 * UNIT}} : QMap<QString, qint64>());
        e.fWatchOnly = true;
        list << e;
        return true;
    }
    bool isXpub(const QString& text) const override { return text.startsWith("xpub"); }
    bool watchXpub(XpubWatch& watch, bool fRescan, QString& error) override
    {
        calls << QString("xpub %1 %2 gap %3 from %4/%5 %6").arg(watch.xpub, watch.label).arg(watch.gap).arg(watch.receive).arg(watch.change).arg(fRescan);
        if (!fail.isEmpty()) {
            error = fail;
            return false;
        }
        if (fRescan)
            watch.usedReceive = usedReceive;
        watch.receive = qMax(watch.receive, watch.usedReceive + watch.gap);
        watch.change = qMax(watch.change, watch.usedChange + watch.gap);
        return true;
    }
    int usedReceive = 3;
    bool removeWatch(const QString& address, QString& error) override
    {
        calls << "remove " + address;
        for (int i = 0; i < list.size(); i++)
            if (list[i].address == address)
                list.removeAt(i--);
        return true;
    }
};

class FakeCpfp : public CpfpBackend
{
public:
    CpfpParent tx;
    QString fail, refuse;
    QStringList calls;
    bool parent(const QString& txid, CpfpParent& parent, QString& error) override
    {
        if (!refuse.isEmpty()) {
            error = refuse;
            return false;
        }
        parent = tx;
        parent.txid = txid;
        return true;
    }
    qint64 suggestedFeeRate() override { return 1000000; }   // 0.01 per kB
    bool send(const QString& txid, int vout, qint64 amount, qint64 fee, QString& child, QString& error) override
    {
        calls << QString("send %1 %2 %3 %4").arg(txid).arg(vout).arg(amount).arg(fee);
        if (!fail.isEmpty()) {
            error = fail;
            return false;
        }
        child = "c1d";
        return true;
    }
    static CpfpParent Stuck()
    {
        CpfpParent p;
        p.size = 226;
        p.fee = 22600;           // 0.001 per kB
        CpfpParent::Output a, b;
        a.vout = 1;
        a.amount = 2 * UNIT;
        a.address = "RchangeOne";
        b.vout = 0;
        b.amount = 50000;        // too small for the fee
        b.address = "Rdust";
        p.outputs << a << b;
        return p;
    }
};

class FakeLabels : public LabelBackend
{
public:
    QList<Bip329Label> list;
    QList<Bip329Label> applied;
    bool fOverwrite = false;
    QList<Bip329Label> labels() override { return list; }
    Bip329Counts apply(const QList<Bip329Label>& labels, bool overwrite) override
    {
        applied = labels;
        fOverwrite = overwrite;
        Bip329Counts counts;
        for (const Bip329Label& l : labels) {
            if (l.type == "addr")
                l.ref.startsWith("R") ? counts.addresses++ : counts.unknown++;
            else if (l.type == "tx")
                counts.transactions++;
            else if (l.type == "output")
                counts.outputs++;
            else
                counts.unsupported++;
        }
        return counts;
    }
    static Bip329Label Label(const QString& type, const QString& ref, const QString& label, int spendable = -1)
    {
        Bip329Label l;
        l.type = type;
        l.ref = ref;
        l.label = label;
        l.spendable = spendable;
        return l;
    }
};

class FakeSeed : public SeedBackend
{
public:
    bool fWords = true;
    bool fLocked = false;
    QString words = "abandon ability able about above absent absorb abstract absurd abuse access accident";
    QString passphrase;
    int checks = 0;
    bool hasWords() override { return fWords; }
    SeedCheck check(const QString& typed, const QString& typedPassphrase) override
    {
        checks++;
        if (fLocked) {
            SeedCheck locked;
            locked.result = SeedCheck::Locked;
            return locked;
        }
        return CoreSeedBackend::compare(typed, typedPassphrase, words, passphrase);
    }
};

class FakeSweep : public SweepBackend
{
public:
    QStringList calls;
    QString fail;
    QMutex mutex;
    bool sweep(const QString& key, const QString& address, bool fPreview, SweepResult& result, QString& error) override
    {
        QMutexLocker lock(&mutex);
        calls << QString("%1 %2 %3").arg(key, address).arg(fPreview);
        if (!fail.isEmpty()) {
            error = fail;
            return false;
        }
        result = SweepResult();
        result.inputs = 3;
        result.amount = 9 * UNIT;
        result.fee = 500000;
        result.assets["GOLD"] = 5 * UNIT;
        result.skipped["$LIMITED"] = "the address is frozen";
        result.address = fPreview && address.isEmpty() ? QString() : address.isEmpty() ? "RnewOne" : address;
        result.txid = fPreview ? QString() : "5we9";
        result.fPreview = fPreview;
        return true;
    }
};

const QString KEY_A = "02" + QString(64, 'a');
const QString KEY_B = "03" + QString(64, 'b');
const QString KEY_C = "02" + QString(64, 'c');

class FakeMultisig : public MultisigBackend
{
public:
    QStringList calls;
    QString fail;
    QMutex mutex;
    bool ownKey(QString& pubkey, QString&) override
    {
        pubkey = KEY_C;
        return true;
    }
    bool create(MultisigSetup& setup, bool fRescan, QString& error) override
    {
        QMutexLocker lock(&mutex);
        calls << QString("create %1 %2 %3 %4").arg(setup.required).arg(setup.keys.size()).arg(setup.label).arg(fRescan);
        if (!fail.isEmpty()) {
            error = fail;
            return false;
        }
        setup.address = "rMulti";
        setup.redeemScript = "5221";
        return true;
    }
};

class FakeHardware : public HardwareBackend
{
public:
    QList<SignerDevice> list;
    QStringList known, calls;
    QString fail;
    QMutex mutex;
    bool enumerate(QList<SignerDevice>& devices, QString& error) override
    {
        QMutexLocker lock(&mutex);
        calls << "enumerate";
        if (!fail.isEmpty()) {
            error = fail;
            return false;
        }
        devices = list;
        return true;
    }
    bool watch(const SignerDevice& device, int count, int& added, QString&) override
    {
        QMutexLocker lock(&mutex);
        calls << QString("watch %1 %2").arg(device.fingerprint).arg(count);
        known << device.fingerprint;
        added = 2 * count;
        return true;
    }
    bool display(const SignerDevice& device, QString& address, QString&) override
    {
        QMutexLocker lock(&mutex);
        calls << "display " + device.fingerprint;
        address = "RdeviceFirst";
        return true;
    }
    QStringList knownDevices() override
    {
        QMutexLocker lock(&mutex);
        return known;
    }
};

/** Encrypts for real with a key of its own; "Rmine" is its address */
class FakeConsolidate : public ConsolidateBackend
{
public:
    QStringList calls;
    QString fail;
    int batches = 2;
    QMutex mutex;
    bool consolidate(const ConsolidateRequest& r, bool fPreview, ConsolidateResult& result, QString& error) override
    {
        QMutexLocker lock(&mutex);
        calls << QString("%1 %2 %3 %4 %5 %6").arg(r.address).arg(r.minCoins).arg(r.maxBatches).arg(r.maxAmount).arg(r.fOtherAddresses).arg(fPreview);
        if (!fail.isEmpty()) {
            error = fail;
            return false;
        }
        result = ConsolidateResult();
        for (int i = 0; i < batches; i++) {
            ConsolidateResult::Batch b;
            b.inputs = i == 0 ? 500 : 120;
            b.amount = (i == 0 ? 50 : 12) * UNIT;
            b.fee = (i == 0 ? 4 : 1) * UNIT / 100;
            b.txid = fPreview ? QString() : QString("c0n%1").arg(i);
            result.batches << b;
        }
        result.remaining = batches ? 7 : 0;
        result.fPreview = fPreview;
        return true;
    }
    bool busiestAddress(QString& address, int& coins, QString& error) override
    {
        address = "Rminer";
        coins = 627;
        return true;
    }
};

class FakeTags : public TagBackend
{
public:
    QStringList calls;
    QString fail;
    QMutex mutex;
    bool answer(const QString& call, QString& error)
    {
        QMutexLocker lock(&mutex);
        calls << call;
        error = fail;
        return fail.isEmpty();
    }
    bool addressesForTag(const QString& tag, QStringList& addresses, QString& error) override
    {
        addresses = tag == "#KYC" ? QStringList({"Ralice", "Rbob"}) : QStringList();
        return answer("addresses " + tag, error);
    }
    bool tagsForAddress(const QString& address, QStringList& tags, QString& error) override
    {
        tags = QStringList({"#KYC", "#US"});
        return answer("tags " + address, error);
    }
    bool hasTag(const QString& address, const QString& tag, bool& fHas, QString& error) override
    {
        fHas = tag == "#KYC";
        return answer("has " + address + " " + tag, error);
    }
    bool isFrozen(const QString& address, const QString& restricted, bool& fFrozen, QString& error) override
    {
        fFrozen = address == "Rbob";
        return answer("frozen " + address + " " + restricted, error);
    }
    bool isGloballyFrozen(const QString& restricted, bool& fFrozen, QString& error) override
    {
        fFrozen = false;
        return answer("global " + restricted, error);
    }
};

class FakeUniques : public UniqueBatchBackend
{
public:
    QStringList calls;
    QString fail;
    QMutex mutex;
    bool ownedRoots(QStringList& roots, QString& error) override
    {
        roots = QStringList({"TICKETS", "TICKETS/VIP"});
        return true;
    }
    qint64 burnPerAsset() override { return 5 * UNIT; }
    QString checkTag(const QString& root, const QString& tag) override { return tag.contains('!') ? QString("bad tag %1").arg(tag) : QString(); }
    bool issue(const QString& root, const QList<UniqueTag>& tags, const QString& address, QString& txid, QString& error) override
    {
        QMutexLocker lock(&mutex);
        QStringList t;
        for (const UniqueTag& u : tags)
            t << u.tag + (u.ipfs.isEmpty() ? QString() : "=" + u.ipfs);
        calls << root + " " + t.join(",") + " " + address;
        error = fail;
        txid = "un1q";
        return fail.isEmpty();
    }
};

class FakeEcies : public EciesBackend
{
public:
    CKey key;
    FakeEcies()
    {
        const std::vector<unsigned char> secret(32, 0x01);
        key.Set(secret.begin(), secret.end(), true);
    }
    bool publicKey(const QString& what, QString& pubkey, QString& error) override
    {
        if (what == "Rmine") {
            const CPubKey pub = key.GetPubKey();
            pubkey = QString::fromStdString(HexStr(pub.begin(), pub.end()));
            return true;
        }
        if (what.size() == 66) {
            pubkey = what;
            return true;
        }
        error = "The public key of this address is not known";
        return false;
    }
    bool encrypt(const QString& pubkey, const QString& message, QString& encrypted, QString& error) override
    {
        const std::vector<unsigned char> bytes = ParseHex(pubkey.toStdString());
        std::string out;
        if (!Ecies::encrypt(CPubKey(bytes.begin(), bytes.end()), message.toStdString(), out)) {
            error = "bad key";
            return false;
        }
        encrypted = QString::fromStdString(out);
        return true;
    }
    bool decrypt(const QString& address, const QString& encrypted, QString& message, QString& error) override
    {
        if (address != "Rmine") {
            error = "Not an address of this wallet";
            return false;
        }
        std::string plain;
        if (!Ecies::decrypt(key, encrypted.toStdString(), plain, error))
            return false;
        message = QString::fromStdString(plain);
        return true;
    }
};

/**
 * Accessibility, shortcuts and contrast of a window that is made in each mode, as the wallet makes its windows after the mode is
 * chosen (a selectable label keeps the text colour of the mode it was made in)
 */
void checkLooks(const std::function<QWidget*()>& make)
{
    inBothModes([&make]() {
        std::unique_ptr<QWidget> widget(make());
        widget->show();
        QCOMPARE(accessibilityProblem(widget.get()), QString());
        QCOMPARE(shortcutProblem(widget.get()), QString());
        QCOMPARE(contrastProblem(widget.get()), QString());
    });
}

/** Answer the next input dialog with a text, or cancel it */
void answerInput(const QString& value, bool fAccept = true)
{
    QTimer::singleShot(0, qApp, [value, fAccept]() {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            QInputDialog* input = qobject_cast<QInputDialog*>(widget);
            if (!input || !input->isVisible())
                continue;
            input->setTextValue(value);
            fAccept ? input->accept() : input->reject();
            return;
        }
        qWarning("no input dialog");
    });
}

} // namespace

void WalletPlusTests::psbtInfoTest()
{
    // What decodepsbt and analyzepsbt of this node write for an asset transfer that this wallet signs half of
    const UniValue decoded = Json(R"({
        "tx": {"txid": "77aa", "vin": [{"txid": "11", "vout": 0}, {"txid": "22", "vout": 3}], "vout": []},
        "chain": "0b2c", "this_chain": true,
        "inputs": [
          {"state": "unspent", "utxo": {"amount": 50.0, "scriptPubKey": {"addresses": ["Rmine"], "type": "pubkeyhash"}},
           "partial_signatures": {"02ab": "3044"}},
          {"state": "spent in the mempool", "utxo": {"amount": 0, "scriptPubKey": {"addresses": ["Rother"], "type": "transfer_asset", "asset": {"name": "GOLD", "amount": 10.5}}}}
        ],
        "signatures_valid": true, "fee": 0.0102,
        "summary": {
          "outputs": [
            {"vout": 0, "type": "coin", "amount": 25.0, "address": "Rtheir"},
            {"vout": 1, "type": "transfer", "asset": "GOLD", "asset_amount": 10.5, "amount": 0, "address": "Rmine", "ismine": true},
            {"vout": 2, "type": "coin", "amount": 24.9898, "address": "Rchange", "change": "wallet", "ismine": true},
            {"vout": 3, "type": "issue", "asset": "NEW", "asset_amount": 1, "amount": 500, "address": "RXBurn", "burn": true}
          ],
          "wallet": {"inputs": [0], "outputs": [1, 2], "coins": -25.0102, "assets": {"GOLD": 10.5}},
          "warnings": ["Input 1: the output to spend is spent in the mempool"]
        }
    })");
    const UniValue analysed = Json(R"({
        "inputs": [
          {"has_utxo": true, "is_final": false, "next": "signer", "missing": {"signatures": ["aa", "bb"]}},
          {"has_utxo": true, "is_final": false, "next": "updater", "missing": {"non_witness_utxo": true, "preimage": "cc"}}
        ],
        "estimated_vsize": 412, "estimated_feerate": 0.0247, "fee": 0.0102, "next": "signer",
        "rules": {"valid": false, "reject-reason": "bad-txns-asset-inputs-amount-mismatch"}
    })");
    const PsbtInfo info = CorePsbtBackend::infoFrom(decoded, analysed);
    QCOMPARE(info.txid, QString("77aa"));
    QCOMPARE(info.inputs.size(), 2);
    QCOMPARE(info.inputs[0].outpoint, QString("11:0"));
    QCOMPARE(info.inputs[0].address, QString("Rmine"));
    QCOMPARE(info.inputs[0].amount, 50 * UNIT);
    QCOMPARE(info.inputs[0].signatures, 1);
    QVERIFY(info.inputs[0].fMine);
    QCOMPARE(info.inputs[0].missing, QStringList("2 signature(s)"));
    QCOMPARE(info.inputs[1].outpoint, QString("22:3"));
    QCOMPARE(info.inputs[1].asset, QString("GOLD"));
    QCOMPARE(info.inputs[1].assetAmount, qint64(1050000000));
    QCOMPARE(info.inputs[1].state, QString("spent in the mempool"));
    QVERIFY(!info.inputs[1].fMine);
    QCOMPARE(info.inputs[1].missing, QStringList() << "token names of the address" << "the transaction it spends from");
    QCOMPARE(info.signable, 1);
    QCOMPARE(info.outputs.size(), 4);
    QCOMPARE(info.outputs[1].asset, QString("GOLD"));
    QVERIFY(info.outputs[1].fMine);
    QCOMPARE(info.outputs[2].change, QString("wallet"));
    QVERIFY(info.outputs[3].fBurn);
    QCOMPARE(info.outputs[3].type, QString("issue"));
    QCOMPARE(info.fee, qint64(1020000));
    QCOMPARE(info.feeRate, qint64(2470000));
    QCOMPARE(info.size, 412);
    QCOMPARE(info.next, QString("signer"));
    QVERIFY(!info.fComplete);
    QVERIFY(info.fChainKnown && info.fThisChain);
    QVERIFY(info.fRulesKnown && !info.fRulesValid);
    QCOMPARE(info.rulesReason, QString("bad-txns-asset-inputs-amount-mismatch"));
    QVERIFY(info.fWalletKnown);
    QCOMPARE(info.walletCoins, -2501020000LL);
    QCOMPARE(info.walletAssets.value("GOLD"), qint64(1050000000));
    QCOMPARE(info.warnings, QStringList("Input 1: the output to spend is spent in the mempool"));
    QVERIFY(info.hasAssets());

    // Complete, and an older summary without outputs: the transaction's own
    const UniValue bare = Json(R"({"tx": {"txid": "88", "vin": [{"txid": "11", "vout": 0}],
        "vout": [{"value": 1.5, "n": 0, "scriptPubKey": {"type": "transfer_asset", "addresses": ["Rx"], "asset": {"name": "SILVER", "amount": 2}}}]},
        "inputs": [{"final_scriptSig": {"hex": "00"}}], "this_chain": false, "chain": "ff"})");
    const PsbtInfo complete = CorePsbtBackend::infoFrom(bare, Json(R"({"next": "extractor"})"));
    QVERIFY(complete.fComplete);
    QVERIFY(complete.inputs[0].fFinal);
    QVERIFY(!complete.fThisChain);
    QCOMPARE(complete.outputs.size(), 1);
    QCOMPARE(complete.outputs[0].asset, QString("SILVER"));
    QCOMPARE(complete.outputs[0].amount, qint64(150000000));
    QCOMPARE(complete.fee, qint64(-1));
}

void WalletPlusTests::psbtCallsTest()
{
    // The calls that the core backend makes, and how it reads their answers
    QStringList calls;
    QMap<std::string, UniValue> answers;
    answers["walletcreatefundedpsbt"] = Json(R"({"psbt": "cHNidP8new", "fee": 0.00226, "changepos": 1})");
    answers["walletprocesspsbt"] = Json(R"({"psbt": "cHNidP8signed", "complete": false, "signed": [0]})");
    answers["finalizepsbt"] = Json(R"({"psbt": "cHNidP8final", "complete": true})");
    answers["combinepsbt"] = UniValue("cHNidP8both");
    answers["sendrawtransaction"] = UniValue("77aa");
    CorePsbtBackend backend([&](const std::string& method, const UniValue& params, UniValue& result, QString& error) {
        calls << QString::fromStdString(method + " " + params.write());
        if (method == "finalizepsbt" && params.size() > 1 && params[1].get_bool()) {
            result = Json(R"({"hex": "0200aa", "complete": true})");
            return true;
        }
        if (!answers.count(method)) {
            error = "Method not found";
            return false;
        }
        result = answers[method];
        return true;
    });

    PsbtRecipient coins;
    coins.address = "Rtheir";
    coins.amount = 25 * UNIT + 5;
    coins.fSubtractFee = true;
    PsbtRecipient gold;
    gold.address = "Rgold";
    gold.amount = 10 * UNIT;
    gold.asset = "GOLD";
    PsbtFunding funding;
    funding.inputs << "11aa:2";
    funding.changeAddress = "Rchange";
    funding.feeRate = 1000000;
    QString psbt, error;
    qint64 fee = 0;
    QVERIFY(backend.create({coins, gold}, funding, psbt, fee, error));
    QCOMPARE(psbt, QString("cHNidP8new"));
    QCOMPARE(fee, qint64(226000));
    QCOMPARE(calls.takeFirst(), QString("walletcreatefundedpsbt [[{\"txid\":\"11aa\",\"vout\":2}],[{\"Rtheir\":25.00000005},{\"Rgold\":{\"transfer\":{\"GOLD\":10.00000000}}}],0,"
                                        "{\"includeWatching\":true,\"changeAddress\":\"Rchange\",\"feeRate\":0.01000000,\"subtractFeeFromOutputs\":[0]},true]"));
    funding = PsbtFunding();
    funding.confTarget = 6;
    QVERIFY(backend.create({gold}, funding, psbt, fee, error));
    QCOMPARE(calls.takeFirst(), QString("walletcreatefundedpsbt [[],[{\"Rgold\":{\"transfer\":{\"GOLD\":10.00000000}}}],0,{\"includeWatching\":true,\"conf_target\":6},true]"));

    bool fSigned = false;
    QString result, hex;
    QVERIFY(backend.sign(" cHNidP8new\n", result, fSigned, error));
    QVERIFY(fSigned);
    QCOMPARE(result, QString("cHNidP8signed"));
    QCOMPARE(calls.takeFirst(), QString("walletprocesspsbt [\"cHNidP8new\",true,\"ALL\",true,false]"));
    answers["walletprocesspsbt"] = Json(R"({"psbt": "cHNidP8new", "complete": false, "signed": []})");
    QVERIFY(backend.sign("cHNidP8new", result, fSigned, error));
    QVERIFY(!fSigned);
    calls.clear();

    QVERIFY(backend.combine({"a", "b"}, result, error));
    QCOMPARE(result, QString("cHNidP8both"));
    QCOMPARE(calls.takeFirst(), QString("combinepsbt [[\"a\",\"b\"]]"));

    QVERIFY(backend.finalize("cHNidP8signed", result, hex, error));
    QCOMPARE(result, QString("cHNidP8final"));
    QCOMPARE(hex, QString("0200aa"));
    QCOMPARE(calls, QStringList() << "finalizepsbt [\"cHNidP8signed\",false]" << "finalizepsbt [\"cHNidP8final\",true]");
    calls.clear();

    QString txid;
    QVERIFY(backend.broadcast("0200aa", txid, error));
    QCOMPARE(txid, QString("77aa"));

    // analyzepsbt refuses another chain, decodepsbt shows it: the dialog gets what there is, with the reason
    answers["decodepsbt"] = Json(R"({"tx": {"txid": "99", "vin": [], "vout": []}, "this_chain": false, "chain": "ff"})");
    PsbtInfo info;
    QVERIFY(backend.analyse("cHNidP8x", info, error));
    QVERIFY(!info.fThisChain);
    QCOMPARE(info.warnings.value(0), QString("Method not found"));
    answers.remove("decodepsbt");
    QVERIFY(!backend.analyse("cHNidP8x", info, error));
    QCOMPARE(error, QString("Method not found"));
}

void WalletPlusTests::psbtFileTest()
{
    const QByteArray binary = QByteArray("psbt\xff\x01\x00", 7);
    const QString base64 = PsbtDialog::fromFileData(binary);
    QCOMPARE(base64, QString("cHNidP8BAA=="));
    QCOMPARE(PsbtDialog::toFileData(base64), binary);
    // A text file with line breaks and spaces
    QCOMPARE(PsbtDialog::fromFileData("cHNi dP8B\nAA==\n"), QString("cHNidP8BAA=="));
    QCOMPARE(PsbtDialog::formatAsset(10 * UNIT), QString("10"));
    QCOMPARE(PsbtDialog::formatAsset(1050000000), QString("10.5"));
    QCOMPARE(PsbtDialog::formatAsset(-1), QString("-0.00000001"));
}

void WalletPlusTests::psbtDialogTest()
{
    PsbtTest test;
    QVERIFY(!test.w.button("buttonSignPsbt")->isEnabled());
    QCOMPARE(test.dialog.statusText(), QString("Load a PSBT from a file or paste it."));

    // Pasted: every input and output with its asset, what the wallet gains and loses, the warnings
    QApplication::clipboard()->setText("  cHNidP8unsigned \n");
    test.w.button("buttonPastePsbt")->click();
    QVERIFY(waitFor(&test.dialog));
    QCOMPARE(test.dialog.psbt(), QString("cHNidP8unsigned"));
    QCOMPARE(test.dialog.statusText(), QString("This wallet can sign 1 input(s)."));
    const QString in = test.table("psbtInputs");
    QVERIFY2(in.contains("bb22:0 | RmineAddress (this wallet)") && in.contains("needs 1 signature"), qPrintable(in));
    QVERIFY2(in.contains("cc33:1 | RotherAddress") && in.contains("10 GOLD"), qPrintable(in));
    const QString out = test.table("psbtOutputs");
    QVERIFY2(out.contains("RtheirAddress") && out.contains("coin"), qPrintable(out));
    QVERIFY2(out.contains("RmineAddress (this wallet)") && out.contains("10 GOLD | transfer"), qPrintable(out));
    QVERIFY2(out.contains("RchangeAddress (change: wallet)"), qPrintable(out));
    const QString summary = test.w.label("psbtSummary")->text();
    QVERIFY2(summary.contains("Transaction ID: aa11") && summary.contains("about 400 byte(s) when signed") && summary.contains("GOLD +10"), qPrintable(summary));
    QVERIFY(test.w.label("psbtWarnings")->text().contains("only claims"));
    QVERIFY(test.w.button("buttonSignPsbt")->isEnabled());
    QVERIFY(!test.w.button("buttonBroadcastPsbt")->isEnabled());
    QVERIFY(!test.w.button("buttonFinalizePsbt")->isEnabled());

    // Sign, then the other signer's copy is combined
    bool fUnlocked = false;
    test.dialog.setUnlocker([&fUnlocked]() { fUnlocked = true; return std::make_shared<int>(1); });
    test.w.button("buttonSignPsbt")->click();
    QVERIFY(waitFor(&test.dialog));
    QVERIFY(waitFor(&test.dialog));
    QVERIFY(fUnlocked);
    QCOMPARE(test.dialog.psbt(), QString("cHNidP8unsigned+mine"));
    QCOMPARE(test.w.label("psbtResult")->text(), QString("Signed with this wallet."));
    QCOMPARE(test.dialog.statusText(), QString("Waiting for other signers: save it or copy it for them."));
    QVERIFY(!test.w.button("buttonSignPsbt")->isEnabled());

    QApplication::clipboard()->setText("cHNidP8other");
    test.dialog.combineClipboard();
    QVERIFY(waitFor(&test.dialog));
    QVERIFY(test.w.label("psbtResult")->text().startsWith("These can't be combined: PSBTs not compatible"));
    QCOMPARE(test.dialog.psbt(), QString("cHNidP8unsigned+mine"));
    QApplication::clipboard()->setText("cHNidP8unsigned+theirs");
    test.dialog.combineClipboard();
    QVERIFY(waitFor(&test.dialog));
    QVERIFY(waitFor(&test.dialog));
    QCOMPARE(test.dialog.psbt(), QString("cHNidP8unsigned+mine+theirs"));
    QCOMPARE(test.dialog.statusText(), QString("Every signature is there: finalize it."));
    QVERIFY(test.w.button("buttonFinalizePsbt")->isEnabled());

    // Finalize, then broadcast after the question
    test.w.button("buttonFinalizePsbt")->click();
    QVERIFY(waitFor(&test.dialog));
    QVERIFY(waitFor(&test.dialog));
    QCOMPARE(test.dialog.transactionHex(), QString("0200beef"));
    QCOMPARE(test.dialog.statusText(), QString("Complete: every input is signed. It can be broadcast."));
    QVERIFY(test.w.button("buttonCopyHex")->isVisibleTo(&test.dialog));
    QVERIFY(test.w.button("buttonBroadcastPsbt")->isEnabled());

    QString question;
    answerBox(QMessageBox::Cancel, &question);
    test.w.button("buttonBroadcastPsbt")->click();
    QVERIFY2(question.contains("RtheirAddress") && question.contains("10 GOLD") && question.contains("can't be undone"), qPrintable(question));
    QVERIFY2(!question.contains("RchangeAddress"), qPrintable(question));
    QVERIFY(!test.backend.calls.join(",").contains("broadcast"));

    QString sentTxid;
    QObject::connect(&test.dialog, &PsbtDialog::sent, [&sentTxid](const QString& txid) { sentTxid = txid; });
    test.backend.failBroadcast = "bad-txns-inputs-missingorspent";
    answerBox(QMessageBox::Yes);
    test.w.button("buttonBroadcastPsbt")->click();
    QVERIFY(waitFor(&test.dialog));
    QCOMPARE(test.w.label("psbtResult")->text(), QString("Broadcasting failed: bad-txns-inputs-missingorspent"));
    QVERIFY(sentTxid.isEmpty());
    test.backend.failBroadcast.clear();
    answerBox(QMessageBox::Yes);
    test.w.button("buttonBroadcastPsbt")->click();
    QVERIFY(waitFor(&test.dialog));
    QCOMPARE(sentTxid, QString("aa11"));
    QCOMPARE(test.w.label("psbtResult")->text(), QString("Sent. Transaction ID: aa11"));
    QVERIFY(test.backend.calls.contains("broadcast 0200beef"));

    test.w.button("buttonCopyPsbt")->click();
    QCOMPARE(QApplication::clipboard()->text(), test.dialog.psbt());
    test.w.button("buttonCopyHex")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("0200beef"));
}

void WalletPlusTests::psbtErrorTest()
{
    PsbtTest test;
    // Something that isn't a PSBT
    test.load("hello");
    QCOMPARE(test.dialog.statusText(), QString("Not a PSBT."));
    QCOMPARE(test.w.label("psbtResult")->text(), QString("This is not a PSBT that can be read: TX decode failed"));
    QVERIFY(!test.w.button("buttonSavePsbt")->isEnabled());

    // Another chain: shown, but nothing can be done with it
    test.load("cHNidP8otherchain");
    QCOMPARE(test.dialog.statusText(), QString("This PSBT is for another chain. Don't sign it here."));
    QVERIFY(!test.w.button("buttonSignPsbt")->isEnabled());
    QVERIFY(!test.w.button("buttonCombinePsbt")->isEnabled());
    QVERIFY(test.w.button("buttonSavePsbt")->isEnabled());

    // Signing fails; a locked wallet that isn't unlocked signs nothing
    test.load("cHNidP8unsigned");
    test.backend.failSign = "Private keys are not available";
    test.w.button("buttonSignPsbt")->click();
    QVERIFY(waitFor(&test.dialog));
    QCOMPARE(test.w.label("psbtResult")->text(), QString("Signing failed: Private keys are not available"));
    test.backend.failSign.clear();
    test.backend.calls.clear();
    test.dialog.setUnlocker([]() { return std::shared_ptr<void>(); });
    test.w.button("buttonSignPsbt")->click();
    QVERIFY(waitFor(&test.dialog));
    QVERIFY(!test.backend.calls.join(",").contains("sign"));

    // Typed by hand: read again as it changes
    test.w.find<QPlainTextEdit>("psbtText")->setPlainText("cHNidP8unsigned+mine+theirs+final");
    QVERIFY(waitFor(&test.dialog));
    QVERIFY(waitFor(&test.dialog));
    QCOMPARE(test.dialog.statusText(), QString("Complete: every input is signed. It can be broadcast."));
}

void WalletPlusTests::psbtAccessibilityTest()
{
    inBothModes([]() {
        PsbtTest test;
        test.dialog.resize(900, 700);
        test.dialog.show();
        test.load("cHNidP8unsigned");
        QCOMPARE(accessibilityProblem(&test.dialog), QString());
        QCOMPARE(shortcutProblem(&test.dialog), QString());
        QCOMPARE(contrastProblem(&test.dialog), QString());
        test.load("hello");
        QCOMPARE(contrastProblem(&test.dialog), QString());
        test.load("cHNidP8unsigned+mine+theirs+final");
        QCOMPARE(contrastProblem(&test.dialog), QString());
    });
}

void WalletPlusTests::psbtSendButtonTest()
{
    // "Create unsigned" sits next to Send and its key is free on the page
    SendCoinsDialog send(style());
    send.resize(1000, 700);
    send.show();
    QPushButton* create = send.findChild<QPushButton*>("createUnsignedButton");
    QVERIFY(create && create->isVisible());
    QCOMPARE(create->text(), QString("Create u&nsigned"));
    QCOMPARE(shortcutProblem(&send), QString());
    // Without a wallet it does nothing
    create->click();
}

void WalletPlusTests::psbtScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("psbt", [](const QString& prefix) {
        PsbtTest test;
        test.dialog.resize(900, 700);
        test.dialog.show();
        test.load("cHNidP8unsigned");
        shot(&test.dialog, prefix + "1-to-sign");
        test.load("cHNidP8unsigned+mine+theirs+final");
        shot(&test.dialog, prefix + "2-complete");
    });
}

void WalletPlusTests::addressFilterTest()
{
    AddressTest test;
    QCOMPARE(test.shown().size(), 6);
    QCOMPARE(test.w.label("addressTotals")->text(), QString("6 shown. In the wallet: 4 receiving, 2 change; 5 used, 4 with a balance."));
    QVERIFY(test.w.choose("addressKind", QString::number(WalletAddressFilter::Change)));
    QCOMPARE(test.shown(), QStringList() << "RchangeOne" << "RchangeSpent");
    QVERIFY(test.w.choose("addressKind", QString::number(WalletAddressFilter::Receiving)));
    QCOMPARE(test.shown(), QStringList() << "RreceiveEmpty" << "RreceiveNew" << "RreceiveUsed");
    QVERIFY(test.w.choose("addressState", QString::number(WalletAddressFilter::Unused)));
    QCOMPARE(test.shown(), QStringList("RreceiveNew"));
    QVERIFY(test.w.choose("addressKind", QString::number(WalletAddressFilter::AllKinds)));
    QVERIFY(test.w.choose("addressState", QString::number(WalletAddressFilter::Funded)));
    QCOMPARE(test.shown(), QStringList() << "RchangeOne" << "RchangeSpent" << "RreceiveUsed" << "RwatchCold");
    QVERIFY(test.w.choose("addressKind", QString::number(WalletAddressFilter::WatchOnly)));
    QCOMPARE(test.shown(), QStringList("RwatchCold"));
    QVERIFY(test.w.choose("addressKind", QString::number(WalletAddressFilter::AllKinds)));
    QVERIFY(test.w.choose("addressState", QString::number(WalletAddressFilter::Used)));
    QCOMPARE(test.shown().size(), 5);
    QVERIFY(test.w.choose("addressState", QString::number(WalletAddressFilter::AllStates)));
    // Text: address, label or asset
    test.w.line("addressSearch")->setText("gold");
    QCOMPARE(test.shown(), QStringList("RreceiveUsed"));
    test.w.line("addressSearch")->setText("invoice");
    QCOMPARE(test.shown(), QStringList("RreceiveNew"));
    test.w.line("addressSearch")->clear();

    // What a row says
    QVERIFY(test.dialog.selectAddress("RreceiveUsed"));
    const QAbstractItemModel* m = test.dialog.view()->model();
    int row = test.dialog.view()->selectionModel()->selectedRows().first().row();
    QCOMPARE(m->index(row, WalletAddressModel::Type).data().toString(), QString("receiving"));
    QCOMPARE(m->index(row, WalletAddressModel::Transactions).data().toInt(), 3);
    QCOMPARE(m->index(row, WalletAddressModel::Assets).data().toString(), QString("10 GOLD"));
    QCOMPARE(m->index(row, WalletAddressModel::Path).data().toString(), QString("m/44'/175'/0'/0/12"));
    QVERIFY(test.dialog.selectAddress("RchangeSpent"));
    row = test.dialog.view()->selectionModel()->selectedRows().first().row();
    QCOMPARE(m->index(row, WalletAddressModel::Type).data().toString(), QString("change"));
    QCOMPARE(m->index(row, WalletAddressModel::Assets).data().toString(), QString("0.5 SILVER"));
    QVERIFY(test.dialog.selectAddress("RwatchCold"));
    row = test.dialog.view()->selectionModel()->selectedRows().first().row();
    QCOMPARE(m->index(row, WalletAddressModel::Type).data().toString(), QString("watch-only"));

    // Sorted by balance, largest first
    test.dialog.view()->sortByColumn(WalletAddressModel::Balance, Qt::DescendingOrder);
    QCOMPARE(m->index(0, WalletAddressModel::Address).data().toString(), QString("RwatchCold"));
    QCOMPARE(m->index(1, WalletAddressModel::Address).data().toString(), QString("RreceiveUsed"));

    test.w.button("buttonCopyAddress")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("RwatchCold"));
    // Refreshed: the selection stays
    test.backend.list.removeAt(0);
    test.dialog.refresh();
    QCOMPARE(test.dialog.selectedAddress(), QString("RwatchCold"));
    QCOMPARE(test.shown().size(), 5);
}

void WalletPlusTests::addressLabelTest()
{
    AddressTest test;
    QVERIFY(!test.w.button("buttonEditLabel")->isEnabled());
    QVERIFY(test.dialog.selectAddress("RchangeOne"));
    QVERIFY(test.w.button("buttonEditLabel")->isEnabled());
    QString changed;
    QObject::connect(&test.dialog, &AddressListDialog::labelChanged, [&changed](const QString& address, const QString& label) { changed = address + "=" + label; });
    answerInput("  Refund from Bob ");
    test.w.button("buttonEditLabel")->click();
    QCOMPARE(changed, QString("RchangeOne=Refund from Bob"));
    QCOMPARE(test.backend.list[3].label, QString("Refund from Bob"));
    QCOMPARE(test.dialog.selectedAddress(), QString("RchangeOne"));
    // Cancelled: nothing changes
    changed.clear();
    answerInput("other", false);
    test.w.button("buttonEditLabel")->click();
    QVERIFY(changed.isEmpty());
    // Refused by the wallet
    test.backend.failLabel = "The label can't be saved";
    answerInput("x");
    test.w.button("buttonEditLabel")->click();
    QCOMPARE(test.w.label("addressResult")->text(), QString("The label wasn't changed: The label can't be saved"));
}

void WalletPlusTests::addressAccessibilityTest()
{
    inBothModes([]() {
        AddressTest test;
        test.dialog.show();
        test.dialog.selectAddress("RreceiveUsed");
        QCOMPARE(accessibilityProblem(&test.dialog), QString());
        QCOMPARE(shortcutProblem(&test.dialog), QString());
        QCOMPARE(contrastProblem(&test.dialog), QString());
    });
}

void WalletPlusTests::addressScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("addresses", [](const QString& prefix) {
        AddressTest test;
        test.dialog.show();
        test.dialog.selectAddress("RreceiveUsed");
        shot(&test.dialog, prefix + "1-all");
        test.w.choose("addressKind", QString::number(WalletAddressFilter::Change));
        shot(&test.dialog, prefix + "2-change");
    });
}

void WalletPlusTests::walletInfoTest()
{
    // What getwalletinfo says
    WalletInfoData data;
    CoreWalletInfoBackend::fromWalletInfo(Json(R"({"walletname": "cold.dat", "walletversion": 169900, "txcount": 12,
        "keypoolsize": 1000, "keypoolsize_hd_internal": 999, "keypoololdest": 1796000000, "unlocked_until": 0,
        "hdseedid": "3f1c0e8a9b2d4f6a8c0e2a4c6e8a0c2e4a6c8e0a"})"), data);
    QCOMPARE(data.name, QString("cold.dat"));
    QCOMPARE(data.version, 169900);
    QCOMPARE(data.transactions, 12);
    QCOMPARE(data.keypool, 1000);
    QCOMPARE(data.keypoolInternal, 999);
    QVERIFY(data.fEncrypted);
    QCOMPARE(data.unlockedUntil, qint64(0));
    QCOMPARE(data.kind, WalletInfoData::HD);
    QCOMPARE(data.seedId, QString("3f1c0e8a9b2d4f6a8c0e2a4c6e8a0c2e4a6c8e0a"));
    WalletInfoData old;
    CoreWalletInfoBackend::fromWalletInfo(Json(R"({"walletname": "", "keypoolsize": 100, "hdmasterkeyid": "aa"})"), old);
    QCOMPARE(old.seedId, QString("aa"));
    QVERIFY(!old.fEncrypted);
    QCOMPARE(old.keypoolInternal, -1);
    WalletInfoData plain;
    CoreWalletInfoBackend::fromWalletInfo(Json(R"({"walletname": "x", "keypoolsize": 100})"), plain);
    QCOMPARE(plain.kind, WalletInfoData::NotHD);

    FakeWalletInfo backend;
    backend.data = data;
    backend.data.kind = WalletInfoData::HD44;
    backend.data.coinType = 175;
    backend.data.file = "/home/user/.raven/regtest/cold.dat";
    backend.data.fWatchOnly = true;
    WalletInfoDialog dialog(style());
    dialog.setBackend(&backend);
    QCOMPARE(dialog.value("infoName"), QString("cold.dat"));
    QCOMPARE(dialog.value("infoKind"), QString("HD, from 12 words (BIP39 and BIP44)"));
    QCOMPARE(dialog.value("infoReceivingPath"), QString("m/44'/175'/0'/0/n"));
    QCOMPARE(dialog.value("infoChangePath"), QString("m/44'/175'/0'/1/n"));
    QVERIFY(dialog.value("infoKeypool").startsWith("1000 receiving, 999 change (oldest made "));
    QCOMPARE(dialog.value("infoEncryption"), QString("encrypted, locked"));
    QCOMPARE(dialog.value("infoWatchOnly"), QString("has addresses it watches without keys"));
    QCOMPARE(dialog.value("infoFile"), QString("/home/user/.raven/regtest/cold.dat"));
    dialog.findChild<QAbstractButton*>("infoSeedCopy")->click();
    QCOMPARE(QApplication::clipboard()->text(), data.seedId);

    backend.data = plain;
    dialog.refresh();
    QCOMPARE(dialog.value("infoSeed"), QString("none"));
    QCOMPARE(dialog.value("infoReceivingPath"), QString("none"));
    QCOMPARE(dialog.value("infoEncryption"), QString("not encrypted"));
    backend.data = old;
    backend.data.kind = WalletInfoData::HD;
    dialog.refresh();
    QCOMPARE(dialog.value("infoName"), QString("(default wallet)"));
    QCOMPARE(dialog.value("infoChangePath"), QString("m/0'/0'/n'"));
    backend.error = "Method not found";
    dialog.refresh();
    QVERIFY(dialog.findChild<QLabel*>("infoError")->isVisibleTo(&dialog));

    backend.error.clear();
    backend.data = data;
    dialog.refresh();
    checkLooks([&backend]() {
        WalletInfoDialog* other = new WalletInfoDialog(style());
        other->setBackend(&backend);
        return other;
    });
}

void WalletPlusTests::walletInfoScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("walletinfo", [](const QString& prefix) {
        FakeWalletInfo backend;
        backend.data.name = "wallet.dat";
        backend.data.kind = WalletInfoData::HD44;
        backend.data.coinType = 175;
        backend.data.seedId = "3f1c0e8a9b2d4f6a8c0e2a4c6e8a0c2e4a6c8e0a";
        backend.data.keypool = 1000;
        backend.data.keypoolInternal = 1000;
        backend.data.fEncrypted = true;
        backend.data.transactions = 42;
        backend.data.version = 169900;
        backend.data.file = "/home/user/.raven/wallet.dat";
        WalletInfoDialog dialog(style());
        dialog.setBackend(&backend);
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::transactionDetailTest()
{
    FakeTxDetail backend;
    TransactionDetailWidget widget;
    QVERIFY(!widget.load(&backend, "99"));
    QVERIFY(widget.findChild<QLabel*>("txError")->text().endsWith("The transaction is not in this wallet"));
    QVERIFY(widget.load(&backend, "77aa"));
    QVERIFY(!widget.findChild<QLabel*>("txError")->isVisibleTo(&widget));
    const QString in = widget.tableText(true);
    QCOMPARE(in, QString("11bb:0 | RmineAddress (this wallet) | 50 | \n22cc:1 | RmineAddress (this wallet) | 0 | 100 GOLD\n33dd:7 |  | (not known) | "));
    const QString out = widget.tableText(false);
    QCOMPARE(out, QString("0 | RtheirAddress | 10 |  | payment\n1 | RtheirAddress | 0 | 40 GOLD | transfer\n2 | RchangeAddress (change) | 39.99549 |  | payment\n3 |  | 0 |  | data"));
    const QString summary = widget.findChild<QLabel*>("txSummary")->text();
    QVERIFY2(summary.contains("Transaction ID: 77aa") && summary.contains("410 byte(s)") && summary.contains("fee 0.00451 (0.011/kB)") && summary.contains("3 confirmation(s)"), qPrintable(summary));
    QCOMPARE(widget.findChild<QPlainTextEdit*>("txHex")->toPlainText(), QString("0200000001aa"));
    widget.findChild<QPushButton*>("buttonCopyTxid")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("77aa"));
    widget.findChild<QPushButton*>("buttonCopyRaw")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("0200000001aa"));
    widget.findChild<QTableWidget*>("txOutputs")->selectRow(2);
    widget.findChild<QPushButton*>("buttonCopyRow")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("RchangeAddress"));
    widget.findChild<QTableWidget*>("txInputs")->selectRow(0);
    QVERIFY(widget.findChild<QTableWidget*>("txOutputs")->selectedItems().isEmpty());
    widget.findChild<QPushButton*>("buttonCopyRow")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("RmineAddress"));

    // Without every spent output the fee isn't known; new coins of a block have none
    TxDetail d = FakeTxDetail::Detail();
    d.fee = -1;
    widget.setDetail(d);
    QVERIFY(widget.findChild<QLabel*>("txSummary")->text().contains("fee not known"));
    d.fCoinbase = true;
    d.inputs = {TxDetailInput()};
    widget.setDetail(d);
    QVERIFY(widget.findChild<QLabel*>("txSummary")->text().contains("new coins, no fee"));
    QVERIFY(widget.tableText(true).startsWith("new coins of the block"));

    widget.setDetail(FakeTxDetail::Detail());
    checkLooks([]() {
        TransactionDetailWidget* other = new TransactionDetailWidget();
        other->setDetail(FakeTxDetail::Detail());
        other->resize(900, 600);
        return other;
    });
}

void WalletPlusTests::transactionDetailScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("txdetail", [](const QString& prefix) {
        TransactionDetailWidget widget;
        widget.setDetail(FakeTxDetail::Detail());
        widget.resize(900, 600);
        widget.show();
        shot(&widget, prefix + "1");
    });
}

void WalletPlusTests::requestExpiryTest()
{
    // Status from what was asked, what came and the time
    QCOMPARE(PaymentRequestStatus(10, 0, 1000, 0, 99999), QString("Waiting"));
    QCOMPARE(PaymentRequestStatus(10, 4, 1000, 0, 99999), QString("Partly paid"));
    QCOMPARE(PaymentRequestStatus(10, 10, 1000, 600, 99999), QString("Paid"));
    QCOMPARE(PaymentRequestStatus(0, 1, 1000, 600, 1100), QString("Paid"));
    QCOMPARE(PaymentRequestStatus(0, 0, 1000, 600, 1100), QString("Waiting"));
    QCOMPARE(PaymentRequestStatus(10, 0, 1000, 600, 1601), QString("Expired"));
    QCOMPARE(PaymentRequestStatus(10, 3, 1000, 600, 1601), QString("Expired, partly paid"));

    // The URI carries time and expiry as Electrum writes them, and they are read back
    SendCoinsRecipient request("RAddr", "Shop", 150000000, "Order 7");
    request.nTime = 1796000000;
    request.nExpiry = 3600;
    const QString uri = GUIUtil::formatRavenURI(request);
    QVERIFY2(uri.endsWith("?amount=1.50000000&label=Shop&message=Order%207&time=1796000000&exp=3600"), qPrintable(uri));
    SendCoinsRecipient read;
    QVERIFY(GUIUtil::parseRavenURI(uri, &read));
    QCOMPARE(read.nTime, qint64(1796000000));
    QCOMPARE(read.nExpiry, qint64(3600));
    QVERIFY(read.isExpired(1796003601));
    QVERIFY(!read.isExpired(1796003600));
    QVERIFY(!GUIUtil::parseRavenURI(uri.left(uri.indexOf(':')) + ":RAddr?exp=soon", &read));
    request.nExpiry = 0;
    QVERIFY(!GUIUtil::formatRavenURI(request).contains("exp="));

    // A request saved by the old version has no expiry; a new one keeps it
    RecentRequestEntry old;
    old.nVersion = 1;
    old.id = 4;
    old.date = QDateTime::fromTime_t(1796000000);
    old.recipient = SendCoinsRecipient("RAddr", "Old", 1, "");
    old.nExpiry = 999;  // not written by version 1
    CDataStream oldStream(SER_DISK, CLIENT_VERSION);
    oldStream << old;
    RecentRequestEntry readOld;
    oldStream >> readOld;
    QCOMPARE(readOld.nVersion, 1);
    QCOMPARE(readOld.nExpiry, qint64(0));
    QCOMPARE(readOld.recipient.label, QString("Old"));
    RecentRequestEntry current;
    current.id = 5;
    current.date = QDateTime::fromTime_t(1796000000);
    current.recipient = SendCoinsRecipient("RAddr", "New", 1, "");
    current.nExpiry = 86400;
    CDataStream newStream(SER_DISK, CLIENT_VERSION);
    newStream << current;
    RecentRequestEntry readNew;
    newStream >> readNew;
    QCOMPARE(readNew.nVersion, 2);
    QCOMPARE(readNew.nExpiry, qint64(86400));
    QCOMPARE(readNew.recipient.nTime, qint64(1796000000));
    QCOMPARE(readNew.recipient.nExpiry, qint64(86400));

    // The Receive page has the choice, and its keys don't clash
    ReceiveCoinsDialog receive(style());
    receive.resize(900, 600);
    receive.show();
    QComboBox* expiry = receive.findChild<QComboBox*>("reqExpiry");
    QVERIFY(expiry && expiry->isVisible());
    QCOMPARE(expiry->count(), 5);
    QCOMPARE(expiry->itemData(3).toLongLong(), qint64(86400));
    QCOMPARE(shortcutProblem(&receive), QString());
}

void WalletPlusTests::invoiceRecordTest()
{
    Invoice invoice;
    invoice.id = 12;
    invoice.saved = 1796000100;
    invoice.request = SendCoinsRecipient("RAddr", "Shop", 2 * UNIT, "Order 7");
    invoice.request.nTime = 1796000000;
    invoice.request.nExpiry = 600;
    const std::string record = CoreInvoiceBackend::toRecord(invoice);
    Invoice read;
    QVERIFY(CoreInvoiceBackend::fromRecord(record, read));
    QCOMPARE(read.id, qint64(12));
    QCOMPARE(read.saved, qint64(1796000100));
    QCOMPARE(read.request.address, QString("RAddr"));
    QCOMPARE(read.request.amount, 2 * UNIT);
    QCOMPARE(read.request.message, QString("Order 7"));
    QCOMPARE(read.request.nExpiry, qint64(600));
    QVERIFY(!CoreInvoiceBackend::fromRecord("12\nx", read));

    QCOMPARE(invoice.status(1796000200), QString("Unpaid"));
    QCOMPARE(invoice.status(1796000601), QString("Expired"));
    invoice.paid = UNIT;
    QCOMPARE(invoice.status(1796000200), QString("Partly paid"));
    QCOMPARE(invoice.status(1796000601), QString("Expired, partly paid"));
    invoice.paid = 2 * UNIT;
    QCOMPARE(invoice.status(1796000601), QString("Paid"));
}

void WalletPlusTests::invoicesDialogTest()
{
    FakeInvoices backend;
    InvoicesDialog dialog(style());
    qint64 clock = 1796000100;
    dialog.setClock([&clock]() { return clock; });
    dialog.setBackend(&backend);
    QCOMPARE(dialog.table()->rowCount(), 0);
    QVERIFY(!dialog.findChild<QPushButton*>("buttonPayInvoice")->isEnabled());

    // From a URI on the clipboard
    SendCoinsRecipient request("RAddr", "Shop", 2 * UNIT, "Order 7");
    request.nTime = 1796000000;
    request.nExpiry = 600;
    QApplication::clipboard()->setText(GUIUtil::formatRavenURI(request));
    answerInput(GUIUtil::formatRavenURI(request));
    dialog.findChild<QPushButton*>("buttonAddInvoice")->click();
    QCOMPARE(dialog.table()->rowCount(), 1);
    QCOMPARE(dialog.findChild<QLabel*>("invoiceResult")->text(), QString("Saved."));
    QCOMPARE(dialog.table()->item(0, 1)->text(), QString("RAddr"));
    QCOMPARE(dialog.table()->item(0, 2)->text(), QString("Shop - Order 7"));
    QCOMPARE(dialog.table()->item(0, 5)->text(), QString("Unpaid"));
    // The same request again is not added
    QVERIFY(!dialog.addRequest(request));
    answerInput("not a uri");
    dialog.findChild<QPushButton*>("buttonAddInvoice")->click();
    QCOMPARE(dialog.findChild<QLabel*>("invoiceResult")->text(), QString("This is not a payment URI of this chain."));

    // Pay: the Send page gets the request
    SendCoinsRecipient paid;
    QObject::connect(&dialog, &InvoicesDialog::payRequested, [&paid](const SendCoinsRecipient& r) { paid = r; });
    dialog.table()->selectRow(0);
    dialog.findChild<QPushButton*>("buttonPayInvoice")->click();
    QCOMPARE(paid.address, QString("RAddr"));
    QCOMPARE(paid.amount, 2 * UNIT);

    // Expired: asked first; refused, nothing happens
    clock = 1796000700;
    dialog.refresh();
    QCOMPARE(dialog.table()->item(0, 5)->text(), QString("Expired"));
    paid = SendCoinsRecipient();
    QString question;
    answerBox(QMessageBox::Cancel, &question);
    dialog.findChild<QPushButton*>("buttonPayInvoice")->click();
    QVERIFY2(question.contains("expired") && question.contains("Pay it anyway?"), qPrintable(question));
    QVERIFY(paid.address.isEmpty());
    answerBox(QMessageBox::Yes);
    dialog.findChild<QPushButton*>("buttonPayInvoice")->click();
    QCOMPARE(paid.address, QString("RAddr"));

    // Partly paid shows what came
    backend.list[0].paid = UNIT;
    dialog.refresh();
    QVERIFY(dialog.table()->item(0, 5)->text().startsWith("Expired, partly paid ("));

    checkLooks([&backend, &clock]() {
        InvoicesDialog* other = new InvoicesDialog(style());
        other->setClock([&clock]() { return clock; });
        other->setBackend(&backend);
        other->table()->selectRow(0);
        return other;
    });

    dialog.findChild<QPushButton*>("buttonRemoveInvoice")->click();
    QCOMPARE(dialog.table()->rowCount(), 0);
}

void WalletPlusTests::invoicesScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("invoices", [](const QString& prefix) {
        FakeInvoices backend;
        InvoicesDialog dialog(style());
        dialog.setClock([]() { return (qint64)1796000700; });
        dialog.setBackend(&backend);
        SendCoinsRecipient a("RshopAddress", "Shop", 2 * UNIT, "Order 7");
        a.nTime = 1796000000;
        a.nExpiry = 600;
        dialog.addRequest(a);
        SendCoinsRecipient b("RfriendAddress", "Dinner", UNIT / 2, "");
        dialog.addRequest(b);
        backend.list[0].paid = UNIT / 2;
        dialog.refresh();
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::watchOnlyCallTest()
{
    std::string method;
    UniValue params = CoreWatchOnlyBackend::importCall(" RAddr ", " Cold ", true, true, method);
    QCOMPARE(QString::fromStdString(method), QString("importaddress"));
    QCOMPARE(QString::fromStdString(params.write()), QString("[\"RAddr\",\"Cold\",true,false]"));
    const QString pubkey = "02" + QString(64, 'a');
    params = CoreWatchOnlyBackend::importCall(pubkey, "", false, false, method);
    QCOMPARE(QString::fromStdString(method), QString("importpubkey"));
    QCOMPARE(params.size(), (size_t)3);
    params = CoreWatchOnlyBackend::importCall("5221aa52ae", "", false, false, method);
    QCOMPARE(QString::fromStdString(method), QString("importaddress"));
    QVERIFY(params[3].get_bool());   // a script: its P2SH address too

    // The list is the address list's watch-only part
    FakeAddresses addresses;
    QStringList calls;
    CoreWatchOnlyBackend backend(&addresses, [&calls](const std::string& m, const UniValue& p, UniValue& r, QString& e) {
        calls << QString::fromStdString(m + " " + p.write());
        return true;
    });
    QCOMPARE(backend.addresses().size(), 1);
    QCOMPARE(backend.addresses()[0].address, QString("RwatchCold"));
    QString error;
    QVERIFY(!backend.importWatch("not hex", "", false, error));
    QVERIFY(calls.isEmpty());
    QVERIFY(backend.removeWatch("RwatchCold", error));
    QCOMPARE(calls, QStringList("removewatchonly [\"RwatchCold\"]"));
}

void WalletPlusTests::watchOnlyDialogTest()
{
    FakeWatch backend;
    WatchOnlyDialog dialog(style());
    dialog.setBackend(&backend);
    Widgets w(&dialog);
    QCOMPARE(w.label("watchTotals")->text(), QString("No address is watched."));
    QVERIFY(!w.button("buttonImportWatch")->isEnabled());
    w.line("watchInput")->setText("RcoldOne");
    w.line("watchLabel")->setText("Cold");
    QVERIFY(w.box("watchRescan")->isChecked());
    w.button("buttonImportWatch")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls, QStringList("import RcoldOne Cold 1"));
    QCOMPARE(w.label("watchResult")->text(), QString("Watching it now; past payments are counted."));
    QVERIFY(w.line("watchInput")->text().isEmpty());
    QCOMPARE(dialog.view()->model()->rowCount(), 1);
    QCOMPARE(w.label("watchTotals")->text(), QString("Watched: 5; assets: 3 GOLD"));

    backend.fail = "Invalid Raven address or script";
    w.line("watchInput")->setText("zz");
    w.box("watchRescan")->setChecked(false);
    w.button("buttonImportWatch")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("watchResult")->text(), QString("Not imported: Invalid Raven address or script"));
    QCOMPARE(w.line("watchInput")->text(), QString("zz"));

    // Removing asks first
    dialog.view()->selectRow(0);
    QVERIFY(w.button("buttonRemoveWatch")->isEnabled());
    answerBox(QMessageBox::Cancel);
    w.button("buttonRemoveWatch")->click();
    QCOMPARE(dialog.view()->model()->rowCount(), 1);
    checkLooks([&backend]() {
        WatchOnlyDialog* other = new WatchOnlyDialog(style());
        other->setBackend(&backend);
        return other;
    });
    dialog.view()->selectRow(0);
    answerBox(QMessageBox::Yes);
    w.button("buttonRemoveWatch")->click();
    QCOMPARE(dialog.view()->model()->rowCount(), 0);
    QVERIFY(backend.calls.contains("remove RcoldOne"));
}

void WalletPlusTests::watchOnlyScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("watchonly", [](const QString& prefix) {
        FakeWatch backend;
        QString error;
        backend.importWatch("RcoldStorageAddress", "Cold storage", true, error);
        WatchOnlyDialog dialog(style());
        dialog.setBackend(&backend);
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::cpfpFeeTest()
{
    // Both together pay the rate: 0.01 per kB on 226 + 192 bytes is 418000, the parent paid 22600
    QCOMPARE(CpfpDialog::childFee(226, 22600, 1000000), (qint64)(418000 - 22600));
    // The child pays at least the rate for itself, even when the parent paid much
    QCOMPARE(CpfpDialog::childFee(226, 10 * UNIT, 1000000), (qint64)192000);
    // A fee that isn't known counts as none
    QCOMPARE(CpfpDialog::childFee(226, -1, 1000000), (qint64)418000);
    QCOMPARE(CpfpDialog::childFee(1000, 0, 1001, 192), (qint64)1194);
}

void WalletPlusTests::cpfpDialogTest()
{
    FakeCpfp backend;
    backend.tx = FakeCpfp::Stuck();
    CpfpDialog dialog(style());
    QVERIFY(dialog.setTransaction(&backend, "77aa"));
    Widgets w(&dialog);
    QComboBox* output = w.combo("cpfpOutput");
    QCOMPARE(output->count(), 2);
    QVERIFY(output->itemText(0).contains("RchangeOne"));
    // The rate offered is the estimate, or twice the parent's rate if that is higher
    QDoubleSpinBox* rate = w.find<QDoubleSpinBox>("cpfpRate");
    QCOMPARE(std::llround(rate->value() * 1e8), (qint64)1000000);
    QCOMPARE(dialog.currentChildFee(), (qint64)395400);
    QVERIFY(w.label("cpfpParent")->text().contains("226 byte"));
    QVERIFY(w.button("buttonSpeedUp")->isEnabled());
    QVERIFY(!w.label("cpfpWarning")->isVisible() || w.label("cpfpWarning")->text().isEmpty());

    // The small coin can't pay it
    output->setCurrentIndex(1);
    QVERIFY(!w.button("buttonSpeedUp")->isEnabled());
    QVERIFY(w.label("cpfpWarning")->text().contains("too small"));
    output->setCurrentIndex(0);

    checkLooks([&backend]() {
        CpfpDialog* other = new CpfpDialog(style());
        other->setTransaction(&backend, "77aa");
        return other;
    });

    // Asks first; a failure is shown and can be tried again
    answerBox(QMessageBox::Cancel);
    w.button("buttonSpeedUp")->click();
    QVERIFY(backend.calls.isEmpty());
    backend.fail = "min relay fee not met";
    answerBox(QMessageBox::Yes);
    w.button("buttonSpeedUp")->click();
    QCOMPARE(w.label("cpfpResult")->text(), QString("Not sent: min relay fee not met"));
    backend.fail.clear();
    answerBox(QMessageBox::Yes);
    w.button("buttonSpeedUp")->click();
    QCOMPARE(backend.calls.last(), QString("send 77aa 1 %1 395400").arg(2 * UNIT));
    QCOMPARE(dialog.childTxid(), QString("c1d"));
    QVERIFY(!w.button("buttonSpeedUp")->isEnabled());

    // A transaction that can't be sped up says why
    FakeCpfp confirmed;
    confirmed.refuse = "The transaction is confirmed already";
    CpfpDialog other(style());
    QVERIFY(!other.setTransaction(&confirmed, "88"));
    QVERIFY(Widgets(&other).label("cpfpParent")->text().contains("confirmed already"));
    QVERIFY(!Widgets(&other).button("buttonSpeedUp")->isEnabled());
}

void WalletPlusTests::cpfpScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("cpfp", [](const QString& prefix) {
        FakeCpfp backend;
        backend.tx = FakeCpfp::Stuck();
        CpfpDialog dialog(style());
        dialog.setTransaction(&backend, "77aa1c0ffee");
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::bip329Test()
{
    // The examples of BIP329, and lines that are not records
    const QString text = "{\"type\": \"tx\", \"ref\": \"f91d0a8a78462bc59398f2c5d7a84fcff491c26ba54c4833478b202796c8aafd\", \"label\": \"Transaction\", \"origin\": \"wpkh([d34db33f/84'/0'/0'])\"}\n"
                         "{\"type\": \"addr\", \"ref\": \"bc1q34aq5drpuwy3wgl9lhup9892qp6svr8ldzyy7c\", \"label\": \"Address\"}\n"
                         "\n"
                         "{\"type\": \"output\", \"ref\": \"f91d0a8a78462bc59398f2c5d7a84fcff491c26ba54c4833478b202796c8aafd:1\", \"label\": \"Output\", \"spendable\": false}\n"
                         "{\"type\": \"xpub\", \"ref\": \"xpub661MyMwAqRbcFtXgS5sYJABqqG9YLmC4Q1Rdap9gSE8NqtwybGhePY2gZ29ESFjqJoCu1Rupje8YtGqsefD265TMg7usUDFdp6W1EGMcet8\", \"label\": \"Extended Public Key\"}\n"
                         "not json\n"
                         "{\"type\": \"coin\", \"ref\": \"x\", \"label\": \"unknown type\"}\n"
                         "{\"type\": \"addr\", \"label\": \"no ref\"}\n"
                         "{\"type\": \"output\", \"ref\": \"aa:0\", \"spendable\": \"no\"}\n";
    int skipped = 0;
    const QList<Bip329Label> labels = Bip329::parse(text, skipped);
    QCOMPARE(labels.size(), 4);
    QCOMPARE(skipped, 4);
    QCOMPARE(labels[0].origin, QString("wpkh([d34db33f/84'/0'/0'])"));
    QCOMPARE(labels[2].spendable, 0);
    QCOMPARE(labels[1].spendable, -1);
    QCOMPARE(labels[3].type, QString("xpub"));

    // Written back the same; a frozen coin without a label has no label key
    int again = 0;
    QCOMPARE(Bip329::parse(Bip329::format(labels), again), labels);
    QCOMPARE(again, 0);
    QCOMPARE(Bip329::format({FakeLabels::Label("output", "aa:1", "", 0)}), QString("{\"type\":\"output\",\"ref\":\"aa:1\",\"spendable\":false}\n"));
    QCOMPARE(Bip329::format({FakeLabels::Label("addr", "Rx", "Caf\u00e9")}), QString::fromUtf8("{\"type\":\"addr\",\"ref\":\"Rx\",\"label\":\"Caf\u00e9\"}\n"));
}

void WalletPlusTests::labelsDialogTest()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    FakeLabels backend;
    backend.list << FakeLabels::Label("addr", "Rsavings", "Savings") << FakeLabels::Label("tx", QString(64, 'a'), "Rent")
                 << FakeLabels::Label("output", QString(64, 'a') + ":0", "", 0);
    LabelsDialog dialog(style());
    Widgets w(&dialog);
    QVERIFY(!w.button("buttonExportLabels")->isEnabled());
    dialog.setBackend(&backend);
    QCOMPARE(w.label("labelsSummary")->text(), QString("This wallet has 1 address labels, 1 transaction labels and 1 locked coins."));

    const QString path = dir.filePath("labels.jsonl");
    QVERIFY(dialog.exportTo(path));
    QCOMPARE(w.label("labelsResult")->text(), QString("Wrote 3 labels."));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    int skipped = 0;
    QCOMPARE(Bip329::parse(QString::fromUtf8(file.readAll()), skipped), backend.list);
    file.close();
    QVERIFY(!dialog.exportTo(dir.filePath("missing/labels.jsonl")));
    QVERIFY(w.label("labelsResult")->text().startsWith("The file can't be written"));

    // Import: counts what changed and what the wallet has nothing for
    QFile other(dir.filePath("electrum.jsonl"));
    QVERIFY(other.open(QIODevice::WriteOnly));
    other.write("{\"type\":\"addr\",\"ref\":\"Rnew\",\"label\":\"Shop\"}\n{\"type\":\"addr\",\"ref\":\"bc1q\",\"label\":\"x\"}\n"
                "{\"type\":\"xpub\",\"ref\":\"xpub1\",\"label\":\"k\"}\nbroken\n");
    other.close();
    QVERIFY(dialog.importFrom(other.fileName(), true));
    QVERIFY(backend.fOverwrite);
    QCOMPARE(backend.applied.size(), 3);
    QCOMPARE(w.label("labelsResult")->text(), QString("Changed 1 address labels, 0 transaction labels and 0 coins. 1 are for addresses or transactions that this wallet doesn't have. "
                                                      "1 are of kinds this wallet keeps no label for (keys, inputs, xpubs). 1 lines are not valid records."));
    QFile empty(dir.filePath("empty.jsonl"));
    QVERIFY(empty.open(QIODevice::WriteOnly));
    empty.close();
    QVERIFY(!dialog.importFrom(empty.fileName(), false));
    QCOMPARE(w.label("labelsResult")->text(), QString("There is no BIP329 label in this file."));

    checkLooks([&backend]() {
        LabelsDialog* other = new LabelsDialog(style());
        other->setBackend(&backend);
        return other;
    });
}

void WalletPlusTests::labelsScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("labels", [](const QString& prefix) {
        FakeLabels backend;
        backend.list << FakeLabels::Label("addr", "Rsavings", "Savings") << FakeLabels::Label("tx", QString(64, 'a'), "Rent");
        LabelsDialog dialog(style());
        dialog.setBackend(&backend);
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::addressReuseTest()
{
    QVERIFY(AddressReuse::requestWarning(0).isEmpty());
    QVERIFY(AddressReuse::requestWarning(1).startsWith("This address has been paid once already."));
    QVERIFY(AddressReuse::requestWarning(3).startsWith("This address has been paid 3 times already."));
    QCOMPARE(AddressReuse::paymentsTo(nullptr, "Rx"), 0);

    // The request window says it when the address was paid before
    ReceiveRequestDialog dialog;
    dialog.setInfo(SendCoinsRecipient("RusedAddress", "Shop", UNIT, ""));
    Widgets w(&dialog);
    dialog.setPaymentsSeen(0);
    QVERIFY(!w.label("reuseWarning")->isVisibleTo(&dialog));
    dialog.setPaymentsSeen(2);
    QVERIFY(w.label("reuseWarning")->isVisibleTo(&dialog));
    QVERIFY(w.label("reuseWarning")->text().contains("2 times"));
    checkLooks([]() {
        ReceiveRequestDialog* other = new ReceiveRequestDialog();
        other->setPaymentsSeen(2);
        return other;
    });
}

void WalletPlusTests::seedCompareTest()
{
    const QString words = "abandon ability able about above absent absorb abstract absurd abuse access accident";
    QCOMPARE(CoreSeedBackend::normalise("  Abandon\tABILITY\n able  "), QString("abandon ability able"));
    QCOMPARE(CoreSeedBackend::compare(" ABANDON ability able about above absent\nabsorb abstract absurd abuse access accident ", "", words, "").result, SeedCheck::Match);
    SeedCheck wrong = CoreSeedBackend::compare("abandon ability able about above absent absorb abstract absurd abuse access actor", "", words, "");
    QCOMPARE(wrong.result, SeedCheck::WrongWords);
    QCOMPARE(wrong.firstWrong, 12);
    QCOMPARE(wrong.wordCount, 12);
    SeedCheck shorter = CoreSeedBackend::compare("abandon ability", "", words, "");
    QCOMPARE(shorter.result, SeedCheck::WrongWords);
    QCOMPARE(shorter.wordCount, 2);
    // The passphrase is compared as it is
    QCOMPARE(CoreSeedBackend::compare(words, "Secret", words, "secret").result, SeedCheck::WrongPassphrase);
    QCOMPARE(CoreSeedBackend::compare(words, "secret", words, "secret").result, SeedCheck::Match);
}

void WalletPlusTests::seedDialogTest()
{
    FakeSeed backend;
    SeedCheckDialog dialog(style());
    dialog.setBackend(&backend);
    Widgets w(&dialog);
    QPlainTextEdit* words = w.find<QPlainTextEdit>("seedWords");
    QVERIFY(!w.button("buttonCheckSeed")->isEnabled());
    QCOMPARE(w.line("seedPassphrase")->echoMode(), QLineEdit::Password);
    words->setPlainText("abandon ability able about above absent absorb abstract absurd abuse access actor");
    QVERIFY(w.button("buttonCheckSeed")->isEnabled());
    w.button("buttonCheckSeed")->click();
    QCOMPARE(w.label("seedResult")->text(), QString("These are not the words of this wallet. Word 12 is the first that differs."));
    words->setPlainText("abandon ability able");
    w.button("buttonCheckSeed")->click();
    QCOMPARE(w.label("seedResult")->text(), QString("These are 3 words; the backup has 12."));
    words->setPlainText(backend.words.toUpper());
    w.button("buttonCheckSeed")->click();
    QCOMPARE(w.label("seedResult")->text(), QString("These are the words of this wallet. Keep the backup safe and offline."));
    backend.passphrase = "secret";
    w.button("buttonCheckSeed")->click();
    QVERIFY(w.label("seedResult")->text().startsWith("The words are right, but the passphrase is not."));
    w.line("seedPassphrase")->setText("secret");
    w.button("buttonCheckSeed")->click();
    QVERIFY(w.label("seedResult")->text().startsWith("These are the words"));
    backend.fLocked = true;
    w.button("buttonCheckSeed")->click();
    QCOMPARE(w.label("seedResult")->text(), QString("The wallet has to be unlocked for the check."));

    // A wallet without words can't be checked
    FakeSeed none;
    none.fWords = false;
    SeedCheckDialog other(style());
    other.setBackend(&none);
    Widgets(&other).find<QPlainTextEdit>("seedWords")->setPlainText("abandon");
    QVERIFY(!Widgets(&other).button("buttonCheckSeed")->isEnabled());
    QVERIFY(Widgets(&other).label("seedResult")->text().startsWith("This wallet was not made from words"));
    QCOMPARE(none.checks, 0);

    checkLooks([&backend]() {
        SeedCheckDialog* look = new SeedCheckDialog(style());
        look->setBackend(&backend);
        return look;
    });
}

void WalletPlusTests::seedScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("seedcheck", [](const QString& prefix) {
        FakeSeed backend;
        SeedCheckDialog dialog(style());
        dialog.setBackend(&backend);
        Widgets(&dialog).find<QPlainTextEdit>("seedWords")->setPlainText("abandon ability able about above absent absorb abstract absurd abuse access actor");
        Widgets(&dialog).button("buttonCheckSeed")->click();
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::sweepParseTest()
{
    const SweepResult r = CoreSweepBackend::fromResult(Json(R"({"address": "", "inputs": 4, "amount": 9.99, "fee": 0.0101,
        "assets": {"GOLD": 2, "SILVER/COIN": 0.5}, "skipped": {"$X": "the asset is frozen"}, "remaining": 1, "preview": true})"));
    QVERIFY(r.fPreview);
    QVERIFY(r.txid.isEmpty());
    QCOMPARE(r.inputs, 4);
    QCOMPARE(r.amount, (qint64)999000000);
    QCOMPARE(r.fee, (qint64)1010000);
    QCOMPARE(r.assets["SILVER/COIN"], (qint64)50000000);
    QCOMPARE(r.skipped["$X"], QString("the asset is frozen"));
    QCOMPARE(r.remaining, 1);

    QStringList calls;
    CoreSweepBackend backend([&calls](const std::string& m, const UniValue& p, UniValue& r, QString& e) {
        calls << QString::fromStdString(m + " " + p.write());
        r = Json(R"({"txid": "aa", "address": "Rx", "inputs": 1, "amount": 1, "fee": 0.01, "assets": {}, "skipped": {}, "remaining": 0, "preview": false})");
        return true;
    });
    SweepResult out;
    QString error;
    QVERIFY(backend.sweep(" 5Kkey ", "", true, out, error));
    QCOMPARE(calls.last(), QString("sweepprivkey [\"5Kkey\",\"\",true]"));
    QCOMPARE(out.txid, QString("aa"));
}

void WalletPlusTests::sweepDialogTest()
{
    FakeSweep backend;
    SweepDialog dialog(style());
    dialog.setBackend(&backend);
    Widgets w(&dialog);
    QCOMPARE(w.line("sweepKey")->echoMode(), QLineEdit::Password);
    QVERIFY(!w.button("buttonPreviewSweep")->isEnabled());
    QVERIFY(!w.button("buttonSweep")->isEnabled());
    w.line("sweepKey")->setText("5Kpaper");
    w.button("buttonPreviewSweep")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls, QStringList("5Kpaper  1"));
    const QString preview = w.label("sweepPreview")->text();
    QVERIFY(preview.startsWith("3 outputs of the key: 9 to a new address of this wallet, fee 0.005."));
    QVERIFY(preview.contains("Assets: 5 GOLD."));
    QVERIFY(preview.contains("$LIMITED stays with the key: the address is frozen."));
    QVERIFY(w.button("buttonSweep")->isEnabled());

    // Another address needs another look
    w.line("sweepAddress")->setText("Rmine");
    QVERIFY(!w.button("buttonSweep")->isEnabled());
    QVERIFY(w.label("sweepPreview")->text().isEmpty());
    w.button("buttonPreviewSweep")->click();
    QVERIFY(waitFor(&dialog));
    answerBox(QMessageBox::Cancel);
    w.button("buttonSweep")->click();
    QCOMPARE(backend.calls.size(), 2);
    answerBox(QMessageBox::Yes);
    w.button("buttonSweep")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls.last(), QString("5Kpaper Rmine 0"));
    QCOMPARE(w.label("sweepResult")->text(), QString("Sent: 5we9"));
    QVERIFY(w.line("sweepKey")->text().isEmpty());
    QVERIFY(!w.button("buttonSweep")->isEnabled());

    backend.fail = "The private key has no confirmed coins or assets";
    w.line("sweepKey")->setText("5Kempty");
    w.button("buttonPreviewSweep")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("sweepResult")->text(), QString("Nothing to sweep: The private key has no confirmed coins or assets"));
    QVERIFY(!w.button("buttonSweep")->isEnabled());

    checkLooks([&backend]() {
        SweepDialog* look = new SweepDialog(style());
        look->setBackend(&backend);
        return look;
    });
}

void WalletPlusTests::sweepScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("sweep", [](const QString& prefix) {
        FakeSweep backend;
        SweepDialog dialog(style());
        dialog.setBackend(&backend);
        Widgets(&dialog).line("sweepKey")->setText("5Kpaper");
        Widgets(&dialog).button("buttonPreviewSweep")->click();
        waitFor(&dialog);
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::multisigSetupTest()
{
    MultisigSetup setup;
    setup.required = 2;
    setup.keys << KEY_A << KEY_B << KEY_C;
    setup.address = "rMulti";
    setup.redeemScript = "5221";
    setup.label = "Family";
    MultisigSetup back;
    QString error;
    QVERIFY(MultisigSetup::fromText(setup.toText(), back, error));
    QCOMPARE(back.keys, setup.keys);
    QCOMPARE(back.required, 2);
    QCOMPARE(back.address, QString("rMulti"));
    QCOMPARE(back.label, QString("Family"));
    QVERIFY(!MultisigSetup::fromText("hello", back, error));
    QVERIFY(!MultisigSetup::fromText(R"({"required": 3, "keys": ["a", "b"]})", back, error));
    QVERIFY(!MultisigSetup::fromText(R"({"required": 1, "keys": ["a", 2]})", back, error));
    QCOMPARE(MultisigDialog::parseKeys(" a,b\n\n\"c\" a ; d"), QStringList() << "a" << "b" << "c" << "d");
}

void WalletPlusTests::multisigCallsTest()
{
    QStringList calls;
    CoreMultisigBackend backend([&calls](const std::string& m, const UniValue& p, UniValue& r, QString& e) {
        calls << QString::fromStdString(m + " " + p.write());
        if (m == "createmultisig")
            r = Json(R"({"address": "rMulti", "redeemScript": "5221ab"})");
        else if (m == "getnewaddress")
            r = UniValue("Rnew");
        else if (m == "validateaddress")
            r = Json(R"({"isvalid": true, "pubkey": "02ff"})");
        return true;
    });
    QString pubkey, error;
    QVERIFY(backend.ownKey(pubkey, error));
    QCOMPARE(pubkey, QString("02ff"));
    calls.clear();
    MultisigSetup setup;
    setup.keys << "k1" << "k2";
    setup.label = "Joint";
    QVERIFY(backend.create(setup, false, error));
    QCOMPARE(calls, QStringList() << "createmultisig [2,[\"k1\",\"k2\"]]" << "addmultisigaddress [2,[\"k1\",\"k2\"],\"Joint\"]"
                                  << "importaddress [\"5221ab\",\"Joint\",false,true]");
    QCOMPARE(setup.address, QString("rMulti"));
    QCOMPARE(setup.redeemScript, QString("5221ab"));
    // A setup that says another address is not added
    calls.clear();
    setup.address = "rOther";
    QVERIFY(!backend.create(setup, true, error));
    QVERIFY(error.contains("not rOther"));
    QCOMPARE(calls.size(), 1);
}

void WalletPlusTests::multisigDialogTest()
{
    FakeMultisig backend;
    MultisigDialog dialog(style());
    dialog.setBackend(&backend);
    Widgets w(&dialog);
    QPlainTextEdit* keys = w.find<QPlainTextEdit>("multisigKeys");
    QVERIFY(!w.button("buttonCreateMultisig")->isEnabled());
    QCOMPARE(w.label("multisigSummary")->text(), QString("Add at least two keys."));
    keys->setPlainText(KEY_A + "\nnot a key");
    QVERIFY(w.label("multisigSummary")->text().endsWith("is not a public key in hex."));
    QVERIFY(!w.button("buttonCreateMultisig")->isEnabled());
    keys->setPlainText(KEY_A + "\n" + KEY_B);
    w.button("buttonOwnKey")->click();
    QCOMPARE(MultisigDialog::parseKeys(keys->toPlainText()), QStringList() << KEY_A << KEY_B << KEY_C);
    QCOMPARE(w.label("multisigSummary")->text(), QString("2 of 3: any 2 of these keys can spend."));
    w.find<QSpinBox>("multisigRequired")->setValue(4);
    QVERIFY(!w.button("buttonCreateMultisig")->isEnabled());
    w.find<QSpinBox>("multisigRequired")->setValue(2);
    w.line("multisigLabel")->setText("Family");
    w.button("buttonCreateMultisig")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls, QStringList("create 2 3 Family 0"));
    QCOMPARE(dialog.setup().address, QString("rMulti"));
    QVERIFY(w.find<QPlainTextEdit>("multisigSetup")->isVisibleTo(&dialog));
    w.button("buttonCopySetup")->click();
    MultisigSetup copied;
    QString error;
    QVERIFY(MultisigSetup::fromText(QApplication::clipboard()->text(), copied, error));
    QCOMPARE(copied.redeemScript, QString("5221"));

    // Another signer pastes it: same keys, the address is checked, past payments are looked for
    MultisigDialog other(style());
    other.setBackend(&backend);
    Widgets o(&other);
    o.button("buttonPasteSetup")->click();
    QCOMPARE(MultisigDialog::parseKeys(o.find<QPlainTextEdit>("multisigKeys")->toPlainText()), copied.keys);
    QVERIFY(o.box("multisigRescan")->isChecked());
    QCOMPARE(o.label("multisigResult")->text(), QString("Filled in; it should make rMulti."));
    backend.fail = "These keys make rX, not rMulti";
    o.button("buttonCreateMultisig")->click();
    QVERIFY(waitFor(&other));
    QCOMPARE(o.label("multisigResult")->text(), QString("Not made: These keys make rX, not rMulti"));
    QApplication::clipboard()->setText("nothing");
    o.button("buttonPasteSetup")->click();
    QVERIFY(o.label("multisigResult")->text().startsWith("This is not a multisig setup"));

    checkLooks([&backend]() {
        MultisigDialog* look = new MultisigDialog(style());
        look->setBackend(&backend);
        return look;
    });
}

void WalletPlusTests::multisigScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("multisig", [](const QString& prefix) {
        FakeMultisig backend;
        MultisigDialog dialog(style());
        dialog.setBackend(&backend);
        Widgets(&dialog).find<QPlainTextEdit>("multisigKeys")->setPlainText(KEY_A + "\n" + KEY_B + "\n" + KEY_C);
        Widgets(&dialog).button("buttonCreateMultisig")->click();
        waitFor(&dialog);
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::deviceKeysTest()
{
    BasicTestingSetup setup(CBaseChainParams::REGTEST);
    QCOMPARE(DeviceKeys::accountPath(175), QString("m/44'/175'/0'"));
    std::vector<uint32_t> path;
    QVERIFY(DeviceKeys::parsePath("m/44'/175h/0H/1/5", path));
    QCOMPARE(path, std::vector<uint32_t>({0x8000002c, 0x800000af, 0x80000000, 1, 5}));
    QVERIFY(!DeviceKeys::parsePath("44'/0", path));
    QVERIFY(!DeviceKeys::parsePath("m/x", path));
    QVERIFY(!DeviceKeys::parsePath("m/2147483648", path));

    // Test vector 2 of BIP32: the keys below m/0 of the master key, whatever the version bytes of the xpub
    const QString root = "xpub661MyMwAqRbcFW31YEwpkMuc5THy2PSt5bDMsktWQcFF8syAmRUapSCGu8ED9W6oDMSgv6Zz8idoc4a6mr8BDzTJY47LJhkJ8UB7WEGuduB";
    std::vector<unsigned char> data;
    QVERIFY(DeviceKeys::decodeBase58Check("xpub69H7F5d8KSRgmmdJg2KhpAK8SR3DjMwAdkxj3ZuxV27CprR9LgpeyGmXUbC6wb7ERfvrnKZjXoUmmDznezpbZb7ap6r1D3tgFxHmwMkQTPH", data));
    CExtPubKey m0, child;
    m0.Decode(data.data() + 4);
    QList<DeviceKey> keys;
    QString error;
    QVERIFY(DeviceKeys::derive(root, "m/44'/1'/0'", false, 3, 2, keys, error));
    QCOMPARE(keys.size(), 2);
    QVERIFY(m0.Derive(child, 4));
    QCOMPARE(keys[1].pubkey, QString::fromStdString(HexStr(child.pubkey.begin(), child.pubkey.end())));
    QCOMPARE(keys[1].address, QString::fromStdString(EncodeDestination(child.pubkey.GetID())));
    QCOMPARE(keys[1].path, QString("m/44'/1'/0'/0/4"));
    QVERIFY(!keys[1].fChange);
    QVERIFY(DeviceKeys::derive(root, "m/44'/1'/0'", true, 0, 1, keys, error));
    QCOMPARE(keys.last().path, QString("m/44'/1'/0'/1/0"));
    QVERIFY(keys.last().fChange);
    QVERIFY(!DeviceKeys::derive("xpubnonsense", "m", false, 0, 1, keys, error));
}

void WalletPlusTests::externalSignerTest()
{
    QStringList calls;
    QByteArray answer;
    ExternalSigner signer([&calls, &answer](const QStringList& args, QByteArray& out, QString&) {
        calls << args.join(" ");
        out = answer;
        return true;
    }, "regtest");
    QList<SignerDevice> devices;
    QString error, value;
    answer = R"([{"type": "trezor", "model": "trezor_t", "fingerprint": "d34db33f"}, {"type": "ledger", "error": "Not initialized"}])";
    QVERIFY(signer.enumerate(devices, error));
    QCOMPARE(calls.last(), QString("--chain regtest enumerate"));
    QCOMPARE(devices.size(), 2);
    QCOMPARE(devices[0].model, QString("trezor_t"));
    QCOMPARE(devices[1].model, QString("ledger"));
    QCOMPARE(devices[1].error, QString("Not initialized"));
    answer = R"({"xpub": "xpubABC"})";
    QVERIFY(signer.getxpub("d34db33f", "m/44'/1'/0'", value, error));
    QCOMPARE(calls.last(), QString("--fingerprint d34db33f --chain regtest getxpub m/44'/1'/0'"));
    QCOMPARE(value, QString("xpubABC"));
    answer = R"({"psbt": "cHNidP8signed", "signed": true})";
    QVERIFY(signer.signtx("d34db33f", "cHNidP8", value, error));
    QCOMPARE(calls.last(), QString("--fingerprint d34db33f --chain regtest signtx cHNidP8"));
    QCOMPARE(value, QString("cHNidP8signed"));
    answer = R"({"error": "Device is locked", "code": -13})";
    QVERIFY(!signer.signtx("d34db33f", "cHNidP8", value, error));
    QCOMPARE(error, QString("Device is locked"));
    answer = "Traceback (most recent call last)";
    QVERIFY(!signer.displayaddress("d34db33f", "m/44'/1'/0'/0/0", value, error));
    QVERIFY(error.startsWith("The signer program gave no JSON"));
    QCOMPARE(calls.last(), QString("--fingerprint d34db33f --chain regtest displayaddress --path m/44'/1'/0'/0/0"));

    // A program that isn't there
    QByteArray out;
    QVERIFY(!ExternalSigner::processRunner("/nonexistent/hwi --debug")(QStringList("enumerate"), out, error));
    QVERIFY(error.startsWith("The signer program can't be started"));
    QVERIFY(!ExternalSigner::processRunner("  ")(QStringList("enumerate"), out, error));
}

void WalletPlusTests::hardwareDialogTest()
{
    FakeHardware backend;
    SignerDevice trezor;
    trezor.fingerprint = "d34db33f";
    trezor.model = "trezor_t";
    SignerDevice locked;
    locked.model = "ledger";
    locked.error = "Not initialized";
    backend.list << locked << trezor;
    HardwareWalletDialog dialog(style());
    Widgets w(&dialog);
    QStringList commands;
    dialog.setBackendFactory([&backend, &commands](const QString& command) -> HardwareBackend* {
        commands << command;
        // The dialog owns what it gets: a forwarding copy keeps the fake here
        struct Forward : public HardwareBackend {
            HardwareBackend* to;
            explicit Forward(HardwareBackend* b) : to(b) {}
            bool enumerate(QList<SignerDevice>& d, QString& e) override { return to->enumerate(d, e); }
            bool watch(const SignerDevice& d, int c, int& a, QString& e) override { return to->watch(d, c, a, e); }
            bool display(const SignerDevice& d, QString& a, QString& e) override { return to->display(d, a, e); }
            QStringList knownDevices() override { return to->knownDevices(); }
        };
        return new Forward(&backend);
    });
    w.line("signerCommand")->setText("");
    QVERIFY(!w.button("buttonFindDevices")->isEnabled());
    w.line("signerCommand")->setText("hwi --emulators");
    QVERIFY(w.button("buttonFindDevices")->isEnabled());
    QVERIFY(!w.button("buttonWatchDevice")->isEnabled());
    QCOMPARE(w.label("signerKnown")->text(), QString("This wallet watches no hardware wallet yet."));
    w.button("buttonFindDevices")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(HardwareWalletDialog::savedCommand(), QString("hwi --emulators"));
    QCOMPARE(commands.last(), QString("hwi --emulators"));
    QComboBox* device = w.combo("signerDevice");
    QCOMPARE(device->count(), 2);
    QCOMPARE(device->itemText(0), QString("ledger: Not initialized"));
    QVERIFY(!w.button("buttonWatchDevice")->isEnabled());
    device->setCurrentIndex(1);
    QVERIFY(w.button("buttonWatchDevice")->isEnabled());
    w.find<QSpinBox>("signerKeyCount")->setValue(5);
    w.button("buttonWatchDevice")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls.last(), QString("watch d34db33f 5"));
    QCOMPARE(w.label("signerResult")->text(), QString("Watching 10 more addresses of the device."));
    QCOMPARE(w.label("signerKnown")->text(), QString("This wallet watches the keys of: d34db33f"));
    w.button("buttonDisplayAddress")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("signerResult")->text(), QString("The device shows RdeviceFirst, as this wallet expects."));
    backend.fail = "No such file";
    w.button("buttonFindDevices")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("signerResult")->text(), QString("No devices: No such file"));
    QCOMPARE(device->count(), 0);
    HardwareWalletDialog::saveCommand(QString());

    // The PSBT window signs on the device when a signer is set
    PsbtDialog psbt(style());
    QVERIFY(!Widgets(&psbt).button("buttonSignDevicePsbt")->isVisibleTo(&psbt));
    psbt.setDeviceSigner([](const QString& in, QString& out, QString&) { out = in + "+device"; return true; });
    QVERIFY(Widgets(&psbt).button("buttonSignDevicePsbt")->isVisibleTo(&psbt));

    checkLooks([&backend]() {
        HardwareWalletDialog* look = new HardwareWalletDialog(style());
        look->setBackendFactory([&backend](const QString&) -> HardwareBackend* { return nullptr; });
        return look;
    });
}

void WalletPlusTests::hardwareScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("hardware", [](const QString& prefix) {
        HardwareWalletDialog dialog(style());
        Widgets(&dialog).line("signerCommand")->setText("hwi");
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::eciesTest()
{
    BasicTestingSetup setup(CBaseChainParams::REGTEST);
    // Vectors from Electrum's encrypt_message, written with the cryptography package (scripts/ecies_ref.py of feat/qt-wallet-plus)
    auto keyOf = [](unsigned char byte) {
        const std::vector<unsigned char> secret(32, byte);
        CKey key;
        key.Set(secret.begin(), secret.end(), true);
        return key;
    };
    const CKey recipient = keyOf(0x01), ephemeral = keyOf(0x02), other = keyOf(0x03);
    const CPubKey pub = recipient.GetPubKey();
    QCOMPARE(QString::fromStdString(HexStr(pub.begin(), pub.end())), QString("031b84c5567b126440995d3ed5aaba0565d71e1834604819ff9c17f5e9d5dd078f"));
    const std::string vector = "QklFMQJNS2zRNhAyypvSrrnZAKpNRdnq2ArJQjN0xFGnJU0HZq57VaHSiVbVRKB7euK8/72zwBJtzHlAPw8AVCBSd4smNwKw/vXcxS2as9jm/MLCgQ==";
    std::string encrypted, message;
    QVERIFY(Ecies::encrypt(pub, "Hello, Electrum", encrypted, &ephemeral));
    QCOMPARE(QString::fromStdString(encrypted), QString::fromStdString(vector));
    QString error;
    QVERIFY(Ecies::decrypt(recipient, vector, message, error));
    QCOMPARE(QString::fromStdString(message), QString("Hello, Electrum"));
    // The empty message is one block of padding
    QVERIFY(Ecies::decrypt(recipient, "QklFMQJTH+YGgTRQPScjEzInyGesj6bIPFN+mkTDxb29yx/jN3PHebdJ9VFvE0khqhR75LRYfRGXys0cWDI6J0WHuUAEz99v+DGGTU04uUGdDE1AUw==", message, error));
    QCOMPARE(message, std::string());

    // Random ephemeral keys, long and binary messages, line breaks in the base64
    const std::string longer(1000, 'x');
    QVERIFY(Ecies::encrypt(pub, longer, encrypted));
    QVERIFY(encrypted != vector);
    std::string wrapped = encrypted.substr(0, 40) + "\n" + encrypted.substr(40);
    QVERIFY(Ecies::decrypt(recipient, wrapped, message, error));
    QCOMPARE(message, longer);

    // Another key, a changed byte, other formats
    QVERIFY(!Ecies::decrypt(other, vector, message, error));
    QCOMPARE(error, QString("This message is not for this key, or it was changed"));
    std::string changed = vector;
    changed[60] = changed[60] == 'A' ? 'B' : 'A';
    QVERIFY(!Ecies::decrypt(recipient, changed, message, error));
    QVERIFY(!Ecies::decrypt(recipient, "aGVsbG8=", message, error));
    QCOMPARE(error, QString("This is not an encrypted message"));
    QVERIFY(!Ecies::decrypt(recipient, EncodeBase64(std::string("BIE2") + std::string(33 + 16 + 32, 'a')), message, error));
    QVERIFY(error.contains("BIE1"));
    QVERIFY(!Ecies::encrypt(CPubKey(), "x", encrypted));
}

void WalletPlusTests::eciesDialogTest()
{
    BasicTestingSetup setup(CBaseChainParams::REGTEST);
    FakeEcies backend;
    EciesDialog dialog(style());
    dialog.setBackend(&backend);
    Widgets w(&dialog);
    QVERIFY(!w.button("buttonEncrypt")->isEnabled());
    w.line("encryptTo")->setText("Rmine");
    w.find<QPlainTextEdit>("encryptMessage")->setPlainText("Meet at noon");
    w.button("buttonEncrypt")->click();
    const QString encrypted = w.find<QPlainTextEdit>("encryptOutput")->toPlainText();
    QVERIFY(encrypted.startsWith("QklFMQ"));
    QCOMPARE(QApplication::clipboard()->text(), encrypted);
    QVERIFY(w.label("encryptResult")->text().startsWith("Encrypted to 031b84c5567b1264..."));
    w.line("encryptTo")->setText("Rsomeone");
    w.button("buttonEncrypt")->click();
    QCOMPARE(w.label("encryptResult")->text(), QString("The public key of this address is not known"));
    QVERIFY(w.find<QPlainTextEdit>("encryptOutput")->toPlainText().isEmpty());

    dialog.tabs()->setCurrentIndex(1);
    QVERIFY(!w.button("buttonDecrypt")->isEnabled());
    w.line("decryptAddress")->setText("Rmine");
    w.find<QPlainTextEdit>("decryptInput")->setPlainText(encrypted);
    w.button("buttonDecrypt")->click();
    QCOMPARE(w.find<QPlainTextEdit>("decryptOutput")->toPlainText(), QString("Meet at noon"));
    w.button("buttonShowPublicKey")->click();
    QCOMPARE(QApplication::clipboard()->text(), QString("031b84c5567b126440995d3ed5aaba0565d71e1834604819ff9c17f5e9d5dd078f"));
    w.find<QPlainTextEdit>("decryptInput")->setPlainText("garbage");
    w.button("buttonDecrypt")->click();
    QCOMPARE(w.label("decryptResult")->text(), QString("This is not an encrypted message"));
    QVERIFY(w.find<QPlainTextEdit>("decryptOutput")->toPlainText().isEmpty());

    checkLooks([&backend]() {
        EciesDialog* look = new EciesDialog(style());
        look->setBackend(&backend);
        return look;
    });
    checkLooks([&backend]() {
        EciesDialog* look = new EciesDialog(style());
        look->setBackend(&backend);
        look->tabs()->setCurrentIndex(1);
        return look;
    });
}

void WalletPlusTests::eciesScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    BasicTestingSetup setup(CBaseChainParams::REGTEST);
    screenshots("ecies", [](const QString& prefix) {
        FakeEcies backend;
        EciesDialog dialog(style());
        dialog.setBackend(&backend);
        Widgets(&dialog).line("encryptTo")->setText("Rmine");
        Widgets(&dialog).find<QPlainTextEdit>("encryptMessage")->setPlainText("Meet at noon");
        Widgets(&dialog).button("buttonEncrypt")->click();
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::consolidateCallsTest()
{
    ConsolidateRequest request;
    request.address = " Rminer ";
    request.minCoins = 50;
    request.maxBatches = 3;
    const UniValue all = CoreConsolidateBackend::params(request, true);
    QCOMPARE(QString::fromStdString(all.write()), QString("[\"Rminer\",50,3,0.00000000,null,false,true]"));
    request.maxAmount = 10 * UNIT;
    request.fOtherAddresses = true;
    QCOMPARE(QString::fromStdString(CoreConsolidateBackend::params(request, false).write()), QString("[\"Rminer\",50,3,0.00000000,10.00000000,true,false]"));

    UniValue reply;
    QVERIFY(reply.read("{\"transactions\":[{\"inputs\":500,\"amount\":49.96,\"fee\":0.04},{\"inputs\":3,\"amount\":1,\"fee\":0.001}],\"remaining\":2,\"preview\":true}"));
    const ConsolidateResult r = CoreConsolidateBackend::fromResult(reply);
    QCOMPARE(r.batches.size(), 2);
    QCOMPARE(r.inputs(), 503);
    QCOMPARE(r.fee(), qint64(4100000));
    QCOMPARE(r.batches.at(0).amount, qint64(4996000000));
    QVERIFY(r.batches.at(0).txid.isEmpty());
    QCOMPARE(r.remaining, 2);
    QVERIFY(r.fPreview);
    QVERIFY(reply.read("{\"transactions\":[{\"txid\":\"ab\",\"inputs\":2,\"amount\":1,\"fee\":0.001}],\"remaining\":0}"));
    QVERIFY(!CoreConsolidateBackend::fromResult(reply).fPreview);
    QCOMPARE(CoreConsolidateBackend::fromResult(reply).batches.at(0).txid, QString("ab"));

    // The busiest address: spendable coins only, no assets
    const CoreCaller caller = [](const std::string& method, const UniValue&, UniValue& out, QString&) {
        if (method != "listunspent")
            return false;
        out.read("[{\"address\":\"Ra\",\"spendable\":true},{\"address\":\"Rb\",\"spendable\":true},{\"address\":\"Rb\",\"spendable\":true},"
                 "{\"address\":\"Ra\",\"spendable\":false},{\"address\":\"Ra\",\"spendable\":false},{\"address\":\"Rc\",\"spendable\":true,\"asset_name\":\"GOLD\"},"
                 "{\"address\":\"Rc\",\"spendable\":true,\"asset_name\":\"GOLD\"},{\"address\":\"Rc\",\"spendable\":true,\"asset_name\":\"GOLD\"}]");
        return true;
    };
    CoreConsolidateBackend backend(caller);
    QString address, error;
    int coins = 0;
    QVERIFY(backend.busiestAddress(address, coins, error));
    QCOMPARE(address, QString("Rb"));
    QCOMPARE(coins, 2);
}

void WalletPlusTests::consolidateDialogTest()
{
    FakeConsolidate backend;
    ConsolidateDialog dialog(style());
    dialog.setAmountParser([](const QString& text, qint64& amount) {
        bool fOk = false;
        amount = qint64(text.toDouble(&fOk) * UNIT);
        return fOk;
    });
    dialog.setBackend(&backend);
    QVERIFY(waitFor(&dialog));
    Widgets w(&dialog);
    QCOMPARE(w.line("consolidateAddress")->text(), QString("Rminer"));
    QVERIFY(w.label("consolidateResult")->text().contains("627 coins"));
    QVERIFY(w.button("buttonPreviewConsolidate")->isEnabled());
    QVERIFY(!w.button("buttonConsolidate")->isEnabled());

    w.find<QSpinBox>("consolidateBatches")->setValue(2);
    w.line("consolidateMaxAmount")->setText("abc");
    QVERIFY(!w.button("buttonPreviewConsolidate")->isEnabled());
    QCOMPARE(w.label("consolidateResult")->text(), QString("\"abc\" is not an amount."));
    w.line("consolidateMaxAmount")->setText("0.5");
    QVERIFY(w.label("consolidateResult")->text().isEmpty());
    w.button("buttonPreviewConsolidate")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls, QStringList("Rminer 2 2 50000000 0 1"));
    const QString preview = w.label("consolidatePreview")->text();
    QVERIFY2(preview.startsWith("2 transaction(s) merge 620 coins, fee 0.05 in all."), qPrintable(preview));
    QVERIFY(preview.contains("1. 500 coins, 50 after the fee of 0.04"));
    QVERIFY(preview.contains("7 coins are left to merge afterwards."));
    QVERIFY(w.button("buttonConsolidate")->isEnabled());

    // A change needs another preview
    w.box("consolidateOtherAddresses")->setChecked(true);
    QVERIFY(!w.button("buttonConsolidate")->isEnabled());
    QVERIFY(w.label("consolidatePreview")->text().isEmpty());
    w.button("buttonPreviewConsolidate")->click();
    QVERIFY(waitFor(&dialog));
    answerBox(QMessageBox::Cancel);
    w.button("buttonConsolidate")->click();
    QCOMPARE(backend.calls.size(), 2);
    answerBox(QMessageBox::Yes);
    w.button("buttonConsolidate")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls.last(), QString("Rminer 2 2 50000000 1 0"));
    QCOMPARE(w.label("consolidateResult")->text(), QString("Sent 2 transaction(s)."));
    QVERIFY(w.label("consolidatePreview")->text().contains("c0n1"));
    QVERIFY(!w.button("buttonConsolidate")->isEnabled());

    // Nothing to merge: nothing to send
    backend.batches = 0;
    w.button("buttonPreviewConsolidate")->click();
    QVERIFY(waitFor(&dialog));
    QVERIFY(w.label("consolidatePreview")->text().startsWith("Nothing to merge"));
    QVERIFY(!w.button("buttonConsolidate")->isEnabled());

    backend.fail = "The address is not one this wallet can spend from";
    w.button("buttonPreviewConsolidate")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("consolidateResult")->text(), QString("No preview: The address is not one this wallet can spend from"));

    checkLooks([&backend]() {
        ConsolidateDialog* look = new ConsolidateDialog(style());
        look->setBackend(&backend);
        waitFor(look);
        return look;
    });
}

void WalletPlusTests::consolidateScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("consolidate", [](const QString& prefix) {
        FakeConsolidate backend;
        ConsolidateDialog dialog(style());
        dialog.setBackend(&backend);
        waitFor(&dialog);
        Widgets(&dialog).button("buttonPreviewConsolidate")->click();
        waitFor(&dialog);
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::tagLookupCallsTest()
{
    QStringList methods;
    const CoreCaller caller = [&methods](const std::string& method, const UniValue& params, UniValue& out, QString& error) {
        methods << QString::fromStdString(method + " " + params.write());
        if (method == "listaddressesfortag" || method == "listtagsforaddress")
            return out.read("[\"Rz\",\"Ra\"]");
        if (method == "checkaddresstag") {
            out = UniValue(true);
            return true;
        }
        if (method == "checkaddressrestriction") {
            out = UniValue(1);    // not a bool
            return true;
        }
        error = "Restricted asset database not available";
        return false;
    };
    CoreTagBackend backend(caller);
    QStringList items;
    QString error;
    bool fYes = false;
    QVERIFY(backend.addressesForTag("#KYC", items, error));
    QCOMPARE(items, QStringList({"Ra", "Rz"}));
    QVERIFY(backend.tagsForAddress("Ra", items, error));
    QVERIFY(backend.hasTag("Ra", "#KYC", fYes, error));
    QVERIFY(fYes);
    QVERIFY(!backend.isFrozen("Ra", "$GOLD", fYes, error));
    QVERIFY(error.startsWith("Unexpected answer"));
    QVERIFY(!backend.isGloballyFrozen("$GOLD", fYes, error));
    QCOMPARE(error, QString("Restricted asset database not available"));
    QCOMPARE(methods, QStringList({"listaddressesfortag [\"#KYC\"]", "listtagsforaddress [\"Ra\"]", "checkaddresstag [\"Ra\",\"#KYC\"]",
                                   "checkaddressrestriction [\"Ra\",\"$GOLD\"]", "checkglobalrestriction [\"$GOLD\"]"}));

    QCOMPARE(TagLookupDialog::queryFor("", "", error), TagLookupDialog::None);
    QCOMPARE(TagLookupDialog::queryFor("Ra", "", error), TagLookupDialog::TagsForAddress);
    QCOMPARE(TagLookupDialog::queryFor("", "#KYC", error), TagLookupDialog::AddressesForTag);
    QCOMPARE(TagLookupDialog::queryFor(" ", "$GOLD", error), TagLookupDialog::CheckGlobalFreeze);
    QCOMPARE(TagLookupDialog::queryFor("Ra", "#KYC", error), TagLookupDialog::CheckTag);
    QCOMPARE(TagLookupDialog::queryFor("Ra", "$GOLD", error), TagLookupDialog::CheckFreeze);
    error.clear();
    QCOMPARE(TagLookupDialog::queryFor("Ra", "GOLD", error), TagLookupDialog::None);
    QVERIFY(!error.isEmpty());
}

void WalletPlusTests::tagLookupDialogTest()
{
    FakeTags backend;
    TagLookupDialog dialog(style());
    dialog.setBackend(&backend);
    Widgets w(&dialog);
    QVERIFY(!w.button("buttonTagLookUp")->isEnabled());
    w.line("tagLookupAsset")->setText("#kyc");
    QCOMPARE(w.label("tagLookupHint")->text(), QString("Lists the addresses that have this tag."));
    w.button("buttonTagLookUp")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls.last(), QString("addresses #KYC"));
    QCOMPARE(w.label("tagLookupResult")->text(), QString("2 address(es) have #KYC:"));
    QCOMPARE(w.find<QPlainTextEdit>("tagLookupList")->toPlainText(), QString("Ralice\nRbob"));

    w.line("tagLookupAddress")->setText("Rbob");
    w.line("tagLookupAsset")->setText("$GOLD");
    w.button("buttonTagLookUp")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("tagLookupResult")->text(), QString("$GOLD is frozen at Rbob: it can't be sent from there."));
    QVERIFY(w.find<QPlainTextEdit>("tagLookupList")->isHidden());

    w.line("tagLookupAsset")->setText("#US");
    w.button("buttonTagLookUp")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("tagLookupResult")->text(), QString("Rbob does not have the tag #US."));

    w.line("tagLookupAsset")->clear();
    w.button("buttonTagLookUp")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("tagLookupResult")->text(), QString("Rbob has 2 tag(s):"));

    w.line("tagLookupAddress")->clear();
    w.line("tagLookupAsset")->setText("$GOLD");
    w.button("buttonTagLookUp")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("tagLookupResult")->text(), QString("$GOLD is not frozen for everyone."));

    w.line("tagLookupAsset")->setText("GOLD");
    QVERIFY(!w.button("buttonTagLookUp")->isEnabled());
    QCOMPARE(w.label("tagLookupHint")->text(), QString("A tag starts with # and a restricted asset with $."));

    backend.fail = "Restricted assets are not active";
    w.line("tagLookupAsset")->setText("#KYC");
    w.button("buttonTagLookUp")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("tagLookupResult")->text(), QString("No answer: Restricted assets are not active"));

    checkLooks([&backend]() {
        TagLookupDialog* look = new TagLookupDialog(style());
        look->setBackend(&backend);
        return look;
    });
}

void WalletPlusTests::tagLookupScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("taglookup", [](const QString& prefix) {
        FakeTags backend;
        TagLookupDialog dialog(style());
        dialog.setBackend(&backend);
        Widgets(&dialog).line("tagLookupAsset")->setText("#KYC");
        Widgets(&dialog).button("buttonTagLookUp")->click();
        waitFor(&dialog);
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

void WalletPlusTests::assetIndexOptionTest()
{
    QSettings().clear();
    const bool fBefore = fAssetIndex;
    fAssetIndex = false;
    {
        OptionsModel model;
        const QModelIndex index = model.index(OptionsModel::AssetIndex, 0);
        QCOMPARE(model.data(index, Qt::EditRole).toBool(), false);
        QVERIFY(model.setData(index, true));
        QVERIFY(model.isRestartRequired());
        QVERIFY(QSettings().value("fReindexForAssetIndex").toBool());
        // Back to what the node runs with: no reindex
        QVERIFY(model.setData(index, false));
        QVERIFY(!QSettings().contains("fReindexForAssetIndex"));
        QVERIFY(model.setData(index, true));
    }
    // The next start reindexes once
    gArgs.ForceSetArg("-reindex", "0");
    {
        OptionsModel model;
        QVERIFY(model.data(model.index(OptionsModel::AssetIndex, 0), Qt::EditRole).toBool());
        QVERIFY(!QSettings().contains("fReindexForAssetIndex"));
    }

    OptionsDialog dialog(nullptr, true);
    Widgets w(&dialog);
    QCheckBox* box = w.box("assetIndex");
    QVERIFY(box->text().contains("&"));
    QVERIFY(!box->toolTip().isEmpty());
    QVERIFY(w.label("assetIndexNote")->text().contains("without the index now"));
    QCOMPARE(box->isEnabled(), !fPruneMode);
    fAssetIndex = fBefore;
    QSettings().clear();
}

void WalletPlusTests::uniqueBatchTest()
{
    QList<UniqueTag> tags;
    QString error;
    QVERIFY(UniqueBatchDialog::parseTags("SEAT-1\n\n  SEAT-2  \n", tags, error));
    QCOMPARE(tags.size(), 2);
    QCOMPARE(tags.at(1).tag, QString("SEAT-2"));
    QVERIFY(UniqueBatchDialog::parseTags("A QmA\nB QmB", tags, error));
    QCOMPARE(tags.at(1).ipfs, QString("QmB"));
    QVERIFY(!UniqueBatchDialog::parseTags("A QmA\nB", tags, error));
    QCOMPARE(error, QString("Give a hash for every tag or for none."));
    QVERIFY(!UniqueBatchDialog::parseTags("A\nA", tags, error));
    QCOMPARE(error, QString("A is there twice."));
    QVERIFY(!UniqueBatchDialog::parseTags("A b c", tags, error));

    tags = {{"A", ""}, {"B", ""}};
    QCOMPARE(QString::fromStdString(CoreUniqueBatchBackend::params("ROOT", tags, "").write()), QString("[\"ROOT\",[\"A\",\"B\"],null,\"\"]"));
    tags = {{"A", "QmA"}, {"B", "QmB"}};
    QCOMPARE(QString::fromStdString(CoreUniqueBatchBackend::params("ROOT", tags, " Rto ").write()), QString("[\"ROOT\",[\"A\",\"B\"],[\"QmA\",\"QmB\"],\"Rto\"]"));

    // The names and burn come from the chain's rules
    BasicTestingSetup setup(CBaseChainParams::REGTEST);
    const CoreCaller caller = [](const std::string& method, const UniValue& params, UniValue& out, QString&) {
        return method == "listmyassets" && params.write() == "[\"*\"]" && out.read("{\"GOLD!\":1,\"GOLD/SUB!\":1,\"GOLD\":100,\"#KYC\":1,\"$LIMIT!\":1}");
    };
    CoreUniqueBatchBackend backend(caller);
    QStringList roots;
    QVERIFY(backend.ownedRoots(roots, error));
    QCOMPARE(roots, QStringList({"GOLD", "GOLD/SUB"}));
    QCOMPARE(backend.burnPerAsset(), qint64(GetBurnAmount(AssetType::UNIQUE)));
    QVERIFY(backend.checkTag("GOLD", "SEAT-1").isEmpty());
    QVERIFY(!backend.checkTag("GOLD", "a b").isEmpty());
    QVERIFY(!backend.checkTag("GOLD", "").isEmpty());
}

void WalletPlusTests::uniqueBatchDialogTest()
{
    FakeUniques backend;
    UniqueBatchDialog dialog(style());
    dialog.setBackend(&backend);
    QVERIFY(waitFor(&dialog));
    Widgets w(&dialog);
    QCOMPARE(w.combo("uniqueBatchRoot")->count(), 2);
    QVERIFY(!w.button("buttonIssueUniques")->isEnabled());
    QPlainTextEdit* tags = w.find<QPlainTextEdit>("uniqueBatchTags");
    tags->setPlainText("SEAT-1\nSEAT-2\nSEAT-3");
    QCOMPARE(w.label("uniqueBatchSummary")->text(), QString("3 unique asset(s) of TICKETS, burning 15 (5 each) plus the fee."));
    QVERIFY(w.button("buttonIssueUniques")->isEnabled());
    tags->setPlainText("SEAT-1\nBAD!");
    QCOMPARE(w.label("uniqueBatchSummary")->text(), QString("bad tag BAD!"));
    QVERIFY(!w.button("buttonIssueUniques")->isEnabled());

    tags->setPlainText("SEAT-1 QmA\nSEAT-2 QmB");
    w.combo("uniqueBatchRoot")->setCurrentIndex(1);
    w.line("uniqueBatchAddress")->setText("Rfan");
    answerBox(QMessageBox::Cancel);
    w.button("buttonIssueUniques")->click();
    QVERIFY(backend.calls.isEmpty());
    answerBox(QMessageBox::Yes);
    w.button("buttonIssueUniques")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls, QStringList("TICKETS/VIP SEAT-1=QmA,SEAT-2=QmB Rfan"));
    QCOMPARE(w.label("uniqueBatchResult")->text(), QString("Sent: un1q"));
    QVERIFY(tags->toPlainText().isEmpty());

    backend.fail = "Insufficient funds";
    tags->setPlainText("SEAT-9");
    answerBox(QMessageBox::Yes);
    w.button("buttonIssueUniques")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("uniqueBatchResult")->text(), QString("Not sent: Insufficient funds"));
    QCOMPARE(tags->toPlainText(), QString("SEAT-9"));

    checkLooks([&backend]() {
        UniqueBatchDialog* look = new UniqueBatchDialog(style());
        look->setBackend(&backend);
        waitFor(look);
        return look;
    });
}

void WalletPlusTests::uniqueBatchScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("uniquebatch", [](const QString& prefix) {
        FakeUniques backend;
        UniqueBatchDialog dialog(style());
        dialog.setBackend(&backend);
        waitFor(&dialog);
        Widgets(&dialog).find<QPlainTextEdit>("uniqueBatchTags")->setPlainText("SEAT-1\nSEAT-2\nSEAT-3");
        dialog.show();
        shot(&dialog, prefix + "1");
    });
}

/** "QR test 1: pay-to field", version 2-M (made with segno) */
static const char* const QR_TEST_ROWS[] = {
    "#######.#..####.#.#######",
    "#.....#.##.####.#.#.....#",
    "#.###.#.#....#....#.###.#",
    "#.###.#....#.#.##.#.###.#",
    "#.###.#.#####.#.#.#.###.#",
    "#.....#..#..###.#.#.....#",
    "#######.#.#.#.#.#.#######",
    "...........####.#........",
    "#..#######..#.##.#..#.###",
    "###....##.#.####.#..#.#..",
    "#..##.#..##...####.###.##",
    ".##.#..#.#.##.#..#...###.",
    "#....###.#......###....##",
    "#.#.#..#....####...###.##",
    "####..#.###..###..##.####",
    "#.##.#..#...#...#.#.#####",
    "#.#.####.#####..#########",
    "........####.#.##...###.#",
    "#######.#...##..#.#.#.#.#",
    "#.....#.#..#.####...##.#.",
    "#.###.#.#####.#######..##",
    "#.###.#.##..#.#####...###",
    "#.###.#...###..#....#.###",
    "#.....#..#.##....##..####",
    "#######.##.####.###.#...#",
};
static const char* const QR_TEST_TEXT = "QR test 1: pay-to field";

/** The code drawn as on a page: modules of `scale` pixels and a quiet zone of four modules */
static QImage qrTestImage(int scale, bool fTransparent = false)
{
    const int modules = sizeof(QR_TEST_ROWS) / sizeof(QR_TEST_ROWS[0]);
    QImage image((modules + 8) * scale, (modules + 8) * scale, QImage::Format_ARGB32);
    image.fill(fTransparent ? Qt::transparent : Qt::white);
    QPainter painter(&image);
    for (int y = 0; y < modules; y++) {
        for (int x = 0; x < modules; x++) {
            if (QR_TEST_ROWS[y][x] == '#')
                painter.fillRect((x + 4) * scale, (y + 4) * scale, scale, scale, Qt::black);
        }
    }
    return image;
}

void WalletPlusTests::qrDecodeTest()
{
    QCOMPARE(QrReader::decode(qrTestImage(8)), QStringList() << QR_TEST_TEXT);
    QCOMPARE(QrReader::decode(qrTestImage(3)), QStringList() << QR_TEST_TEXT);
    // Turned, as a phone picture may be, and on a transparent background
    QCOMPARE(QrReader::decode(qrTestImage(6).transformed(QTransform().rotate(90))), QStringList() << QR_TEST_TEXT);
    QCOMPARE(QrReader::decode(qrTestImage(6, true)), QStringList() << QR_TEST_TEXT);
    // Mirrored
    QCOMPARE(QrReader::decode(qrTestImage(6).mirrored(true, false)), QStringList() << QR_TEST_TEXT);
    // Somewhere in a bigger picture, as a screen shows it
    {
        QImage screen(1280, 800, QImage::Format_RGB32);
        screen.fill(QColor("#3050a0"));
        QPainter painter(&screen);
        painter.drawImage(700, 300, qrTestImage(5));
        painter.end();
        QCOMPARE(QrReader::decode(screen), QStringList() << QR_TEST_TEXT);
    }
    // Nothing to find, or no picture at all
    QImage blank(200, 200, QImage::Format_RGB32);
    blank.fill(Qt::white);
    QCOMPARE(QrReader::decode(blank), QStringList());
    QCOMPARE(QrReader::decode(QImage()), QStringList());

    // What the button says
    QStringList given;
    const auto none = [&given](const QString& text) { given << text; return false; };
    QVERIFY(QrReader::use(QImage(), none).contains("can't be read"));
    QVERIFY(QrReader::use(blank, none).contains("No QR code"));
    QVERIFY(QrReader::use(qrTestImage(6), none).contains(QR_TEST_TEXT));
    QCOMPARE(given, QStringList() << QR_TEST_TEXT);
    QCOMPARE(QrReader::use(qrTestImage(6), [](const QString&) { return true; }), QString());

    // The icon has something drawn
    QVERIFY(!QrReader::icon(nullptr).isNull());
}

void WalletPlusTests::qrSendEntryTest()
{
    BasicTestingSetup setup(CBaseChainParams::REGTEST);
    std::unique_ptr<const PlatformStyle> platformStyle(PlatformStyle::instantiate("other"));
    CKey key;
    key.MakeNewKey(true);
    const QString address = QString::fromStdString(EncodeDestination(key.GetPubKey().GetID()));

    SendCoinsEntry entry(platformStyle.get());
    QToolButton* button = entry.findChild<QToolButton*>("qrReadButton");
    QVERIFY(button);
    QCOMPARE(button->accessibleName(), QString("Read a QR code"));
    QVERIFY(button->menu() && button->menu()->actions().size() == 2);
    QVERIFY(entry.findChild<QAction*>("qrFromFile") && entry.findChild<QAction*>("qrFromScreen"));

    // A payment URI fills in the address, the amount and the label
    QVERIFY(entry.useQrText(" raven:" + address + "?amount=1.5&label=Shop\n"));
    QCOMPARE(entry.getValue().address, address);
    QCOMPARE(entry.getValue().amount, CAmount(150000000));
    QCOMPARE(entry.getValue().label, QString("Shop"));
    // An address alone
    entry.clear();
    QVERIFY(entry.useQrText(address));
    QCOMPARE(entry.getValue().address, address);
    // Text of another kind or another network is refused and changes nothing
    QVERIFY(!entry.useQrText("hello"));
    QVERIFY(!entry.useQrText("bitcoin:1BoatSLRHtKNngkdXEeobR76b53LETtpyT"));
    QVERIFY(!entry.useQrText("raven:notanaddress?amount=1"));
    QCOMPARE(entry.getValue().address, address);

    // The asset entry takes the address of either
    SendAssetsEntry assetEntry(platformStyle.get(), QStringList());
    QVERIFY(assetEntry.findChild<QToolButton*>("qrReadButton"));
    QVERIFY(assetEntry.useQrText("raven:" + address + "?amount=2"));
    QCOMPARE(assetEntry.findChild<QLineEdit*>("payTo")->text(), address);
    QVERIFY(!assetEntry.useQrText("hello"));

}

void WalletPlusTests::immatureAssetTest()
{
    AssetRecord record("&GOLD", 5 * COIN, 2, false, "", 0);
    QCOMPARE(AssetTableModel::formatWithImmature(&record), QString("5"));
    record.immature = 250000000;
    record.nMaturesIn = 12;
    QCOMPARE(QString::fromStdString(record.formattedImmature()), QString("2.50"));
    QCOMPARE(AssetTableModel::formatWithImmature(&record), QString("5 + 2.50 immature"));
    record.quantity = 0;
    QCOMPARE(AssetTableModel::formatWithImmature(&record), QString("0 + 2.50 immature"));
}

void WalletPlusTests::psbtTokenControlledTest()
{
    // summary.token_controlled_inputs as decodepsbt of feat/psbt-p2ah writes it: one input authorised, one not
    const UniValue decoded = Json(R"({
        "tx": {"txid": "99", "vin": [{"txid": "11", "vout": 0}, {"txid": "22", "vout": 1}, {"txid": "33", "vout": 2}], "vout": []},
        "inputs": [
          {"utxo": {"amount": 5.0, "scriptPubKey": {"addresses": ["Rtoken1"], "type": "assetauth"}}},
          {"utxo": {"amount": 2.0, "scriptPubKey": {"type": "assetauth"}}},
          {"utxo": {"amount": 1.0, "scriptPubKey": {"addresses": ["Rmine"], "type": "pubkeyhash"}}}
        ],
        "summary": {
          "token_controlled_inputs": [
            {"input": 0, "address": "Rtoken1", "spends": "5.00000000 RVN", "required": 1, "names": ["GOLD!", "SILVER!"], "tokens": ["GOLD!"], "authorised": true},
            {"input": 1, "address": "Rtoken2", "spends": "2.00000000 RVN", "tokens": [], "authorised": false},
            {"input": 7, "address": "Rnowhere", "authorised": true}
          ],
          "warnings": ["Input 1 spends from a token-controlled address whose names are not known here"]
        }
    })");
    const PsbtInfo info = CorePsbtBackend::infoFrom(decoded, Json("{}"));
    QCOMPARE(info.inputs.size(), 3);
    QVERIFY(info.inputs[0].fTokenControlled);
    QCOMPARE(info.inputs[0].nTokensRequired, 1);
    QCOMPARE(info.inputs[0].tokenNames, QStringList() << "GOLD!" << "SILVER!");
    QCOMPARE(info.inputs[0].authorisingTokens, QStringList("GOLD!"));
    QVERIFY(info.inputs[0].fAuthorised);
    QVERIFY(info.inputs[1].fTokenControlled);
    QCOMPARE(info.inputs[1].address, QString("Rtoken2"));
    QCOMPARE(info.inputs[1].nTokensRequired, 0);
    QVERIFY(!info.inputs[1].fAuthorised);
    QVERIFY(!info.inputs[2].fTokenControlled);
    QCOMPARE(info.warnings.size(), 1);
}

namespace {
class FakeTokenOps : public TokenAddressOpBackend
{
public:
    QStringList calls;
    QString fail;
    QMutex mutex;
    bool holdings(QList<TokenAddressHolding>& result, QString& error) override
    {
        result = CoreTokenAddressOpBackend::fromList(Json(R"([
            {"address": "Rtca1", "nrequired": 2, "owner_assets": ["KEYA!", "KEYB!"], "held_by_wallet": ["KEYA!"], "balance": 600, "assets": {"OPS!": 1, "#OPS": 10}},
            {"address": "Rtca2", "nrequired": 1, "owner_assets": ["KEYC!"], "held_by_wallet": ["KEYC!"], "balance": 5, "assets": {}}
        ])"));
        return true;
    }
    bool run(const TokenAddressOp& op, bool fBroadcast, TokenAddressOpResult& result, QString& error) override
    {
        QMutexLocker lock(&mutex);
        calls << QString::fromStdString(CoreTokenAddressOpBackend::params(op, fBroadcast).write());
        error = fail;
        if (fBroadcast)
            result.txid = "op1d";
        else
            result = CoreTokenAddressOpBackend::fromResult(Json(R"({"hex": "0200ab", "prevtxs": [{"txid": "11", "vout": 0}], "required_tokens": ["KEYA!", "KEYB!"], "fee": 0.01, "complete": false})"));
        return fail.isEmpty();
    }
};
} // namespace

void WalletPlusTests::tokenAddressOpCallsTest()
{
    TokenAddressOp op;
    op.address = "Rtca";
    op.op = "reissue";
    op.name = "OPS";
    op.qty = 5 * UNIT;
    op.to = "Rto";
    QCOMPARE(QString::fromStdString(CoreTokenAddressOpBackend::params(op, true).write()),
             QString(R"(["Rtca","reissue",{"asset_name":"OPS","qty":5.00000000,"to_address":"Rto","reissuable":true},{}])"));
    op.fFeeFromWallet = true;
    op.roots["KEYB!"] = QString(64, 'a') + ":1";
    QCOMPARE(QString::fromStdString(CoreTokenAddressOpBackend::params(op, false)[3].write()),
             QString(R"({"fee_from":"wallet","roots":{"KEYB!":{"txid":"%1","vout":1}},"broadcast":false})").arg(QString(64, 'a')));
    TokenAddressOp tag;
    tag.address = "Rtca";
    tag.op = "tag";
    tag.name = "#KYC";
    tag.to = "Rx";
    QCOMPARE(QString::fromStdString(CoreTokenAddressOpBackend::params(tag, true)[2].write()), QString(R"({"tag_name":"#KYC","address":"Rx"})"));
    TokenAddressOp unique;
    unique.op = "issueunique";
    unique.name = "OPS";
    unique.tags = QStringList({"A", "B"});
    unique.to = "Rto";
    QCOMPARE(QString::fromStdString(CoreTokenAddressOpBackend::params(unique, true)[2].write()), QString(R"({"root_name":"OPS","asset_tags":["A","B"],"to_address":"Rto"})"));
    TokenAddressOp all;
    all.op = "freezeall";
    all.name = "$SEC";
    QCOMPARE(QString::fromStdString(CoreTokenAddressOpBackend::params(all, true)[2].write()), QString(R"({"asset_name":"$SEC"})"));
    TokenAddressOp message;
    message.op = "message";
    message.name = "OPS!";
    message.ipfs = "QmHash";
    QCOMPARE(QString::fromStdString(CoreTokenAddressOpBackend::params(message, true)[2].write()), QString(R"({"channel":"OPS!","ipfs_hash":"QmHash"})"));

    // Sent, or prepared in the form that Vaults > Co-sign reads
    const TokenAddressOpResult sent = CoreTokenAddressOpBackend::fromResult(UniValue("abcd"));
    QCOMPARE(sent.txid, QString("abcd"));
    QVERIFY(sent.fComplete && sent.proposal.isEmpty());
    const TokenAddressOpResult prepared = CoreTokenAddressOpBackend::fromResult(Json(R"({"hex": "02ff", "prevtxs": [{"txid": "11"}], "preimages": {"Rtca": "51"}, "required_tokens": ["KEYA!"], "fee": 0.5, "complete": false})"));
    QCOMPARE(prepared.proposal, QString(R"({"hex":"02ff","prevtxs":[{"txid":"11"}]})"));
    QVERIFY(!prepared.fComplete);
    QCOMPARE(prepared.required, QStringList("KEYA!"));
    QCOMPARE(prepared.fee, qint64(50000000));

    // The token an operation uses
    QCOMPARE(TokenAddressOpDialog::tokenFor("reissue", "OPS"), QString("OPS!"));
    QCOMPARE(TokenAddressOpDialog::tokenFor("issue", "OPS/SUB/DEEP"), QString("OPS/SUB!"));
    QCOMPARE(TokenAddressOpDialog::tokenFor("freeze", "$SEC"), QString("SEC!"));
    QCOMPARE(TokenAddressOpDialog::tokenFor("tag", "#KYC"), QString("#KYC"));
    QCOMPARE(TokenAddressOpDialog::tokenFor("issueunique", "OPS"), QString("OPS!"));

    // Token places as Vaults > Co-sign copies them
    QMap<QString, QString> roots;
    QString error;
    const QString place = QString(64, 'b') + ":2";
    QVERIFY(TokenAddressOpDialog::parseRoots("Tokens of this wallet and their places:\nKEYB!  " + place + "\n...\n", roots, error));
    QCOMPARE(roots.value("KEYB!"), place);
    QVERIFY(!TokenAddressOpDialog::parseRoots("KEYB! nowhere", roots, error));
    QVERIFY(error.contains("nowhere"));
}

void WalletPlusTests::tokenAddressOpDialogTest()
{
    FakeTokenOps backend;
    TokenAddressOpDialog dialog(style());
    dialog.setBackend(&backend);
    QVERIFY(waitFor(&dialog));
    Widgets w(&dialog);
    // Only the address that holds something to use
    QCOMPARE(w.combo("tokenOpAddress")->count(), 1);
    QCOMPARE(w.combo("tokenOpAddress")->currentText(), QString("Rtca1"));
    QVERIFY(w.label("tokenOpHolding")->text().contains("Opened by 2 of KEYA!, KEYB!; this wallet holds KEYA!. Held there: #OPS, OPS!."));
    QVERIFY(!w.button("buttonTokenOpSend")->isEnabled());

    w.line("tokenOpName")->setText("OPS");
    w.line("tokenOpQty")->setText("5");
    w.line("tokenOpTo")->setText("Rto");
    QCOMPARE(w.label("tokenOpHint")->text(), QString("Uses OPS!, held at the address; it comes back to it."));
    QVERIFY(w.button("buttonTokenOpSend")->isEnabled());

    // Sent after the question
    answerBox(QMessageBox::Cancel);
    w.button("buttonTokenOpSend")->click();
    QVERIFY(backend.calls.isEmpty());
    answerBox(QMessageBox::Yes);
    w.button("buttonTokenOpSend")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls.size(), 1);
    QVERIFY(backend.calls[0].startsWith(R"(["Rtca1","reissue",{"asset_name":"OPS","qty":5.00000000,"to_address":"Rto")"));
    QCOMPARE(w.label("tokenOpResult")->text(), QString("Sent: op1d"));

    // Prepared for the other holder, with its token place; then shown in Co-sign
    const QString place = QString(64, 'c') + ":0";
    w.find<QPlainTextEdit>("tokenOpRoots")->setPlainText("KEYB! " + place);
    w.button("buttonTokenOpPrepare")->click();
    QVERIFY(waitFor(&dialog));
    QVERIFY(backend.calls[1].contains(QString(R"("roots":{"KEYB!":{"txid":"%1","vout":0}},"broadcast":false)").arg(QString(64, 'c'))));
    QPlainTextEdit* proposal = w.find<QPlainTextEdit>("tokenOpProposal");
    QVERIFY(proposal->isVisible() || !dialog.isVisible());
    QCOMPARE(proposal->toPlainText(), QString(R"({"hex":"0200ab","prevtxs":[{"txid":"11","vout":0}]})"));
    QVERIFY(w.label("tokenOpResult")->text().contains("KEYA!, KEYB! must authorise it"));
    QString cosigned;
    connect(&dialog, &TokenAddressOpDialog::cosignRequested, [&cosigned](const QString& text) { cosigned = text; });
    QVERIFY(w.button("buttonTokenOpCosign")->isEnabled());
    w.button("buttonTokenOpCosign")->click();
    QCOMPARE(cosigned, proposal->toPlainText());

    // The fields follow the operation; refusals before any call
    w.combo("tokenOpOperation")->setCurrentIndex(w.combo("tokenOpOperation")->findData("tag"));
    QVERIFY(!w.line("tokenOpQty")->isVisibleTo(&dialog));
    w.line("tokenOpName")->setText("KYC");
    QCOMPARE(w.label("tokenOpHint")->text(), QString("A tag starts with #."));
    QVERIFY(!w.button("buttonTokenOpSend")->isEnabled());
    w.line("tokenOpName")->setText("#OPS");
    QVERIFY(w.button("buttonTokenOpSend")->isEnabled());
    w.combo("tokenOpOperation")->setCurrentIndex(w.combo("tokenOpOperation")->findData("freezeall"));
    QVERIFY(!w.line("tokenOpTo")->isVisibleTo(&dialog));
    w.line("tokenOpName")->setText("$SEC");
    QCOMPARE(w.label("tokenOpHint")->text(), QString("Uses SEC!, held at the address; it comes back to it."));
    w.find<QPlainTextEdit>("tokenOpRoots")->setPlainText("KEYB! x");
    QVERIFY(!w.button("buttonTokenOpPrepare")->isEnabled());

    backend.fail = "cannot authorize";
    w.find<QPlainTextEdit>("tokenOpRoots")->clear();
    answerBox(QMessageBox::Yes);
    w.button("buttonTokenOpSend")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("tokenOpResult")->text(), QString("Not sent: cannot authorize"));

    checkLooks([&backend]() {
        TokenAddressOpDialog* look = new TokenAddressOpDialog(style());
        look->setBackend(&backend);
        waitFor(look);
        return look;
    });
}

void WalletPlusTests::tokenAddressOpScreenshots()
{
    if (qgetenv("ASSET_SCREENSHOTS").isEmpty())
        QSKIP("ASSET_SCREENSHOTS is not set");
    screenshots("tokenaddressop", [](const QString& prefix) {
        FakeTokenOps backend;
        TokenAddressOpDialog dialog(style());
        dialog.setBackend(&backend);
        waitFor(&dialog);
        Widgets w(&dialog);
        w.line("tokenOpName")->setText("OPS");
        w.line("tokenOpQty")->setText("5");
        w.line("tokenOpTo")->setText("Rto");
        dialog.show();
        shot(&dialog, prefix + "1");
        w.button("buttonTokenOpPrepare")->click();
        waitFor(&dialog);
        shot(&dialog, prefix + "2");
    });
}

void WalletPlusTests::xpubDeriveTest()
{
    BasicTestingSetup setup(CBaseChainParams::MAIN);
    // The addresses of an xpub are those of the private keys at m/0/i and m/1/i under it
    std::vector<unsigned char> seed(32, 7);
    CExtKey master, account, branch, child;
    master.SetSeed(seed.data(), seed.size());
    QVERIFY(master.Derive(account, 0x80000000));
    const QString xpub = QString::fromStdString(CRavenExtPubKey(account.Neuter()).ToString());
    QVERIFY(xpub.startsWith("xpub"));
    CoreWatchOnlyBackend backend(nullptr, CoreCaller());
    QVERIFY(backend.isXpub(xpub));
    QVERIFY(!backend.isXpub(xpub.left(xpub.size() - 1) + (xpub.endsWith('a') ? "b" : "a")));
    QVERIFY(!backend.isXpub(QString::fromStdString(CRavenExtKey(account).ToString())));   // a private key isn't taken
    QVERIFY(!backend.isXpub("RAddressNotAnXpub"));
    for (int chain = 0; chain < 2; chain++) {
        QStringList pubkeys;
        const QStringList addresses = CoreWatchOnlyBackend::deriveAddresses(xpub, chain, 3, 6, &pubkeys);
        QCOMPARE(addresses.size(), 3);
        QCOMPARE(pubkeys.size(), 3);
        QVERIFY(account.Derive(branch, chain));
        for (int i = 3; i < 6; i++) {
            QVERIFY(branch.Derive(child, i));
            QCOMPARE(addresses[i - 3], QString::fromStdString(EncodeDestination(child.key.GetPubKey().GetID())));
            QCOMPARE(pubkeys[i - 3], QString::fromStdString(HexStr(child.key.GetPubKey())));
        }
    }
    QVERIFY(CoreWatchOnlyBackend::deriveAddresses("xpubnonsense", 0, 0, 5).isEmpty());

    // importmulti: watch-only with the key; change without a label
    const UniValue requests = CoreWatchOnlyBackend::importRequests(QStringList({"Ra", "Rb"}), QStringList({"02aa", "02bb"}), false, "Cold");
    QCOMPARE(QString::fromStdString(requests[1].write()),
             QString(R"({"scriptPubKey":{"address":"Rb"},"pubkeys":["02bb"],"timestamp":0,"watchonly":true,"label":"Cold"})"));
    const UniValue change = CoreWatchOnlyBackend::importRequests(QStringList("Rc"), QStringList("02cc"), true, "Cold");
    QCOMPARE(QString::fromStdString(change[0].write()), QString(R"({"scriptPubKey":{"address":"Rc"},"pubkeys":["02cc"],"timestamp":0,"watchonly":true,"internal":true})"));

    // Kept per wallet; a label may hold the separator
    XpubWatch w;
    w.xpub = xpub;
    w.label = "a|b";
    w.gap = 7;
    w.receive = 30;
    w.change = 9;
    w.usedReceive = 23;
    w.usedChange = 2;
    XpubWatch back;
    QVERIFY(XpubWatch::fromSetting(w.toSetting(), back));
    QCOMPARE(back.toSetting(), w.toSetting());
    QCOMPARE(back.label, QString("a|b"));
    QVERIFY(!XpubWatch::fromSetting("xpub|1", back));
    QVERIFY(GUIUtil::walletSettingsGroup("") != GUIUtil::walletSettingsGroup("cold.dat"));
    QVERIFY(!GUIUtil::walletSettingsGroup("a/b").contains("a/b"));
}

void WalletPlusTests::xpubWatchDialogTest()
{
    QSettings().remove("wallets");
    FakeWatch backend;
    WatchOnlyDialog dialog(style());
    dialog.setBackend(&backend);
    dialog.setSettingsGroup(GUIUtil::walletSettingsGroup("cold.dat"));
    Widgets w(&dialog);
    QVERIFY(!w.button("buttonExtendXpubs")->isEnabled());
    w.line("watchInput")->setText("xpubCOLD");
    w.line("watchLabel")->setText("Cold");
    w.find<QSpinBox>("watchGap")->setValue(5);
    QVERIFY(w.find<QSpinBox>("watchGap")->isEnabled());
    w.button("buttonImportWatch")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls, QStringList("xpub xpubCOLD Cold gap 5 from 0/0 1"));
    QCOMPARE(w.label("watchResult")->text(), QString("Watching 13 more address(es); past payments are counted."));
    QCOMPARE(dialog.savedXpubs().size(), 1);
    QCOMPARE(dialog.savedXpubs()[0].receive, 8);
    QVERIFY(w.label("watchXpubs")->text().contains("(Cold): 8 receiving addresses (3 used) and 5 change addresses (0 used), gap 5"));

    // More used later: checking follows further; then nothing new
    backend.usedReceive = 6;
    QVERIFY(w.button("buttonExtendXpubs")->isEnabled());
    w.button("buttonExtendXpubs")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(backend.calls.last(), QString("xpub xpubCOLD Cold gap 5 from 8/5 1"));
    QCOMPARE(dialog.savedXpubs()[0].receive, 11);
    w.button("buttonExtendXpubs")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("watchResult")->text(), QString("No new addresses: the last ones followed are unused."));

    // Another wallet keeps its own
    WatchOnlyDialog other(style());
    other.setBackend(&backend);
    other.setSettingsGroup(GUIUtil::walletSettingsGroup("hot.dat"));
    QVERIFY(other.savedXpubs().isEmpty());

    backend.fail = "Rescan aborted";
    w.line("watchInput")->setText("xpubOTHER");
    w.button("buttonImportWatch")->click();
    QVERIFY(waitFor(&dialog));
    QCOMPARE(w.label("watchResult")->text(), QString("Not imported: Rescan aborted"));
    QCOMPARE(dialog.savedXpubs().size(), 1);
    QSettings().remove("wallets");
}

namespace {
class FakeWalletManager : public WalletManagerBackend
{
public:
    QStringList files = {"wallet.dat", "cold.dat", "savings.dat"};
    QStringList open = {"wallet.dat"};
    QStringList startup;
    bool fromConfig = false;
    int restarts = 0;
    QStringList walletFiles() override { return files; }
    QStringList openWallets() override { return open; }
    QStringList startupWallets() override { return startup; }
    void setStartupWallets(const QStringList& wallets) override { startup = wallets; }
    bool walletsFromConfig() override { return fromConfig; }
    void restart() override { restarts++; }
};
} // namespace

void WalletPlusTests::walletManagerTest()
{
    QCOMPARE(WalletManagerDialog::checkName("cold", QStringList("cold.dat")), QString("There is a wallet called cold already."));
    QVERIFY(!WalletManagerDialog::checkName("../x", QStringList()).isEmpty());
    QVERIFY(!WalletManagerDialog::checkName("a b", QStringList()).isEmpty());
    QVERIFY(WalletManagerDialog::checkName("trading-2", QStringList()).isEmpty());
    QCOMPARE(CoreWalletManagerBackend::restartArguments(QStringList({"raven-qt", "-regtest", "-wallet=a.dat", "--wallet=b", "-server"})),
             QStringList({"-regtest", "-server"}));

    FakeWalletManager backend;
    WalletManagerDialog dialog(&backend, "wallet.dat");
    Widgets w(&dialog);
    QListWidget* list = w.find<QListWidget>("walletManagerList");
    QCOMPARE(list->count(), 3);
    QCOMPARE(dialog.chosenWallets(), QStringList("wallet.dat"));
    QCOMPARE(w.label("walletManagerStatus")->text(), QString("These are the wallets open now."));
    // Open: tick another
    list->item(1)->setCheckState(Qt::Checked);
    QCOMPARE(w.label("walletManagerStatus")->text(), QString("At the restart: wallet.dat, cold.dat."));
    // Create
    w.line("walletManagerName")->setText("savings");
    QVERIFY(!w.button("buttonCreateWallet")->isEnabled());
    w.line("walletManagerName")->setText("trading");
    w.button("buttonCreateWallet")->click();
    QCOMPARE(dialog.chosenWallets(), QStringList({"wallet.dat", "cold.dat", "trading.dat"}));
    QCOMPARE(backend.startup, dialog.chosenWallets());
    QVERIFY(list->item(3)->text().contains("new, made at the restart"));
    // Close the current one
    dialog.setFocusOn(WalletManagerDialog::FocusClose);
    QCOMPARE(dialog.chosenWallets(), QStringList({"cold.dat", "trading.dat"}));
    answerBox(QMessageBox::Cancel);
    w.button("buttonApplyWallets")->click();
    QCOMPARE(backend.restarts, 0);
    answerBox(QMessageBox::Yes);
    w.button("buttonApplyWallets")->click();
    QCOMPARE(backend.restarts, 1);
    QCOMPARE(backend.startup, QStringList({"cold.dat", "trading.dat"}));

    // The last open wallet isn't unticked by Close; -wallet in the configuration wins
    FakeWalletManager config;
    config.fromConfig = true;
    WalletManagerDialog locked(&config, "wallet.dat");
    locked.setFocusOn(WalletManagerDialog::FocusClose);
    QCOMPARE(locked.chosenWallets(), QStringList("wallet.dat"));
    QVERIFY(!Widgets(&locked).button("buttonApplyWallets")->isEnabled());
    QVERIFY(Widgets(&locked).label("walletManagerStatus")->text().contains("configuration file"));

    checkLooks([]() {
        static FakeWalletManager looks;
        return new WalletManagerDialog(&looks, "wallet.dat");
    });
}

// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "masternodestests.h"

#include "evo/providertx.h"
#include "evo/specialtx.h"
#include "init.h"
#include "validation.h"
#include "netbase.h"
#include "qt/masternodespage.h"
#include "qt/platformstyle.h"
#include "qt/transactionrecord.h"
#include "qt/transactiontablemodel.h"
#include "test/test_raven.h"
#include "wallet/wallet.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>

namespace {
/** Answers the page's RPCs from a table: key "method" or "method subcommand". */
class FakeMasternodesBackend : public MasternodesBackend
{
public:
    std::map<std::string, UniValue> answers;
    std::map<std::string, std::string> errors;
    std::vector<std::string> calls; // "method <params as JSON>"

    bool call(const std::string& strMethod, const UniValue& params, UniValue& result, std::string& strError) override
    {
        calls.push_back(strMethod + " " + params.write());
        std::string key = strMethod;
        if (params.size() > 0 && params[0].isStr()) key += " " + params[0].get_str();
        if (errors.count(key)) {
            strError = errors[key];
            return false;
        }
        if (answers.count(key)) {
            result = answers[key];
            return true;
        }
        if (answers.count(strMethod)) {
            result = answers[strMethod];
            return true;
        }
        result = UniValue(UniValue::VNULL);
        return true;
    }
    int count(const std::string& prefix) const
    {
        int n = 0;
        for (const auto& c : calls) n += c.compare(0, prefix.size(), prefix) == 0;
        return n;
    }
    std::string last(const std::string& prefix) const
    {
        for (auto it = calls.rbegin(); it != calls.rend(); ++it)
            if (it->compare(0, prefix.size(), prefix) == 0) return *it;
        return std::string();
    }
};

UniValue parse(const std::string& json)
{
    UniValue v;
    v.read(json);
    return v;
}

const std::string HASH_A = "aa00000000000000000000000000000000000000000000000000000000000001";
const std::string HASH_B = "bb00000000000000000000000000000000000000000000000000000000000002";
const std::string HASH_C = "cc00000000000000000000000000000000000000000000000000000000000003";

std::string entry(const std::string& hash, const std::string& service, int dropped, int revoked)
{
    return "{\"proTxHash\":\"" + hash + "\",\"collateralHash\":\"" + hash + "\",\"collateralIndex\":0,\"operatorReward\":5.25,"
           "\"state\":{\"registeredHeight\":110,\"lastServiceHeight\":110,\"revokedHeight\":" + std::to_string(revoked) +
           ",\"revocationReason\":0,\"droppedHeight\":" + std::to_string(dropped) + ",\"missedPeriods\":0,"
           "\"ownerAddress\":\"mOwner\",\"votingAddress\":\"mOwner\",\"pubKeyOperator\":\"8f00\",\"service\":\"" + service +
           "\",\"payoutAddress\":\"mPayout\"},\"validForSigning\":true}";
}

struct Page {
    std::unique_ptr<const PlatformStyle> style;
    std::unique_ptr<MasternodesPage> page;
    FakeMasternodesBackend backend;
    std::vector<QString> questions;
    bool answer = true;

    Page() : style(PlatformStyle::instantiate("other"))
    {
        page.reset(new MasternodesPage(style.get()));
        backend.answers["masternode status"] = parse("{\"state\":\"NOT_CONFIGURED\",\"status\":\"This node has no -masternodeblsprivkey\"}");
        backend.answers["getbestchainlock"] = parse("{\"height\":-1,\"chainlocks_enabled\":true}");
        backend.answers["getblockchaininfo"] = parse("{\"bip9_softforks\":{\"native_masternodes\":{\"status\":\"active\"}}}");
        backend.answers["protx list"] = parse("[]");
        page->setBackend(&backend);
        page->setConfirm([this](const QString& q) { questions.push_back(q); return answer; });
    }
    template <typename T> T* get(const char* name)
    {
        T* w = page->findChild<T*>(name);
        if (!w) qFatal("no widget %s", name);
        return w;
    }
    QString text(const char* label) { return get<QLabel>(label)->text(); }
    void click(const char* button) { get<QPushButton>(button)->click(); }
};
} // namespace

void MasternodesTests::statusStatesTest()
{
    Page p;
    for (const char* state : {"NOT_CONFIGURED", "WAITING_FOR_PROTX", "READY", "DROPPED", "REVOKED"}) {
        std::string json = std::string("{\"state\":\"") + state + "\",\"status\":\"core text\"";
        if (std::string(state) != "NOT_CONFIGURED" && std::string(state) != "WAITING_FOR_PROTX")
            json += ",\"proTxHash\":\"" + HASH_A + "\",\"service\":\"127.0.0.1:18444\"";
        json += "}";
        p.backend.answers["masternode status"] = parse(json);
        p.page->refresh();
        QCOMPARE(p.text("labelNodeState"), QString(state));
        QVERIFY(!MasternodesPage::stateText(state).isEmpty());
        QVERIFY2(p.text("labelNodeStatus").startsWith(MasternodesPage::stateText(state)), qPrintable(p.text("labelNodeStatus")));
        if (json.find("proTxHash") != std::string::npos)
            QVERIFY(p.text("labelNodeStatus").contains(QString::fromStdString(HASH_A)));
    }
    QVERIFY(MasternodesPage::stateText("NOT_CONFIGURED").contains("-masternodeblsprivkey"));
    QVERIFY(MasternodesPage::stateText("DROPPED").contains("update_service"));
    // a state this version does not know: core's own text
    p.backend.answers["masternode status"] = parse("{\"state\":\"POSE_BANNED\",\"status\":\"core says so\"}");
    p.page->refresh();
    QCOMPARE(p.text("labelNodeStatus"), QString("core says so"));
    QVERIFY(p.text("labelDeployment").contains("active"));
}

void MasternodesTests::chainLockTest()
{
    Page p;
    p.page->refresh();
    QVERIFY(p.text("labelChainLock").contains("No ChainLock yet"));

    p.backend.answers["getbestchainlock"] = parse("{\"height\":120,\"blockhash\":\"" + HASH_B + "\",\"basehash\":\"" + HASH_C +
                                                  "\",\"signers\":3,\"setsize\":4,\"known_block\":true,\"enforced\":true,\"chainlocks_enabled\":true}");
    p.page->refresh();
    const QString text = p.text("labelChainLock");
    QVERIFY2(text.contains("height 120") && text.contains("3 of 4") && text.contains("enforced") && !text.contains("not enforced"), qPrintable(text));
    QVERIFY(text.contains(QString::fromStdString(HASH_B).left(16)));

    UniValue lock = parse("{\"height\":120,\"blockhash\":\"" + HASH_B + "\",\"signers\":3,\"setsize\":4,\"enforced\":false,\"chainlocks_enabled\":false,"
                          "\"suspended\":{\"height\":120,\"time\":1}}");
    const QString off = MasternodesPage::chainLockText(lock);
    QVERIFY2(off.contains("not enforced") && off.contains("-chainlocks=0") && off.contains("suspended"), qPrintable(off));

    p.backend.errors["getbestchainlock"] = "Method not found";
    p.page->refresh();
    QCOMPARE(p.text("labelChainLock"), QString("Method not found"));
}

void MasternodesTests::listTest()
{
    Page p;
    p.backend.answers["protx list"] = parse("[" + entry(HASH_A, "1.2.3.4:8767", -1, -1) + "," + entry(HASH_B, "1.2.3.5:8767", 130, -1) + "," +
                                            entry(HASH_C, "1.2.3.6:8767", -1, 140) + "]");
    p.page->refresh();
    QCOMPARE(p.backend.last("protx"), std::string("protx [\"list\",true]"));
    QTableWidget* table = p.get<QTableWidget>("tableMasternodes");
    QCOMPARE(table->rowCount(), 3);
    QCOMPARE(table->item(0, 0)->text(), QString::fromStdString(HASH_A));
    QCOMPARE(table->item(0, 1)->text(), QString("1.2.3.4:8767"));
    QCOMPARE(table->item(0, 2)->text(), QString("READY"));
    QCOMPARE(table->item(1, 2)->text(), QString("DROPPED"));
    QCOMPARE(table->item(2, 2)->text(), QString("REVOKED"));
    QCOMPARE(table->item(0, 3)->text(), QString("110"));
    QCOMPARE(table->item(0, 4)->text(), QString("mPayout"));
    QCOMPARE(table->item(0, 5)->text(), QString("5.25 %"));
    QCOMPARE(p.get<QComboBox>("comboUpdateMn")->count(), 3);
    QCOMPARE(p.get<QComboBox>("comboRevokeMn")->count(), 3);
    // Nothing chosen yet: the first masternode is shown, not an empty box
    QCOMPARE(p.get<QComboBox>("comboUpdateMn")->currentText(), QString::fromStdString(HASH_A));
    QCOMPARE(p.get<QComboBox>("comboRevokeMn")->currentText(), QString::fromStdString(HASH_A));
    // What was typed or chosen stays over a refresh
    p.get<QComboBox>("comboUpdateMn")->setEditText(QString::fromStdString(HASH_C));
    p.page->refresh();
    QCOMPARE(p.get<QComboBox>("comboUpdateMn")->currentText(), QString::fromStdString(HASH_C));
    QCOMPARE(p.get<QComboBox>("comboRevokeMn")->currentText(), QString::fromStdString(HASH_A));

    table->selectRow(1);
    QCOMPARE(p.get<QComboBox>("comboUpdateMn")->currentText(), QString::fromStdString(HASH_B));
    QCOMPARE(p.get<QComboBox>("comboRevokeMn")->currentText(), QString::fromStdString(HASH_B));
    QCOMPARE(p.get<QLineEdit>("editUpdateService")->text(), QString("1.2.3.5:8767"));
}

void MasternodesTests::registerTest()
{
    Page p;
    p.backend.answers["getnewaddress"] = UniValue("mNewAddress");
    p.backend.answers["protx register_fund"] = UniValue(HASH_A);
    p.get<QLineEdit>("editService")->setText("1.2.3.4:8767");
    p.get<QLineEdit>("editOperatorPub")->setText("8fpub");
    p.get<QLineEdit>("editOperatorPoP")->setText("a1pop");
    p.get<QLineEdit>("editOwner")->setText("mOwner");
    p.get<QDoubleSpinBox>("spinReward")->setValue(5);
    p.click("buttonRegister");
    // collateral and payout were empty: new addresses; the owner was given
    QCOMPARE(p.backend.count("getnewaddress"), 2);
    QCOMPARE(p.backend.last("protx [\"register_fund\""),
             std::string("protx [\"register_fund\",\"mNewAddress\",\"1.2.3.4:8767\",\"mOwner\",\"8fpub\",\"a1pop\",\"\",5,\"mNewAddress\"]"));
    QCOMPARE((int)p.questions.size(), 1);
    QVERIFY(p.questions[0].contains("1.2.3.4:8767"));
    QVERIFY(p.text("labelResult").contains(QString::fromStdString(HASH_A)));
    // the list is read again after sending
    QCOMPARE(p.backend.last("protx [\"list\""), std::string("protx [\"list\",true]"));

    // cancelled: nothing sent
    p.answer = false;
    const int before = p.backend.count("protx [\"register_fund\"");
    p.click("buttonRegister");
    QCOMPARE(p.backend.count("protx [\"register_fund\""), before);
    QVERIFY(p.text("labelResult").contains("Cancelled"));
}

void MasternodesTests::registerValidationTest()
{
    Page p;
    p.get<QLineEdit>("editOperatorPub")->setText("8fpub");
    p.get<QLineEdit>("editOperatorPoP")->setText("a1pop");
    p.click("buttonRegister");
    QCOMPARE(p.backend.count("protx [\"register_fund\""), 0);
    QCOMPARE(p.backend.count("getnewaddress"), 0);
    QVERIFY(p.text("labelResult").startsWith("Error:"));
    QVERIFY(p.questions.empty());
}

void MasternodesTests::generateKeyTest()
{
    Page p;
    p.backend.answers["bls generate"] = parse("{\"secret\":\"5ecret\",\"public\":\"8fpub\",\"pop\":\"a1pop\"}");
    p.click("buttonGenerateKey");
    QCOMPARE(p.backend.last("bls"), std::string("bls [\"generate\"]"));
    QCOMPARE(p.get<QLineEdit>("editOperatorPub")->text(), QString("8fpub"));
    QCOMPARE(p.get<QLineEdit>("editOperatorPoP")->text(), QString("a1pop"));
    QCOMPARE(p.get<QLineEdit>("editOperatorSecret")->text(), QString("5ecret"));
    QVERIFY(p.get<QLineEdit>("editOperatorSecret")->isReadOnly());
    QVERIFY(p.text("labelResult").contains("-masternodeblsprivkey"));
}

void MasternodesTests::updateServiceTest()
{
    Page p;
    p.backend.answers["protx update_service"] = UniValue(HASH_C);
    p.get<QComboBox>("comboUpdateMn")->setEditText(QString::fromStdString(HASH_A));
    p.get<QLineEdit>("editUpdateService")->setText("5.6.7.8:8767");
    p.get<QLineEdit>("editUpdateKey")->setText("5ecret");
    p.click("buttonUpdateService");
    QCOMPARE(p.backend.last("protx [\"update_service\""), std::string("protx [\"update_service\",\"" + HASH_A + "\",\"5.6.7.8:8767\",\"5ecret\"]"));
    QVERIFY(p.get<QLineEdit>("editUpdateKey")->text().isEmpty());
    QCOMPARE(p.get<QLineEdit>("editUpdateKey")->echoMode(), QLineEdit::Password);
    QVERIFY(p.text("labelResult").contains(QString::fromStdString(HASH_C)));

    // with the operator payout address
    p.get<QComboBox>("comboUpdateMn")->setEditText(QString::fromStdString(HASH_A));
    p.get<QLineEdit>("editUpdateKey")->setText("5ecret");
    p.get<QLineEdit>("editUpdatePayout")->setText("mOperator");
    p.click("buttonUpdateService");
    QCOMPARE(p.backend.last("protx [\"update_service\""), std::string("protx [\"update_service\",\"" + HASH_A + "\",\"5.6.7.8:8767\",\"5ecret\",\"mOperator\"]"));

    // no key: refused before any call
    const int before = p.backend.count("protx [\"update_service\"");
    p.click("buttonUpdateService");
    QCOMPARE(p.backend.count("protx [\"update_service\""), before);
}

void MasternodesTests::revokeTest()
{
    Page p;
    p.backend.answers["protx revoke"] = UniValue(HASH_B);
    p.get<QComboBox>("comboRevokeMn")->setEditText(QString::fromStdString(HASH_A));
    p.get<QLineEdit>("editRevokeKey")->setText("5ecret");
    p.get<QComboBox>("comboReason")->setCurrentIndex(2);
    p.click("buttonRevoke");
    QCOMPARE(p.backend.last("protx [\"revoke\""), std::string("protx [\"revoke\",\"" + HASH_A + "\",\"5ecret\",2]"));
    QVERIFY(p.questions.back().contains("Revoke"));
    QVERIFY(p.get<QLineEdit>("editRevokeKey")->text().isEmpty());
}

void MasternodesTests::errorTest()
{
    Page p;
    p.backend.errors["protx revoke"] = "operatorKey is not the masternode's operator key";
    p.get<QComboBox>("comboRevokeMn")->setEditText(QString::fromStdString(HASH_A));
    p.get<QLineEdit>("editRevokeKey")->setText("wrong");
    QString shown;
    QObject::connect(p.page.get(), &MasternodesPage::message, [&shown](const QString&, const QString& msg, unsigned int) { shown = msg; });
    p.click("buttonRevoke");
    QCOMPARE(p.text("labelResult"), QString("Error: operatorKey is not the masternode's operator key"));
    QCOMPARE(shown, QString("operatorKey is not the masternode's operator key"));
    // the key stays for another try
    QCOMPARE(p.get<QLineEdit>("editRevokeKey")->text(), QString("wrong"));

    // the list can't be read
    p.backend.errors["protx list"] = "Method not found";
    p.page->refresh();
    QCOMPARE(p.get<QTableWidget>("tableMasternodes")->rowCount(), 0);
    QVERIFY(p.text("labelResult").contains("Method not found"));
}

void MasternodesTests::helpTextTest()
{
    const QString help = MasternodesPage::optionsHelpText();
    QVERIFY(help.contains("-masternodeblsprivkey"));
    QVERIFY(help.contains("-chainlocks"));
    Page p;
    QCOMPARE(p.text("labelOptionsHelp"), help);
    // the Help > Command-line options window shows core's text for both options
    const std::string usage = HelpMessage(HMM_RAVEN_QT);
    QVERIFY(usage.find("-masternodeblsprivkey=<hex>") != std::string::npos);
    QVERIFY(usage.find("-chainlocks=<0|1>") != std::string::npos);
}

void MasternodesTests::lockMarkerTest()
{
    TransactionStatus status;
    QVERIFY(!status.chainLocked);
    QVERIFY(TransactionTableModel::chainLockMarker(status).isEmpty());
    status.chainLocked = true;
    QCOMPARE(TransactionTableModel::chainLockMarker(status), QString("locked"));
}

namespace {
int wtxPayloadIndex(const CMutableTransaction& tx)
{
    for (unsigned int i = 0; i < tx.vout.size(); i++)
        if (tx.vout[i].nValue == 0 && tx.vout[i].scriptPubKey.size() > 0 && tx.vout[i].scriptPubKey[0] == OP_RETURN) return i;
    return -1;
}
void AddToTestWallet(CWallet& wallet, const CMutableTransaction& tx)
{
    CWalletTx wtx(&wallet, MakeTransactionRef(tx));
    wallet.mapWallet.insert(std::make_pair(wtx.GetHash(), wtx));
    wallet.mapWallet.at(wtx.GetHash()).BindWallet(&wallet);
}
} // namespace

void MasternodesTests::historyRowTest()
{
    // A masternode transaction is one row: its type, the masternode, and the fee as the amount (not "Sent to" nobody)
    TestingSetup setup(CBaseChainParams::REGTEST);
    CWallet wallet;
    LOCK2(cs_main, wallet.cs_wallet);
    CKey key;
    key.MakeNewKey(true);
    wallet.AddKeyPubKey(key, key.GetPubKey());
    const CScript mine = GetScriptForDestination(key.GetPubKey().GetID());

    CMutableTransaction funding;
    funding.vout.push_back(CTxOut(2000 * COIN, mine));
    funding.vout.push_back(CTxOut(10 * COIN, mine));
    funding.vout.push_back(CTxOut(10 * COIN, mine));
    funding.vout.push_back(CTxOut(10 * COIN, mine));
    AddToTestWallet(wallet, funding);

    const CService service = LookupNumeric("127.0.0.1", 30002);
    const uint256 proTxHash = uint256S("1234567890abcdef1234567890abcdef1234567890abcdef1234567890abcdef");
    struct Case { uint16_t nType; TransactionRecord::Type expected; std::string address; };
    const std::vector<Case> cases = {
        {TRANSACTION_PROVIDER_REGISTER, TransactionRecord::ProRegTx, service.ToString()},
        {TRANSACTION_PROVIDER_UPDATE_SERVICE, TransactionRecord::ProUpServTx, service.ToString()},
        {TRANSACTION_PROVIDER_UPDATE_REGISTRAR, TransactionRecord::ProUpRegTx, "1234567890abcdef"},
        {TRANSACTION_PROVIDER_UPDATE_REVOKE, TransactionRecord::ProUpRevTx, "1234567890abcdef"},
    };
    for (unsigned int n = 0; n < cases.size(); n++) {
        CMutableTransaction tx;
        tx.nVersion = MakeSpecialTxVersion(cases[n].nType);
        tx.vin.push_back(CTxIn(COutPoint(funding.GetHash(), n)));
        if (cases[n].nType == TRANSACTION_PROVIDER_REGISTER) {
            tx.vout.push_back(CTxOut(1000 * COIN, mine)); // the collateral, back to this wallet
            tx.vout.push_back(CTxOut(999 * COIN, mine));  // change
            CProRegTx payload;
            payload.collateralOutpoint = COutPoint(uint256(), 0);
            payload.addr = service;
            payload.scriptPayout = mine;
            SetTxPayload(tx, payload);
        } else {
            tx.vout.push_back(CTxOut(9 * COIN, mine)); // change
            if (cases[n].nType == TRANSACTION_PROVIDER_UPDATE_SERVICE) {
                CProUpServTx payload;
                payload.proTxHash = proTxHash;
                payload.addr = service;
                SetTxPayload(tx, payload);
            } else if (cases[n].nType == TRANSACTION_PROVIDER_UPDATE_REGISTRAR) {
                CProUpRegTx payload;
                payload.proTxHash = proTxHash;
                SetTxPayload(tx, payload);
            } else {
                CProUpRevTx payload;
                payload.proTxHash = proTxHash;
                SetTxPayload(tx, payload);
            }
        }
        QList<TransactionRecord> records = TransactionRecord::decomposeTransaction(&wallet, CWalletTx(&wallet, MakeTransactionRef(tx)));
        QCOMPARE(records.size(), 1);
        QCOMPARE((int)records[0].type, (int)cases[n].expected);
        QVERIFY(records[0].isProviderTx());
        QCOMPARE(records[0].address, cases[n].address);
        QCOMPARE((qint64)(records[0].credit + records[0].debit), (qint64)-COIN); // only the fee
        QCOMPARE(wtxPayloadIndex(tx), records[0].idx);
    }

    // An ordinary payment is not one of them
    CMutableTransaction plain;
    plain.vin.push_back(CTxIn(COutPoint(funding.GetHash(), 3)));
    plain.vout.push_back(CTxOut(9 * COIN, GetScriptForDestination(CKeyID())));
    QList<TransactionRecord> records = TransactionRecord::decomposeTransaction(&wallet, CWalletTx(&wallet, MakeTransactionRef(plain)));
    QCOMPARE(records.size(), 1);
    QCOMPARE((int)records[0].type, (int)TransactionRecord::SendToAddress);
    QVERIFY(!records[0].isProviderTx());
}

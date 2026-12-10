// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "masternodespage.h"

#include "platformstyle.h"
#include "walletmodel.h"

#include "ui_interface.h"

#include "rpc/protocol.h"
#include "rpc/server.h"
#include "wallet/wallet.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QShowEvent>
#include <QTableWidget>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

bool CoreMasternodesBackend::call(const std::string& strMethod, const UniValue& params, UniValue& result, std::string& strError)
{
    JSONRPCRequest req;
    req.strMethod = strMethod;
    req.params = params;
    req.fHelp = false;
    if (walletModel && walletModel->getWallet()) {
        QByteArray encodedName = QUrl::toPercentEncoding(QString::fromStdString(walletModel->getWallet()->GetName()));
        req.URI = "/wallet/" + std::string(encodedName.constData(), encodedName.length());
    }
    try {
        result = tableRPC.execute(req);
        return true;
    } catch (const UniValue& objError) {
        const UniValue& msg = find_value(objError, "message");
        strError = msg.isStr() ? msg.get_str() : objError.write();
    } catch (const std::exception& e) {
        strError = e.what();
    }
    return false;
}

namespace {
QLineEdit* makeEdit(const char* name, const QString& placeholder, QWidget* parent)
{
    QLineEdit* edit = new QLineEdit(parent);
    edit->setObjectName(name);
    edit->setPlaceholderText(placeholder);
    return edit;
}

QPushButton* makeButton(const char* name, const QString& text, QWidget* parent)
{
    QPushButton* button = new QPushButton(text, parent);
    button->setObjectName(name);
    return button;
}

int intField(const UniValue& obj, const char* key, int fallback)
{
    const UniValue& v = find_value(obj, key);
    return v.isNum() ? v.get_int() : fallback;
}

QString strField(const UniValue& obj, const char* key)
{
    const UniValue& v = find_value(obj, key);
    return v.isStr() ? QString::fromStdString(v.get_str()) : QString();
}
} // namespace

MasternodesPage::MasternodesPage(const PlatformStyle* platformStyle, QWidget* parent) :
    QWidget(parent)
{
    Q_UNUSED(platformStyle);
    setObjectName("MasternodesPage");
    confirm = [this](const QString& question) {
        return QMessageBox::question(this, tr("Confirm masternode transaction"), question,
                                     QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes;
    };

    QVBoxLayout* layout = new QVBoxLayout(this);

    // This node and the ChainLocks
    QGroupBox* nodeBox = new QGroupBox(tr("This node"), this);
    QFormLayout* nodeForm = new QFormLayout(nodeBox);
    labelNodeState = new QLabel(nodeBox);
    labelNodeState->setObjectName("labelNodeState");
    labelNodeState->setTextInteractionFlags(Qt::TextSelectableByMouse);
    labelNodeStatus = new QLabel(nodeBox);
    labelNodeStatus->setObjectName("labelNodeStatus");
    labelNodeStatus->setWordWrap(true);
    labelChainLock = new QLabel(nodeBox);
    labelChainLock->setObjectName("labelChainLock");
    labelChainLock->setWordWrap(true);
    labelChainLock->setTextInteractionFlags(Qt::TextSelectableByMouse);
    labelDeployment = new QLabel(nodeBox);
    labelDeployment->setObjectName("labelDeployment");
    labelDeployment->setWordWrap(true);
    QLabel* labelHelp = new QLabel(optionsHelpText(), nodeBox);
    labelHelp->setObjectName("labelOptionsHelp");
    labelHelp->setWordWrap(true);
    labelHelp->setTextFormat(Qt::RichText);
    nodeForm->addRow(tr("Masternode state:"), labelNodeState);
    nodeForm->addRow(QString(), labelNodeStatus);
    nodeForm->addRow(tr("ChainLock:"), labelChainLock);
    nodeForm->addRow(tr("Deployment:"), labelDeployment);
    nodeForm->addRow(labelHelp);
    QPushButton* buttonRefresh = makeButton("buttonRefresh", tr("&Refresh"), nodeBox);
    buttonRefresh->setToolTip(tr("Read the masternode list, this node's state and the best ChainLock again"));
    nodeForm->addRow(QString(), buttonRefresh);
    layout->addWidget(nodeBox);

    tabs = new QTabWidget(this);
    tabs->setObjectName("masternodeTabs");

    // List
    QWidget* listTab = new QWidget(tabs);
    QVBoxLayout* listLayout = new QVBoxLayout(listTab);
    table = new QTableWidget(0, 6, listTab);
    table->setObjectName("tableMasternodes");
    table->setHorizontalHeaderLabels({tr("ProTx hash"), tr("Service"), tr("State"), tr("Registered"), tr("Payout address"), tr("Operator reward")});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->setVisible(false);
    table->setAccessibleName(tr("Masternode list"));
    listLayout->addWidget(table);
    tabs->addTab(listTab, tr("List"));

    // Register (protx register_fund)
    QWidget* regTab = new QWidget(tabs);
    QFormLayout* regForm = new QFormLayout(regTab);
    editCollateral = makeEdit("editCollateral", tr("empty: a new address of this wallet"), regTab);
    editService = makeEdit("editService", tr("public IP and port, e.g. 1.2.3.4:8767"), regTab);
    editOwner = makeEdit("editOwner", tr("empty: a new address of this wallet"), regTab);
    editOperatorPub = makeEdit("editOperatorPub", tr("BLS public key of the operator"), regTab);
    editOperatorPoP = makeEdit("editOperatorPoP", tr("proof of possession of the operator key"), regTab);
    editOperatorSecret = makeEdit("editOperatorSecret", QString(), regTab);
    editOperatorSecret->setReadOnly(true);
    editOperatorSecret->setToolTip(tr("The operator's secret key. It is not kept in the wallet: put it in the masternode's configuration as -masternodeblsprivkey=<key>"));
    editVoting = makeEdit("editVoting", tr("empty: the owner address"), regTab);
    spinReward = new QDoubleSpinBox(regTab);
    spinReward->setObjectName("spinReward");
    spinReward->setRange(0, 100);
    spinReward->setDecimals(2);
    spinReward->setSuffix(" %");
    editPayout = makeEdit("editPayout", tr("empty: a new address of this wallet"), regTab);
    QPushButton* buttonGenerate = makeButton("buttonGenerateKey", tr("&Generate operator key"), regTab);
    QPushButton* buttonRegister = makeButton("buttonRegister", tr("Re&gister masternode"), regTab);
    regForm->addRow(new QLabel(tr("Locks the collateral of exactly one masternode in a new output of this wallet and registers it (protx register_fund)."), regTab));
    regForm->addRow(tr("Collateral address:"), editCollateral);
    regForm->addRow(tr("Service (IP:port):"), editService);
    regForm->addRow(tr("Owner address:"), editOwner);
    regForm->addRow(tr("Operator public key:"), editOperatorPub);
    regForm->addRow(tr("Operator proof of possession:"), editOperatorPoP);
    regForm->addRow(QString(), buttonGenerate);
    regForm->addRow(tr("Operator secret key:"), editOperatorSecret);
    regForm->addRow(tr("Voting address:"), editVoting);
    regForm->addRow(tr("Operator reward:"), spinReward);
    regForm->addRow(tr("Payout address:"), editPayout);
    regForm->addRow(QString(), buttonRegister);
    tabs->addTab(regTab, tr("Register"));

    // Update service (protx update_service)
    QWidget* updTab = new QWidget(tabs);
    QFormLayout* updForm = new QFormLayout(updTab);
    comboUpdateMn = new QComboBox(updTab);
    comboUpdateMn->setObjectName("comboUpdateMn");
    comboUpdateMn->setEditable(true);
    editUpdateService = makeEdit("editUpdateService", tr("new IP and port"), updTab);
    editUpdateKey = makeEdit("editUpdateKey", tr("the operator's BLS secret key"), updTab);
    editUpdateKey->setEchoMode(QLineEdit::Password);
    editUpdatePayout = makeEdit("editUpdatePayout", tr("optional"), updTab);
    QPushButton* buttonUpdate = makeButton("buttonUpdateService", tr("&Update service"), updTab);
    updForm->addRow(new QLabel(tr("Sets a new address for the masternode. It also brings back a masternode that dropped out of the signing sets."), updTab));
    updForm->addRow(tr("Masternode (ProTx hash):"), comboUpdateMn);
    updForm->addRow(tr("Service (IP:port):"), editUpdateService);
    updForm->addRow(tr("Operator secret key:"), editUpdateKey);
    updForm->addRow(tr("Operator payout address:"), editUpdatePayout);
    updForm->addRow(QString(), buttonUpdate);
    tabs->addTab(updTab, tr("Update service"));

    // Revoke (protx revoke)
    QWidget* revTab = new QWidget(tabs);
    QFormLayout* revForm = new QFormLayout(revTab);
    comboRevokeMn = new QComboBox(revTab);
    comboRevokeMn->setObjectName("comboRevokeMn");
    comboRevokeMn->setEditable(true);
    editRevokeKey = makeEdit("editRevokeKey", tr("the operator's BLS secret key"), revTab);
    editRevokeKey->setEchoMode(QLineEdit::Password);
    comboReason = new QComboBox(revTab);
    comboReason->setObjectName("comboReason");
    comboReason->addItem(tr("Not specified"), 0);
    comboReason->addItem(tr("End of service"), 1);
    comboReason->addItem(tr("Compromised keys"), 2);
    comboReason->addItem(tr("Change of keys"), 3);
    QPushButton* buttonRevoke = makeButton("buttonRevoke", tr("Re&voke operator key"), revTab);
    revForm->addRow(new QLabel(tr("The operator stops signing for this masternode until the owner sets a new operator key (protx update_registrar)."), revTab));
    revForm->addRow(tr("Masternode (ProTx hash):"), comboRevokeMn);
    revForm->addRow(tr("Operator secret key:"), editRevokeKey);
    revForm->addRow(tr("Reason:"), comboReason);
    revForm->addRow(QString(), buttonRevoke);
    tabs->addTab(revTab, tr("Revoke"));

    layout->addWidget(tabs, 1);
    labelResult = new QLabel(this);
    labelResult->setObjectName("labelResult");
    labelResult->setWordWrap(true);
    labelResult->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(labelResult);

    connect(buttonRefresh, SIGNAL(clicked()), this, SLOT(refresh()));
    connect(buttonGenerate, SIGNAL(clicked()), this, SLOT(generateOperatorKey()));
    connect(buttonRegister, SIGNAL(clicked()), this, SLOT(registerMasternode()));
    connect(buttonUpdate, SIGNAL(clicked()), this, SLOT(updateService()));
    connect(buttonRevoke, SIGNAL(clicked()), this, SLOT(revokeOperator()));
    connect(table, SIGNAL(itemSelectionChanged()), this, SLOT(listSelectionChanged()));
}

MasternodesPage::~MasternodesPage()
{
    delete coreBackend;
}

void MasternodesPage::setModel(WalletModel* model)
{
    delete coreBackend;
    coreBackend = model ? new CoreMasternodesBackend(model) : nullptr;
    backend = coreBackend;
}

void MasternodesPage::setBackend(MasternodesBackend* b)
{
    backend = b;
}

void MasternodesPage::showTab(Tab tab)
{
    tabs->setCurrentIndex(tab);
}

void MasternodesPage::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    refresh();
}

QString MasternodesPage::stateText(const QString& state)
{
    if (state == "NOT_CONFIGURED")
        return tr("Not a masternode. To run one, start this node with -masternodeblsprivkey=<operator secret key>.");
    if (state == "WAITING_FOR_PROTX")
        return tr("Waiting for the registration: no masternode in the list has this node's operator key yet.");
    if (state == "READY")
        return tr("Ready: in the masternode list and in the ChainLock signing sets.");
    if (state == "DROPPED")
        return tr("Dropped out of the signing sets. Send \"Update service\" (protx update_service) to come back.");
    if (state == "REVOKED")
        return tr("The operator key was revoked. The owner has to set a new operator key (protx update_registrar).");
    return QString();
}

QString MasternodesPage::chainLockText(const UniValue& lock)
{
    const UniValue& enabled = find_value(lock, "chainlocks_enabled");
    const bool fEnabled = !enabled.isBool() || enabled.get_bool();
    const int nHeight = intField(lock, "height", -1);
    QString text;
    if (nHeight < 0) {
        text = tr("No ChainLock yet.");
    } else {
        const UniValue& enforced = find_value(lock, "enforced");
        const bool fEnforced = enforced.isBool() && enforced.get_bool();
        text = tr("Locked at height %1 (block %2), signed by %3 of %4 masternodes; %5.")
                   .arg(nHeight)
                   .arg(strField(lock, "blockhash").left(16))
                   .arg(intField(lock, "signers", 0))
                   .arg(intField(lock, "setsize", 0))
                   .arg(fEnforced ? tr("enforced") : tr("not enforced"));
    }
    const UniValue& suspended = find_value(lock, "suspended");
    if (suspended.isObject())
        text += " " + tr("Locks at height %1 and below are suspended: the locked chain was invalid here.").arg(intField(suspended, "height", -1));
    if (!fEnabled)
        text += " " + tr("This node does not enforce ChainLocks (-chainlocks=0): it follows the most work only.");
    return text;
}

QString MasternodesPage::entryState(const UniValue& entry)
{
    const UniValue& state = find_value(entry, "state");
    if (intField(state, "revokedHeight", -1) >= 0) return "REVOKED";
    if (intField(state, "droppedHeight", -1) >= 0) return "DROPPED";
    return "READY";
}

QString MasternodesPage::optionsHelpText()
{
    return tr("<b>-masternodeblsprivkey=&lt;hex&gt;</b>: run this node as a native masternode with this BLS operator secret key; it then signs ChainLocks. "
              "<b>-chainlocks=&lt;0|1&gt;</b>: enforce ChainLocks (default: 1). With 0 this node follows the most work only; the setting is local to this node. "
              "Both are set in the configuration file or on the command line and take effect after a restart.");
}

bool MasternodesPage::run(const std::string& strMethod, const UniValue& params, UniValue& result, QString& strError)
{
    if (!backend) {
        strError = tr("No wallet");
        return false;
    }
    std::string err;
    if (backend->call(strMethod, params, result, err)) return true;
    strError = QString::fromStdString(err);
    return false;
}

void MasternodesPage::refresh()
{
    if (!backend) return;
    UniValue result;
    QString err;

    UniValue statusParams(UniValue::VARR);
    statusParams.push_back("status");
    if (run("masternode", statusParams, result, err)) {
        const QString state = strField(result, "state");
        labelNodeState->setText(state);
        QString text = stateText(state);
        if (text.isEmpty()) text = strField(result, "status");
        const QString proTxHash = strField(result, "proTxHash");
        if (!proTxHash.isEmpty()) text += " " + tr("ProTx %1, service %2.").arg(proTxHash, strField(result, "service"));
        labelNodeStatus->setText(text);
    } else {
        labelNodeState->setText(tr("unknown"));
        labelNodeStatus->setText(err);
    }

    if (run("getbestchainlock", UniValue(UniValue::VARR), result, err))
        labelChainLock->setText(chainLockText(result));
    else
        labelChainLock->setText(err);

    if (run("getblockchaininfo", UniValue(UniValue::VARR), result, err)) {
        const UniValue& dep = find_value(find_value(result, "bip9_softforks"), "native_masternodes");
        const QString status = strField(dep, "status");
        labelDeployment->setText(status.isEmpty() ? tr("native_masternodes is not known to this node") :
                                 status == "active" ? tr("native_masternodes is active") :
                                                      tr("native_masternodes is %1: masternodes can't be registered yet").arg(status));
    }

    UniValue listParams(UniValue::VARR);
    listParams.push_back("list");
    listParams.push_back(UniValue(true));
    const QString updateText = comboUpdateMn->currentText();
    const QString revokeText = comboRevokeMn->currentText();
    comboUpdateMn->clear();
    comboRevokeMn->clear();
    table->setRowCount(0);
    if (!run("protx", listParams, result, err)) {
        showResult(false, err);
        return;
    }
    if (!result.isArray()) return;
    table->setRowCount(result.size());
    for (unsigned int i = 0; i < result.size(); i++) {
        const UniValue& mn = result[i];
        const UniValue& state = find_value(mn, "state");
        const QString hash = strField(mn, "proTxHash");
        const UniValue& reward = find_value(mn, "operatorReward");
        const QStringList cells = {hash, strField(state, "service"), entryState(mn),
                                   QString::number(intField(state, "registeredHeight", -1)),
                                   strField(state, "payoutAddress"),
                                   reward.isNum() ? QString::number(reward.get_real(), 'f', 2) + " %" : QString()};
        for (int c = 0; c < cells.size(); c++) table->setItem(i, c, new QTableWidgetItem(cells[c]));
        comboUpdateMn->addItem(hash);
        comboRevokeMn->addItem(hash);
    }
    // Keep what was typed or chosen; with nothing yet the first masternode stays shown
    if (!updateText.isEmpty()) comboUpdateMn->setEditText(updateText);
    if (!revokeText.isEmpty()) comboRevokeMn->setEditText(revokeText);
}

void MasternodesPage::listSelectionChanged()
{
    const QList<QTableWidgetItem*> items = table->selectedItems();
    if (items.isEmpty()) return;
    QTableWidgetItem* hash = table->item(items.first()->row(), 0);
    if (!hash) return;
    comboUpdateMn->setEditText(hash->text());
    comboRevokeMn->setEditText(hash->text());
    QTableWidgetItem* service = table->item(items.first()->row(), 1);
    if (service && editUpdateService->text().isEmpty()) editUpdateService->setText(service->text());
}

void MasternodesPage::showResult(bool fOk, const QString& text)
{
    labelResult->setProperty("ok", fOk);
    labelResult->setText(fOk ? text : tr("Error: %1").arg(text));
    if (!fOk) Q_EMIT message(tr("Masternodes"), text, CClientUIInterface::MSG_ERROR);
}

bool MasternodesPage::send(const QString& question, const std::string& strMethod, const UniValue& params)
{
    if (!confirm(question)) {
        showResult(true, tr("Cancelled."));
        return false;
    }
    UniValue result;
    QString err;
    if (!run(strMethod, params, result, err)) {
        showResult(false, err);
        return false;
    }
    showResult(true, tr("Sent: %1").arg(result.isStr() ? QString::fromStdString(result.get_str()) : QString::fromStdString(result.write())));
    refresh();
    return true;
}

bool MasternodesPage::newAddress(QLineEdit* edit, QString& strError)
{
    if (!edit->text().trimmed().isEmpty()) return true;
    UniValue result;
    if (!run("getnewaddress", UniValue(UniValue::VARR), result, strError)) return false;
    if (!result.isStr()) {
        strError = tr("getnewaddress gave no address");
        return false;
    }
    edit->setText(QString::fromStdString(result.get_str()));
    return true;
}

void MasternodesPage::generateOperatorKey()
{
    UniValue params(UniValue::VARR);
    params.push_back("generate");
    UniValue result;
    QString err;
    if (!run("bls", params, result, err)) {
        showResult(false, err);
        return;
    }
    editOperatorPub->setText(strField(result, "public"));
    editOperatorPoP->setText(strField(result, "pop"));
    editOperatorSecret->setText(strField(result, "secret"));
    showResult(true, tr("New operator key. Keep the secret key safe: the masternode's node needs it as -masternodeblsprivkey; the wallet does not keep it."));
}

void MasternodesPage::registerMasternode()
{
    if (editService->text().trimmed().isEmpty() || editOperatorPub->text().trimmed().isEmpty() || editOperatorPoP->text().trimmed().isEmpty()) {
        showResult(false, tr("The service address, the operator public key and its proof of possession are needed."));
        return;
    }
    QString err;
    if (!newAddress(editCollateral, err) || !newAddress(editOwner, err) || !newAddress(editPayout, err)) {
        showResult(false, err);
        return;
    }
    UniValue params(UniValue::VARR);
    params.push_back("register_fund");
    params.push_back(editCollateral->text().trimmed().toStdString());
    params.push_back(editService->text().trimmed().toStdString());
    params.push_back(editOwner->text().trimmed().toStdString());
    params.push_back(editOperatorPub->text().trimmed().toStdString());
    params.push_back(editOperatorPoP->text().trimmed().toStdString());
    params.push_back(editVoting->text().trimmed().toStdString());
    params.push_back(spinReward->value());
    params.push_back(editPayout->text().trimmed().toStdString());
    send(tr("Register a masternode at %1? The collateral is locked in a new output to %2 until the masternode is given up.")
             .arg(editService->text().trimmed(), editCollateral->text().trimmed()),
         "protx", params);
}

void MasternodesPage::updateService()
{
    const QString hash = comboUpdateMn->currentText().trimmed();
    if (hash.isEmpty() || editUpdateService->text().trimmed().isEmpty() || editUpdateKey->text().isEmpty()) {
        showResult(false, tr("The masternode, the service address and the operator secret key are needed."));
        return;
    }
    UniValue params(UniValue::VARR);
    params.push_back("update_service");
    params.push_back(hash.toStdString());
    params.push_back(editUpdateService->text().trimmed().toStdString());
    params.push_back(editUpdateKey->text().toStdString());
    if (!editUpdatePayout->text().trimmed().isEmpty()) params.push_back(editUpdatePayout->text().trimmed().toStdString());
    if (send(tr("Set the service of masternode %1 to %2?").arg(hash.left(16), editUpdateService->text().trimmed()), "protx", params))
        editUpdateKey->clear();
}

void MasternodesPage::revokeOperator()
{
    const QString hash = comboRevokeMn->currentText().trimmed();
    if (hash.isEmpty() || editRevokeKey->text().isEmpty()) {
        showResult(false, tr("The masternode and the operator secret key are needed."));
        return;
    }
    UniValue params(UniValue::VARR);
    params.push_back("revoke");
    params.push_back(hash.toStdString());
    params.push_back(editRevokeKey->text().toStdString());
    params.push_back(comboReason->currentData().toInt());
    if (send(tr("Revoke the operator key of masternode %1? It stops signing until the owner sets a new operator key.").arg(hash.left(16)), "protx", params))
        editRevokeKey->clear();
}

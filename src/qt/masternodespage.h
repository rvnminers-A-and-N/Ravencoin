// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_MASTERNODESPAGE_H
#define RAVEN_QT_MASTERNODESPAGE_H

#include <functional>
#include <string>

#include <QString>
#include <QWidget>

#include <univalue.h>

class PlatformStyle;
class WalletModel;

QT_BEGIN_NAMESPACE
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QShowEvent;
class QTableWidget;
class QTabWidget;
QT_END_NAMESPACE

/** Runs the RPCs of native masternodes for the Masternodes page; the Qt tests give it a fake. */
class MasternodesBackend
{
public:
    virtual ~MasternodesBackend() {}
    /** One RPC call. False, with a message in strError, if it fails. */
    virtual bool call(const std::string& strMethod, const UniValue& params, UniValue& result, std::string& strError) = 0;
};

/** MasternodesBackend on this node's RPC table, for the page's wallet. */
class CoreMasternodesBackend : public MasternodesBackend
{
public:
    explicit CoreMasternodesBackend(WalletModel* model) : walletModel(model) {}
    bool call(const std::string& strMethod, const UniValue& params, UniValue& result, std::string& strError) override;

private:
    WalletModel* walletModel;
};

/**
 * Native masternodes and ChainLocks: the masternode list (protx list), registering a masternode (protx register_fund),
 * updating its service (protx update_service), revoking the operator key (protx revoke), this node's own masternode
 * state (masternode status) and the best ChainLock (getbestchainlock).
 */
class MasternodesPage : public QWidget
{
    Q_OBJECT

public:
    enum Tab { TAB_LIST = 0, TAB_REGISTER, TAB_UPDATE, TAB_REVOKE };

    explicit MasternodesPage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    ~MasternodesPage();

    /** Uses a CoreMasternodesBackend on this wallet. */
    void setModel(WalletModel* model);
    /** Another backend (not owned). */
    void setBackend(MasternodesBackend* backend);
    /** Asked before a transaction is sent; the default is a message box. */
    void setConfirm(std::function<bool(const QString&)> f) { confirm = f; }
    void showTab(Tab tab);

    /** What one state of "masternode status" means: NOT_CONFIGURED, WAITING_FOR_PROTX, READY, DROPPED, REVOKED. */
    static QString stateText(const QString& state);
    /** One line for getbestchainlock's answer. */
    static QString chainLockText(const UniValue& lock);
    /** The state of one "protx list true" entry: READY, DROPPED or REVOKED. */
    static QString entryState(const UniValue& entry);
    /** Help for the options of a masternode's node, -masternodeblsprivkey and -chainlocks. */
    static QString optionsHelpText();

public Q_SLOTS:
    void refresh();

Q_SIGNALS:
    void message(const QString& title, const QString& message, unsigned int style);

private Q_SLOTS:
    void generateOperatorKey();
    void registerMasternode();
    void updateService();
    void revokeOperator();
    void listSelectionChanged();

protected:
    void showEvent(QShowEvent* event) override;

private:
    bool run(const std::string& strMethod, const UniValue& params, UniValue& result, QString& strError);
    bool send(const QString& question, const std::string& strMethod, const UniValue& params);
    bool newAddress(QLineEdit* edit, QString& strError);
    void showResult(bool fOk, const QString& text);

    MasternodesBackend* backend = nullptr;
    CoreMasternodesBackend* coreBackend = nullptr;
    std::function<bool(const QString&)> confirm;

    QTabWidget* tabs;
    QLabel* labelNodeState;
    QLabel* labelNodeStatus;
    QLabel* labelChainLock;
    QLabel* labelDeployment;
    QLabel* labelResult;
    QTableWidget* table;

    QLineEdit* editCollateral;
    QLineEdit* editService;
    QLineEdit* editOwner;
    QLineEdit* editOperatorPub;
    QLineEdit* editOperatorPoP;
    QLineEdit* editOperatorSecret;
    QLineEdit* editVoting;
    QDoubleSpinBox* spinReward;
    QLineEdit* editPayout;

    QComboBox* comboUpdateMn;
    QLineEdit* editUpdateService;
    QLineEdit* editUpdateKey;
    QLineEdit* editUpdatePayout;

    QComboBox* comboRevokeMn;
    QLineEdit* editRevokeKey;
    QComboBox* comboReason;
};

#endif // RAVEN_QT_MASTERNODESPAGE_H

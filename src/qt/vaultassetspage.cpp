// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "vaultassetspage.h"

#include "assetamount.h"
#include "assetlistmodel.h"
#include "assetwidgets.h"
#include "guiutil.h"
#include "sendcoinsdialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>


using namespace AssetWidgets;

enum VaultColumn { VAULT_NAME, VAULT_FACE, VAULT_CIRCULATING, VAULT_FUND, VAULT_RESERVE, VAULT_TERMS, VAULT_HELD };
enum PeriodColumn { PERIOD_HEIGHT, PERIOD_CHANGE, PERIOD_FUND, PERIOD_RESERVE, PERIOD_FACE };

static const qint64 RATE_SCALE = 1000000000;

VaultAssetsPage::VaultAssetsPage(const PlatformStyle* _platformStyle, QWidget* parent) :
    AssetPage(_platformStyle, tr("Vault assets"),
              tr("A vault asset (^NAME) has coins held for it by the network, its fund: each unit can be melted for its share of the fund, "
                 "its face value. New units cost their face value, so nobody's share is diluted."), parent),
    confirmDelay(SEND_CONFIRM_DELAY),
    nAutoConfirm(-1),
    backend(nullptr)
{
    vaultModel = new AssetListModel(QStringList() << tr("Vault") << tr("Face value") << tr("Circulating") << tr("Fund") << tr("Reserve") << tr("Interest") << tr("In this wallet"),
        QList<int>() << VAULT_FACE << VAULT_CIRCULATING << VAULT_FUND << VAULT_RESERVE << VAULT_HELD, this);
    vaultProxy = new AssetListProxy(this);
    vaultProxy->setSourceModel(vaultModel);
    scheduleModel = new AssetListModel(QStringList() << tr("Block") << tr("Moves") << tr("Fund") << tr("Reserve") << tr("Face value"),
        QList<int>() << PERIOD_HEIGHT << PERIOD_CHANGE << PERIOD_FUND << PERIOD_RESERVE << PERIOD_FACE, this);
    scheduleProxy = new AssetListProxy(this);
    scheduleProxy->setSourceModel(scheduleModel);

    addTab(createVaults(), tr("&Vaults"));
    addTab(createIssue(), tr("&Issue"), true);
    addTab(createVotes(), tr("V&otes"), true);
    tabs()->setObjectName("vaultAssetTabs");
    updateDetails();
    updateIssueForm();
    updateVoteForm();
}

QWidget* VaultAssetsPage::createVaults()
{
    QWidget* page = new QWidget(this);
    vaultSearch = line("vaultAssetSearch", tr("Search vault"), page, false);
    vaultSearch->setAccessibleName(vaultSearch->placeholderText());
    vaultSearch->setClearButtonEnabled(true);
    vaultView = table("vaultAssetView", tr("Vaults"), vaultProxy, page);
    vaultView->sortByColumn(VAULT_NAME, Qt::AscendingOrder);
    const int nChar = vaultView->fontMetrics().averageCharWidth();
    vaultView->setColumnWidth(VAULT_NAME, nChar * 22);
    vaultView->setColumnWidth(VAULT_TERMS, nChar * 22);

    QGroupBox* group = new QGroupBox(tr("Selected vault"), page);
    vaultDetails = text("vaultAssetDetails", group);
    vaultWarning = warning("vaultAssetWarning", group);
    scheduleView = table("vaultAssetSchedule", tr("Next periods of interest or demurrage"), scheduleProxy, group);
    scheduleView->setMinimumHeight(scheduleView->fontMetrics().height() * 6);
    actionAmount = line("vaultAssetAmount", tr("Units to melt, unmelt or remint; coins to top up, fund or withdraw"), group);
    actionAddress = line("vaultAssetAddress", tr("Optional: where units or coins go (a new address of this wallet if empty)"), group);
    actionFrom = new QComboBox(group);
    actionFrom->setObjectName("vaultAssetFrom");
    actionFrom->setToolTip(tr("Melt and top up with this wallet's own addresses, or from a token-controlled address it watches"));
    actionRoots = line("vaultAssetRoots", tr("Tokens of other holders and where they are: NAME! txid:n, ..."), group);
    actionFromNote = text("vaultAssetFromNote", group);
    buttonMelt = button("vaultAssetMelt", tr("&Melt"), tr("Take units out of circulation and receive their face value from the fund"), group);
    buttonTopUp = button("vaultAssetTopUp", tr("&Top up"), tr("Add coins to the fund: every unit's face value rises. Anybody may."), group);
    buttonReserve = button("vaultAssetReserve", tr("Fund r&eserve"), tr("Add coins to the reserve that interest is paid from. Anybody may."), group);
    buttonUnmelt = button("vaultAssetUnmelt", tr("&Unmelt"), tr("Owner: put melted units back into circulation by paying their face value"), group);
    buttonRemint = button("vaultAssetRemint", tr("&Remint"), tr("Owner: create new units by paying their face value"), group);
    buttonWithdraw = button("vaultAssetWithdraw", tr("Withdraw re&serve"), tr("Owner: take coins out of the reserve to the interest address"), group);
    buttonDetails = button("vaultAssetDetailsButton", tr("Asset &details..."), tr("Show what is known about the asset"), group);
    actionResult = text("vaultAssetResult", group);

    QFormLayout* form = new QFormLayout();
    addRow(form, tr("&Amount:"), actionAmount);
    addRow(form, tr("Recipie&nt address:"), actionAddress);
    // One row for where it comes from, so that the group keeps its height
    QWidget* fromRow = new QWidget(group);
    QHBoxLayout* fromLayout = new QHBoxLayout(fromRow);
    fromLayout->setContentsMargins(0, 0, 0, 0);
    QLabel* rootsLabel = new QLabel(tr("Other holders' tokens (p&laces):"), fromRow);
    rootsLabel->setBuddy(actionRoots);
    fromLayout->addWidget(actionFrom, 1);
    fromLayout->addWidget(rootsLabel);
    fromLayout->addWidget(actionRoots, 1);
    fromRow->setFocusProxy(actionFrom);
    addRow(form, tr("Pa&y from:"), fromRow);
    actionFrom->setAccessibleName(tr("Pay from"));
    QHBoxLayout* anyone = new QHBoxLayout();
    anyone->addWidget(buttonMelt);
    anyone->addWidget(buttonTopUp);
    anyone->addWidget(buttonReserve);
    anyone->addStretch(1);
    anyone->addWidget(buttonDetails);
    QHBoxLayout* owner = new QHBoxLayout();
    owner->addWidget(buttonUnmelt);
    owner->addWidget(buttonRemint);
    owner->addWidget(buttonWithdraw);
    owner->addStretch(1);
    QVBoxLayout* groupLayout = new QVBoxLayout(group);
    groupLayout->addWidget(vaultDetails);
    groupLayout->addWidget(vaultWarning);
    groupLayout->addWidget(scheduleView);
    groupLayout->addLayout(form);
    groupLayout->addWidget(actionFromNote);
    groupLayout->addLayout(anyone);
    groupLayout->addLayout(owner);
    groupLayout->addWidget(actionResult);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(vaultSearch);
    layout->addWidget(vaultView, 1);
    layout->addWidget(group, 2);

    connect(vaultSearch, &QLineEdit::textChanged, [this](const QString& text) { vaultProxy->setText(text); reload(); });
    connect(vaultView->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(updateDetails()));
    connect(buttonMelt, &QPushButton::clicked, [this]() { act(VaultAssetRequest::Melt); });
    connect(buttonTopUp, &QPushButton::clicked, [this]() { act(VaultAssetRequest::TopUp); });
    connect(buttonReserve, &QPushButton::clicked, [this]() { act(VaultAssetRequest::Reserve); });
    connect(buttonUnmelt, &QPushButton::clicked, [this]() { act(VaultAssetRequest::Unmelt); });
    connect(buttonRemint, &QPushButton::clicked, [this]() { act(VaultAssetRequest::Remint); });
    connect(buttonWithdraw, &QPushButton::clicked, [this]() { act(VaultAssetRequest::Withdraw); });
    connect(buttonDetails, &QPushButton::clicked, [this]() {
        const int n = selectedEntry();
        if (n >= 0)
            Q_EMIT assetDetailsRequested(entries[n].name);
    });
    connect(actionAmount, &QLineEdit::textChanged, this, &VaultAssetsPage::updateDetails);
    connect(actionFrom, SIGNAL(currentIndexChanged(int)), this, SLOT(updateDetails()));
    return page;
}

QWidget* VaultAssetsPage::createIssue()
{
    QWidget* page = new QWidget(this);
    issueName = new QComboBox(page);
    issueName->setObjectName("vaultIssueName");
    issueName->setFont(GUIUtil::fixedPitchFont());
    issueName->setToolTip(tr("^ and an asset whose owner token is in this wallet"));
    issueQty = line("vaultIssueQty", tr("Units to issue"), page);
    issueUnits = new QSpinBox(page);
    issueUnits->setObjectName("vaultIssueUnits");
    issueUnits->setRange(0, 8);
    issueFund = line("vaultIssueFund", tr("Coins for the fund: the face value of all the units together"), page);
    issueReserve = line("vaultIssueReserve", tr("Optional: coins for the reserve that interest is paid from"), page);
    issueAddress = line("vaultIssueAddress", tr("Optional: where the units go (a new address of this wallet if empty)"), page);
    issueRemintable = new QCheckBox(tr("New units may be reminted at face value"), page);
    issueRemintable->setObjectName("vaultIssueRemintable");
    issueRemintable->setChecked(true);
    issueUnmeltByVote = new QCheckBox(tr("Unmelting needs a holder vote"), page);
    issueUnmeltByVote->setObjectName("vaultIssueUnmeltByVote");
    issueZeroRemint = new QCheckBox(tr("Holders may vote to remint units at zero value (a cash-out)"), page);
    issueZeroRemint->setObjectName("vaultIssueZeroRemint");
    issueTermsByVote = new QCheckBox(tr("Holders may vote new interest terms"), page);
    issueTermsByVote->setObjectName("vaultIssueTermsByVote");
    issueMetadataMutable = new QCheckBox(tr("The metadata hash may be changed later"), page);
    issueMetadataMutable->setObjectName("vaultIssueMetadataMutable");
    issueHash = line("vaultIssueHash", tr("Optional: IPFS hash or transaction ID"), page);
    issueKind = new QComboBox(page);
    issueKind->setObjectName("vaultIssueKind");
    issueKind->addItem(tr("No interest"), "none");
    issueKind->addItem(tr("Interest, from the reserve into the fund"), "interest");
    issueKind->addItem(tr("Demurrage, from the fund into the reserve"), "demurrage");
    issuePeriod = new QSpinBox(page);
    issuePeriod->setObjectName("vaultIssuePeriod");
    issuePeriod->setRange(60, 525600);
    issuePeriod->setValue(1440);
    issuePeriod->setToolTip(tr("Blocks per period; 1440 is about a day at a block a minute"));
    issueRate = line("vaultIssueRate", tr("Percent of the fund per period, e.g. 0.01"), page);
    issueFixed = line("vaultIssueFixed", tr("Optional: coins per period on top"), page);
    issueInterestAddress = line("vaultIssueInterestAddress", tr("Where reserve withdrawals go"), page);
    issueQuorum = new QSpinBox(page);
    issueQuorum->setObjectName("vaultIssueQuorum");
    issueQuorum->setRange(1, 10000);
    issueQuorum->setValue(5000);
    issueQuorum->setToolTip(tr("Least part of the supply that must vote for a vote to count, in 1/10000"));
    issueThreshold = new QSpinBox(page);
    issueThreshold->setObjectName("vaultIssueThreshold");
    issueThreshold->setRange(5001, 10000);
    issueThreshold->setValue(5001);
    issueThreshold->setToolTip(tr("Least part of yes + no that must be yes, in 1/10000"));
    issueSummary = text("vaultIssueSummary", page);
    issueWarning = warning("vaultIssueWarning", page);
    buttonIssue = button("vaultIssueButton", tr("I&ssue vault asset..."), tr("Issue the vault asset as described"), page);

    QFormLayout* form = new QFormLayout();
    addRow(form, tr("&Name:"), issueName);
    addRow(form, tr("&Units to issue:"), issueQty);
    addRow(form, tr("Deci&mals:"), issueUnits);
    addRow(form, tr("Fund (&coins):"), issueFund);
    addRow(form, tr("R&eserve (coins):"), issueReserve);
    addRow(form, tr("To &address:"), issueAddress);
    addRow(form, tr("Meta&data:"), issueHash);
    QGroupBox* rights = new QGroupBox(tr("Rights (they can only be made stricter later)"), page);
    QVBoxLayout* rightsLayout = new QVBoxLayout(rights);
    for (QCheckBox* box : {issueRemintable, issueUnmeltByVote, issueZeroRemint, issueTermsByVote, issueMetadataMutable})
        rightsLayout->addWidget(box);
    QGroupBox* interest = new QGroupBox(tr("Interest or demurrage"), page);
    QFormLayout* interestForm = new QFormLayout(interest);
    addRow(interestForm, tr("&Kind:"), issueKind);
    addRow(interestForm, tr("&Period (blocks):"), issuePeriod);
    addRow(interestForm, tr("&Rate (%):"), issueRate);
    addRow(interestForm, tr("Fi&xed (coins):"), issueFixed);
    addRow(interestForm, tr("Withdrawals &go to:"), issueInterestAddress);
    QGroupBox* votes = new QGroupBox(tr("Holder votes"), page);
    QFormLayout* voteForm = new QFormLayout(votes);
    addRow(voteForm, tr("Least &quorum:"), issueQuorum);
    addRow(voteForm, tr("Least &threshold:"), issueThreshold);

    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    buttons->addWidget(buttonIssue);
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addWidget(rights);
    layout->addWidget(interest);
    layout->addWidget(votes);
    layout->addWidget(issueSummary);
    layout->addWidget(issueWarning);
    layout->addLayout(buttons);
    layout->addStretch(1);

    for (QLineEdit* edit : {issueQty, issueFund, issueReserve, issueAddress, issueHash, issueRate, issueFixed, issueInterestAddress})
        connect(edit, &QLineEdit::textChanged, this, &VaultAssetsPage::updateIssueForm);
    for (QCheckBox* box : {issueRemintable, issueUnmeltByVote, issueZeroRemint, issueTermsByVote, issueMetadataMutable})
        connect(box, &QCheckBox::toggled, this, &VaultAssetsPage::updateIssueForm);
    connect(issueKind, SIGNAL(currentIndexChanged(int)), this, SLOT(updateIssueForm()));
    connect(issueUnits, SIGNAL(valueChanged(int)), this, SLOT(updateIssueForm()));
    connect(issuePeriod, SIGNAL(valueChanged(int)), this, SLOT(updateIssueForm()));
    connect(buttonIssue, &QPushButton::clicked, [this]() { act(VaultAssetRequest::Issue); });
    return page;
}

QWidget* VaultAssetsPage::createVotes()
{
    QWidget* page = new QWidget(this);
    voteDetails = text("vaultVoteDetails", page);
    voteFrom = new QComboBox(page);
    voteFrom->setObjectName("vaultVoteFrom");
    voteFrom->setToolTip(tr("Vote with this wallet's own addresses, or with a token-controlled address it watches"));
    voteRoots = line("vaultVoteRoots", tr("Tokens of other holders and where they are: NAME! txid:n, ..."), page);
    voteFromNote = text("vaultVoteFromNote", page);
    voteAction = new QComboBox(page);
    voteAction->setObjectName("vaultVoteAction");
    voteAction->addItem(tr("Unmelt units at face value"), "unmelt");
    voteAction->addItem(tr("Remint units at zero value (cash-out)"), "zero_remint");
    voteAction->addItem(tr("New interest terms"), "terms");
    voteAction->addItem(tr("Withdraw from the reserve while interest is paid"), "withdraw");
    voteAmount = line("vaultVoteAmount", tr("Units (unmelt, remint) or coins (withdraw)"), page);
    votePeriod = new QSpinBox(page);
    votePeriod->setObjectName("vaultVotePeriod");
    votePeriod->setRange(60, 525600);
    votePeriod->setValue(1440);
    voteRate = line("vaultVoteRate", tr("Percent per period; negative for demurrage, 0 for none"), page);
    voteInterestAddress = line("vaultVoteInterestAddress", tr("Interest address of the new terms"), page);
    voteDelay = new QSpinBox(page);
    voteDelay->setObjectName("vaultVoteDelay");
    voteDelay->setRange(0, 100000);
    voteDelay->setValue(10);
    voteDelay->setToolTip(tr("Blocks until the snapshot: what each holder has after it is what the vote weighs"));
    voteDuration = new QSpinBox(page);
    voteDuration->setObjectName("vaultVoteDuration");
    voteDuration->setRange(0, 525600);
    voteDuration->setValue(1440);
    voteDuration->setToolTip(tr("Blocks of voting, which starts 60 blocks after the snapshot"));
    voteHash = text("vaultVoteHash", page);
    voteWarning = warning("vaultVoteWarning", page);
    buttonPropose = button("vaultVotePropose", tr("&Propose..."), tr("Owner: start a binding vote on this action"), page);
    buttonYes = button("vaultVoteYes", tr("Vote &yes"), tr("Vote yes with every address of this wallet that holds units"), page);
    buttonNo = button("vaultVoteNo", tr("Vote &no"), tr("Vote no with every address of this wallet that holds units"), page);
    buttonAbstain = button("vaultVoteAbstain", tr("A&bstain"), tr("Count for the quorum without taking a side"), page);
    buttonExecute = button("vaultVoteExecute", tr("&Execute..."), tr("Owner: carry out the action of the passed vote"), page);

    QGroupBox* current = new QGroupBox(tr("The vault's vote"), page);
    QVBoxLayout* currentLayout = new QVBoxLayout(current);
    currentLayout->addWidget(voteDetails);
    QFormLayout* fromForm = new QFormLayout();
    addRow(fromForm, tr("Vote wi&th:"), voteFrom);
    addRow(fromForm, tr("Other holders' to&kens:"), voteRoots);
    fromForm->addRow(voteFromNote);
    currentLayout->addLayout(fromForm);
    QHBoxLayout* ballots = new QHBoxLayout();
    ballots->addWidget(buttonYes);
    ballots->addWidget(buttonNo);
    ballots->addWidget(buttonAbstain);
    ballots->addStretch(1);
    ballots->addWidget(buttonExecute);
    currentLayout->addLayout(ballots);

    QGroupBox* propose = new QGroupBox(tr("Propose an action"), page);
    QFormLayout* form = new QFormLayout(propose);
    addRow(form, tr("&Action:"), voteAction);
    addRow(form, tr("A&mount:"), voteAmount);
    addRow(form, tr("Period (b&locks):"), votePeriod);
    addRow(form, tr("&Rate (%):"), voteRate);
    addRow(form, tr("Withdrawals &go to:"), voteInterestAddress);
    addRow(form, tr("&Snapshot in (blocks):"), voteDelay);
    addRow(form, tr("Voting d&uration (blocks):"), voteDuration);
    form->addRow(voteHash);
    form->addRow(voteWarning);
    QHBoxLayout* proposeButtons = new QHBoxLayout();
    proposeButtons->addStretch(1);
    proposeButtons->addWidget(buttonPropose);
    form->addRow(proposeButtons);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(current);
    layout->addWidget(propose);
    layout->addStretch(1);

    connect(voteAction, SIGNAL(currentIndexChanged(int)), this, SLOT(updateVoteForm()));
    connect(voteFrom, SIGNAL(currentIndexChanged(int)), this, SLOT(updateVoteForm()));
    for (QLineEdit* edit : {voteAmount, voteRate, voteInterestAddress})
        connect(edit, &QLineEdit::textChanged, this, &VaultAssetsPage::updateVoteForm);
    connect(votePeriod, SIGNAL(valueChanged(int)), this, SLOT(updateVoteForm()));
    connect(buttonPropose, &QPushButton::clicked, [this]() { act(VaultAssetRequest::Propose); });
    connect(buttonExecute, &QPushButton::clicked, [this]() { act(VaultAssetRequest::Execute); });
    for (QPushButton* b : {buttonYes, buttonNo, buttonAbstain})
        connect(b, &QPushButton::clicked, [this, b]() {
            VaultAssetRequest request;
            request.op = VaultAssetRequest::Vote;
            const int n = selectedEntry();
            if (n < 0 || !entries[n].fProposal)
                return;
            request.name = entries[n].name;
            request.proposal = entries[n].proposal.txid;
            request.choice = b == buttonYes ? "yes" : b == buttonNo ? "no" : "abstain";
            QString problem;
            if (!takeFrom(voteFrom, voteRoots, request, problem)) {
                setWarning(voteWarning, problem);
                return;
            }
            QList<QPair<QString, QString> > rows;
            rows << qMakePair(tr("Vault:"), request.name) << qMakePair(tr("Choice:"), b->text().remove('&'));
            QStringList notes;
            if (request.from.isEmpty()) {
                notes << tr("Your weight is what your addresses held after block %1. A later vote replaces this one.").arg(entries[n].proposal.snapshotHeight);
            } else {
                rows << qMakePair(tr("With:"), request.from);
                notes << tr("The token-controlled address weighs what it held after block %1. A later vote replaces this one.").arg(entries[n].proposal.snapshotHeight);
            }
            if (confirm(tr("Vote"), rows, notes))
                send(request);
        });
    return page;
}

void VaultAssetsPage::setBackend(VaultAssetsBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        connect(backend, &VaultAssetsBackend::statusChanged, this, &VaultAssetsPage::updateStatus);
        connect(backend, &VaultAssetsBackend::vaultsChanged, this, &VaultAssetsPage::reload);
        connect(backend, &VaultAssetsBackend::sent, this, &VaultAssetsPage::sent);
        connect(backend, &VaultAssetsBackend::signaturesNeeded, this, &VaultAssetsPage::signaturesNeeded);
    }
    updateStatus();
}

void VaultAssetsPage::showTab(int index)
{
    tabs()->setCurrentIndex(index);
}

void VaultAssetsPage::selectVault(const QString& name)
{
    const int row = vaultModel->rowOf(name);
    if (row >= 0)
        vaultView->selectRow(vaultProxy->mapFromSource(vaultModel->index(row, 0)).row());
}

void VaultAssetsPage::showEvent(QShowEvent* event)
{
    AssetPage::showEvent(event);
    updateStatus();
}

void VaultAssetsPage::updateStatus()
{
    if (!backend)
        return;
    setFeatureStatus(backend->status());
    reload();
}

int VaultAssetsPage::selectedEntry() const
{
    const int n = selectedRow(vaultView);
    return n < entries.size() ? n : -1;
}

QString VaultAssetsPage::amountText(qint64 amount, int units) const
{
    return backend ? backend->formatUnits(amount, units) : AssetAmount::format(amount, units, true);
}

// A rate in parts per 10^9 is a percent with 7 decimals; AssetAmount counts in 10^-8, hence the factor 10
static qint64 ParseRate(const QString& text)
{
    qint64 amount = 0;
    if (text.trimmed().isEmpty() || !AssetAmount::parse(text.trimmed(), 7, amount))
        return -1;
    return amount / 10;
}

static QString PercentText(qint64 rate)
{
    QString s = AssetAmount::format(std::abs(rate) * 10, 7, false);
    while (s.contains('.') && (s.endsWith('0') || s.endsWith('.')))
        s.chop(1);
    return (rate < 0 ? "-" : "") + s;
}

QString VaultAssetsPage::termsText(const VaultAssetEntry& e) const
{
    if (e.kind == "none")
        return tr("None");
    QString text = e.rate ? tr("%1% per %2 blocks").arg(PercentText(e.rate)).arg(e.period) : tr("per %1 blocks").arg(e.period);
    if (e.fixed)
        text += tr(", %1 fixed").arg(backend ? backend->formatCoins(e.fixed) : QString::number(e.fixed));
    return (e.kind == "interest" ? tr("Interest ") : tr("Demurrage ")) + text;
}

qint64 VaultAssetsPage::parseAmount(const QString& text, int decimals)
{
    qint64 amount = 0;
    if (text.trimmed().isEmpty() || !AssetAmount::parse(text.trimmed(), decimals, amount))
        return -1;
    return amount;
}

void VaultAssetsPage::reload()
{
    if (!backend)
        return;
    const bool fUsable = featureStatus().usable();
    const int n = selectedEntry();
    const QString selected = n >= 0 ? entries[n].name : QString();
    entries = fUsable ? backend->entries() : QList<VaultAssetEntry>();

    QList<AssetListRow> rows;
    for (const VaultAssetEntry& e : entries) {
        AssetListRow row;
        row.id = e.name;
        row.texts << e.name << backend->formatCoins(e.faceValue) << amountText(e.circulating, e.units) << backend->formatCoins(e.fund)
                  << backend->formatCoins(e.reserve) << termsText(e) << (e.held ? amountText(e.held, e.units) : QString("-"));
        row.keys << QVariant() << (qlonglong)e.faceValue << (qlonglong)e.circulating << (qlonglong)e.fund << (qlonglong)e.reserve << QVariant() << (qlonglong)e.held;
        row.toolTip = e.fOwner ? tr("This wallet holds the owner token %1").arg(e.ownerToken) : QString();
        rows.append(row);
    }
    vaultModel->setRows(rows);
    if (!selected.isEmpty() && selectedEntry() < 0)
        selectVault(selected);
    vaultView->setEmptyText(!fUsable ? QString() : vaultProxy->isFiltered() ? tr("No vault matches the search.") :
                            tr("No vault asset exists on this chain yet. The Issue tab makes one from an asset whose owner token you hold."));

    QList<QPair<QString, QString> > items;
    for (const QString& name : fUsable ? backend->issuableNames() : QStringList())
        items << qMakePair(name, name);
    setItems(issueName, items);
    sources = fUsable ? backend->sources() : QList<VaultAssetSource>();
    fillSources(actionFrom);
    fillSources(voteFrom);
    updateDetails();
    updateIssueForm();
}

void VaultAssetsPage::updateDetails()
{
    const int n = selectedEntry();
    const bool fWorking = backend && backend->isWorking();
    for (QPushButton* b : {buttonMelt, buttonTopUp, buttonReserve, buttonUnmelt, buttonRemint, buttonWithdraw, buttonDetails})
        b->setEnabled(false);
    if (n < 0 || !backend) {
        vaultDetails->setText(tr("Select a vault to see its fund, its interest schedule and what you can do with it."));
        setWarning(vaultWarning, QString());
        scheduleModel->setRows(QList<AssetListRow>());
        updateVoteForm();
        return;
    }
    const VaultAssetEntry& e = entries[n];
    QStringList lines;
    lines << tr("%1 units circulate, %2 are melted (%3 in all). The fund holds %4: a unit's face value is %5, rounded down.")
                 .arg(amountText(e.circulating, e.units), amountText(e.melted, e.units), amountText(e.total, e.units), backend->formatCoins(e.fund), backend->formatCoins(e.faceValue));
    if (e.kind == "none")
        lines << tr("No interest or demurrage.");
    else if (e.kind == "interest")
        lines << tr("Interest: %1. It is paid from the reserve (%2) into the fund at every period; when the reserve is empty it stops until somebody refills it. Next period at block %3: %4.")
                     .arg(termsText(e), backend->formatCoins(e.reserve)).arg(e.nextBoundary).arg(backend->formatCoins(e.nextChange));
    else
        lines << tr("Demurrage: %1. It moves coins from the fund into the reserve at every period; the owner can withdraw the reserve to %2. Next period at block %3: %4.")
                     .arg(termsText(e), e.interestAddress).arg(e.nextBoundary).arg(backend->formatCoins(-e.nextChange));
    QStringList rights;
    if (e.fRemintable) rights << tr("new units at face value");
    if (e.fUnmeltByVote) rights << tr("unmelting only by a vote");
    if (e.fZeroRemintByVote) rights << tr("remint at zero value by a vote");
    if (e.fTermsByVote) rights << tr("new terms by a vote");
    lines << tr("Owner token: %1%2. Rights: %3.").arg(e.ownerToken, e.fOwner ? tr(" (in this wallet)") : QString(), rights.isEmpty() ? tr("none") : rights.join(", "));
    if (e.held)
        lines << tr("This wallet holds %1, worth %2 at face value.").arg(amountText(e.held, e.units), backend->formatCoins(e.circulating > 0 ? (qint64)((__int128)e.held * e.fund / e.circulating) : 0));
    vaultDetails->setText(lines.join("\n"));
    QString warn;
    if (!e.pendingTxid.isEmpty())
        warn = tr("An operation of this vault is waiting to be mined (%1). A vault takes one at a time, as each is checked against its state at the next block: melt, top-up and the others are possible again once it is in a block.").arg(e.pendingTxid.left(16) + "...");
    else if (e.kind == "interest" && e.reserve == 0)
        warn = tr("The reserve is empty: no interest is paid until it is refilled.");
    else if (e.kind == "demurrage")
        warn = tr("Holding this vault costs: its face value shrinks every period.");
    setWarning(vaultWarning, warn);

    QList<VaultAssetPeriod> periods;
    QString error;
    QList<AssetListRow> rows;
    if (e.kind != "none" && backend->schedule(e.name, 12, periods, error)) {
        for (const VaultAssetPeriod& p : periods) {
            AssetListRow row;
            row.id = QString::number(p.height);
            row.texts << QString::number(p.height) << backend->formatCoins(p.change) << backend->formatCoins(p.fund) << backend->formatCoins(p.reserve) << backend->formatCoins(p.faceValue);
            row.keys << (qlonglong)p.height << (qlonglong)p.change << (qlonglong)p.fund << (qlonglong)p.reserve << (qlonglong)p.faceValue;
            rows.append(row);
        }
    }
    scheduleModel->setRows(rows);
    scheduleView->setEmptyText(e.kind == "none" ? tr("This vault pays no interest and charges no demurrage.") : error);

    const bool fUsable = featureStatus().usable() && !fWorking && e.pendingTxid.isEmpty();
    updateFrom(actionFrom, actionRoots, actionFromNote);
    const VaultAssetSource* from = source(actionFrom);
    buttonDetails->setEnabled(true);
    if (from) {
        // From a token-controlled address: its units and coins; the owner's operations stay with the wallet
        buttonMelt->setEnabled(fUsable && from->units.value(e.name) > 0);
        buttonTopUp->setEnabled(fUsable && e.circulating > 0 && from->coins > 0);
    } else {
        buttonMelt->setEnabled(fUsable && e.held > 0);
        buttonTopUp->setEnabled(fUsable && e.circulating > 0);
        buttonReserve->setEnabled(fUsable);
        buttonUnmelt->setEnabled(fUsable && e.fOwner && e.melted > 0 && !e.fUnmeltByVote);
        buttonRemint->setEnabled(fUsable && e.fOwner && e.fRemintable);
        buttonWithdraw->setEnabled(fUsable && e.fOwner && e.reserve > 0 && (e.kind != "interest" || e.circulating == 0));
    }
    updateVoteForm();
}

void VaultAssetsPage::updateIssueForm()
{
    if (!backend)
        return;
    QString problem;
    const int units = issueUnits->value();
    const qint64 qty = parseAmount(issueQty->text(), units);
    const qint64 fund = parseAmount(issueFund->text(), 8);
    const qint64 reserve = issueReserve->text().trimmed().isEmpty() ? 0 : parseAmount(issueReserve->text(), 8);
    const QString kind = issueKind->currentData().toString();
    for (QWidget* w : {(QWidget*)issueRate, (QWidget*)issueFixed, (QWidget*)issueInterestAddress, (QWidget*)issuePeriod})
        w->setEnabled(kind != "none");
    if (issueName->count() == 0)
        problem = tr("This wallet holds no owner token of an asset that has no vault yet.");
    else if (qty <= 0)
        problem = tr("Enter the units to issue (with at most %1 decimals).").arg(units);
    else if (fund < 0)
        problem = tr("Enter the coins for the fund (0 is allowed).");
    else if (reserve < 0)
        problem = tr("The reserve is not an amount.");
    else if (!issueAddress->text().trimmed().isEmpty() && !backend->checkAddress(issueAddress->text().trimmed()))
        problem = tr("The address is not valid.");
    else if (!issueHash->text().trimmed().isEmpty() && !backend->checkHash(issueHash->text().trimmed()))
        problem = tr("The metadata is not an IPFS hash or a transaction ID.");
    else if (kind != "none") {
        const qint64 rate = issueRate->text().trimmed().isEmpty() ? 0 : ParseRate(issueRate->text());
        const qint64 fixed = issueFixed->text().trimmed().isEmpty() ? 0 : parseAmount(issueFixed->text(), 8);
        if (rate < 0 || rate > 100000000)
            problem = tr("The rate is a percent between 0 and 10, with at most 7 decimals.");
        else if (fixed < 0)
            problem = tr("The fixed part is not an amount.");
        else if (rate == 0 && fixed == 0)
            problem = tr("Enter a rate or a fixed amount, or choose no interest.");
        else if (!backend->checkAddress(issueInterestAddress->text().trimmed()))
            problem = tr("Interest and demurrage need an interest address: reserve withdrawals can only go there.");
    }
    if (problem.isEmpty()) {
        issueSummary->setText(tr("%1 units of %2 with a face value of %3 each, rounded down. Issuing burns what issuing the asset itself costs.")
                                  .arg(amountText(qty, units), issueName->currentText(), backend->formatCoins(qty > 0 ? (qint64)((__int128)fund * 100000000 / qty) : 0)));
    } else {
        issueSummary->setText(problem);
    }
    setWarning(issueWarning, issueZeroRemint->isChecked() ? tr("With remint at zero value, holders who win a vote can create units without paying: that lowers everybody's face value.") : QString());
    buttonIssue->setEnabled(problem.isEmpty() && featureStatus().usable() && !backend->isWorking());
}

void VaultAssetsPage::updateVoteForm()
{
    const int n = selectedEntry();
    const QString type = voteAction->currentData().toString();
    for (QWidget* w : {(QWidget*)votePeriod, (QWidget*)voteRate, (QWidget*)voteInterestAddress})
        w->setEnabled(type == "terms");
    voteAmount->setEnabled(type != "terms");
    for (QPushButton* b : {buttonPropose, buttonYes, buttonNo, buttonAbstain, buttonExecute})
        b->setEnabled(false);
    if (n < 0 || !backend) {
        voteDetails->setText(tr("Select a vault on the Vaults tab."));
        voteHash->clear();
        setWarning(voteWarning, QString());
        return;
    }
    const VaultAssetEntry& e = entries[n];
    const bool fUsable = featureStatus().usable() && !backend->isWorking();
    const int next = backend->height() + 1;
    updateFrom(voteFrom, voteRoots, voteFromNote);
    if (!e.fProposal) {
        voteDetails->setText(tr("%1 has no vote yet. Only the holder of %2 can propose one; holders then vote with what they held after the snapshot.").arg(e.name, e.ownerToken));
    } else {
        const VaultAssetProposal& p = e.proposal;
        voteDetails->setText(tr("Vote %1 (%2): snapshot at block %3, voting in blocks %4 to %5.\nYes %6, no %7, abstain %8 of %9 eligible. Needs %10% of the supply to vote and %11% of yes and no to be yes.\n%12")
                                 .arg(p.txid.left(16) + "...", p.state).arg(p.snapshotHeight).arg(p.votingStarts).arg(p.endHeight)
                                 .arg(amountText(p.yes, e.units), amountText(p.no, e.units), amountText(p.abstain, e.units), amountText(p.eligible, e.units))
                                 .arg(QString::number(p.quorum / 100.0, 'f', 2), QString::number(p.threshold / 100.0, 'f', 2))
                                 .arg(p.fExecuted ? tr("Executed.") : p.fPassed ? tr("It passes as things stand.") : tr("It does not pass as things stand.")));
        const bool fVoting = next >= p.votingStarts && next <= p.endHeight;
        const VaultAssetSource* from = source(voteFrom);
        // A token-controlled address may have voted weight with units it no longer has: then a coin of it signs
        const bool fCanVote = from ? (from->units.value(e.name) > 0 || from->coins > 0) : e.held > 0;
        for (QPushButton* b : {buttonYes, buttonNo, buttonAbstain})
            b->setEnabled(fUsable && fVoting && fCanVote);
        buttonExecute->setEnabled(fUsable && e.fOwner && p.fExecutable && e.pendingTxid.isEmpty());
        if (e.pendingTxid.isEmpty())
            buttonExecute->setToolTip(tr("Owner: carry out the action of the passed vote"));
        else
            buttonExecute->setToolTip(tr("An operation of this vault is waiting to be mined: a vault takes one at a time"));
    }
    const bool fOpen = e.fProposal && next <= e.proposal.endHeight;
    QString problem;
    if (!e.fOwner)
        problem = tr("Proposing needs the owner token %1 in this wallet.").arg(e.ownerToken);
    else if (fOpen)
        problem = tr("The vault's vote is open until block %1.").arg(e.proposal.endHeight);
    else if (type == "zero_remint" && !(e.fRemintable && e.fZeroRemintByVote))
        problem = tr("This vault doesn't allow a remint at zero value.");
    else if (type == "terms" && !e.fTermsByVote)
        problem = tr("This vault doesn't let holders change its terms.");
    else if (type != "terms" && parseAmount(voteAmount->text(), type == "withdraw" ? 8 : e.units) <= 0)
        problem = tr("Enter the amount.");
    else if (type == "terms" && !voteRate->text().trimmed().isEmpty() && !backend->checkAddress(voteInterestAddress->text().trimmed()))
        problem = tr("New terms with interest or demurrage need an interest address.");
    if (problem.isEmpty()) {
        VaultAssetRequest r;
        r.op = VaultAssetRequest::Propose;
        r.name = e.name;
        r.actionType = type;
        r.actionAmount = parseAmount(voteAmount->text(), type == "withdraw" ? 8 : e.units);
        r.period = votePeriod->value();
        r.rate = voteRate->text().trimmed().isEmpty() ? 0 : (voteRate->text().trimmed().startsWith('-') ? -ParseRate(voteRate->text().trimmed().mid(1)) : ParseRate(voteRate->text()));
        r.interestAddress = voteInterestAddress->text().trimmed();
        QString error;
        const QString hash = backend->actionHash(r, error);
        voteHash->setText(hash.isEmpty() ? error : tr("Action hash (the proposal's document hash): %1").arg(hash));
        problem = hash.isEmpty() ? error : QString();
    } else {
        voteHash->clear();
    }
    setWarning(voteWarning, problem);
    buttonPropose->setEnabled(fUsable && problem.isEmpty());
}

bool VaultAssetsPage::confirm(const QString& title, const QList<QPair<QString, QString> >& rows, const QStringList& notes)
{
    strLastQuestion = question(title, rows, notes);
    if (nAutoConfirm >= 0)
        return nAutoConfirm == QMessageBox::Yes;
    SendConfirmationDialog confirmation(title, strLastQuestion, confirmDelay, this);
    confirmation.setObjectName("confirmVaultAsset");
    confirmation.exec();
    return confirmation.result() == QMessageBox::Yes;
}

void VaultAssetsPage::send(const VaultAssetRequest& request)
{
    if (!backend)
        return;
    std::shared_ptr<void> unlocked = backend->unlockWallet();
    if (!unlocked)
        return;
    if (backend->startSend(request))
        actionResult->setText(tr("Working..."));
    updateDetails();
    updateIssueForm();
}

void VaultAssetsPage::act(VaultAssetRequest::Operation op)
{
    if (!backend)
        return;
    VaultAssetRequest r;
    r.op = op;
    QList<QPair<QString, QString> > rows;
    QStringList notes;
    QString title;
    if (op == VaultAssetRequest::Issue) {
        r.name = issueName->currentText();
        r.units = issueUnits->value();
        r.amount = parseAmount(issueQty->text(), r.units);
        r.fund = parseAmount(issueFund->text(), 8);
        r.reserve = issueReserve->text().trimmed().isEmpty() ? 0 : parseAmount(issueReserve->text(), 8);
        r.address = issueAddress->text().trimmed();
        r.fRemintable = issueRemintable->isChecked();
        r.fUnmeltByVote = issueUnmeltByVote->isChecked();
        r.fZeroRemintByVote = issueZeroRemint->isChecked();
        r.fTermsByVote = issueTermsByVote->isChecked();
        r.fMetadataMutable = issueMetadataMutable->isChecked();
        r.ipfsHash = issueHash->text().trimmed();
        const QString kind = issueKind->currentData().toString();
        if (kind != "none") {
            const qint64 sign = kind == "demurrage" ? -1 : 1;
            r.period = issuePeriod->value();
            r.rate = sign * (issueRate->text().trimmed().isEmpty() ? 0 : ParseRate(issueRate->text()));
            r.fixed = sign * (issueFixed->text().trimmed().isEmpty() ? 0 : parseAmount(issueFixed->text(), 8));
            r.interestAddress = issueInterestAddress->text().trimmed();
        }
        r.quorumMin = issueQuorum->value();
        r.thresholdMin = issueThreshold->value();
        title = tr("Issue a vault asset?");
        rows << qMakePair(tr("Vault:"), r.name) << qMakePair(tr("Units:"), amountText(r.amount, r.units))
             << qMakePair(tr("Fund:"), backend->formatCoins(r.fund)) << qMakePair(tr("Reserve:"), backend->formatCoins(r.reserve));
        if (kind != "none")
            rows << qMakePair(tr("Interest:"), tr("%1% and %2 per %3 blocks").arg(PercentText(r.rate), backend->formatCoins(r.fixed)).arg(r.period));
        notes << tr("The fund and the reserve are held by the network: no key can spend them. Coins leave the fund only when units are melted, and the reserve only as interest or to the interest address.");
        if (kind != "none") {
            notes << tr("The interest terms can only change by a holder vote, and only if you allow it now. Rights can only be made stricter later.");
            notes << tr("Interest is paid from the reserve only: when it is empty, nothing is paid. Paying interest on a token may have legal consequences where you live.");
        } else {
            notes << tr("Rights can only be made stricter later.");
        }
    } else if (op == VaultAssetRequest::Propose) {
        const int n = selectedEntry();
        if (n < 0)
            return;
        const VaultAssetEntry& e = entries[n];
        r.name = e.name;
        r.actionType = voteAction->currentData().toString();
        r.actionAmount = parseAmount(voteAmount->text(), r.actionType == "withdraw" ? 8 : e.units);
        r.period = votePeriod->value();
        r.rate = voteRate->text().trimmed().isEmpty() ? 0 : (voteRate->text().trimmed().startsWith('-') ? -ParseRate(voteRate->text().trimmed().mid(1)) : ParseRate(voteRate->text()));
        r.interestAddress = voteInterestAddress->text().trimmed();
        r.snapshotDelay = voteDelay->value();
        r.duration = voteDuration->value();
        title = tr("Start a binding vote?");
        rows << qMakePair(tr("Vault:"), r.name) << qMakePair(tr("Action:"), voteAction->currentText());
        if (r.actionType != "terms")
            rows << qMakePair(tr("Amount:"), r.actionType == "withdraw" ? backend->formatCoins(r.actionAmount) : amountText(r.actionAmount, e.units));
        else
            rows << qMakePair(tr("New terms:"), tr("%1% per %2 blocks").arg(PercentText(r.rate)).arg(r.period));
        notes << tr("Holders vote with what they hold after the snapshot block. If the vote passes, you can carry out exactly this action once.");
    } else if (op == VaultAssetRequest::Execute) {
        const int n = selectedEntry();
        if (n < 0 || !entries[n].fProposal)
            return;
        const VaultAssetEntry& e = entries[n];
        r.name = e.name;
        r.proposal = e.proposal.txid;
        r.actionType = voteAction->currentData().toString();
        r.actionAmount = parseAmount(voteAmount->text(), r.actionType == "withdraw" ? 8 : e.units);
        r.period = votePeriod->value();
        r.rate = voteRate->text().trimmed().isEmpty() ? 0 : (voteRate->text().trimmed().startsWith('-') ? -ParseRate(voteRate->text().trimmed().mid(1)) : ParseRate(voteRate->text()));
        r.interestAddress = voteInterestAddress->text().trimmed();
        r.address = actionAddress->text().trimmed();
        title = tr("Carry out the action of the vote?");
        rows << qMakePair(tr("Vault:"), r.name) << qMakePair(tr("Action:"), voteAction->currentText());
        notes << tr("The action must be the one voted on: the network checks its hash.");
    } else {
        const int n = selectedEntry();
        if (n < 0)
            return;
        const VaultAssetEntry& e = entries[n];
        r.name = e.name;
        const bool fUnits = op == VaultAssetRequest::Melt || op == VaultAssetRequest::Unmelt || op == VaultAssetRequest::Remint;
        r.amount = parseAmount(actionAmount->text(), fUnits ? e.units : 8);
        r.address = actionAddress->text().trimmed();
        if (r.amount <= 0) {
            actionResult->setText(tr("Enter the amount first."));
            return;
        }
        if (!r.address.isEmpty() && !backend->checkAddress(r.address)) {
            actionResult->setText(tr("The address is not valid."));
            return;
        }
        QString problem;
        if ((op == VaultAssetRequest::Melt || op == VaultAssetRequest::TopUp) && !takeFrom(actionFrom, actionRoots, r, problem)) {
            actionResult->setText(problem);
            return;
        }
        if (!r.from.isEmpty()) {
            rows << qMakePair(tr("From:"), r.from);
            notes << tr("The token-controlled address pays%1; change goes back to it. This wallet signs for its tokens; if other holders' tokens are needed, you get a PSBT for them to sign in turn.")
                         .arg(op == VaultAssetRequest::Melt ? tr(" with its units, and the payout goes to it unless you give a recipient") : QString());
        }
        const QString units = amountText(r.amount, e.units), coins = backend->formatCoins(r.amount);
        const qint64 face = e.circulating > 0 ? (qint64)((__int128)r.amount * e.fund / e.circulating) : 0;
        switch (op) {
        case VaultAssetRequest::Melt:
            title = tr("Melt units?");
            rows << qMakePair(tr("Melt:"), units + " " + e.name) << qMakePair(r.from.isEmpty() || !r.address.isEmpty() ? tr("You receive about:") : tr("It receives about:"), backend->formatCoins(r.amount >= e.circulating ? e.fund : face));
            notes << tr("The units leave circulation; the payout is their face value rounded down, less the fee. This can't be undone by you: only the owner can unmelt.");
            break;
        case VaultAssetRequest::Unmelt:
        case VaultAssetRequest::Remint:
            title = op == VaultAssetRequest::Unmelt ? tr("Unmelt units?") : tr("Remint units?");
            rows << qMakePair(tr("New units:"), units + " " + e.name) << qMakePair(tr("You pay into the fund about:"), backend->formatCoins(face));
            if (op == VaultAssetRequest::Remint)
                notes << tr("Reminting burns 100 coins.");
            notes << tr("The payment is their face value rounded up; it stays in the fund for all holders.");
            break;
        case VaultAssetRequest::TopUp:
            title = tr("Top up the fund?");
            rows << qMakePair(tr("Add to the fund of %1:").arg(e.name), coins);
            notes << tr("The coins become part of the face value of the units. You can only get them back by holding and melting units.");
            break;
        case VaultAssetRequest::Reserve:
            title = tr("Fund the reserve?");
            rows << qMakePair(tr("Add to the reserve of %1:").arg(e.name), coins);
            notes << tr("Interest is paid from the reserve. While interest is paid, the reserve can only be withdrawn by a holder vote.");
            break;
        case VaultAssetRequest::Withdraw:
            title = tr("Withdraw from the reserve?");
            rows << qMakePair(tr("Withdraw:"), coins) << qMakePair(tr("To:"), e.interestAddress.isEmpty() ? tr("a new address of this wallet") : e.interestAddress);
            break;
        default:
            return;
        }
    }
    if (confirm(title, rows, notes))
        send(r);
}

void VaultAssetsPage::sent(const VaultAssetRequest& request, const QString& txid, const QString& detail, const QString& error)
{
    if (!error.isEmpty()) {
        actionResult->setText(tr("Not sent: %1").arg(error));
        if (nAutoConfirm < 0)
            QMessageBox::critical(this, tr("Vault assets"), tr("The transaction couldn't be sent: %1").arg(error), QMessageBox::Ok);
    } else {
        actionResult->setText(tr("Sent %1: %2%3").arg(request.name, txid, detail.isEmpty() ? QString() : " (" + detail + ")"));
        if (request.op == VaultAssetRequest::Issue) {
            issueQty->clear();
            issueFund->clear();
            issueReserve->clear();
        }
        actionAmount->clear();
    }
    updateDetails();
    updateIssueForm();
}

void VaultAssetsPage::fillSources(QComboBox* box)
{
    QList<QPair<QString, QString> > items;
    items << qMakePair(tr("This wallet's addresses"), QString());
    // Only those with something to act with: a wallet also watches an address for each token it issued
    for (const VaultAssetSource& s : sources)
        if (s.coins > 0 || !s.units.isEmpty())
            items << qMakePair(tr("Token-controlled address %1 (%2 of %3)").arg(s.address).arg(s.required).arg(s.names.size()), s.address);
    setItems(box, items);
    box->setEnabled(items.size() > 1);
}

const VaultAssetSource* VaultAssetsPage::source(QComboBox* box) const
{
    const QString address = box->currentData().toString();
    for (const VaultAssetSource& s : sources)
        if (!address.isEmpty() && s.address == address)
            return &s;
    return nullptr;
}

bool VaultAssetsPage::takeFrom(QComboBox* box, QLineEdit* roots, VaultAssetRequest& request, QString& problem) const
{
    const VaultAssetSource* from = source(box);
    if (!from)
        return true;
    request.from = from->address;
    if (from->opensAlone())
        return true;
    for (const QString& item : roots->text().split(',', QString::SkipEmptyParts)) {
        const QStringList parts = item.simplified().split(' ');
        const QStringList place = parts.value(1).split(':');
        bool fNumber = false;
        place.value(1).toInt(&fNumber);
        if (parts.size() != 2 || !from->names.contains(parts[0]) || from->held.contains(parts[0]) || place.size() != 2 || place[0].size() != 64 || !fNumber) {
            problem = tr("This is not a token of the token-controlled address and its place (NAME! txid:n): %1").arg(item.trimmed());
            return false;
        }
        request.roots[parts[0]] = parts[1];
    }
    if (from->held.size() + request.roots.size() < from->required) {
        problem = tr("%1 of its tokens have to sign; this wallet holds %2. Enter where the others are.").arg(from->required).arg(from->held.size());
        return false;
    }
    return true;
}

void VaultAssetsPage::updateFrom(QComboBox* box, QLineEdit* roots, QLabel* note)
{
    const VaultAssetSource* from = source(box);
    roots->setEnabled(from && !from->opensAlone());
    if (!from) {
        note->setText(sources.isEmpty() ? QString() : tr("Or choose a token-controlled address that this wallet watches."));
        return;
    }
    QStringList others;
    for (const QString& name : from->names)
        if (!from->held.contains(name))
            others << name;
    note->setText(from->opensAlone() ?
        tr("This wallet holds %1 of its tokens: enough to send it at once.").arg(from->held.join(", ")) :
        tr("It needs %1 of %2. This wallet signs for %3; you get a PSBT that the holders of %4 sign in turn (Token-controlled addresses > Co-sign).")
            .arg(from->required).arg(from->names.join(", "), from->held.isEmpty() ? tr("none") : from->held.join(", "), others.join(", ")));
}

void VaultAssetsPage::signaturesNeeded(const VaultAssetRequest& request, const QString& psbt, const QStringList& tokens, const QString& detail)
{
    strLastPsbt = psbt;
    const QString text = tr("%1 from %2 is signed for this wallet's tokens%3. The holders of the other tokens it needs (of %4) sign it in turn: give them this PSBT. They open it in Token-controlled addresses > Co-sign, check it, sign and send it.")
                             .arg(request.name, request.from, detail.isEmpty() ? QString() : " (" + detail + ")", tokens.join(", "));
    actionResult->setText(tr("%1: waiting for the other holders' signatures (tokens %2).").arg(request.name, tokens.join(", ")));
    if (nAutoConfirm < 0) {
        QDialog dialog(this);
        dialog.setObjectName("vaultAssetPsbtDialog");
        dialog.setWindowTitle(tr("Other holders sign"));
        QLabel* label = new QLabel(text, &dialog);
        label->setWordWrap(true);
        QPlainTextEdit* edit = new QPlainTextEdit(psbt, &dialog);
        edit->setObjectName("vaultAssetPsbt");
        edit->setAccessibleName(tr("PSBT"));
        edit->setReadOnly(true);
        QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
        QPushButton* copy = buttons->addButton(tr("&Copy"), QDialogButtonBox::ActionRole);
        copy->setObjectName("vaultAssetPsbtCopy");
        QPushButton* save = buttons->addButton(tr("&Save file..."), QDialogButtonBox::ActionRole);
        save->setObjectName("vaultAssetPsbtSave");
        QPushButton* cosign = buttons->addButton(tr("&Open in Co-sign"), QDialogButtonBox::ActionRole);
        cosign->setObjectName("vaultAssetPsbtCosign");
        cosign->setVisible(receivers(SIGNAL(cosignRequested(QString))) > 0);
        connect(copy, &QPushButton::clicked, [psbt]() { QApplication::clipboard()->setText(psbt); });
        connect(save, &QPushButton::clicked, [psbt, &dialog]() {
            const QString file = GUIUtil::getSaveFileName(&dialog, tr("Save PSBT"), QString(), tr("Partially signed transaction (*.psbt)"), nullptr);
            QFile out(file);
            if (!file.isEmpty() && (!out.open(QIODevice::WriteOnly) || out.write(QByteArray::fromBase64(psbt.toLatin1())) < 0))
                QMessageBox::critical(&dialog, tr("Save PSBT"), tr("The file couldn't be written."));
        });
        connect(cosign, &QPushButton::clicked, [this, psbt, &dialog]() { Q_EMIT cosignRequested(psbt); dialog.accept(); });
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QVBoxLayout* layout = new QVBoxLayout(&dialog);
        layout->addWidget(label);
        layout->addWidget(edit, 1);
        layout->addWidget(buttons);
        dialog.resize(fontMetrics().averageCharWidth() * 90, fontMetrics().height() * 22);
        dialog.exec();
    }
    actionAmount->clear();
    updateDetails();
}

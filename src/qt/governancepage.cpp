// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "governancepage.h"

#include "assetamount.h"
#include "assetlistmodel.h"
#include "assetwidgets.h"
#include "guiutil.h"
#include "sendcoinsdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegExp>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace AssetWidgets;

enum ProposalColumn { PROPOSAL_TITLE, PROPOSAL_AMOUNT, PROPOSAL_STATUS, PROPOSAL_TURNOUT, PROPOSAL_YES, PROPOSAL_NO, PROPOSAL_ENDS };

static const int COIN_DECIMALS = 8;
static const int MAX_TITLE = 64;

GovernancePage::GovernancePage(const PlatformStyle* _platformStyle, QWidget* parent) :
    AssetPage(_platformStyle, tr("Governance"), tr("Asset fees are split: part is burned, part goes to a pool that pays future miners block by block, and part to a community fund. The fund pays only proposals that pass a vote of the coin holders."), parent),
    confirmDelay(SEND_CONFIRM_DELAY),
    backend(nullptr)
{
    proposalModel = new AssetListModel(QStringList() << tr("Proposal") << tr("Amount") << tr("Status") << tr("Turnout") << tr("Yes") << tr("No") << tr("Next step at block"),
        QList<int>() << PROPOSAL_AMOUNT << PROPOSAL_TURNOUT << PROPOSAL_YES << PROPOSAL_NO << PROPOSAL_ENDS, this);
    proposalProxy = new AssetListProxy(this);
    proposalProxy->setSourceModel(proposalModel);

    addHeader(createHeader());
    addTab(createProposals(), tr("&Proposals"));
    addTab(createPropose(), tr("&New proposal"), true);
    addTab(createDonate(), tr("D&onate"), true);
    tabs()->setObjectName("governanceTabs");

    updateDetails();
    updateForms();
    updateSplit();
}

QWidget* GovernancePage::createHeader()
{
    QWidget* header = new QWidget(this);
    tileFund = text("tileFund", header);
    tileCap = text("tileCap", header);
    tilePool = text("tilePool", header);
    tileTotals = text("tileTotals", header);
    QGridLayout* grid = new QGridLayout(header);
    grid->setContentsMargins(0, 0, 0, 0);
    int column = 0;
    for (QLabel* tile : {tileFund, tileCap, tilePool, tileTotals}) {
        tile->setTextFormat(Qt::RichText);
        tile->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        grid->addWidget(tile, 0, column);
        grid->setColumnStretch(column++, 1);
    }
    return header;
}

QWidget* GovernancePage::createProposals()
{
    QWidget* page = new QWidget(this);
    proposalHelp = text("proposalHelp", page);
    proposalFilter = new QComboBox(page);
    proposalFilter->setObjectName("proposalFilter");
    proposalFilter->setAccessibleName(tr("Show proposals"));
    proposalFilter->addItem(tr("Open proposals"), "open");
    proposalFilter->addItem(tr("All proposals"), "");
    for (const QString& status : {"voting", "objection", "payable", "executed", "rejected", "vetoed", "expired"})
        proposalFilter->addItem(statusText(status), status);
    proposalView = table("proposalView", tr("Proposals"), proposalProxy, page);
    proposalView->sortByColumn(PROPOSAL_ENDS, Qt::AscendingOrder);
    const int nChar = proposalView->fontMetrics().averageCharWidth();
    proposalView->setColumnWidth(PROPOSAL_TITLE, nChar * 34);
    proposalView->setColumnWidth(PROPOSAL_AMOUNT, nChar * 18);
    proposalView->setColumnWidth(PROPOSAL_STATUS, nChar * 22);
    proposalView->setColumnWidth(PROPOSAL_TURNOUT, nChar * 12);
    proposalView->setColumnWidth(PROPOSAL_YES, nChar * 18);
    proposalView->setColumnWidth(PROPOSAL_NO, nChar * 18);
    proposalView->setEmptyText(tr("No proposal to show. Anyone can propose a payment from the community fund on the New proposal tab."));

    QGroupBox* group = new QGroupBox(tr("Selected proposal"), page);
    proposalDetails = text("proposalDetails", group);
    proposalDetails->setTextFormat(Qt::RichText);
    proposalResult = text("proposalResult", group);
    buttonYes = button("buttonYes", tr("Vote &yes"), tr("Vote with every coin of this wallet that is older than the proposal"), group);
    buttonNo = button("buttonNo", tr("Vot&e no"), tr("Vote against with every coin of this wallet that is older than the proposal"), group);
    buttonAbstain = button("buttonAbstain", tr("&Abstain"), tr("Count towards the turnout without taking a side"), group);
    buttonExecute = button("buttonExecute", tr("Pay the p&roposal..."), tr("Pay a proposal that passed from the fund; this wallet pays the transaction fee"), group);
    checkVeto = new QCheckBox(tr("The blocks this node &mines veto it"), group);
    checkVeto->setObjectName("checkVeto");
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonYes);
    buttons->addWidget(buttonNo);
    buttons->addWidget(buttonAbstain);
    buttons->addStretch(1);
    buttons->addWidget(buttonExecute);
    QVBoxLayout* groupLayout = new QVBoxLayout(group);
    groupLayout->addWidget(proposalDetails);
    groupLayout->addWidget(proposalResult);
    groupLayout->addLayout(buttons);
    groupLayout->addWidget(checkVeto);

    QHBoxLayout* top = new QHBoxLayout();
    top->addWidget(proposalHelp, 1);
    top->addWidget(proposalFilter);
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(top);
    layout->addWidget(proposalView, 1);
    layout->addWidget(group);

    connect(proposalFilter, SIGNAL(currentIndexChanged(int)), this, SLOT(reload()));
    connect(proposalView->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(updateDetails()));
    connect(buttonYes, &QPushButton::clicked, [this]() { voteClicked("yes"); });
    connect(buttonNo, &QPushButton::clicked, [this]() { voteClicked("no"); });
    connect(buttonAbstain, &QPushButton::clicked, [this]() { voteClicked("abstain"); });
    connect(buttonExecute, SIGNAL(clicked()), this, SLOT(executeClicked()));
    connect(checkVeto, SIGNAL(clicked(bool)), this, SLOT(vetoClicked(bool)));
    return page;
}

QWidget* GovernancePage::createPropose()
{
    QWidget* page = new QWidget(this);
    formAmount = line("formAmount", tr("Coins the fund is to pay"), page);
    formPayee = line("formPayee", tr("The address that gets them"), page);
    formTitle = line("formTitle", tr("Up to 64 plain characters"), page, false);
    formTitle->setMaxLength(MAX_TITLE);
    formHash = line("formHash", tr("SHA-256 of the full proposal document, 64 hex digits"), page);
    formText = text("formText", page);
    formWarning = warning("formWarning", page);
    buttonPropose = button("buttonPropose", tr("Re&view and propose..."), tr("Show the deposit and the timeline and ask before anything is sent"), page);

    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("A&mount:"), formAmount);
    addRow(form, tr("Pa&yee:"), formPayee);
    addRow(form, tr("&Title:"), formTitle);
    addRow(form, tr("&Document hash:"), formHash);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonPropose);
    buttons->addStretch(1);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addWidget(formWarning);
    layout->addWidget(formText);
    layout->addLayout(buttons);
    layout->addStretch(1);

    for (QLineEdit* edit : {formAmount, formPayee, formTitle, formHash})
        connect(edit, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(buttonPropose, SIGNAL(clicked()), this, SLOT(proposeClicked()));
    return page;
}

QWidget* GovernancePage::createDonate()
{
    QWidget* page = new QWidget(this);
    donateTarget = new QComboBox(page);
    donateTarget->setObjectName("donateTarget");
    donateTarget->addItem(tr("Community fund"), "fund");
    donateTarget->addItem(tr("Future-miner pool"), "pool");
    donateAmount = line("donateAmount", tr("Coins to give"), page);
    donateText = text("donateText", page);
    buttonDonate = button("buttonDonate", tr("Re&view and donate..."), tr("Ask before anything is sent"), page);
    QGroupBox* split = new QGroupBox(tr("Where an asset fee goes"), page);
    splitFee = line("splitFee", tr("An asset fee in coins, for example 500"), split);
    splitText = text("splitText", split);
    QFormLayout* splitForm = new QFormLayout(split);
    splitForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(splitForm, tr("Fee to &split:"), splitFee);
    splitForm->addRow(splitText);

    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("&To:"), donateTarget);
    addRow(form, tr("Amo&unt:"), donateAmount);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonDonate);
    buttons->addStretch(1);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addWidget(donateText);
    layout->addLayout(buttons);
    layout->addWidget(split);
    layout->addStretch(1);

    connect(splitFee, SIGNAL(textChanged(QString)), this, SLOT(updateSplit()));
    connect(donateTarget, SIGNAL(currentIndexChanged(int)), this, SLOT(updateForms()));
    connect(donateAmount, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(buttonDonate, SIGNAL(clicked()), this, SLOT(donateClicked()));
    return page;
}

void GovernancePage::setBackend(GovernanceBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        connect(backend, &GovernanceBackend::statusChanged, this, &GovernancePage::updateStatus);
        connect(backend, &GovernanceBackend::changed, this, &GovernancePage::reload);
        connect(backend, &GovernanceBackend::finished, this, &GovernancePage::finished);
    }
    updateStatus();
}

void GovernancePage::showTab(int index)
{
    tabs()->setCurrentIndex(index);
}

void GovernancePage::showEvent(QShowEvent* event)
{
    AssetPage::showEvent(event);
    updateStatus();
}

void GovernancePage::updateStatus()
{
    if (!backend)
        return;
    setFeatureStatus(backend->status());
    reload();
}

QString GovernancePage::statusText(const QString& status)
{
    if (status == "voting")
        return tr("Voting");
    if (status == "objection")
        return tr("Passed, objection window");
    if (status == "payable")
        return tr("Passed, can be paid");
    if (status == "executed")
        return tr("Paid");
    if (status == "rejected")
        return tr("Rejected");
    if (status == "vetoed")
        return tr("Vetoed by miners");
    if (status == "expired")
        return tr("Expired, not paid");
    return status;
}

//
// The figures and the proposals
//

int GovernancePage::selectedEntry() const
{
    const int n = selectedRow(proposalView);
    return n < entries.size() ? n : -1;
}

void GovernancePage::reload()
{
    if (!backend)
        return;

    const bool fUsable = featureStatus().usable();
    summary = backend->summary();
    const int n = selectedEntry();
    const QString selected = n >= 0 ? entries[n].txid : QString();
    const QString filter = proposalFilter->currentData().toString();
    entries.clear();
    if (fUsable) {
        for (const FundProposalEntry& entry : backend->proposals()) {
            const bool fOpen = entry.status == "voting" || entry.status == "objection" || entry.status == "payable";
            if (filter.isEmpty() || entry.status == filter || (filter == "open" && fOpen))
                entries.append(entry);
        }
    }

    auto coins = [this](qint64 amount) { return backend->formatCoins(amount); };
    auto tile = [](const QString& title, const QStringList& lines) {
        return "<b>" + GUIUtil::HtmlEscape(title) + "</b><br />" + lines.join("<br />");
    };
    tileFund->setText(tile(tr("Community fund"), QStringList() << coins(summary.fundBalance) << tr("%1 open proposals of at most %2").arg(summary.open).arg(summary.maxOpen)));
    tileCap->setText(tile(tr("This period"), QStringList() << tr("Cap %1").arg(coins(summary.cap)) << tr("Paid %1").arg(coins(summary.spent)) << tr("Can still pay %1").arg(coins(summary.available)) << tr("Ends at block %1").arg(summary.periodEnds)));
    tilePool->setText(tile(tr("Future-miner pool"), QStringList() << coins(summary.poolBalance) << tr("Next block pays %1").arg(coins(summary.nextPayout)) << tr("Paid to miners %1").arg(coins(summary.poolPaid))));
    tileTotals->setText(tile(tr("Asset fees since activation"), QStringList() << coins(summary.fees)
        << tr("Burned %1 (%2%)").arg(coins(summary.burned)).arg(summary.burnShare) << tr("To the pool %1 (%2%)").arg(coins(summary.toPool)).arg(summary.poolShare)
        << tr("To the fund %1 (%2%)").arg(coins(summary.toFund)).arg(summary.fundShare)));
    for (QLabel* label : {tileFund, tileCap, tilePool, tileTotals})
        label->setVisible(fUsable);
    proposalHelp->setText(tr("Coin holders vote with coins that are older than a proposal; a vote spends them back to this wallet. A proposal passes with a turnout of %1% of the coin supply and %2% yes. Miners can then object for %3 blocks; after that anyone can have it paid, within the cap.")
        .arg(summary.quorumBps / 100.0).arg(summary.thresholdBps / 100.0).arg(summary.objectionBlocks));

    QList<AssetListRow> rows;
    for (const FundProposalEntry& entry : entries) {
        AssetListRow row;
        row.id = entry.txid;
        const int nEnds = entry.status == "voting" ? entry.voteEnd : entry.status == "objection" ? entry.objectionEnd : entry.status == "payable" ? entry.executeEnd : entry.executedHeight > 0 ? entry.executedHeight : entry.executeEnd;
        const qint64 nTurnout = entry.quorum > 0 ? entry.cast() * 100 / entry.quorum : 0;
        row.texts << entry.title << AssetAmount::format(entry.amount, COIN_DECIMALS, true) << statusText(entry.status) << tr("%1% of quorum").arg(nTurnout)
                  << AssetAmount::format(entry.yes, COIN_DECIMALS, true) << AssetAmount::format(entry.no, COIN_DECIMALS, true) << QString::number(nEnds);
        row.keys << QVariant() << (qlonglong)entry.amount << QVariant() << (qlonglong)nTurnout << (qlonglong)entry.yes << (qlonglong)entry.no << nEnds;
        row.toolTip = entry.txid;
        rows.append(row);
    }
    proposalModel->setRows(rows);
    const int nRow = selected.isEmpty() ? -1 : proposalModel->rowOf(selected);
    if (nRow >= 0)
        proposalView->selectRow(proposalProxy->mapFromSource(proposalModel->index(nRow, 0)).row());
    updateDetails();
    updateForms();
}

void GovernancePage::updateDetails()
{
    const int n = selectedEntry();
    const bool fBusy = !backend || backend->isWorking() || !featureStatus().usable();
    if (n < 0) {
        proposalDetails->setText(tr("Select a proposal to see its timeline and to vote."));
        for (QPushButton* button : {buttonYes, buttonNo, buttonAbstain, buttonExecute})
            button->setEnabled(false);
        checkVeto->setChecked(false);
        checkVeto->setEnabled(false);
        return;
    }
    const FundProposalEntry& e = entries[n];
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Title:"), e.title);
    rows << qMakePair(tr("Amount:"), backend->formatCoins(e.amount));
    rows << qMakePair(tr("Payee:"), e.payee);
    rows << qMakePair(tr("Document hash:"), e.documentHash);
    rows << qMakePair(tr("Proposal:"), e.txid);
    rows << qMakePair(tr("Timeline:"), tr("proposed at block %1, voting until %2, objections until %3, can be paid until %4").arg(e.height).arg(e.voteEnd).arg(e.objectionEnd).arg(e.executeEnd));
    rows << qMakePair(tr("Votes:"), tr("yes %1, no %2, abstain %3; quorum %4 %5").arg(backend->formatCoins(e.yes), backend->formatCoins(e.no), backend->formatCoins(e.abstain), backend->formatCoins(e.quorum), e.fQuorumMet ? tr("(met)") : tr("(not met)")));
    const bool fVetoed = backend->vetoes().contains(e.txid);
    rows << qMakePair(tr("Miner vetoes:"), tr("%1 of %2 needed").arg(e.vetoes).arg(e.vetoNeeded) + (fVetoed ? tr("; this node vetoes it") : QString()));
    if (e.executedHeight > 0)
        rows << qMakePair(tr("Paid at block:"), QString::number(e.executedHeight));
    QString html = "<table>";
    for (const auto& row : rows)
        html += QString("<tr><td>%1&nbsp;</td><td>%2</td></tr>").arg(GUIUtil::HtmlEscape(row.first), GUIUtil::HtmlEscape(row.second));
    proposalDetails->setText(html + "</table>");
    const bool fVoting = e.status == "voting" && summary.height >= e.height;
    for (QPushButton* button : {buttonYes, buttonNo, buttonAbstain})
        button->setEnabled(!fBusy && fVoting);
    buttonExecute->setEnabled(!fBusy && e.status == "payable" && e.amount <= summary.available);
    // Miners veto in the objection window; a vetoed proposal stays marked so the veto can be taken back
    checkVeto->setVisible(e.vetoNeeded > 0);
    checkVeto->setChecked(fVetoed);
    checkVeto->setEnabled(featureStatus().usable() && (e.status == "objection" || fVetoed));
    checkVeto->setToolTip(e.status == "objection" ? tr("Blocks this node builds (generate, getblocktemplate) carry a veto of this proposal until the objection window ends. Kept until the node stops; -fundveto=<txid> keeps it across restarts.")
                                                  : tr("Miners can only veto a proposal that passed, in its objection window (until block %1).").arg(e.objectionEnd));
    buttonExecute->setToolTip(e.status == "payable" && e.amount > summary.available ? tr("The fund can pay %1 more in this period, which ends at block %2.").arg(backend->formatCoins(summary.available)).arg(summary.periodEnds)
                                                                                   : tr("Pay a proposal that passed from the fund; this wallet pays the transaction fee"));
}

void GovernancePage::updateForms()
{
    const bool fUsable = backend && featureStatus().usable() && !backend->isWorking();
    QString problem;
    qint64 amount = 0;
    if (!formAmount->text().isEmpty() && (!AssetAmount::parse(formAmount->text(), COIN_DECIMALS, amount) || amount <= 0))
        problem = tr("The amount is not a number of coins.");
    else if (!formPayee->text().isEmpty() && backend && !backend->checkAddress(formPayee->text().trimmed()))
        problem = tr("The payee is not an address of this network.");
    else if (!formTitle->text().isEmpty() && QRegExp("[\\x20-\\x7e]{1,64}").exactMatch(formTitle->text()) == false)
        problem = tr("The title can only have plain characters (no accents or emoji).");
    else if (!formHash->text().isEmpty() && !QRegExp("[0-9a-fA-F]{64}").exactMatch(formHash->text().trimmed()))
        problem = tr("The document hash has 64 hex digits.");
    setWarning(formWarning, problem);
    const bool fComplete = amount > 0 && !formPayee->text().isEmpty() && !formTitle->text().isEmpty() && !formHash->text().isEmpty();
    buttonPropose->setEnabled(fUsable && problem.isEmpty() && fComplete && summary.open < summary.maxOpen);
    if (backend && formText->property("result").toString().isEmpty())
        formText->setText(tr("A proposal carries a deposit of %1, which goes to the fund and is not returned. Voting takes %2 blocks, objections %3 more; a proposal that passed can then be paid for %4 blocks.")
            .arg(backend->formatCoins(summary.deposit)).arg(summary.voteBlocks).arg(summary.objectionBlocks).arg(summary.executeBlocks));
    else
        formText->setText(formText->property("result").toString());

    qint64 donation = 0;
    const bool fDonation = AssetAmount::parse(donateAmount->text(), COIN_DECIMALS, donation) && donation > 0;
    buttonDonate->setEnabled(fUsable && fDonation);
    if (donateText->property("result").toString().isEmpty())
        donateText->setText(donateTarget->currentData().toString() == "pool" ? tr("Coins given to the pool are paid to miners, a small part with every block.")
                                                                             : tr("Coins given to the fund can only leave it through proposals that pass."));
    else
        donateText->setText(donateText->property("result").toString());
    updateDetails();
}

//
// Actions
//

bool GovernancePage::confirm(const QString& object, const QString& title, const QString& text, const QList<QPair<QString, QString> >& rows, const QStringList& notes)
{
    SendConfirmationDialog confirmation(title, question(text, rows, notes), confirmDelay, this);
    confirmation.setObjectName(object);
    confirmation.exec();
    return confirmation.result() == QMessageBox::Yes;
}

bool GovernancePage::begin()
{
    if (!backend || backend->isWorking())
        return false;
    unlocked = backend->unlockWallet();
    return (bool)unlocked;
}

void GovernancePage::voteClicked(const QString& choice)
{
    const int n = selectedEntry();
    if (n < 0 || !begin())
        return;
    const FundProposalEntry e = entries[n];
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Proposal:"), e.title) << qMakePair(tr("Amount:"), backend->formatCoins(e.amount)) << qMakePair(tr("Vote:"), choice == "yes" ? tr("Yes") : choice == "no" ? tr("No") : tr("Abstain"));
    QStringList notes;
    notes << tr("Every coin of this wallet that is older than block %1 votes. The coins are spent back to this wallet, in as many transactions as that takes; each pays a small fee.").arg(e.height);
    notes << tr("A wallet votes once per coin: coins that have voted are new and can't vote on this proposal again.");
    if (!confirm("confirmVote", tr("Confirm vote"), tr("Vote on this proposal?"), rows, notes) || !backend->startVote(e.txid, choice))
        unlocked.reset();
    updateForms();
}

void GovernancePage::executeClicked()
{
    const int n = selectedEntry();
    if (n < 0 || !begin())
        return;
    const FundProposalEntry e = entries[n];
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Proposal:"), e.title) << qMakePair(tr("Pays:"), backend->formatCoins(e.amount)) << qMakePair(tr("To:"), e.payee);
    if (!confirm("confirmExecute", tr("Confirm payment"), tr("Pay this proposal from the community fund?"), rows, QStringList() << tr("This wallet pays only the transaction fee.")) || !backend->startExecute(e.txid))
        unlocked.reset();
    updateForms();
}

void GovernancePage::proposeClicked()
{
    qint64 amount = 0;
    if (!buttonPropose->isEnabled() || !AssetAmount::parse(formAmount->text(), COIN_DECIMALS, amount) || !begin())
        return;
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Title:"), formTitle->text()) << qMakePair(tr("Amount:"), backend->formatCoins(amount)) << qMakePair(tr("Payee:"), formPayee->text().trimmed())
         << qMakePair(tr("Document hash:"), formHash->text().trimmed().toLower()) << qMakePair(tr("Deposit:"), backend->formatCoins(summary.deposit));
    QStringList notes;
    notes << tr("The deposit goes to the community fund and is not returned, whatever the result.");
    notes << tr("Voting starts with the next block and lasts %1 blocks. Publish the document so that voters can check it against the hash.").arg(summary.voteBlocks);
    if (!confirm("confirmPropose", tr("Confirm proposal"), tr("Send this proposal?"), rows, notes) || !backend->startPropose(amount, formPayee->text().trimmed(), formTitle->text(), formHash->text().trimmed().toLower()))
        unlocked.reset();
    updateForms();
}

void GovernancePage::donateClicked()
{
    qint64 amount = 0;
    if (!buttonDonate->isEnabled() || !AssetAmount::parse(donateAmount->text(), COIN_DECIMALS, amount) || !begin())
        return;
    const QString target = donateTarget->currentData().toString();
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("To:"), donateTarget->currentText()) << qMakePair(tr("Amount:"), backend->formatCoins(amount));
    if (!confirm("confirmDonate", tr("Confirm donation"), tr("Give these coins?"), rows, QStringList() << tr("A donation can't be taken back.")) || !backend->startDonate(target, amount))
        unlocked.reset();
    updateForms();
}

void GovernancePage::vetoClicked(bool fVeto)
{
    const int n = selectedEntry();
    if (n < 0 || !backend)
        return;
    QString error;
    if (!backend->setVeto(entries[n].txid, fVeto, error))
        QMessageBox::critical(this, tr("Governance"), tr("The veto couldn't be set: %1").arg(error), QMessageBox::Ok);
    updateDetails();
}

void GovernancePage::updateSplit()
{
    qint64 fee = 0, burn = 0, pool = 0, fund = 0;
    if (splitFee->text().trimmed().isEmpty())
        splitText->setText(tr("Type a fee to see how it is split."));
    else if (!AssetAmount::parse(splitFee->text().trimmed(), COIN_DECIMALS, fee) || fee <= 0)
        splitText->setText(tr("The fee is not a number of coins."));
    else if (!backend || !backend->feeSplit(fee, burn, pool, fund))
        splitText->setText(tr("The split can't be told now."));
    else
        splitText->setText(tr("Burned %1, to the future-miner pool %2, to the community fund %3.").arg(backend->formatCoins(burn), backend->formatCoins(pool), backend->formatCoins(fund)));
}

void GovernancePage::finished(int action, const QString& result, const QString& error)
{
    unlocked.reset();
    if (!error.isEmpty()) {
        updateForms();
        QMessageBox::critical(this, tr("Governance"), tr("It couldn't be sent: %1").arg(error), QMessageBox::Ok);
        return;
    }
    switch (action) {
    case GovernanceBackend::PROPOSE:
        formAmount->clear();
        formPayee->clear();
        formTitle->clear();
        formHash->clear();
        formText->setProperty("result", tr("Sent the proposal: %1. Voting starts with the block after the one it gets into.").arg(result));
        break;
    case GovernanceBackend::VOTE: {
        const QStringList parts = result.split(' ');
        proposalResult->setText(tr("Voted with %1 in %2 transactions.").arg(backend->formatCoins(parts.value(1).toLongLong()), parts.value(0)));
        break;
    }
    case GovernanceBackend::EXECUTE:
        proposalResult->setText(tr("Sent the payment: %1").arg(result));
        break;
    case GovernanceBackend::DONATE:
        donateAmount->clear();
        donateText->setProperty("result", tr("Sent the donation: %1").arg(result));
        break;
    }
    updateForms();
}

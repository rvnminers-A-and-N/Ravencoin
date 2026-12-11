// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "tokenvotepanel.h"

#include <algorithm>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRegExp>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTableView>
#include <QVBoxLayout>

static const qint64 TOKEN_COIN = 100000000;

static bool AskUser(QWidget* parent, const QString& title, const QString& text)
{
    return QMessageBox::question(parent, title, text, QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes;
}

static QLabel* Text(const QString& name, QWidget* parent)
{
    QLabel* label = new QLabel(parent);
    label->setObjectName(name);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

static QPushButton* Button(const QString& name, const QString& text, const QString& tip, QWidget* parent)
{
    QPushButton* button = new QPushButton(text, parent);
    button->setObjectName(name);
    button->setToolTip(tip);
    return button;
}

QString TokenVotePanel::amountText(qint64 amount)
{
    QString s = QString::number(amount / TOKEN_COIN);
    qint64 frac = amount % TOKEN_COIN;
    if (frac) {
        QString f = QString("%1").arg(frac, 8, 10, QChar('0'));
        while (f.endsWith('0'))
            f.chop(1);
        s += "." + f;
    }
    return s;
}

QString TokenVotePanel::stateText(const QString& state)
{
    if (state == "before_snapshot")
        return tr("Waiting for the snapshot");
    if (state == "open")
        return tr("Open");
    if (state == "expired")
        return tr("Ended");
    if (state == "pruned")
        return tr("Ended, tokens removed");
    return state;
}

QString TokenVotePanel::activationText(const TokenVoteActivation& a, int tipHeight)
{
    QString text;
    if (a.state.isEmpty())
        text = tr("This node can't tell whether vote tokens are active.");
    else if (a.state == "defined")
        text = a.startTime >= 4000000000LL ? tr("Vote tokens (deployment vote_tokens, bit %1) aren't scheduled on this chain: no block may signal for them yet.").arg(a.bit)
                                           : tr("Vote tokens (deployment vote_tokens, bit %1) wait for their start time; then miners signal with bit %1.").arg(a.bit);
    else if (a.state == "started")
        text = tr("Miners are signalling for vote tokens (bit %1): %2 of the %3 blocks so far in this window of %4; %5 are needed for the lock-in.")
                   .arg(a.bit).arg(a.count).arg(a.elapsed).arg(a.period).arg(a.threshold);
    else if (a.state == "locked_in")
        text = tr("Vote tokens are locked in since block %1 and become active with block %2.").arg(a.sinceHeight).arg(a.activationHeight());
    else if (a.state == "failed")
        text = tr("The deployment of vote tokens timed out without being locked in.");
    else if (a.state == "active" && !a.fAssetsV2Active)
        text = tr("The deployment vote_tokens is active, but vote tokens also need assets_v2, which isn't active yet.");
    else
        return tr("Vote tokens are active since block %1.").arg(a.sinceHeight);
    if (a.state == "locked_in" && tipHeight > 0 && a.activationHeight() > tipHeight)
        text += " " + tr("%n block(s) to go.", "", a.activationHeight() - tipHeight);
    return text + " " + tr("Until then the consensus votes are hidden; proposals with ballots (New proposal) work on the nodes of today.");
}

TokenVotePanel::TokenVotePanel(QWidget* parent) :
    QWidget(parent), backend(nullptr)
{
    confirm = [this](const QString& title, const QString& text) { return AskUser(this, title, text); };

    activation = new QGroupBox(tr("Activation of vote tokens"), this);
    activation->setObjectName("tokenActivation");
    activationLabel = Text("tokenActivationText", activation);
    activationProgress = new QProgressBar(activation);
    activationProgress->setObjectName("tokenActivationProgress");
    activationProgress->setAccessibleName(tr("Signalling blocks in this window"));
    QVBoxLayout* activationLayout = new QVBoxLayout(activation);
    activationLayout->addWidget(activationLabel);
    activationLayout->addWidget(activationProgress);
    activation->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);

    content = new QWidget(this);
    content->setObjectName("tokenVoteContent");

    intro = Text("tokenIntro", this);
    intro->setText(tr("Vote tokens are counted by every node. The owner of an asset registers a vote; whoever held the asset after the snapshot "
                      "block claims tokens (one per unit), may pass them on to someone who votes for them, and casts them by sending them to "
                      "the address of an option. A cast vote can't be changed. After the last block of the vote the tokens can't move any more."));

    model = new QStandardItemModel(0, 7, this);
    model->setHorizontalHeaderLabels({tr("Vote"), tr("Source"), tr("State"), tr("Last block"), tr("Yours"), tr("To claim"), tr("Cast")});
    view = new QTableView(this);
    view->setObjectName("tokenVoteView");
    view->setModel(model);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->verticalHeader()->hide();
    view->horizontalHeader()->setStretchLastSection(true);
    view->setAccessibleName(tr("Vote tokens"));

    details = Text("tokenDetails", this);
    optionModel = new QStandardItemModel(0, 4, this);
    optionModel->setHorizontalHeaderLabels({tr("Option"), tr("Votes"), tr("Share"), tr("Tally address")});
    optionView = new QTableView(this);
    optionView->setObjectName("tokenOptionView");
    optionView->setModel(optionModel);
    optionView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    optionView->verticalHeader()->hide();
    optionView->horizontalHeader()->setStretchLastSection(true);
    optionView->setAccessibleName(tr("Votes per option"));

    buttonCount = Button("buttonCountTokens", tr("Co&unt against the snapshot"), tr("Count the votes against the supply that could vote at the snapshot: quorum, result and winner. Reads the chain state, which takes a while."), this);
    countText = Text("tokenCount", this);
    rightsText = Text("tokenRights", this);
    buttonClaim = Button("buttonClaimTokens", tr("C&laim my tokens"), tr("Spend the wallet's snapshot coins back to the same addresses and mint the vote tokens they are worth"), this);

    castOption = new QComboBox(this);
    castOption->setObjectName("castOption");
    castOption->setAccessibleName(tr("Option to vote for"));
    castAmount = new QDoubleSpinBox(this);
    castAmount->setObjectName("castAmount");
    castAmount->setDecimals(8);
    castAmount->setRange(0, 21e9);
    castAmount->setSpecialValueText(tr("All"));
    castAmount->setAccessibleName(tr("Votes to cast, 0 for all"));
    buttonCast = Button("buttonCastTokens", tr("Ca&st"), tr("Send the tokens to the tally address of the option. Final."), this);

    delegateAddress = new QLineEdit(this);
    delegateAddress->setObjectName("delegateAddress");
    delegateAddress->setPlaceholderText(tr("Address of the person who votes for you"));
    delegateAddress->setAccessibleName(tr("Address of the delegate"));
    delegateAmount = new QDoubleSpinBox(this);
    delegateAmount->setObjectName("delegateAmount");
    delegateAmount->setDecimals(8);
    delegateAmount->setRange(0, 21e9);
    delegateAmount->setAccessibleName(tr("Votes to pass on"));
    buttonDelegate = Button("buttonDelegateTokens", tr("P&ass on"), tr("Send tokens to someone who votes for you. They can't be called back."), this);
    resultText = Text("tokenResult", this);

    QGroupBox* actions = new QGroupBox(tr("Your votes"), this);
    QFormLayout* form = new QFormLayout(actions);
    form->addRow(rightsText);
    QHBoxLayout* claimRow = new QHBoxLayout();
    claimRow->addWidget(buttonClaim);
    claimRow->addStretch(1);
    form->addRow(tr("Claim:"), claimRow);
    QHBoxLayout* castRow = new QHBoxLayout();
    castRow->addWidget(castOption, 1);
    castRow->addWidget(castAmount);
    castRow->addWidget(buttonCast);
    form->addRow(tr("Vote for:"), castRow);
    QHBoxLayout* delegateRow = new QHBoxLayout();
    delegateRow->addWidget(delegateAddress, 1);
    delegateRow->addWidget(delegateAmount);
    delegateRow->addWidget(buttonDelegate);
    form->addRow(tr("Delegate:"), delegateRow);
    form->addRow(resultText);

    balanceText = Text("tokenBalance", this);

    QVBoxLayout* contentLayout = new QVBoxLayout(content);
    contentLayout->setContentsMargins(0, 0, 0, 0);
    contentLayout->addWidget(intro);
    contentLayout->addWidget(balanceText);
    contentLayout->addWidget(view, 2);
    contentLayout->addWidget(details);
    contentLayout->addWidget(optionView, 1);
    QHBoxLayout* countRow = new QHBoxLayout();
    countRow->addWidget(buttonCount);
    countRow->addWidget(countText, 1);
    contentLayout->addLayout(countRow);
    contentLayout->addWidget(actions);

    // Small windows scroll; the tables give way first, the box with the buttons keeps its height
    actions->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    for (QTableView* table : {view, optionView}) {
        table->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents); // a short list takes little room
        table->setMinimumHeight(70);
    }
    contentArea = new QScrollArea(this);
    contentArea->setObjectName("tokenVoteScroll");
    contentArea->setAccessibleName(tr("Vote tokens"));
    contentArea->setWidgetResizable(true);
    contentArea->setFrameShape(QFrame::NoFrame);
    contentArea->setWidget(content);

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->addWidget(activation, 0, Qt::AlignTop);
    layout->addWidget(contentArea, 1);

    connect(view->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(selectionChanged()));
    connect(buttonClaim, SIGNAL(clicked()), this, SLOT(claimClicked()));
    connect(buttonCount, SIGNAL(clicked()), this, SLOT(countClicked()));
    connect(buttonCast, SIGNAL(clicked()), this, SLOT(castClicked()));
    connect(buttonDelegate, SIGNAL(clicked()), this, SLOT(delegateClicked()));
    connect(delegateAddress, SIGNAL(textChanged(QString)), this, SLOT(updateButtons()));
    connect(delegateAmount, SIGNAL(valueChanged(double)), this, SLOT(updateButtons()));
    selectionChanged();
}

void TokenVotePanel::setBackend(VotingBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        connect(backend, SIGNAL(statusChanged()), this, SLOT(refresh()));
        connect(backend, SIGNAL(walletChanged()), this, SLOT(refresh()));
        connect(backend, SIGNAL(proposalsChanged()), this, SLOT(refresh()));
        connect(backend, &VotingBackend::tokenResultFinished, this, &TokenVotePanel::countFinished);
    }
    refresh();
}

void TokenVotePanel::refresh()
{
    const QString keep = current;
    votes = backend ? backend->tokenVotes() : QList<TokenVote>();
    const bool fActive = backend && backend->tokenVotesActive();
    model->removeRows(0, model->rowCount());
    for (const TokenVote& v : votes) {
        QList<QStandardItem*> row;
        row << new QStandardItem(v.name) << new QStandardItem(v.source) << new QStandardItem(stateText(v.state))
            << new QStandardItem(QString::number(v.endHeight)) << new QStandardItem(amountText(v.held))
            << new QStandardItem(amountText(v.claimable)) << new QStandardItem(amountText(v.cast()) + " / " + amountText(v.minted));
        model->appendRow(row);
    }
    // Hidden until the deployment is active: until then the box tells how far it is
    const TokenVoteActivation a = backend ? backend->tokenVoteActivation() : TokenVoteActivation();
    activation->setVisible(!fActive);
    contentArea->setVisible(fActive);
    activationLabel->setText(activationText(a, backend ? backend->tipHeight() : 0));
    if (a.state == "started" && a.threshold > 0) {
        activationProgress->setRange(0, a.threshold);
        activationProgress->setValue(std::min(a.count, a.threshold));
        activationProgress->setFormat(tr("%1 of %2 signalling blocks").arg(a.count).arg(a.threshold));
        activationProgress->show();
    } else if (a.state == "locked_in" && a.period > 0) {
        const int total = a.activationHeight() - a.sinceHeight;
        activationProgress->setRange(0, total);
        const int done = backend ? std::max(0, std::min(total, backend->tipHeight() + 1 - a.sinceHeight)) : 0;
        activationProgress->setValue(done);
        activationProgress->setFormat(tr("%1 of %2 blocks to activation").arg(done).arg(total));
        activationProgress->show();
    } else {
        activationProgress->hide();
    }
    qint64 held = 0, claimable = 0;
    int withTokens = 0;
    for (const TokenVote& v : votes) {
        held += v.held;
        claimable += v.claimable;
        if (v.held > 0)
            withTokens++;
    }
    balanceText->setText(tr("Your vote tokens: %1 in %n vote(s), not cast; %2 to claim.", "", withTokens).arg(amountText(held), amountText(claimable)));
    view->resizeColumnsToContents();
    current.clear();
    if (!keep.isEmpty())
        selectVote(keep);
    if (current.isEmpty() && model->rowCount() > 0)
        view->selectRow(0);
    selectionChanged();
}

void TokenVotePanel::selectVote(const QString& name)
{
    for (int i = 0; i < votes.size(); i++)
        if (votes[i].name == name) {
            view->selectRow(i);
            current = name;
        }
}

const TokenVote* TokenVotePanel::currentVote() const
{
    for (const TokenVote& v : votes)
        if (v.name == current)
            return &v;
    return nullptr;
}

void TokenVotePanel::selectionChanged()
{
    const QModelIndexList rows = view->selectionModel()->selectedRows();
    const QString before = current;
    current = rows.isEmpty() ? QString() : model->item(rows.first().row(), 0)->text();
    if (current != before)
        countText->clear();
    const TokenVote* v = currentVote();
    optionModel->removeRows(0, optionModel->rowCount());
    castOption->clear();
    if (!v) {
        details->setText(votes.isEmpty() ? tr("No vote token on the chain yet. The owner of an asset registers one in New proposal.") : QString());
        rightsText->clear();
        updateButtons();
        return;
    }
    QString text = tr("<b>%1</b> on %2. Snapshot after block %3; claims, transfers and votes up to block %4; the count is final with block %5.")
                       .arg(v->name.toHtmlEscaped(), v->source.toHtmlEscaped()).arg(v->snapshotHeight).arg(v->endHeight).arg(v->finalHeight);
    if (!v->documentHash.isEmpty())
        text += " " + tr("Document: %1").arg(v->documentHash.toHtmlEscaped());
    text += " " + tr("Minted %1, cast %2, not cast %3.").arg(amountText(v->minted), amountText(v->cast()), amountText(v->minted - v->cast()));
    details->setText(text);
    const qint64 cast = v->cast();
    for (int i = 0; i < v->tallies.size(); i++) {
        QList<QStandardItem*> row;
        const double share = cast > 0 ? 100.0 * v->tallies[i] / cast : 0;
        row << new QStandardItem(QString::number(i)) << new QStandardItem(amountText(v->tallies[i]))
            << new QStandardItem(QString::number(share, 'f', 2) + "%") << new QStandardItem(v->tallyAddresses.value(i));
        optionModel->appendRow(row);
        castOption->addItem(tr("Option %1").arg(i), i);
    }
    optionView->resizeColumnsToContents();
    rightsText->setText(tr("This wallet holds %1 tokens of this vote and can claim %2 more (claimed so far: %3).")
                            .arg(amountText(v->held), amountText(v->claimable), amountText(v->claimed)));
    updateButtons();
}

void TokenVotePanel::updateButtons()
{
    const TokenVote* v = currentVote();
    const bool fOpen = v && v->state == "open" && backend && backend->tokenVotesActive();
    buttonClaim->setEnabled(fOpen && v->claimable > 0);
    buttonCount->setEnabled(v && backend && backend->tokenVotesActive() && counting.isEmpty());
    buttonCast->setEnabled(fOpen && (v->held > 0 || v->claimable > 0));
    castOption->setEnabled(fOpen);
    castAmount->setEnabled(fOpen);
    buttonDelegate->setEnabled(fOpen && v->held > 0 && !delegateAddress->text().trimmed().isEmpty() && delegateAmount->value() > 0);
    delegateAddress->setEnabled(fOpen);
    delegateAmount->setEnabled(fOpen);
}

void TokenVotePanel::countClicked()
{
    const TokenVote* v = currentVote();
    if (!v || !backend || !counting.isEmpty())
        return;
    if (!backend->startTokenResult(v->name)) {
        countText->setText(tr("Something else is being read; try again in a moment."));
        return;
    }
    counting = v->name;
    countText->setText(tr("Counting against the snapshot..."));
    updateButtons();
}

void TokenVotePanel::countFinished(const TokenVoteResult& r, const QString& error)
{
    const QString name = counting;
    counting.clear();
    updateButtons();
    if (name.isEmpty() || name != current)
        return; // the user has moved on
    if (!error.isEmpty()) {
        countText->setText(tr("The count failed: %1").arg(error));
        return;
    }
    if (r.name != current)
        return;
    const TokenVote* v = currentVote();
    QStringList parts;
    parts << tr("Could vote at the snapshot: %1 votes (%2 of the source).").arg(amountText(r.eligibleVotes), amountText(r.eligibleSupply));
    parts << tr("Cast %1 of %2 minted;").arg(amountText(r.cast), amountText(r.minted))
          + " " + (r.fQuorumMet ? tr("quorum met") : tr("quorum not met")) + (v ? tr(" (%1% needed).").arg(v->quorum / 100.0) : QString("."));
    if (r.fPassed && r.winner >= 0)
        parts << (r.fFinal ? tr("Passed: option %1.").arg(r.winner) : tr("Would pass now: option %1.").arg(r.winner));
    else
        parts << tr("Result: not passed.");
    parts << (r.fFinal ? tr("The count is final.") : tr("The count is not final yet."));
    if (!r.tallyHash.isEmpty())
        parts << tr("Tally hash %1").arg(r.tallyHash);
    countText->setText(parts.join(" "));
}

void TokenVotePanel::showResult(const QString& text)
{
    resultText->setText(text);
}

void TokenVotePanel::claimClicked()
{
    const TokenVote* v = currentVote();
    if (!v || !backend)
        return;
    const QString name = v->name;
    if (!confirm(tr("Claim vote tokens"), tr("Claim %1 tokens of %2? The wallet's snapshot coins of %3 are sent back to the same addresses in the same transaction; it pays a normal fee.")
                                              .arg(amountText(v->claimable), name, v->source)))
        return;
    QString txid, error;
    qint64 minted = 0;
    if (!backend->claimTokens(name, txid, minted, error)) {
        showResult(tr("The claim failed: %1").arg(error));
        return;
    }
    showResult(tr("Claimed %1 tokens. Transaction: %2").arg(amountText(minted), txid));
}

void TokenVotePanel::castClicked()
{
    const TokenVote* v = currentVote();
    if (!v || !backend || castOption->currentIndex() < 0)
        return;
    const QString name = v->name;
    const int option = castOption->currentData().toInt();
    const qint64 amount = (qint64)(castAmount->value() * TOKEN_COIN + 0.5);
    const QString what = amount ? amountText(amount) : tr("all your");
    if (!confirm(tr("Cast votes"), tr("Send %1 tokens of %2 to option %3 (%4)? A cast vote can't be changed or taken back, and everybody can see it.")
                                       .arg(what, name).arg(option).arg(v->tallyAddresses.value(option))))
        return;
    QString txid, error;
    if (!backend->castTokens(name, option, amount, txid, error)) {
        showResult(tr("The vote failed: %1").arg(error));
        return;
    }
    showResult(tr("Voted for option %1. Transaction: %2").arg(option).arg(txid));
}

void TokenVotePanel::delegateClicked()
{
    const TokenVote* v = currentVote();
    if (!v || !backend)
        return;
    const QString name = v->name, address = delegateAddress->text().trimmed();
    const qint64 amount = (qint64)(delegateAmount->value() * TOKEN_COIN + 0.5);
    if (!confirm(tr("Pass on vote tokens"), tr("Send %1 tokens of %2 to %3? Whoever holds them votes with them; you can't call them back.")
                                                 .arg(amountText(amount), name, address)))
        return;
    QString txid, error;
    if (!backend->delegateTokens(name, address, amount, txid, error)) {
        showResult(tr("Passing on failed: %1").arg(error));
        return;
    }
    delegateAddress->clear();
    showResult(tr("Passed on. Transaction: %1").arg(txid));
}

// ----- the form

TokenVoteForm::TokenVoteForm(QWidget* parent) :
    QWidget(parent), backend(nullptr)
{
    confirm = [this](const QString& title, const QString& text) { return AskUser(this, title, text); };

    source = new QComboBox(this);
    source->setObjectName("tokenSource");
    source->setEditable(true);
    source->setInsertPolicy(QComboBox::NoInsert);
    source->setToolTip(tr("NAME, $NAME (its restricted asset), NAME# (all its unique assets, one vote each) or &NAME (its mineable asset). The wallet must hold NAME!."));
    part = new QLineEdit(this);
    part->setObjectName("tokenPart");
    part->setMaxLength(30);
    part->setPlaceholderText(tr("BOARD2027"));
    nameText = Text("tokenNameText", this);
    document = new QLineEdit(this);
    document->setObjectName("tokenDocument");
    document->setPlaceholderText(tr("IPFS hash (Qm...) or transaction ID of the document, optional"));
    options = new QSpinBox(this);
    options->setObjectName("tokenOptions");
    options->setRange(1, 15);
    options->setValue(2);
    snapshot = new QSpinBox(this);
    snapshot->setObjectName("tokenSnapshot");
    snapshot->setRange(0, 99999999);
    snapshot->setSpecialValueText(tr("The block with the registration"));
    length = new QSpinBox(this);
    length->setObjectName("tokenLength");
    length->setRange(60, 525600);
    length->setValue(43200);
    length->setSingleStep(1440);
    length->setSuffix(tr(" blocks"));
    quorum = new QDoubleSpinBox(this);
    quorum->setObjectName("tokenQuorum");
    quorum->setRange(0, 100);
    quorum->setValue(10);
    quorum->setSuffix("%");
    threshold = new QDoubleSpinBox(this);
    threshold->setObjectName("tokenThreshold");
    threshold->setRange(0, 100);
    threshold->setValue(50);
    threshold->setSuffix("%");
    explanation = Text("tokenExplanation", this);
    buttonSend = Button("buttonSendTokenVote", tr("Regi&ster vote..."), tr("Show the vote and its cost, and ask before anything is sent"), this);
    resultText = Text("tokenFormResult", this);

    QFormLayout* form = new QFormLayout();
    form->addRow(tr("Source asset:"), source);
    form->addRow(tr("Vote name:"), part);
    form->addRow(nameText);
    form->addRow(tr("Document:"), document);
    form->addRow(tr("Options:"), options);
    form->addRow(tr("Snapshot:"), snapshot);
    form->addRow(tr("Voting time:"), length);
    form->addRow(tr("Quorum:"), quorum);
    form->addRow(tr("Threshold:"), threshold);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonSend);
    buttons->addStretch(1);
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(form);
    layout->addWidget(explanation);
    layout->addLayout(buttons);
    layout->addWidget(resultText);
    layout->addStretch(1);

    connect(source, SIGNAL(editTextChanged(QString)), this, SLOT(updateForm()));
    connect(part, SIGNAL(textChanged(QString)), this, SLOT(updateForm()));
    connect(document, SIGNAL(textChanged(QString)), this, SLOT(updateForm()));
    connect(snapshot, SIGNAL(valueChanged(int)), this, SLOT(updateForm()));
    connect(length, SIGNAL(valueChanged(int)), this, SLOT(updateForm()));
    connect(buttonSend, SIGNAL(clicked()), this, SLOT(sendClicked()));
    updateForm();
}

void TokenVoteForm::setBackend(VotingBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        connect(backend, SIGNAL(walletChanged()), this, SLOT(refresh()));
        connect(backend, SIGNAL(statusChanged()), this, SLOT(refresh()));
    }
    refresh();
}

void TokenVoteForm::refresh()
{
    const QString keep = source->currentText();
    const bool fBlocked = source->blockSignals(true);
    source->clear();
    if (backend)
        source->addItems(backend->tokenVoteSources());
    if (!keep.isEmpty())
        source->setEditText(keep);
    source->blockSignals(fBlocked);
    updateForm();
}

TokenVoteDraft TokenVoteForm::draft() const
{
    TokenVoteDraft d;
    d.source = source->currentText().trimmed();
    d.part = part->text().trimmed();
    d.documentHash = document->text().trimmed();
    d.options = options->value();
    d.snapshotHeight = snapshot->value();
    d.length = length->value();
    d.quorum = (int)(quorum->value() * 100 + 0.5);
    d.threshold = (int)(threshold->value() * 100 + 0.5);
    return d;
}

static QString SourceBase(const QString& source)
{
    if (source.startsWith('$') || source.startsWith('&'))
        return source.mid(1);
    if (source.endsWith('#'))
        return source.left(source.size() - 1);
    return source;
}

QString TokenVoteForm::problem() const
{
    const TokenVoteDraft d = draft();
    if (!backend || !backend->tokenVotesActive())
        return tr("Vote tokens are not active on this chain yet.");
    if (d.source.isEmpty())
        return tr("Choose the asset whose holders vote.");
    if (d.part.isEmpty() || !QRegExp("[A-Z0-9._]+").exactMatch(d.part))
        return tr("The vote name is made of A-Z, 0-9, . and _.");
    if ((SourceBase(d.source) + "^" + d.part).size() > 31)
        return tr("The whole name may have at most 31 characters.");
    if (!backend->tokenVoteSources().contains(d.source))
        return tr("This wallet doesn't hold the owner token %1!; only the owner can register a vote.").arg(SourceBase(d.source));
    if (!d.documentHash.isEmpty() && !(d.documentHash.size() == 46 && d.documentHash.startsWith("Qm")) &&
        !(d.documentHash.size() == 64 && QRegExp("[0-9a-fA-F]+").exactMatch(d.documentHash)))
        return tr("The document is an IPFS hash (Qm..., 46 characters) or a transaction ID (64 hexadecimal digits).");
    return QString();
}

void TokenVoteForm::updateForm()
{
    const TokenVoteDraft d = draft();
    nameText->setText(d.source.isEmpty() || d.part.isEmpty() ? QString() : tr("The tokens will be called %1.").arg(SourceBase(d.source) + "^" + d.part));
    const int tip = backend ? backend->tipHeight() : 0;
    const int nSnapshot = d.snapshotHeight ? d.snapshotHeight : tip + 1;
    explanation->setText(tr("Registering costs 100 coins, burned. Everybody who holds %1 after block %2 can claim one token per unit; units moved "
                            "later stay with the earlier holder. Tokens can be passed on and cast up to block %3, and are removed from block %4 on. "
                            "The result is counted by every node and can't be changed by anyone.")
                             .arg(d.source.isEmpty() ? tr("the asset") : d.source).arg(nSnapshot).arg(nSnapshot + d.length).arg(nSnapshot + d.length + 61));
    const QString p = problem();
    buttonSend->setEnabled(p.isEmpty());
    if (!p.isEmpty() && resultText->property("sent").toString().isEmpty())
        resultText->setText(p);
}

void TokenVoteForm::sendClicked()
{
    resultText->setProperty("sent", QString());
    if (!backend || !problem().isEmpty())
        return;
    const TokenVoteDraft d = draft();
    const QString name = SourceBase(d.source) + "^" + d.part;
    if (!confirm(tr("Register vote token"), tr("Register %1 on %2 with %3 options? 100 coins are burned and can't be had back. The vote is public and can't be "
                                               "changed; it doesn't change the rules of the chain.").arg(name, d.source).arg(d.options)))
        return;
    QString txid, error;
    if (!backend->issueTokenVote(d, txid, error)) {
        resultText->setText(tr("The vote couldn't be registered: %1").arg(error));
        return;
    }
    resultText->setProperty("sent", txid);
    resultText->setText(tr("Registered %1. Transaction: %2. Holders can claim tokens from the block after the snapshot.").arg(name, txid));
    part->clear();
    Q_EMIT sent(name, txid);
}

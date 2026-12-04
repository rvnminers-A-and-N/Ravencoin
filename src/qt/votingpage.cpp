// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "votingpage.h"

#include "guiutil.h"
#include "platformstyle.h"
#include "sendcoinsdialog.h"
#include "ui_interface.h"

#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdlib>

static const int MATURITY = 60;             // blocks before the first and after the last ballot, part of the format
static const int MAX_SPAN = 525600;         // longest vote
static const int DEFAULT_LENGTH = 43200;
static const double DEFAULT_QUORUM = 10;    // percent
static const double DEFAULT_THRESHOLD = 50;
static const int DEFAULT_SEARCH = 43200;    // blocks
static const qint64 MAX_DOCUMENT_SIZE = 16 * 1024 * 1024;
static const qint64 MAX_BALLOTS_SIZE = 64 * 1024 * 1024;

enum Tab {
    TAB_PROPOSALS,
    TAB_BALLOT,
    TAB_RESULT,
    TAB_CREATE,
    TAB_TOKENS
};

namespace {

enum Method {
    OneOption,
    Approval
};

enum SnapshotMode {
    SnapshotNow,
    SnapshotAt
};

enum BallotKind {
    OnChain,
    Signed
};

QPushButton* CreateButton(const QString& name, const QString& text, const QString& tip, QWidget* parent)
{
    QPushButton* button = new QPushButton(text, parent);
    button->setObjectName(name);
    button->setToolTip(tip);
    button->setAccessibleDescription(tip);
    button->setAutoDefault(false);
    return button;
}

QLabel* CreateText(const QString& name, QWidget* parent)
{
    QLabel* label = new QLabel(parent);
    label->setObjectName(name);
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    label->setWordWrap(true);
    return label;
}

/** A form. Not a QFormLayout, which gives wrapped texts the height for a narrow width. */
QGridLayout* CreateGrid(QWidget* parent = nullptr)
{
    QGridLayout* grid = new QGridLayout(parent);
    grid->setColumnStretch(1, 1);
    return grid;
}

void AddRow(QGridLayout* grid, QWidget* label, QWidget* field, QLayout* layout = nullptr)
{
    const int row = grid->rowCount();
    if (label)
        grid->addWidget(label, row, 0, Qt::AlignLeft | Qt::AlignVCenter);
    if (layout)
        grid->addLayout(layout, row, 1);
    else
        grid->addWidget(field, row, 1);
}

QLabel* CreateDetail(const QString& name, const QString& title, QGridLayout* layout, QWidget* parent, bool fFixed = false)
{
    QLabel* label = CreateText(name, parent);
    if (fFixed)
        label->setFont(GUIUtil::fixedPitchFont());
    label->setAccessibleName(title);
    AddRow(layout, title.isEmpty() ? nullptr : new QLabel(title, parent), label);
    return label;
}

/** An item of a small table, not editable */
QStandardItem* Item(const QString& text, bool fFixed = false)
{
    QStandardItem* item = new QStandardItem(text);
    item->setEditable(false);
    if (fFixed)
        item->setFont(GUIUtil::fixedPitchFont());
    return item;
}

/** A table in a form: high enough for some rows, and it scrolls */
void SetRows(QTableView* view, int rows)
{
    const int nHeight = view->horizontalHeader()->sizeHint().height() + rows * view->verticalHeader()->defaultSectionSize() + 6;
    view->setMinimumHeight(nHeight);
    view->setMaximumHeight(nHeight);
}

bool IsSha256(const QString& text)
{
    if (text.size() != 64)
        return false;
    for (const QChar c : text) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    }
    return true;
}

/** Scroll a form to a text, when the layout has its new size */
void ScrollTo(QWidget* widget)
{
    QTimer::singleShot(50, widget, [widget]() {
        for (QWidget* parent = widget->parentWidget(); parent; parent = parent->parentWidget()) {
            if (QScrollArea* area = qobject_cast<QScrollArea*>(parent))
                area->ensureWidgetVisible(widget);
        }
    });
}

QString Row(const QString& title, const QString& value, bool fBold = false)
{
    const QString text = GUIUtil::HtmlEscape(value);
    return QString("<tr><td>%1&nbsp;</td><td>%2</td></tr>").arg(GUIUtil::HtmlEscape(title), fBold ? "<b>" + text + "</b>" : text);
}

} // namespace

//
// Texts and documents
//

bool VoteDocument::parse(const QByteArray& data, VoteDocument& document)
{
    const QJsonObject object = QJsonDocument::fromJson(data).object();
    if (object.isEmpty() || !object.value("title").isString())
        return false;
    document.title = VotingPage::cleanText(object.value("title").toString(), 200);
    document.text = VotingPage::cleanText(object.value("text").toString(), 2000);
    for (const QJsonValue& value : object.value("options").toArray())
        document.options.append(VotingPage::cleanText(value.toString(), 100));
    return true;
}

QString VotingPage::cleanText(const QString& text, int maxLength)
{
    QString clean;
    for (const QChar c : text.simplified()) {
        // Nothing that changes the direction of the text or can't be seen
        if (c.category() != QChar::Other_Control && c.category() != QChar::Other_Format && c.category() != QChar::Separator_Line && c.category() != QChar::Separator_Paragraph)
            clean.append(c);
    }
    if (clean.size() > maxLength)
        clean = clean.left(maxLength) + "...";
    return clean;
}

QString VotingPage::amountText(qint64 amount)
{
    QString text = QString::number(amount / 100000000);
    QString rest = QString("%1").arg(amount % 100000000, 8, 10, QChar('0'));
    while (rest.endsWith('0'))
        rest.chop(1);
    return rest.isEmpty() ? text : text + "." + rest;
}

QString VotingPage::ballotStatusText(const QString& status)
{
    if (status == "counted")
        return tr("Counted");
    if (status == "superseded")
        return tr("Replaced by a later ballot");
    if (status == "no-weight")
        return tr("Held nothing at the snapshot");
    if (status == "frozen")
        return tr("Frozen at the snapshot");
    if (status == "conflict")
        return tr("Two choices with the same number");
    if (status == "wrong-snapshot")
        return tr("Made for another snapshot block");
    if (status == "bad-choice")
        return tr("No such option");
    if (status == "not-signed")
        return tr("Not signed for the whole transaction");
    return tr("Refused: %1").arg(cleanText(status, 100));
}

QString VotingPage::documentCid(const QString& documentHash)
{
    if (!IsSha256(documentHash))
        return QString();
    // CID version 1, raw, SHA256 of 32 bytes; in base32 as RFC 4648, small letters without padding
    const QByteArray bytes = QByteArray::fromHex("01551220") + QByteArray::fromHex(documentHash.toLatin1());
    static const char* alphabet = "abcdefghijklmnopqrstuvwxyz234567";
    QString cid("b");
    unsigned int nBuffer = 0;
    int nBits = 0;
    for (const char c : bytes) {
        nBuffer = (nBuffer << 8) | (unsigned char)c;
        nBits += 8;
        while (nBits >= 5) {
            nBits -= 5;
            cid.append(alphabet[(nBuffer >> nBits) & 31]);
        }
    }
    if (nBits)
        cid.append(alphabet[(nBuffer << (5 - nBits)) & 31]);
    return cid;
}

QUrl VotingPage::documentUrl(const QString& gateway, const QString& documentHash)
{
    const QString cid = documentCid(documentHash);
    if (cid.isEmpty() || !gateway.contains("%s"))
        return QUrl();

    const QUrl url(QString(gateway).replace("%s", cid), QUrl::StrictMode);
    if (!url.isValid() || url.host().isEmpty() || (url.scheme() != "https" && url.scheme() != "http"))
        return QUrl();
    return url;
}

QString VotingPage::optionText(const VoteProposal& proposal, int option) const
{
    const QStringList labels = documents.value(proposal.txid).options;
    if (option < labels.size() && !labels.at(option).isEmpty())
        return tr("Option %1: %2").arg(option).arg(labels.at(option));
    return tr("Option %1").arg(option);
}

QString VotingPage::choiceText(const VoteProposal& proposal, quint16 choice) const
{
    if (choice == proposal.abstain())
        return tr("Abstain");
    QStringList texts;
    for (int option = 0; option < proposal.options; option++) {
        if (proposal.chooses(choice, option))
            texts.append(optionText(proposal, option));
    }
    return texts.isEmpty() ? tr("No such option") : texts.join(", ");
}

QString VotingPage::proposalTitle(const VoteProposal& proposal) const
{
    const QString title = documents.value(proposal.txid).title;
    const QString kind = proposal.fOfficial ? tr("Official proposal for %1").arg(proposal.asset) : tr("Proposal for %1, not from its owner").arg(proposal.asset);
    return (title.isEmpty() ? kind : kind + ": " + title) + "\n" + proposal.txid;
}

//
// The page
//

VotingPage::VotingPage(const PlatformStyle* _platformStyle, QWidget* parent) :
    AssetPage(_platformStyle, tr("Voting"), tr("The holders of an asset vote on a proposal, each with what it held at a past block, the snapshot. Votes are public. A vote doesn't change the rules of the chain and moves nothing, and nothing forces anyone to act on it."), parent),
    urlOpener([](const QUrl& url) { QDesktopServices::openUrl(url); }),
    confirmDelay(SEND_CONFIRM_DELAY),
    backend(nullptr),
    work(NoWork),
    fListChanging(false)
{
    fileChooser = [this](bool fSave, const QString& title) {
        return fSave ? GUIUtil::getSaveFileName(this, title, QString(), QString(), nullptr) : GUIUtil::getOpenFileName(this, title, QString(), QString(), nullptr);
    };

    model = new VoteProposalModel(this);
    proxy = new VoteProposalProxy(this);
    proxy->setSourceModel(model);

    addTab(createProposals(), tr("&Proposals"));
    addTab(createBallot(), tr("&Ballot"), true);
    addTab(createResult(), tr("&Result"), true);
    addTab(createForm(), tr("&New proposal"), true);
    tokenVotes = new TokenVotePanel(this);
    tokenVotes->setObjectName("tokenVotePanel");
    addTab(tokenVotes, tr("Vote tokens")); // every letter has a key already
    tabs()->setObjectName("votingTabs");
    // Plain widgets get the background of the main window, which isn't the one of the page
    for (QScrollArea* area : findChildren<QScrollArea*>())
        area->viewport()->setStyleSheet(".QWidget {background-color: transparent;}");

    updateEmptyTexts();
    updateProposal();
    updateForm();
}

VotingPage::WorkLine VotingPage::createWorkLine(const QString& name, QWidget* parent)
{
    WorkLine line;
    line.widget = new QFrame(parent);
    line.text = CreateText(name + "Text", line.widget);
    line.bar = new QProgressBar(line.widget);
    line.bar->setObjectName(name + "Progress");
    line.bar->setRange(0, 100);
    line.bar->setAccessibleName(tr("Progress"));
    line.bar->hide();
    line.cancel = CreateButton(name + "Cancel", tr("Cancel"), tr("Stop this work"), line.widget);
    line.cancel->hide();
    connect(line.cancel, &QPushButton::clicked, [this]() { if (backend) backend->cancelWork(); });

    QHBoxLayout* layout = new QHBoxLayout(line.widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(line.text, 1);
    layout->addWidget(line.bar);
    layout->addWidget(line.cancel);
    return line;
}

QWidget* VotingPage::createProposals()
{
    QWidget* page = new QFrame(this);

    proposalFilter = new QComboBox(page);
    proposalFilter->setObjectName("proposalFilter");
    proposalFilter->addItem(tr("All proposals"), VoteProposalProxy::All);
    proposalFilter->addItem(tr("My assets"), VoteProposalProxy::Mine);
    proposalFilter->addItem(tr("Official"), VoteProposalProxy::Official);
    proposalFilter->addItem(tr("Open"), VoteProposalProxy::OpenNow);
    proposalFilter->addItem(tr("Ended"), VoteProposalProxy::Ended);
    proposalFilter->setAccessibleName(tr("Show these proposals"));
    proposalFilter->setToolTip(tr("My assets: those whose units, unique assets or owner token are in this wallet"));

    proposalText = new QLineEdit(page);
    proposalText->setObjectName("proposalText");
    proposalText->setPlaceholderText(tr("Asset, document hash or proposal"));
    proposalText->setAccessibleName(proposalText->placeholderText());
    proposalText->setToolTip(tr("Filters the list. The transaction ID of a proposal can be looked up; add its block (ID:block) if the node doesn't find it."));
    proposalText->setClearButtonEnabled(true);
    proposalText->setMaxLength(80);

    buttonLookup = CreateButton("buttonLookup", tr("Look &up"), tr("Look up the proposal with this transaction ID"), page);
    searchHeight = new QSpinBox(page);
    searchHeight->setObjectName("searchHeight");
    searchHeight->setRange(0, 99999999);
    searchHeight->setAccessibleName(tr("Block to start with"));
    searchHeight->setToolTip(tr("The blocks from this one on are read"));
    QLabel* labelHeight = new QLabel(tr("from bloc&k"), page);
    labelHeight->setBuddy(searchHeight);
    buttonSearch = CreateButton("buttonSearch", tr("F&ind proposals"), tr("Read the blocks for proposals. New blocks are read as they come."), page);

    QHBoxLayout* filterLayout = new QHBoxLayout();
    filterLayout->addWidget(proposalFilter);
    filterLayout->addWidget(proposalText, 1);
    filterLayout->addWidget(buttonLookup);
    filterLayout->addWidget(buttonSearch);
    filterLayout->addWidget(labelHeight);
    filterLayout->addWidget(searchHeight);

    searchLine = createWorkLine("search", page);
    searchLine.widget->hide();

    proposalView = new AssetTableView(page);
    proposalView->setObjectName("proposalView");
    proposalView->setAccessibleName(tr("Proposals"));
    proposalView->setSelectionMode(QAbstractItemView::SingleSelection);
    proposalView->setModel(proxy);
    proposalView->sortByColumn(VoteProposalModel::Ends, Qt::DescendingOrder);
    const int nChar = proposalView->fontMetrics().averageCharWidth();
    proposalView->setColumnWidth(VoteProposalModel::Asset, nChar * 18);
    proposalView->setColumnWidth(VoteProposalModel::Kind, nChar * 18);
    proposalView->setColumnWidth(VoteProposalModel::State, nChar * 12);
    proposalView->setColumnWidth(VoteProposalModel::Opens, nChar * 11);
    proposalView->setColumnWidth(VoteProposalModel::Ends, nChar * 11);
    proposalView->setColumnWidth(VoteProposalModel::Quorum, nChar * 10);
    proposalView->setColumnWidth(VoteProposalModel::Threshold, nChar * 11);
    proposalView->setColumnWidth(VoteProposalModel::Ballots, nChar * 18);

    detailBox = new QGroupBox(tr("Selected proposal"), page);
    // Scrolls, so that the list of proposals stays usable with large fonts
    QScrollArea* detailArea = new QScrollArea(detailBox);
    detailArea->setObjectName("detailArea");
    detailArea->setAccessibleName(detailBox->title());
    detailArea->setWidgetResizable(true);
    detailArea->setFrameShape(QFrame::NoFrame);
    QFrame* detailWidget = new QFrame(detailArea);
    detailArea->setWidget(detailWidget);
    detailArea->viewport()->setAutoFillBackground(false);
    detailWidget->setAutoFillBackground(false);
    QGridLayout* form = CreateGrid(detailWidget);
    form->setContentsMargins(0, 0, 0, 0);
    detailAsset = CreateDetail("detailAsset", tr("Asset:"), form, detailWidget);
    detailState = CreateDetail("detailState", tr("State:"), form, detailWidget);
    detailHeights = CreateDetail("detailHeights", tr("Blocks:"), form, detailWidget);
    detailRules = CreateDetail("detailRules", tr("To pass:"), form, detailWidget);
    detailDocument = CreateDetail("detailDocument", tr("Document:"), form, detailWidget, true);
    detailDocumentText = CreateDetail("detailDocumentText", QString(), form, detailWidget);
    detailId = CreateDetail("detailId", tr("Proposal:"), form, detailWidget, true);
    form->setRowStretch(form->rowCount(), 1);

    buttonCopyHash = CreateButton("buttonCopyHash", tr("&Copy hash"), tr("Copy the SHA256 of the document"), detailBox);
    buttonCheckDocument = CreateButton("buttonCheckDocument", tr("Ch&eck a file..."), tr("Compare a file that you have with the hash of the document, and show its title and options"), detailBox);
    buttonOpenDocument = CreateButton("buttonOpenDocument", tr("&Open with gateway..."), tr("Try to open the document at the IPFS gateway in your browser. You are asked first."), detailBox);
    buttonCopyId = CreateButton("buttonCopyId", tr("Copy I&D"), tr("Copy the transaction ID of the proposal"), detailBox);
    buttonVote = CreateButton("buttonVote", tr("&Vote..."), tr("Show the votes of this wallet and choose"), detailBox);
    buttonResult = CreateButton("buttonResult", tr("Resu&lt..."), tr("Count the vote"), detailBox);

    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonCopyHash);
    buttons->addWidget(buttonCheckDocument);
    buttons->addWidget(buttonOpenDocument);
    buttons->addWidget(buttonCopyId);
    buttons->addStretch(1);
    buttons->addWidget(buttonVote);
    buttons->addWidget(buttonResult);

    QVBoxLayout* detailLayout = new QVBoxLayout(detailBox);
    detailLayout->addWidget(detailArea, 1);
    detailLayout->addLayout(buttons);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(filterLayout);
    layout->addWidget(searchLine.widget);
    layout->addWidget(proposalView, 1);
    layout->addWidget(detailBox, 1);
    proposalView->setMinimumHeight(proposalView->verticalHeader()->defaultSectionSize() * 6);

    connect(proposalFilter, SIGNAL(currentIndexChanged(int)), this, SLOT(filterProposals()));
    connect(proposalText, SIGNAL(textChanged(QString)), this, SLOT(filterProposals()));
    connect(proposalText, SIGNAL(returnPressed()), this, SLOT(lookupClicked()));
    connect(buttonLookup, SIGNAL(clicked()), this, SLOT(lookupClicked()));
    connect(buttonSearch, SIGNAL(clicked()), this, SLOT(searchClicked()));
    connect(proposalView->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(proposalSelected()));
    connect(proposalView, SIGNAL(customContextMenuRequested(QPoint)), this, SLOT(showProposalMenu(QPoint)));
    connect(proposalView, &QTableView::doubleClicked, [this]() { if (buttonVote->isEnabled()) buttonVote->click(); });
    connect(buttonCopyHash, SIGNAL(clicked()), this, SLOT(copyDocumentHash()));
    connect(buttonCheckDocument, SIGNAL(clicked()), this, SLOT(checkDocument()));
    connect(buttonOpenDocument, SIGNAL(clicked()), this, SLOT(openDocument()));
    connect(buttonCopyId, SIGNAL(clicked()), this, SLOT(copyProposal()));
    connect(buttonVote, &QPushButton::clicked, [this]() { showTab(TAB_BALLOT); });
    connect(buttonResult, &QPushButton::clicked, [this]() { showTab(TAB_RESULT); });

    QAction* copy = new QAction(proposalView);
    copy->setShortcut(QKeySequence::Copy);
    copy->setShortcutContext(Qt::WidgetShortcut);
    connect(copy, SIGNAL(triggered()), this, SLOT(copyProposal()));
    proposalView->addAction(copy);

    return page;
}

QWidget* VotingPage::createBallot()
{
    QWidget* page = new QFrame(this);

    ballotTitle = CreateText("ballotTitle", page);
    ballotWarning = CreateText("ballotWarning", page);

    QGroupBox* weightBox = new QGroupBox(tr("Votes of this wallet"), page);
    weightText = CreateText("weightText", weightBox);
    buttonWeights = CreateButton("buttonWeights", tr("W&ork out my votes"), tr("Read what this wallet held at the snapshot. The whole chain state is read, which can take minutes. No index is needed."), weightBox);
    weightsLine = createWorkLine("weights", weightBox);

    addressModel = new QStandardItemModel(this);
    addressView = new AssetTableView(weightBox);
    addressView->setObjectName("addressView");
    addressView->setAccessibleName(tr("Addresses that held the asset at the snapshot"));
    addressView->setModel(addressModel);
    addressView->setSelectionMode(QAbstractItemView::SingleSelection);
    addressView->setSortingEnabled(false);
    addressView->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    addressView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    SetRows(addressView, 4);

    QHBoxLayout* weightButtons = new QHBoxLayout();
    weightButtons->addWidget(buttonWeights);
    weightButtons->addWidget(weightsLine.widget, 1);
    QVBoxLayout* weightLayout = new QVBoxLayout(weightBox);
    weightLayout->addWidget(weightText);
    weightLayout->addLayout(weightButtons);
    weightLayout->addWidget(addressView);

    choiceBox = new QGroupBox(tr("Choice"), page);
    choiceBox->setObjectName("choiceBox");
    choiceLayout = new QVBoxLayout(choiceBox);
    choiceWidget = nullptr;

    buttonCast = CreateButton("buttonCast", tr("Re&view and vote..."), tr("Show the ballot and the fee, and ask before anything is sent"), page);
    buttonCast->setDefault(true);
    QHBoxLayout* buttonLayout = new QHBoxLayout();
    buttonLayout->addWidget(buttonCast);
    buttonLayout->addStretch(1);
    ballotText = CreateText("ballotText", page);

    signedText = new QPlainTextEdit(page);
    signedText->setObjectName("signedText");
    signedText->setReadOnly(true);
    signedText->setFont(GUIUtil::fixedPitchFont());
    signedText->setAccessibleName(tr("Signed ballots"));
    signedText->setTabChangesFocus(true);
    signedText->setMinimumHeight(signedText->fontMetrics().height() * 6);
    buttonCopySigned = CreateButton("buttonCopySigned", tr("Copy ballots"), tr("Copy the signed ballots, for whoever collects them"), page);
    buttonSaveSigned = CreateButton("buttonSaveSigned", tr("Save ballots..."), tr("Write the signed ballots to a file"), page);
    QHBoxLayout* signedButtons = new QHBoxLayout();
    signedButtons->addWidget(buttonCopySigned);
    signedButtons->addWidget(buttonSaveSigned);
    signedButtons->addStretch(1);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(ballotTitle);
    layout->addWidget(ballotWarning);
    layout->addWidget(weightBox);
    layout->addWidget(choiceBox);
    layout->addLayout(buttonLayout);
    layout->addWidget(ballotText);
    layout->addWidget(signedText);
    layout->addLayout(signedButtons);
    layout->addStretch(1);

    connect(buttonWeights, SIGNAL(clicked()), this, SLOT(weightsClicked()));
    connect(addressModel, SIGNAL(itemChanged(QStandardItem*)), this, SLOT(updateBallot()));
    connect(buttonCast, SIGNAL(clicked()), this, SLOT(voteClicked()));
    connect(buttonCopySigned, &QPushButton::clicked, [this]() { GUIUtil::setClipboard(signedText->toPlainText()); });
    connect(buttonSaveSigned, &QPushButton::clicked, [this]() { saveText(tr("Save signed ballots"), signedText->toPlainText() + "\n"); });

    return page;
}

QWidget* VotingPage::createResult()
{
    QWidget* page = new QFrame(this);

    resultTitle = CreateText("resultTitle", page);
    resultState = CreateText("resultState", page);

    signedBox = new QGroupBox(tr("Signed ballots to count"), page);
    signedInput = new QPlainTextEdit(signedBox);
    signedInput->setObjectName("signedInput");
    signedInput->setFont(GUIUtil::fixedPitchFont());
    signedInput->setPlaceholderText(tr("The ballots of this vote are not on the chain. Paste the list of the collector here, or load a file."));
    signedInput->setAccessibleName(tr("Signed ballots to count"));
    signedInput->setTabChangesFocus(true);
    signedInput->setMinimumHeight(signedInput->fontMetrics().height() * 5);
    signedInput->setMaximumHeight(signedInput->fontMetrics().height() * 7);
    buttonLoadBallots = CreateButton("buttonLoadBallots", tr("L&oad a file..."), tr("Read signed ballots from a file"), signedBox);
    QLabel* signedNote = CreateText("signedNote", signedBox);
    signedNote->setText(tr("Signed ballots are the weaker kind: nothing proves that the list is complete or when a ballot was made. Check that yours is in it."));
    QHBoxLayout* signedLayout = new QHBoxLayout();
    signedLayout->addWidget(buttonLoadBallots);
    signedLayout->addWidget(signedNote, 1);
    QVBoxLayout* signedBoxLayout = new QVBoxLayout(signedBox);
    signedBoxLayout->addWidget(signedInput);
    signedBoxLayout->addLayout(signedLayout);

    buttonCount = CreateButton("buttonCount", tr("&Count"), tr("Read the snapshot and the ballots and count them. The first time, the whole chain state is read."), page);
    buttonAudit = CreateButton("buttonAudit", tr("&Audit"), tr("Read everything again from the blocks, take nothing from an earlier count, and list every ballot"), page);
    liveCount = new QCheckBox(tr("Count again with every bloc&k"), page);
    liveCount->setObjectName("liveCount");
    liveCount->setChecked(true);
    liveCount->setToolTip(tr("After the first count, only the new blocks are read"));
    countLine = createWorkLine("count", page);
    QHBoxLayout* countLayout = new QHBoxLayout();
    countLayout->addWidget(buttonCount);
    countLayout->addWidget(buttonAudit);
    countLayout->addWidget(liveCount);
    countLayout->addWidget(countLine.widget, 1);

    optionModel = new QStandardItemModel(this);
    optionView = new AssetTableView(page);
    optionView->setObjectName("optionView");
    optionView->setAccessibleName(tr("Votes of each option"));
    optionView->setModel(optionModel);
    optionView->setSortingEnabled(false);
    optionView->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    SetRows(optionView, 4);

    resultText = CreateText("resultText", page);
    QGridLayout* form = CreateGrid();
    resultHash = CreateDetail("resultHash", tr("Tally hash:"), form, page, true);
    buttonCopyTally = CreateButton("buttonCopyTally", tr("Cop&y tally hash"), tr("Copy the hash that stands for this count, to compare it with others"), page);
    expectedHash = new QLineEdit(page);
    expectedHash->setObjectName("expectedHash");
    expectedHash->setFont(GUIUtil::fixedPitchFont());
    expectedHash->setPlaceholderText(tr("A tally hash that somebody has published"));
    expectedHash->setMaxLength(64);
    QLabel* labelExpected = new QLabel(tr("Co&mpare with:"), page);
    labelExpected->setBuddy(expectedHash);
    AddRow(form, labelExpected, expectedHash);
    expectedText = CreateText("expectedText", page);
    AddRow(form, nullptr, expectedText);
    QHBoxLayout* hashLayout = new QHBoxLayout();
    hashLayout->addWidget(buttonCopyTally);
    hashLayout->addStretch(1);

    auditBox = new QGroupBox(tr("Audit"), page);
    countedModel = new QStandardItemModel(this);
    countedView = new AssetTableView(auditBox);
    countedView->setObjectName("countedView");
    countedView->setAccessibleName(tr("Every ballot and how it was counted"));
    countedView->setModel(countedModel);
    countedView->setSortingEnabled(false);
    countedView->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    countedView->setEmptyText(tr("There is no ballot."));
    SetRows(countedView, 6);
    buttonSaveAudit = CreateButton("buttonSaveAudit", tr("Sa&ve the text of the count..."), tr("Write the text that the tally hash covers to a file. Its SHA256 is the tally hash."), auditBox);
    QHBoxLayout* auditButtons = new QHBoxLayout();
    auditButtons->addWidget(buttonSaveAudit);
    auditButtons->addStretch(1);
    QVBoxLayout* auditLayout = new QVBoxLayout(auditBox);
    auditLayout->addWidget(countedView);
    auditLayout->addLayout(auditButtons);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(resultTitle);
    layout->addWidget(resultState);
    layout->addWidget(signedBox);
    layout->addLayout(countLayout);
    layout->addWidget(optionView);
    layout->addWidget(resultText);
    layout->addLayout(form);
    layout->addLayout(hashLayout);
    layout->addWidget(auditBox);
    layout->addStretch(1);

    connect(buttonCount, SIGNAL(clicked()), this, SLOT(countClicked()));
    connect(buttonAudit, SIGNAL(clicked()), this, SLOT(auditClicked()));
    connect(buttonLoadBallots, SIGNAL(clicked()), this, SLOT(loadBallots()));
    connect(signedInput, &QPlainTextEdit::textChanged, [this]() { signedBallots[currentTxid] = signedInput->toPlainText(); });
    connect(buttonCopyTally, &QPushButton::clicked, [this]() { GUIUtil::setClipboard(counts.value(currentTxid).tallyHash); });
    connect(buttonSaveAudit, SIGNAL(clicked()), this, SLOT(saveResult()));
    connect(expectedHash, SIGNAL(textChanged(QString)), this, SLOT(updateResult()));

    return page;
}

QWidget* VotingPage::createForm()
{
    QWidget* page = new QFrame(this);
    QGridLayout* form = CreateGrid();
    auto addRow = [form, page](const QString& text, QWidget* widget, QLayout* layout) {
        QLabel* label = new QLabel(text, page);
        label->setBuddy(widget);
        AddRow(form, label, widget, layout);
    };
    auto addText = [form, page](const QString& name) {
        QLabel* label = CreateText(name, page);
        AddRow(form, nullptr, label);
        return label;
    };

    formAsset = new QComboBox(page);
    formAsset->setObjectName("formAsset");
    formAsset->setEditable(true);
    formAsset->setFont(GUIUtil::fixedPitchFont());
    formAsset->setInsertPolicy(QComboBox::NoInsert);
    formAsset->lineEdit()->setMaxLength(31);
    formAsset->setToolTip(tr("The asset whose holders vote. NAME# stands for all unique assets of NAME."));
    addRow(tr("Ass&et:"), formAsset, nullptr);
    formAssetText = addText("formAssetText");
    formOfficial = new QCheckBox(tr("Official: &move the owner token in the same transaction"), page);
    formOfficial->setObjectName("formOfficial");
    formOfficial->setToolTip(tr("Shows that the proposal comes from the owner of the asset. The token goes back to the address that holds it."));
    AddRow(form, nullptr, formOfficial);

    formDocument = new QLineEdit(page);
    formDocument->setObjectName("formDocument");
    formDocument->setFont(GUIUtil::fixedPitchFont());
    formDocument->setPlaceholderText(tr("SHA256 of the document (64 hexadecimal digits)"));
    formDocument->setMaxLength(64);
    buttonChooseDocument = CreateButton("buttonChooseDocument", tr("&Choose a file..."), tr("Take the SHA256 of a file. The file isn't sent anywhere."), page);
    QHBoxLayout* documentLayout = new QHBoxLayout();
    documentLayout->addWidget(formDocument, 1);
    documentLayout->addWidget(buttonChooseDocument);
    addRow(tr("&Document:"), formDocument, documentLayout);
    formDocumentText = addText("formDocumentText");

    formOptions = new QSpinBox(page);
    formOptions->setObjectName("formOptions");
    formOptions->setRange(2, 16);
    formMethod = new QComboBox(page);
    formMethod->setObjectName("formMethod");
    formMethod->addItem(tr("A ballot takes one option"), OneOption);
    formMethod->addItem(tr("A ballot takes any number of options (approval)"), Approval);
    formMethod->setAccessibleName(tr("Options per ballot"));
    QHBoxLayout* optionLayout = new QHBoxLayout();
    optionLayout->addWidget(formOptions);
    optionLayout->addWidget(formMethod);
    optionLayout->addStretch(1);
    addRow(tr("Opt&ions:"), formOptions, optionLayout);

    formBallots = new QComboBox(page);
    formBallots->setObjectName("formBallots");
    formBallots->addItem(tr("Transactions on the chain (recommended)"), OnChain);
    formBallots->addItem(tr("Signed messages (weaker)"), Signed);
    addRow(tr("Ba&llots:"), formBallots, nullptr);
    formBallotsText = addText("formBallotsText");

    formSnapshot = new QComboBox(page);
    formSnapshot->setObjectName("formSnapshot");
    formSnapshot->addItem(tr("The newest block when it is sent"), SnapshotNow);
    formSnapshot->addItem(tr("This block:"), SnapshotAt);
    formSnapshotHeight = new QSpinBox(page);
    formSnapshotHeight->setObjectName("formSnapshotHeight");
    formSnapshotHeight->setRange(1, 99999999);
    formSnapshotHeight->setAccessibleName(tr("Height of the snapshot block"));
    QHBoxLayout* snapshotLayout = new QHBoxLayout();
    snapshotLayout->addWidget(formSnapshot);
    snapshotLayout->addWidget(formSnapshotHeight);
    snapshotLayout->addStretch(1);
    addRow(tr("Snapsh&ot:"), formSnapshot, snapshotLayout);
    formSnapshotText = addText("formSnapshotText");

    formLength = new QSpinBox(page);
    formLength->setObjectName("formLength");
    formLength->setRange(1, MAX_SPAN);
    formLength->setSingleStep(1440);
    formLength->setValue(DEFAULT_LENGTH);
    formLength->setSuffix(tr(" blocks"));
    formLengthText = CreateText("formLengthText", page);
    QHBoxLayout* lengthLayout = new QHBoxLayout();
    lengthLayout->addWidget(formLength);
    lengthLayout->addWidget(formLengthText, 1);
    addRow(tr("Votin&g time:"), formLength, lengthLayout);

    formQuorum = new QDoubleSpinBox(page);
    formQuorum->setObjectName("formQuorum");
    formQuorum->setRange(0, 100);
    formQuorum->setDecimals(2);
    formQuorum->setValue(DEFAULT_QUORUM);
    formQuorum->setSuffix("%");
    formQuorumText = CreateText("formQuorumText", page);
    QHBoxLayout* quorumLayout = new QHBoxLayout();
    quorumLayout->addWidget(formQuorum);
    quorumLayout->addWidget(formQuorumText, 1);
    addRow(tr("&Quorum:"), formQuorum, quorumLayout);

    formThreshold = new QDoubleSpinBox(page);
    formThreshold->setObjectName("formThreshold");
    formThreshold->setRange(0, 100);
    formThreshold->setDecimals(2);
    formThreshold->setValue(DEFAULT_THRESHOLD);
    formThreshold->setSuffix("%");
    QLabel* thresholdText = CreateText("formThresholdText", page);
    thresholdText->setText(tr("of the votes that did not abstain: what an option needs to pass."));
    QHBoxLayout* thresholdLayout = new QHBoxLayout();
    thresholdLayout->addWidget(formThreshold);
    thresholdLayout->addWidget(thresholdText, 1);
    addRow(tr("&Threshold:"), formThreshold, thresholdLayout);

    formTimes = addText("formTimes");

    buttonCreate = CreateButton("buttonCreate", tr("Re&view and send..."), tr("Show the proposal and the fee, and ask before anything is sent"), page);
    buttonCreate->setDefault(true);
    formText = CreateText("formText", page);
    QHBoxLayout* buttonLayout = new QHBoxLayout();
    buttonLayout->addWidget(buttonCreate);
    buttonLayout->addStretch(1);

    // Two kinds of proposal: ballots (phase 1, no fork) and vote tokens (consensus, deployment vote_tokens)
    QWidget* ballotPage = new QWidget(page);
    QVBoxLayout* ballotLayout = new QVBoxLayout(ballotPage);
    ballotLayout->setContentsMargins(0, 0, 0, 0);
    ballotLayout->addLayout(form);
    ballotLayout->addLayout(buttonLayout);
    ballotLayout->addWidget(formText);
    ballotLayout->addStretch(1);
    tokenVoteForm = new TokenVoteForm(page);
    tokenVoteForm->setObjectName("tokenVoteForm");
    formStack = new QStackedWidget(page);
    formStack->addWidget(ballotPage);
    formStack->addWidget(tokenVoteForm);

    formKind = new QComboBox(page);
    formKind->setObjectName("formKind");
    formKind->addItem(tr("Ballots (no fork)"));
    formKind->addItem(tr("Vote tokens (consensus)"));
    formKind->setAccessibleName(tr("Kind of proposal"));
    formKindText = CreateText("formKindText", page);
    formKindLabel = new QLabel(tr("&Kind:"), page);
    formKindLabel->setBuddy(formKind);
    QHBoxLayout* kindLayout = new QHBoxLayout();
    kindLayout->addWidget(formKindLabel);
    kindLayout->addWidget(formKind);
    kindLayout->addStretch(1);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(kindLayout);
    layout->addWidget(formKindText);
    layout->addWidget(formStack);
    layout->addStretch(1);

    connect(formKind, SIGNAL(currentIndexChanged(int)), this, SLOT(kindChanged()));
    connect(tokenVoteForm, &TokenVoteForm::sent, [this](const QString& name, const QString&) {
        tokenVotes->refresh();
        tokenVotes->selectVote(name);
    });
    kindChanged();
    formKind->setVisible(false);
    formKindLabel->setVisible(false);
    formKindText->setVisible(false);
    connect(formAsset, SIGNAL(editTextChanged(QString)), this, SLOT(updateForm()));
    connect(formOfficial, SIGNAL(toggled(bool)), this, SLOT(updateForm()));
    connect(formDocument, SIGNAL(textChanged(QString)), this, SLOT(updateForm()));
    connect(buttonChooseDocument, SIGNAL(clicked()), this, SLOT(chooseDocument()));
    connect(formBallots, SIGNAL(currentIndexChanged(int)), this, SLOT(updateForm()));
    connect(formSnapshot, SIGNAL(currentIndexChanged(int)), this, SLOT(updateForm()));
    connect(formSnapshotHeight, SIGNAL(valueChanged(int)), this, SLOT(updateForm()));
    connect(formLength, SIGNAL(valueChanged(int)), this, SLOT(updateForm()));
    connect(formQuorum, SIGNAL(valueChanged(double)), this, SLOT(updateForm()));
    connect(buttonCreate, SIGNAL(clicked()), this, SLOT(createClicked()));

    return page;
}

void VotingPage::kindChanged()
{
    const bool fTokens = formKind->currentIndex() == 1;
    formStack->setCurrentIndex(fTokens ? 1 : 0);
    if (fTokens)
        formKindText->setText(tr("Counted by every node (consensus, deployment vote_tokens). Only the owner of the asset registers a vote, for 100 coins. "
                                 "Holders claim one token per unit they held after the snapshot, may pass tokens on to a delegate, and vote by "
                                 "sending them to the address of an option. A cast vote is final; after the last block the tokens can't move."));
    else
        formKindText->setText(tr("No fork: works with the nodes of today. Anyone can make a proposal; the owner's are shown as official. Each holder "
                                 "votes with what it held after the snapshot block, by a small transaction or a signed message, and can change "
                                 "the vote later. Anyone counts again from the blocks and gets the same result."));
    if (fTokens && tokenVoteForm)
        tokenVoteForm->refresh();
}

void VotingPage::updateKinds()
{
    const bool fActive = backend && backend->tokenVotesActive();
    if (!fActive && formKind->currentIndex() != 0)
        formKind->setCurrentIndex(0);
    formKind->setVisible(fActive);
    formKindLabel->setVisible(fActive);
    formKindText->setVisible(fActive);
}

void VotingPage::setBackend(VotingBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    tokenVotes->setBackend(backend);
    tokenVoteForm->setBackend(backend);
    updateKinds();
    if (backend) {
        connect(backend, SIGNAL(statusChanged()), this, SLOT(updateStatus()));
        connect(backend, SIGNAL(proposalsChanged()), this, SLOT(updateKinds()));
        connect(backend, SIGNAL(statusChanged()), this, SLOT(updateKinds()));
        connect(backend, SIGNAL(proposalsChanged()), this, SLOT(reloadProposals()));
        connect(backend, SIGNAL(walletChanged()), this, SLOT(walletChanged()));
        connect(backend, SIGNAL(workProgress(int)), this, SLOT(workProgressed(int)));
        connect(backend, SIGNAL(searchFinished(int,QString)), this, SLOT(searchFinished(int,QString)));
        connect(backend, SIGNAL(lookupFinished(QString,QString)), this, SLOT(lookupFinished(QString,QString)));
        connect(backend, SIGNAL(weightsFinished(VoteWeights,QString)), this, SLOT(weightsFinished(VoteWeights,QString)));
        connect(backend, SIGNAL(countFinished(VoteCount,QString)), this, SLOT(countFinished(VoteCount,QString)));
    }
    updateStatus();
}

void VotingPage::showTab(int index)
{
    tabs()->setCurrentIndex(index);
}

void VotingPage::showEvent(QShowEvent* event)
{
    AssetPage::showEvent(event);
    updateStatus();
}

void VotingPage::updateStatus()
{
    if (!backend)
        return;

    setFeatureStatus(backend->status());
    reloadProposals();
    walletChanged();
}

void VotingPage::walletChanged()
{
    if (!backend)
        return;

    const QString asset = formAsset->currentText();
    const bool fBlocked = formAsset->blockSignals(true);
    formAsset->clear();
    if (featureStatus().usable())
        formAsset->addItems(backend->votableAssets());
    if (!asset.isEmpty())
        formAsset->setEditText(asset);
    formAsset->blockSignals(fBlocked);
    updateForm();
    updateBallot();
}

void VotingPage::updateEmptyTexts()
{
    if (!featureStatus().usable())
        proposalView->setEmptyText(QString());
    else if (proxy->isFiltered() && model->rowCount() > 0)
        proposalView->setEmptyText(tr("No proposal matches the filter."));
    else if (!backend || backend->searchedFrom() < 0)
        proposalView->setEmptyText(tr("Proposals are in the blocks. Find them by reading the blocks, or look one up by its transaction ID."));
    else
        proposalView->setEmptyText(tr("There is no proposal in the blocks from %1 on.").arg(backend->searchedFrom()));
}

const VoteProposal* VotingPage::currentProposal() const
{
    const int row = model->rowOf(currentTxid);
    return row < 0 ? nullptr : &model->proposal(row);
}

VoteProposal::State VotingPage::currentState() const
{
    const VoteProposal* proposal = currentProposal();
    return proposal ? proposal->stateAt(model->tip()) : VoteProposal::Invalid;
}

void VotingPage::selectProposal(const QString& txid)
{
    const int row = model->rowOf(txid);
    if (row < 0)
        return;
    const QModelIndex index = proxy->mapFromSource(model->index(row, 0));
    if (index.isValid()) {
        proposalView->setCurrentIndex(index);
        proposalView->selectRow(index.row());
    }
    if (currentTxid != txid) {
        currentTxid = txid;
        updateProposal();
    }
}

//
// Proposals
//

void VotingPage::reloadProposals()
{
    if (!backend)
        return;

    const int nTip = backend->tipHeight();
    const int nBefore = model->tip();
    fListChanging = true;
    if (featureStatus().usable())
        model->setProposals(backend->proposals(), nTip);
    else
        model->setProposals(QList<VoteProposal>(), nTip);
    keepSelection();
    if (currentTxid.isEmpty() && proxy->rowCount() > 0)
        proposalView->selectRow(0);
    if (!searchHeight->hasFocus() && (searchHeight->value() == 0 || searchHeight->value() == std::max(1, nBefore - DEFAULT_SEARCH)))
        searchHeight->setValue(std::max(1, nTip - DEFAULT_SEARCH));
    if (formSnapshot->currentData().toInt() == SnapshotNow) {
        const bool fBlocked = formSnapshotHeight->blockSignals(true);
        formSnapshotHeight->setValue(nTip);
        formSnapshotHeight->blockSignals(fBlocked);
    }
    updateEmptyTexts();
    updateProposal();
    updateForm();

    // What is known about the proposal follows the chain
    const VoteProposal* proposal = currentProposal();
    if (proposal && weights.contains(currentTxid) && work == NoWork && isVisible() && tabs()->currentIndex() == TAB_BALLOT && nTip != nBefore) {
        bool fPending = false;
        for (const OwnBallot& ballot : weights[currentTxid].ballots)
            fPending |= ballot.height < 0;
        if (fPending && buttonWeights->isEnabled() && backend->startWeights(*proposal))
            setWork(Weights, tr("Looking for your ballots..."));
    }
    if (proposal && counts.contains(currentTxid) && liveCount->isChecked() && work == NoWork && isVisible() && tabs()->currentIndex() == TAB_RESULT) {
        const VoteCount& count = counts[currentTxid];
        const bool fNewBlocks = !proposal->fSigned && std::min(nTip, proposal->endHeight) > count.countedThrough;
        const bool fNowFinal = !count.fFinal && currentState() == VoteProposal::Final;
        if ((fNewBlocks || fNowFinal || !backend->isCurrent(count)) && countProblem().isEmpty())
            startCount(false);
    }
}

void VotingPage::keepSelection()
{
    // A view selects another row when the one that was selected goes away. The tabs stay with their proposal.
    fListChanging = true;
    const int row = model->rowOf(currentTxid);
    const QModelIndex index = row < 0 ? QModelIndex() : proxy->mapFromSource(model->index(row, 0));
    if (!index.isValid())
        proposalView->clearSelection();
    else if (!proposalView->selectionModel()->isRowSelected(index.row(), QModelIndex()))
        proposalView->selectRow(index.row());
    fListChanging = false;
}

void VotingPage::filterProposals()
{
    fListChanging = true;
    proxy->setFilter((VoteProposalProxy::Filter)proposalFilter->currentData().toInt());
    proxy->setText(proposalText->text());
    keepSelection();
    updateEmptyTexts();
    updateButtons();
}

void VotingPage::proposalSelected()
{
    const QModelIndexList rows = proposalView->selectionModel()->selectedRows();
    if (fListChanging || rows.isEmpty() || currentTxid == rows.first().data(VoteProposalModel::TxidRole).toString())
        return;
    currentTxid = rows.first().data(VoteProposalModel::TxidRole).toString();
    updateProposal();
}

void VotingPage::updateProposal()
{
    const VoteProposal* proposal = currentProposal();
    if (!proposal) {
        for (QLabel* label : {detailAsset, detailState, detailHeights, detailRules, detailDocument, detailDocumentText, detailId})
            label->setText(QString());
    } else {
        detailAsset->setText(proposal->asset + (proposal->fOfficial ? tr(" - official, from the owner of the asset") : tr(" - not official, anyone could have made it")));
        QString state = VoteProposalModel::stateDetail(*proposal, model->tip());
        if (proposal->fPruned)
            state += " " + tr("This node is pruned and no longer has the blocks after the snapshot, so it can't count this vote.");
        detailState->setText(state);
        detailHeights->setText(proposal->height < 0 ? tr("Snapshot after block %1, ballots until block %2").arg(proposal->snapshotHeight).arg(proposal->endHeight) :
            tr("Snapshot after block %1, ballots in blocks %2 to %3, final with block %4").arg(proposal->snapshotHeight).arg(proposal->firstHeight).arg(proposal->endHeight).arg(proposal->finalHeight));
        detailRules->setText((proposal->quorum ? tr("Quorum: %1 of the supply that can vote. ").arg(VoteProposalModel::percentText(proposal->quorum)) : tr("No quorum. ")) +
            tr("Threshold: %1 of the votes that did not abstain. ").arg(VoteProposalModel::percentText(proposal->threshold)) +
            (proposal->fApproval ? tr("%1 options, any number of them per ballot. ").arg(proposal->options) : tr("%1 options, one per ballot. ").arg(proposal->options)) +
            (proposal->fSigned ? tr("Ballots are signed messages (weaker).") : tr("Ballots are transactions.")));
        detailDocument->setText(proposal->documentHash);
        if (documents.contains(proposal->txid)) {
            const VoteDocument& document = documents[proposal->txid];
            QStringList lines;
            lines.append(document.title.isEmpty() ? tr("You have a file with this hash.") : tr("Your file has this hash. Title: %1").arg(document.title));
            if (!document.text.isEmpty())
                lines.append(cleanText(document.text, 400));
            for (int option = 0; option < proposal->options && option < document.options.size(); option++)
                lines.append(optionText(*proposal, option));
            detailDocumentText->setText(lines.join("\n"));
        } else {
            detailDocumentText->setText(tr("The question and the options are in this document, which is not on the chain. Get it from whoever made the proposal, and check it here."));
        }
        detailId->setText(proposal->txid);
    }

    updateChoices();
    updateBallot();

    // The ballots to count belong to the proposal
    const QString ballots = signedBallots.value(currentTxid);
    if (signedInput->toPlainText() != ballots) {
        const bool fBlocked = signedInput->blockSignals(true);
        signedInput->setPlainText(ballots);
        signedInput->blockSignals(fBlocked);
    }
    updateResult();
    updateButtons();
}

void VotingPage::updateButtons()
{
    const VoteProposal* proposal = currentProposal();
    const bool fIdle = work == NoWork;
    const QString id = proposalText->text().trimmed().section(':', 0, 0);

    buttonSearch->setEnabled(backend && fIdle);
    buttonLookup->setEnabled(backend && fIdle && IsSha256(id));
    buttonCopyHash->setEnabled(proposal);
    buttonCopyId->setEnabled(proposal);
    buttonCheckDocument->setEnabled(proposal);
    buttonOpenDocument->setEnabled(proposal);
    buttonVote->setEnabled(proposal);
    buttonResult->setEnabled(proposal);
    const VoteProposal::State state = currentState();
    buttonWeights->setEnabled(proposal && fIdle && !proposal->fPruned && state != VoteProposal::Invalid && state != VoteProposal::Orphaned &&
        state != VoteProposal::Unconfirmed && model->tip() >= proposal->snapshotHeight);
    buttonCount->setEnabled(fIdle && countProblem().isEmpty());
    buttonAudit->setEnabled(buttonCount->isEnabled());
}

void VotingPage::showProposalMenu(const QPoint& pos)
{
    const QModelIndex index = proposalView->indexAt(pos);
    if (!index.isValid())
        return;

    selectProposal(index.data(VoteProposalModel::TxidRole).toString());
    QMenu menu(this);
    for (QPushButton* button : {buttonVote, buttonResult, buttonCopyHash, buttonCheckDocument, buttonOpenDocument, buttonCopyId}) {
        QAction* action = menu.addAction(button->text(), button, SLOT(click()));
        action->setEnabled(button->isEnabled());
    }
    menu.exec(proposalView->viewport()->mapToGlobal(pos));
}

void VotingPage::setWork(Work _work, const QString& text)
{
    work = _work;
    const QList<QPair<Work, WorkLine*> > lines = {{Search, &searchLine}, {Weights, &weightsLine}, {Count, &countLine}};
    for (const QPair<Work, WorkLine*>& item : lines) {
        const bool fThis = item.first == work;
        item.second->bar->setVisible(fThis);
        item.second->cancel->setVisible(fThis);
        if (fThis) {
            item.second->bar->setValue(0);
            item.second->cancel->setEnabled(true);
            item.second->text->setText(text);
        }
    }
    searchLine.widget->setVisible(work == Search || work == Lookup || !searchLine.text->text().isEmpty());
    updateButtons();
    updateBallot();
}

void VotingPage::endWork(WorkLine& line, const QString& text)
{
    setWork(NoWork, QString());
    line.text->setText(text == "Cancelled" ? tr("Cancelled.") : text);
    searchLine.widget->setVisible(!searchLine.text->text().isEmpty());
}

void VotingPage::workProgressed(int percent)
{
    for (WorkLine* line : {&searchLine, &weightsLine, &countLine})
        line->bar->setValue(percent);
}

void VotingPage::searchClicked()
{
    if (!backend || !buttonSearch->isEnabled() || !backend->startSearch(searchHeight->value()))
        return;
    setWork(Search, tr("Reading the blocks from %1 on...").arg(searchHeight->value()));
}

void VotingPage::searchFinished(int found, const QString& error)
{
    const QString text = tr("New proposals: %1").arg(found);
    endWork(searchLine, error.isEmpty() ? text : error == "Cancelled" ? tr("Cancelled. %1").arg(text) : tr("%1 %2").arg(error, text));
    reloadProposals();
}

void VotingPage::lookupClicked()
{
    if (!backend || !buttonLookup->isEnabled())
        return;

    const QString text = proposalText->text().trimmed();
    bool fHeight = false;
    const int nHeight = text.section(':', 1).toInt(&fHeight);
    const QString txid = text.section(':', 0, 0).toLower();
    if (!backend->startLookup(txid, fHeight ? nHeight : -1))
        return;
    setWork(Lookup, QString());
    searchLine.text->setText(tr("Looking up the proposal..."));
}

void VotingPage::lookupFinished(const QString& txid, const QString& error)
{
    endWork(searchLine, error.isEmpty() ? QString() : tr("The proposal wasn't found: %1").arg(error));
    reloadProposals();
    if (error.isEmpty()) {
        proposalFilter->setCurrentIndex(proposalFilter->findData(VoteProposalProxy::All));
        proposalText->setText(txid);
        selectProposal(txid);
    }
}

void VotingPage::copyDocumentHash()
{
    if (const VoteProposal* proposal = currentProposal())
        GUIUtil::setClipboard(proposal->documentHash);
}

void VotingPage::copyProposal()
{
    if (const VoteProposal* proposal = currentProposal())
        GUIUtil::setClipboard(proposal->txid);
}

void VotingPage::openDocument()
{
    const VoteProposal* proposal = currentProposal();
    if (!proposal || !backend)
        return;

    const QUrl url = documentUrl(backend->gatewayUrl(), proposal->documentHash);
    if (!url.isValid()) {
        QMessageBox::warning(this, tr("Open with gateway"), tr("The IPFS viewer in the options is not a web address that contains %s."), QMessageBox::Ok);
        return;
    }

    QMessageBox box(QMessageBox::Warning, tr("Open with gateway?"), tr("Open this address in your browser?"), QMessageBox::Yes | QMessageBox::No, this);
    box.setObjectName("openWithGateway");
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(url.toString() + "\n\n" +
        tr("Anyone can make a proposal with any document. It hasn't been checked, so treat it like a link from a stranger.") + "\n\n" +
        tr("%1 learns your network address and which document you open, and could show you another one. Save the file and check it with \"Check a file\".").arg(url.host()) + "\n\n" +
        tr("The document is only found if it was added to IPFS as one raw block (CID version 1, raw leaves, up to 256 KiB)."));
    box.setDefaultButton(QMessageBox::No);
    box.setEscapeButton(QMessageBox::No);
    if (box.exec() == QMessageBox::Yes)
        urlOpener(url);
}

void VotingPage::checkDocument()
{
    const VoteProposal* proposal = currentProposal();
    if (!proposal)
        return;
    const QString txid = proposal->txid;
    const QString documentHash = proposal->documentHash;
    const QString name = fileChooser(false, tr("Check a file against the document hash"));
    if (name.isEmpty())
        return;

    QFile file(name);
    if (!file.open(QIODevice::ReadOnly) || file.size() > MAX_DOCUMENT_SIZE) {
        QMessageBox::critical(this, tr("Check a file"), tr("The file can't be read, or is larger than 16 MiB."), QMessageBox::Ok);
        return;
    }
    const QByteArray data = file.readAll();
    if (QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != documentHash.toLatin1()) {
        QMessageBox::warning(this, tr("Check a file"), tr("This is not the document of the proposal: its hash is another one."), QMessageBox::Ok);
        return;
    }
    VoteDocument document;
    VoteDocument::parse(data, document);
    documents[txid] = document;
    choiceShown.clear();
    updateProposal();
}

//
// Ballot
//

void VotingPage::updateChoices()
{
    const VoteProposal* proposal = currentProposal();
    const QString shown = proposal ? proposal->txid : QString();
    if (choiceShown == shown && (choiceWidget || !proposal))
        return;
    choiceShown = shown;

    delete choiceWidget;
    choiceWidget = new QFrame(choiceBox);
    choiceButtons.clear();
    QVBoxLayout* layout = new QVBoxLayout(choiceWidget);
    layout->setContentsMargins(0, 0, 0, 0);
    choiceLayout->addWidget(choiceWidget);
    if (!proposal)
        return;

    for (int option = 0; option <= proposal->options; option++) {
        const bool fAbstain = option == proposal->options;
        const QString text = (fAbstain ? tr("Abstain: counts for the quorum, but for no option") : optionText(*proposal, option)).replace("&", "&&");
        QAbstractButton* button;
        if (proposal->fApproval)
            button = new QCheckBox(text, choiceWidget);
        else
            button = new QRadioButton(text, choiceWidget);
        button->setObjectName(fAbstain ? QString("choiceAbstain") : QString("choice%1").arg(option));
        layout->addWidget(button);
        choiceButtons.append(button);
        connect(button, &QAbstractButton::toggled, [this, button, fAbstain](bool fChecked) {
            // Abstaining goes with no option
            for (QAbstractButton* other : choiceButtons) {
                if (fChecked && other != button && (fAbstain || other == choiceButtons.last()) && qobject_cast<QCheckBox*>(other))
                    other->setChecked(false);
            }
            updateBallot();
        });
    }
}

bool VotingPage::currentChoice(quint16& choice) const
{
    const VoteProposal* proposal = currentProposal();
    if (!proposal || choiceButtons.size() != proposal->options + 1)
        return false;
    if (choiceButtons.last()->isChecked()) {
        choice = proposal->abstain();
        return true;
    }
    choice = 0;
    bool fChosen = false;
    for (int option = 0; option < proposal->options; option++) {
        if (!choiceButtons.at(option)->isChecked())
            continue;
        fChosen = true;
        if (proposal->fApproval)
            choice |= 1 << option;
        else
            choice = option;
    }
    return fChosen;
}

QStringList VotingPage::checkedAddresses() const
{
    QStringList addresses;
    for (int row = 0; row < addressModel->rowCount(); row++) {
        const QStandardItem* item = addressModel->item(row);
        if (item->isCheckable() && item->checkState() == Qt::Checked)
            addresses.append(item->text());
    }
    return addresses;
}

QString VotingPage::weightsText(const VoteProposal& proposal, const VoteWeights& found) const
{
    const QString snapshot = tr("after block %1").arg(proposal.snapshotHeight);
    QString text;
    switch (found.reason) {
    case VoteWeights::None:
        text = tr("This wallet can vote with %1 %2, what it held %3.").arg(amountText(found.weight), proposal.asset, snapshot);
        if (found.eligible > 0)
            text += " " + tr("That is %1% of all votes.").arg(QString::number(100.0 * found.weight / found.eligible, 'f', 2));
        if (found.fSentSince)
            text += " " + tr("It was sent on since then; the votes stay with this wallet.");
        if (found.frozen)
            text += " " + tr("Another %1 were frozen then and have no vote.").arg(amountText(found.frozen));
        break;
    case VoteWeights::AllFrozen:
        text = tr("No votes: the %1 %2 that this wallet held %3 were frozen then by the issuer. What happened later doesn't change that.").arg(amountText(found.frozen), proposal.asset, snapshot);
        break;
    case VoteWeights::WatchOnlyWallet:
        text = tr("No votes: this wallet only watches the addresses that held %1 %2. It has no keys to sign for them.").arg(proposal.asset, snapshot);
        break;
    case VoteWeights::SentBefore:
        text = tr("No votes: this wallet had held %1, but had sent it on by the snapshot, so it held none %2.").arg(proposal.asset, snapshot);
        break;
    case VoteWeights::ReceivedLater:
        text = tr("No votes: this wallet holds %1 now, but received it after the snapshot. It held none %2.").arg(proposal.asset, snapshot);
        break;
    case VoteWeights::NeverHeld:
        text = tr("No votes: this wallet held no %1 %2.").arg(proposal.asset, snapshot);
        break;
    }
    if (found.reason != VoteWeights::None)
        text += " " + tr("This was read from the chain itself; an asset index would give the same.");

    if (!found.ballots.isEmpty()) {
        // Which one counts is told for each address in the table
        const OwnBallot& ballot = found.ballots.last();
        text += "\n" + (ballot.height < 0 ?
            tr("Your last ballot: %1. It isn't in a block yet. Transaction: %2").arg(choiceText(proposal, ballot.choice), ballot.txid) :
            tr("Your last ballot: %1, in block %2. Transaction: %3").arg(choiceText(proposal, ballot.choice)).arg(ballot.height).arg(ballot.txid));
        if (currentState() == VoteProposal::Open)
            text += "\n" + tr("You can change your vote until block %1. A new ballot replaces the earlier one; both stay visible on the chain.").arg(proposal.endHeight);
    }
    return text;
}

QString VotingPage::ballotProblem() const
{
    const VoteProposal* proposal = currentProposal();
    if (!featureStatus().usable())
        return featureStatus().text;
    if (!backend || !proposal)
        return tr("Choose a proposal on the Proposals page.");
    const VoteProposal::State state = currentState();
    // Signed ballots are collected outside of the chain, for which the last block doesn't matter
    if (state != VoteProposal::Open && !(proposal->fSigned && state == VoteProposal::Closing))
        return VoteProposalModel::stateDetail(*proposal, model->tip());
    if (proposal->fPruned)
        return tr("This node is pruned: it has deleted the blocks after the snapshot and can't work out who had votes. Vote with a node that has all blocks.");
    if (!weights.contains(proposal->txid))
        return tr("Work out your votes first.");
    const VoteWeights& found = weights[proposal->txid];
    if (!backend->isCurrent(found))
        return tr("The chain was reorganised, and the snapshot is another block now. Work out your votes again.");
    if (found.reason != VoteWeights::None)
        return tr("This wallet has no votes in this proposal.");
    if (checkedAddresses().isEmpty())
        return tr("Tick at least one address.");
    quint16 choice;
    if (!currentChoice(choice))
        return tr("Choose an option.");
    return QString();
}

void VotingPage::updateBallot()
{
    const VoteProposal* proposal = currentProposal();
    ballotTitle->setText(proposal ? proposalTitle(*proposal) : QString());
    ballotTitle->setVisible(proposal);

    QStringList warnings;
    if (proposal && proposal->fSigned)
        warnings.append(tr("The ballots of this proposal are signed messages, the weaker kind: somebody collects them, and nothing on the chain proves that none was left out or when it was made."));
    if (proposal && !documents.contains(proposal->txid))
        warnings.append(tr("You haven't checked the document. The options are only known by their numbers; which is which is in the document."));
    ballotWarning->setText(warnings.join("\n"));
    ballotWarning->setVisible(!warnings.isEmpty());

    // Addresses
    const bool fKnown = proposal && weights.contains(proposal->txid);
    const QString shown = fKnown ? proposal->txid : QString();
    QMap<QString, QString> last; // the choice that counts for an address
    if (fKnown) {
        const VoteWeights& found = weights[proposal->txid];
        for (const OwnBallot& ballot : found.ballots) {
            for (const QString& address : ballot.addresses)
                last[address] = ballot.height < 0 ? tr("%1 (not in a block yet)").arg(choiceText(*proposal, ballot.choice)) : choiceText(*proposal, ballot.choice);
        }
        weightText->setText(weightsText(*proposal, found));
    } else {
        weightText->setText(proposal ? tr("What this wallet held after block %1 is read from the chain state. That can take minutes on a large chain, needs no index, and goes on in the background.").arg(proposal->snapshotHeight) : tr("Choose a proposal on the Proposals page."));
    }
    disconnect(addressModel, SIGNAL(itemChanged(QStandardItem*)), this, SLOT(updateBallot()));
    if (addressModel->property("shown").toString() != shown || !fKnown) {
        addressModel->clear();
        addressModel->setHorizontalHeaderLabels({tr("Address"), tr("Votes"), tr("Your vote")});
        if (fKnown) {
            for (const VoteAddress& address : weights[proposal->txid].addresses) {
                QStandardItem* item = Item(address.address, true);
                const bool fCanVote = address.kind == VoteAddress::CanVote;
                item->setCheckable(fCanVote);
                if (fCanVote)
                    item->setCheckState(unticked.value(shown).contains(address.address) ? Qt::Unchecked : Qt::Checked);
                QString text = last.value(address.address, tr("None"));
                if (address.kind == VoteAddress::Frozen)
                    text = tr("Frozen, can't vote");
                else if (address.kind == VoteAddress::WatchOnly)
                    text = tr("Only watched, can't vote");
                else if (address.kind == VoteAddress::NoVote)
                    text = tr("Can't vote");
                item->setAccessibleText(tr("%1, %2 votes, %3").arg(address.address, amountText(address.amount), text));
                addressModel->appendRow({item, Item(amountText(address.amount)), Item(text)});
            }
        }
        const int nChar = addressView->fontMetrics().averageCharWidth();
        addressView->setColumnWidth(0, nChar * 46);
        addressView->setColumnWidth(1, nChar * 18);
        addressModel->setProperty("shown", shown);
    } else {
        // What the user has unticked stays so when the list is made again
        unticked[shown].clear();
        for (int row = 0; row < addressModel->rowCount(); row++) {
            if (!addressModel->item(row)->isCheckable())
                continue;
            if (addressModel->item(row)->checkState() != Qt::Checked)
                unticked[shown].append(addressModel->item(row)->text());
            if (last.contains(addressModel->item(row)->text()))
                addressModel->item(row, 2)->setText(last.value(addressModel->item(row)->text()));
        }
    }
    connect(addressModel, SIGNAL(itemChanged(QStandardItem*)), this, SLOT(updateBallot()));
    addressView->setVisible(addressModel->rowCount() > 0);
    SetRows(addressView, std::min(std::max(addressModel->rowCount(), 2), 5));

    choiceBox->setVisible(proposal);
    const QString problem = ballotProblem();
    const bool fSigned = proposal && proposal->fSigned;
    buttonCast->setText(fSigned ? tr("Re&view and sign...") : tr("Re&view and vote..."));
    buttonCast->setEnabled(problem.isEmpty() && work == NoWork);
    const QString result = ballotText->property("proposal").toString() == currentTxid ? ballotText->property("result").toString() : QString();
    if (!result.isEmpty())
        ballotText->setText(result);
    else if (!problem.isEmpty())
        ballotText->setText(problem);
    else if (backend && backend->isWalletLocked())
        ballotText->setText(tr("The wallet is locked. You are asked for the passphrase when you vote."));
    else
        ballotText->setText(QString());

    const QString ballots = fSigned ? ownSigned.value(currentTxid) : QString();
    if (signedText->toPlainText() != ballots)
        signedText->setPlainText(ballots);
    for (QWidget* widget : {(QWidget*)signedText, (QWidget*)buttonCopySigned, (QWidget*)buttonSaveSigned})
        widget->setVisible(!ballots.isEmpty());
}

void VotingPage::weightsClicked()
{
    const VoteProposal* proposal = currentProposal();
    if (!backend || !proposal || !buttonWeights->isEnabled() || !backend->startWeights(*proposal))
        return;
    ballotText->setProperty("result", QString());
    setWork(Weights, tr("Reading the holders after block %1...").arg(proposal->snapshotHeight));
}

void VotingPage::weightsFinished(const VoteWeights& found, const QString& error)
{
    if (error.isEmpty()) {
        weights[found.proposal] = found;
        addressModel->setProperty("shown", QString());
    }
    endWork(weightsLine, error.isEmpty() ? QString() : error);
    updateBallot();
}

bool VotingPage::warnSyncing()
{
    if (!backend->isSyncing())
        return true;
    GUIUtil::SyncWarningMessage syncWarning(this);
    return syncWarning.showTransactionSyncWarningMessage();
}

void VotingPage::voteClicked()
{
    ballotText->setProperty("result", QString());
    updateBallot();
    quint16 choice = 0;
    if (!backend || !buttonCast->isEnabled() || !currentChoice(choice) || !warnSyncing())
        return;

    const VoteProposal proposal = *currentProposal();
    const QStringList addresses = checkedAddresses();
    const VoteWeights& found = weights[proposal.txid];

    std::shared_ptr<void> unlocked = backend->unlockWallet();
    if (!unlocked)
        return; // the user didn't want to

    qint64 nWeight = 0;
    bool fChange = false;
    for (const VoteAddress& address : found.addresses) {
        if (addresses.contains(address.address))
            nWeight += address.amount;
    }
    for (const OwnBallot& ballot : found.ballots) {
        for (const QString& address : ballot.addresses)
            fChange |= addresses.contains(address);
    }

    QString question = proposal.fSigned ? tr("Sign this ballot?") : fChange ? tr("Change your vote to this?") : tr("Send this ballot?");
    question += "<hr /><table>";
    question += Row(tr("Asset:"), proposal.asset + (proposal.fOfficial ? tr(" (official)") : tr(" (not official)")));
    question += Row(tr("Proposal:"), proposal.txid);
    question += Row(tr("Choice:"), choiceText(proposal, choice), true);
    question += Row(tr("Votes:"), amountText(nWeight), true);
    question += Row(tr("Addresses:"), addresses.size() <= 3 ? addresses.join(" ") : QString::number(addresses.size()));

    const QString linked = addresses.size() > 1 ? " " + tr("The transaction shows that the addresses belong together.") : QString();
    if (proposal.fSigned) {
        question += "</table><hr />";
        question += GUIUtil::HtmlEscape(tr("Nothing is sent. You get a text to give to whoever collects the ballots. Anyone who has it can read it, and it proves how you voted. This kind of ballot is weaker: the collector can leave it out."));

        SendConfirmationDialog confirmation(tr("Confirm ballot"), question, confirmDelay, this);
        confirmation.setObjectName("confirmBallot");
        confirmation.exec();
        if (confirmation.result() != QMessageBox::Yes)
            return;
        QString ballots, error;
        if (!backend->signBallots(proposal, choice, addresses, ballots, error)) {
            QMessageBox::critical(this, tr("Vote"), tr("The ballot couldn't be signed: %1").arg(error), QMessageBox::Ok);
            return;
        }
        ownSigned[proposal.txid] = ballots;
        ballotText->setProperty("proposal", proposal.txid);
        ballotText->setProperty("result", tr("Signed. Nothing was sent: give this text to whoever collects the ballots. A ballot that you sign later replaces it."));
        updateBallot();
        ScrollTo(buttonCopySigned);
        return;
    }

    QString error;
    std::unique_ptr<PendingVote> pending = backend->prepareBallots(proposal, choice, addresses, error);
    if (!pending) {
        QMessageBox::critical(this, tr("Vote"), tr("The ballot couldn't be made: %1").arg(error), QMessageBox::Ok);
        return;
    }
    question += Row(tr("Transactions:"), QString::number(pending->transactions));
    if (pending->funding)
        question += Row(tr("Paid to your own addresses:"), backend->formatAmount(pending->funding));
    question += Row(tr("Fee:"), pending->fEstimated ? tr("about %1").arg(backend->formatAmount(pending->fee)) : backend->formatAmount(pending->fee), true);
    question += "</table><hr />";
    if (pending->funding)
        question += GUIUtil::HtmlEscape(tr("Some addresses have no coins to spend, so they are paid a small amount first. It stays in your wallet, and links the addresses.")) + "<br />";
    if (fChange)
        question += GUIUtil::HtmlEscape(tr("It replaces your earlier ballot, which stays visible.")) + "<br />";
    question += GUIUtil::HtmlEscape(tr("The ballot is public and proves how these addresses voted. It can't be taken back, only replaced by a later one until block %1. Your assets don't move.").arg(proposal.endHeight) + linked);

    SendConfirmationDialog confirmation(tr("Confirm ballot"), question, confirmDelay, this);
    confirmation.setObjectName("confirmBallot");
    confirmation.exec();
    if (confirmation.result() != QMessageBox::Yes)
        return;

    QStringList txids;
    const bool fSent = backend->send(*pending, txids, error);
    // Show them in the table before they are in a block
    for (const QString& txid : txids) {
        OwnBallot ballot;
        ballot.txid = txid;
        ballot.choice = choice;
        ballot.addresses = addresses;
        weights[proposal.txid].ballots.append(ballot);
    }
    if (!fSent) {
        QMessageBox::critical(this, tr("Vote"), tr("The ballot couldn't be sent: %1").arg(error), QMessageBox::Ok);
        updateBallot();
        return;
    }
    ballotText->setProperty("proposal", proposal.txid);
    ballotText->setProperty("result", tr("Ballot sent. It counts when a block from %1 to %2 contains it. Transaction: %3").arg(proposal.firstHeight).arg(proposal.endHeight).arg(txids.join(", ")));
    updateBallot();
    ScrollTo(ballotText);
}

//
// Result
//

QString VotingPage::countProblem() const
{
    const VoteProposal* proposal = currentProposal();
    if (!featureStatus().usable())
        return featureStatus().text;
    if (!backend || !proposal)
        return tr("Choose a proposal on the Proposals page.");
    const VoteProposal::State state = currentState();
    if (state != VoteProposal::Open && state != VoteProposal::Closing && state != VoteProposal::Final)
        return VoteProposalModel::stateDetail(*proposal, model->tip());
    if (proposal->fPruned)
        return tr("This node is pruned: it has deleted the blocks after the snapshot and can't count this vote. A node with all blocks can do it.");
    return QString();
}

void VotingPage::startCount(bool fAudit)
{
    const VoteProposal* proposal = currentProposal();
    if (!backend || !proposal || !backend->startCount(*proposal, signedBallots.value(proposal->txid), fAudit))
        return;
    auditNote.clear();
    setWork(Count, fAudit ? tr("Reading everything again...") : tr("Counting..."));
}

void VotingPage::countClicked()
{
    if (buttonCount->isEnabled())
        startCount(false);
}

void VotingPage::auditClicked()
{
    if (buttonAudit->isEnabled())
        startCount(true);
}

void VotingPage::countFinished(const VoteCount& count, const QString& error)
{
    if (error.isEmpty()) {
        auditNote.clear();
        if (count.fAudit && counts.contains(count.proposal)) {
            const VoteCount& before = counts[count.proposal];
            if (before.countedThrough == count.countedThrough && before.snapshotBlock == count.snapshotBlock) {
                auditNote = before.tallyHash == count.tallyHash ? tr("The audit gives the same tally hash as the count before.") :
                    tr("The audit gives another tally hash than the count before. The audit read everything again; use its result.");
            }
        }
        VoteCount stored = count;
        // A count that only adds new blocks keeps the list of the audit open
        stored.fAudit |= counts.value(count.proposal).fAudit;
        counts[count.proposal] = stored;
    }
    endWork(countLine, error);
    updateResult();
}

void VotingPage::updateResult()
{
    const VoteProposal* proposal = currentProposal();
    resultTitle->setText(proposal ? proposalTitle(*proposal) : QString());
    resultTitle->setVisible(proposal);
    signedBox->setVisible(proposal && proposal->fSigned);
    liveCount->setVisible(!proposal || !proposal->fSigned);

    const bool fCounted = proposal && counts.contains(proposal->txid);
    const VoteCount count = fCounted ? counts[proposal->txid] : VoteCount();
    const bool fCurrent = fCounted && (!backend || backend->isCurrent(count));

    QString state;
    if (!countProblem().isEmpty())
        state = countProblem();
    else if (!fCounted)
        state = VoteProposalModel::stateDetail(*proposal, model->tip()) + " " + tr("Not counted yet. The first count reads the whole chain state, which can take minutes; it goes on in the background.");
    else if (!fCurrent)
        state = tr("The chain was reorganised after this count, so it isn't valid any more. Count again.");
    else if (count.fFinal)
        state = tr("Final result. Every node with all blocks counts the same.");
    else if (currentState() == VoteProposal::Open)
        state = tr("Preliminary: counted through block %1. Ballots count until block %2.").arg(count.countedThrough).arg(proposal->endHeight);
    else
        state = tr("Preliminary: no ballot counts any more, but a reorganisation could still change the result until block %1.").arg(proposal->finalHeight);
    if (fCounted && proposal->fSigned)
        state += " " + tr("This is the count of the signed ballots below and no others.");
    resultState->setText(state);

    optionModel->clear();
    optionModel->setHorizontalHeaderLabels({tr("Option"), tr("Votes"), tr("Share"), tr("Result")});
    QString text;
    if (fCounted) {
        const qint64 nDecided = count.cast - count.abstained;
        for (int option = 0; option < count.options.size(); option++) {
            QStandardItem* item = Item(optionText(*proposal, option));
            QStandardItem* result = Item(!count.passed.at(option) ? tr("Not passed") : count.fFinal ? tr("Passed") : tr("Would pass now"));
            if (option == count.winner) {
                QFont bold = item->font();
                bold.setBold(true);
                item->setFont(bold);
                result->setFont(bold);
            }
            const QString share = nDecided > 0 ? QString::number(100.0 * count.options.at(option) / nDecided, 'f', 2) + "%" : QString("-");
            item->setAccessibleText(tr("%1, %2 votes, %3, %4").arg(item->text(), amountText(count.options.at(option)), share, result->text()));
            optionModel->appendRow({item, Item(amountText(count.options.at(option))), Item(share), result});
        }
        optionModel->appendRow({Item(tr("Abstained")), Item(amountText(count.abstained)), Item("-"), Item(QString())});

        QStringList lines;
        if (count.fPassed)
            lines.append(count.fFinal ? tr("Passed: %1").arg(optionText(*proposal, count.winner)) : tr("Would pass now: %1").arg(optionText(*proposal, count.winner)));
        else if (!count.fQuorum)
            lines.append(count.fFinal ? tr("Not passed: the quorum wasn't reached.") : tr("Would not pass now: the quorum isn't reached."));
        else if (count.winner < 0)
            lines.append(count.fFinal ? tr("Not passed: no single option has the most votes.") : tr("Would not pass now: no single option has the most votes."));
        else
            lines.append(count.fFinal ? tr("Not passed: no option reached the threshold.") : tr("Would not pass now: no option reaches the threshold."));
        const QString turnout = count.eligible > 0 ? QString::number(100.0 * count.cast / count.eligible, 'f', 2) : QString("0");
        lines.append(tr("Votes cast: %1 of %2 that can vote (%3%), by %4 addresses. Quorum: %5, %6.").arg(amountText(count.cast), amountText(count.eligible), turnout).arg(count.voters)
            .arg(proposal->quorum ? VoteProposalModel::percentText(proposal->quorum) : tr("none"), count.fQuorum ? tr("reached") : tr("not reached")));
        lines.append(tr("Threshold: %1 of the votes that did not abstain.").arg(VoteProposalModel::percentText(proposal->threshold)));
        if (count.frozen)
            lines.append(tr("%1 were frozen at the snapshot and have no vote.").arg(amountText(count.frozen)));
        lines.append(tr("The result doesn't take effect by itself: somebody has to act on it."));
        if (!auditNote.isEmpty())
            lines.append(auditNote);
        text = lines.join("\n");
    }
    const int nChar = optionView->fontMetrics().averageCharWidth();
    optionView->setColumnWidth(0, nChar * 34);
    optionView->setColumnWidth(1, nChar * 20);
    optionView->setColumnWidth(2, nChar * 12);
    SetRows(optionView, std::min(std::max(optionModel->rowCount(), 3), 8));
    optionView->setVisible(fCounted);
    resultText->setText(text);
    resultText->setVisible(fCounted);
    resultHash->setText(fCounted ? count.tallyHash : QString("-"));
    buttonCopyTally->setEnabled(fCounted);

    const QString expected = expectedHash->text().trimmed();
    expectedHash->setEnabled(fCounted);
    if (!fCounted || expected.isEmpty())
        expectedText->setText(QString());
    else if (!IsSha256(expected))
        expectedText->setText(tr("A tally hash has 64 hexadecimal digits."));
    else if (expected.compare(count.tallyHash, Qt::CaseInsensitive) == 0)
        expectedText->setText(tr("The hashes are the same: both counts agree on every vote."));
    else if (!count.fFinal)
        expectedText->setText(tr("The hashes differ. This count isn't final, so the other one may have seen other blocks."));
    else
        expectedText->setText(tr("The hashes differ. One of the counts is wrong, or is of another list of ballots."));

    auditBox->setVisible(fCounted && count.fAudit);
    if (fCounted && count.fAudit) {
        countedModel->clear();
        countedModel->setHorizontalHeaderLabels({tr("Address"), tr("Choice"), tr("Votes"), tr("Counted"), proposal->fSigned ? tr("Number") : tr("Block"), proposal->fSigned ? QString() : tr("Transaction")});
        for (const CountedBallot& ballot : count.ballots) {
            countedModel->appendRow({Item(ballot.address.isEmpty() ? tr("Unknown") : ballot.address, true), Item(choiceText(*proposal, ballot.choice)), Item(amountText(ballot.weight)),
                Item(ballotStatusText(ballot.status)), Item(proposal->fSigned ? ballot.id : QString::number(ballot.height)), Item(proposal->fSigned ? QString() : ballot.id, true)});
        }
        countedView->setColumnWidth(0, nChar * 44);
        countedView->setColumnWidth(1, nChar * 20);
        countedView->setColumnWidth(2, nChar * 14);
        countedView->setColumnWidth(3, nChar * 30);
        countedView->setColumnWidth(4, nChar * 12);
        SetRows(countedView, std::min(std::max(countedModel->rowCount(), 3), 8));
    }
    updateButtons();
}

void VotingPage::loadBallots()
{
    const QString name = fileChooser(false, tr("Load signed ballots"));
    if (name.isEmpty())
        return;
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly) || file.size() > MAX_BALLOTS_SIZE) {
        QMessageBox::critical(this, tr("Load signed ballots"), tr("The file can't be read, or is larger than 64 MiB."), QMessageBox::Ok);
        return;
    }
    signedInput->setPlainText(QString::fromUtf8(file.readAll()));
}

bool VotingPage::saveText(const QString& title, const QString& text)
{
    const QString name = fileChooser(true, title);
    if (name.isEmpty())
        return false;
    QFile file(name);
    const QByteArray data = text.toUtf8();
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) {
        QMessageBox::critical(this, title, tr("The file can't be written."), QMessageBox::Ok);
        return false;
    }
    return true;
}

void VotingPage::saveResult()
{
    // Exactly the bytes that the hash covers
    if (counts.contains(currentTxid))
        saveText(tr("Save the text of the count"), counts[currentTxid].text);
}

//
// New proposal
//

void VotingPage::chooseDocument()
{
    const QString name = fileChooser(false, tr("Choose the document of the proposal"));
    if (name.isEmpty())
        return;
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly) || file.size() > MAX_DOCUMENT_SIZE) {
        QMessageBox::critical(this, tr("New proposal"), tr("The file can't be read, or is larger than 16 MiB."), QMessageBox::Ok);
        return;
    }
    const QByteArray data = file.readAll();
    VoteDocument document;
    QString note;
    if (!VoteDocument::parse(data, document)) {
        note = tr("This file isn't in the recommended form (JSON with title, text and options), so wallets can't show the names of the options. It can be used all the same.");
    } else if (document.options.size() >= 2 && document.options.size() <= 16) {
        formOptions->setValue(document.options.size());
        note = tr("\"%1\", options: %2").arg(document.title, document.options.join(", "));
    } else {
        note = tr("\"%1\" names no options (2 to 16 are possible).").arg(document.title);
    }
    formDocument->setText(QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex()));
    formDocument->setProperty("note", note);
    formDocument->setProperty("noteFor", formDocument->text());
    updateForm();
}

ProposalDraft VotingPage::draft() const
{
    ProposalDraft entry;
    entry.asset = formAsset->currentText().trimmed();
    entry.documentHash = formDocument->text().trimmed().toLower();
    entry.options = formOptions->value();
    entry.fApproval = formMethod->currentData().toInt() == Approval;
    entry.fSigned = formBallots->currentData().toInt() == Signed;
    entry.fOfficial = formOfficial->isChecked() && formOfficial->isEnabled();
    entry.snapshotHeight = formSnapshot->currentData().toInt() == SnapshotAt ? formSnapshotHeight->value() : 0;
    entry.length = formLength->value();
    entry.quorum = qRound(formQuorum->value() * 100);
    entry.threshold = qRound(formThreshold->value() * 100);
    return entry;
}

QString VotingPage::formProblem() const
{
    if (!backend)
        return tr("No wallet is loaded.");
    if (!featureStatus().usable())
        return featureStatus().text;
    const ProposalDraft entry = draft();
    if (entry.asset.isEmpty())
        return tr("Choose the asset whose holders vote.");
    if (!IsSha256(entry.documentHash))
        return tr("Choose the document with the question and the options.");
    if (entry.snapshotHeight && std::abs(entry.snapshotHeight - (backend->tipHeight() + 1)) > MAX_SPAN)
        return tr("The snapshot can be at most %1 blocks away.").arg(MAX_SPAN);
    return QString();
}

void VotingPage::updateForm()
{
    const ProposalDraft entry = draft();
    const int nTip = backend ? backend->tipHeight() : 0;

    const bool fOwner = backend && backend->ownsToken(entry.asset);
    formOfficial->setEnabled(fOwner);
    if (entry.asset.isEmpty())
        formAssetText->setText(tr("Anyone can make a proposal for any asset. Only one that moves the owner token is shown as official."));
    else if (fOwner)
        formAssetText->setText(tr("This wallet holds the owner token, so the proposal can be official."));
    else
        formAssetText->setText(tr("This wallet doesn't hold the owner token. The proposal is valid, but isn't shown as official."));

    const QString hash = formDocument->text().trimmed();
    const bool fHash = IsSha256(hash);
    if (hash.isEmpty())
        formDocumentText->setText(tr("Only the hash of the document goes on the chain. Publish the file itself, unchanged, where the holders find it."));
    else if (!fHash)
        formDocumentText->setText(tr("This is not a SHA256 hash (64 hexadecimal digits)."));
    else if (formDocument->property("noteFor").toString() == hash)
        formDocumentText->setText(formDocument->property("note").toString());
    else
        formDocumentText->setText(tr("It isn't checked that a document with this hash exists."));
    formDocument->setStyleSheet(hash.isEmpty() || fHash ? QString() : QString("QLineEdit {border: 2px solid red;}"));

    formBallotsText->setText(entry.fSigned ?
        tr("Free for the voters, but weaker: somebody has to collect the ballots, can leave some out, and nothing proves when one was made. Use them only where the collector is trusted.") :
        tr("Each voter pays a small fee. Anyone can count the ballots again from the blocks and gets the same result."));

    formSnapshotHeight->setEnabled(entry.snapshotHeight != 0);
    const int nSnapshot = entry.snapshotHeight ? entry.snapshotHeight : nTip;
    QString text = tr("Each holder votes with what it held after this block. Whoever sells later keeps the vote, whoever buys later has none, and no unit votes twice.") + " ";
    if (nSnapshot > nTip)
        text += tr("It lies ahead: until then others can buy or borrow units to vote with them.");
    else if (nSnapshot < nTip)
        text += tr("It lies in the past: nobody can buy votes any more, but you already know how the asset is distributed, and voters may ask why you chose this block.");
    else
        text += tr("With the newest block nobody can buy votes after seeing the proposal.");
    formSnapshotText->setText(text);

    formLengthText->setText(tr("%1, at one block per minute").arg(VoteProposalModel::durationText(entry.length)));
    formQuorumText->setText(entry.quorum ? tr("of the supply that can vote has to vote, or nothing passes. Lost coins and those at exchanges count too, so don't ask for too much.") :
        tr("No quorum: one vote is enough for a result."));
    const int nFirst = std::max(nSnapshot, nTip + 1) + MATURITY;
    const int nEnd = nFirst + entry.length - 1;
    formTimes->setText(tr("If the next block takes it: voting opens with block %1 (%2 blocks after the snapshot and the proposal, so that neither can be reorganised away), ballots count up to block %3, and the result is final with block %4.").arg(nFirst).arg(MATURITY).arg(nEnd).arg(nEnd + MATURITY));

    const QString problem = formProblem();
    buttonCreate->setEnabled(problem.isEmpty());
    const QString result = formText->property("result").toString();
    if (!result.isEmpty())
        formText->setText(result);
    else if (!problem.isEmpty())
        formText->setText(problem);
    else if (backend && backend->isWalletLocked())
        formText->setText(tr("The wallet is locked. You are asked for the passphrase when you send."));
    else
        formText->setText(QString());
}

void VotingPage::createClicked()
{
    formText->setProperty("result", QString());
    updateForm();
    if (!backend || !buttonCreate->isEnabled() || !warnSyncing())
        return;

    const ProposalDraft entry = draft();
    std::shared_ptr<void> unlocked = backend->unlockWallet();
    if (!unlocked)
        return; // the user didn't want to

    QString error;
    std::unique_ptr<PendingVote> pending = backend->prepareProposal(entry, error);
    if (!pending) {
        QMessageBox::critical(this, tr("New proposal"), tr("The proposal couldn't be made: %1").arg(error), QMessageBox::Ok);
        return;
    }

    QString question = tr("Send this proposal?");
    question += "<hr /><table>";
    question += Row(tr("Asset:"), entry.asset, true);
    question += Row(tr("From the owner:"), entry.fOfficial ? tr("Yes, official") : tr("No"));
    question += Row(tr("Document:"), entry.documentHash);
    question += Row(tr("Options:"), QString::number(entry.options) + ", " + (entry.fApproval ? tr("any number per ballot") : tr("one per ballot")));
    question += Row(tr("Ballots:"), entry.fSigned ? tr("signed messages (weaker)") : tr("transactions"));
    question += Row(tr("Snapshot:"), tr("after block %1").arg(pending->snapshotHeight));
    question += Row(tr("Voting:"), tr("blocks %1 to %2, %3").arg(pending->firstHeight).arg(pending->endHeight).arg(VoteProposalModel::durationText(entry.length)));
    question += Row(tr("Final:"), tr("with block %1").arg(pending->finalHeight));
    question += Row(tr("Quorum:"), entry.quorum ? VoteProposalModel::percentText(entry.quorum) : tr("None"));
    question += Row(tr("Threshold:"), VoteProposalModel::percentText(entry.threshold));
    question += Row(tr("Fee:"), backend->formatAmount(pending->fee), true);
    question += "</table><hr />";
    question += GUIUtil::HtmlEscape(tr("The proposal is public and can't be changed or taken back. It doesn't change the rules of the chain, and nothing forces anyone to act on the result."));

    SendConfirmationDialog confirmation(tr("Confirm proposal"), question, confirmDelay, this);
    confirmation.setObjectName("confirmProposal");
    confirmation.exec();
    if (confirmation.result() != QMessageBox::Yes)
        return;

    QStringList txids;
    if (!backend->send(*pending, txids, error)) {
        QMessageBox::critical(this, tr("New proposal"), tr("The proposal couldn't be sent: %1").arg(error), QMessageBox::Ok);
        return;
    }
    formDocument->clear();
    formText->setProperty("result", tr("Proposal sent. It is on the Proposals page; voting opens %1 blocks after a block contains it. Transaction: %2").arg(MATURITY).arg(txids.join(", ")));
    updateForm();
    reloadProposals();
    ScrollTo(formText);
}

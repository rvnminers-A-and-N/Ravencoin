// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "rewardspage.h"

#include "assetamount.h"
#include "assetlistmodel.h"
#include "guiutil.h"
#include "platformstyle.h"
#include "sendcoinsdialog.h"

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegExp>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>

static const int DEFAULT_SNAPSHOT_DISTANCE = 10; // blocks
static const int MAX_SHOWN_ADDRESSES = 3;

enum SnapshotColumn { SNAPSHOT_ASSET, SNAPSHOT_HEIGHT, SNAPSHOT_STATE };
enum HolderColumn { HOLDER_ADDRESS, HOLDER_AMOUNT, HOLDER_SHARE, HOLDER_REWARD };
enum DistributionColumn { DISTRIBUTION_ASSET, DISTRIBUTION_HEIGHT, DISTRIBUTION_AMOUNT, DISTRIBUTION_REWARD, DISTRIBUTION_STATE, DISTRIBUTION_PROGRESS };

namespace {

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
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    return label;
}

AssetTableView* CreateView(const QString& name, const QString& title, AssetListProxy* proxy, QWidget* parent)
{
    AssetTableView* view = new AssetTableView(parent);
    view->setObjectName(name);
    view->setAccessibleName(title);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->setModel(proxy);
    view->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    return view;
}

QString ShareText(qint64 part, qint64 whole)
{
    return whole > 0 ? QString::number(100.0 * part / whole, 'f', 4) + " %" : QString();
}

} // namespace

RewardsPage::RewardsPage(const PlatformStyle* _platformStyle, QWidget* parent) :
    AssetPage(_platformStyle, tr("Rewards"), tr("A snapshot records who holds an asset at a block. Rewards divide coins or an asset of yours among those holders, by what they hold."), parent),
    confirmDelay(SEND_CONFIRM_DELAY),
    backend(nullptr),
    fPreview(false)
{
    snapshotModel = new AssetListModel(QStringList() << tr("Asset") << tr("Block") << tr("State"), QList<int>() << SNAPSHOT_HEIGHT, this);
    snapshotProxy = new AssetListProxy(this);
    snapshotProxy->setSourceModel(snapshotModel);
    holderModel = new AssetListModel(QStringList() << tr("Address") << tr("Holds") << tr("Share"), QList<int>() << HOLDER_AMOUNT << HOLDER_SHARE, this);
    holderProxy = new AssetListProxy(this);
    holderProxy->setSourceModel(holderModel);
    paymentModel = new AssetListModel(QStringList() << tr("Address") << tr("Holds") << tr("Share") << tr("Is paid"), QList<int>() << HOLDER_AMOUNT << HOLDER_SHARE << HOLDER_REWARD, this);
    paymentProxy = new AssetListProxy(this);
    paymentProxy->setSourceModel(paymentModel);
    distributionModel = new AssetListModel(QStringList() << tr("Holders of") << tr("Block") << tr("Amount") << tr("Reward") << tr("State") << tr("Transactions"), QList<int>() << DISTRIBUTION_HEIGHT << DISTRIBUTION_AMOUNT << DISTRIBUTION_PROGRESS, this);
    distributionProxy = new AssetListProxy(this);
    distributionProxy->setSourceModel(distributionModel);

    addTab(createSnapshots(), tr("S&napshots"));
    addTab(createHolders(), tr("Ho&lders"));
    addTab(createDistribute(), tr("&Distribute"), true);
    addTab(createDistributions(), tr("&Payments"));
    tabs()->setObjectName("rewardsTabs");

    updateSnapshotButtons();
    updateRequestForm();
    updateDistributionDetails();
    updateForm();
}

QWidget* RewardsPage::createSnapshots()
{
    QWidget* page = new QWidget(this);

    snapshotText = new QLineEdit(page);
    snapshotText->setObjectName("snapshotText");
    snapshotText->setPlaceholderText(tr("Search asset, block or state"));
    snapshotText->setAccessibleName(snapshotText->placeholderText());
    snapshotText->setClearButtonEnabled(true);

    snapshotView = CreateView("snapshotView", tr("Snapshots"), snapshotProxy, page);
    snapshotView->sortByColumn(SNAPSHOT_HEIGHT, Qt::DescendingOrder);
    const int nChar = snapshotView->fontMetrics().averageCharWidth();
    snapshotView->setColumnWidth(SNAPSHOT_ASSET, nChar * 34);
    snapshotView->setColumnWidth(SNAPSHOT_HEIGHT, nChar * 14);

    buttonHolders = CreateButton("buttonHolders", tr("Show holders"), tr("Show who held the asset at this block"), page);
    buttonDistribute = CreateButton("buttonDistribute", tr("Distr&ibute a reward..."), tr("Fill in the form for a reward to the holders of this snapshot. Nothing is sent yet."), page);
    buttonCancelSnapshot = CreateButton("buttonCancelSnapshot", tr("Cancel request..."), tr("Remove the request, so that no snapshot is taken. You are asked first."), page);
    buttonPurgeSnapshot = CreateButton("buttonPurgeSnapshot", tr("Delete snapshot..."), tr("Delete the holders of this snapshot to free disk space. No reward can be paid from it afterwards. You are asked first."), page);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonHolders);
    buttons->addWidget(buttonDistribute);
    buttons->addStretch(1);
    buttons->addWidget(buttonPurgeSnapshot);
    buttons->addWidget(buttonCancelSnapshot);

    QGroupBox* group = new QGroupBox(tr("Request a snapshot"), page);
    requestAsset = new QComboBox(group);
    requestAsset->setObjectName("requestAsset");
    requestAsset->setEditable(true);
    requestAsset->setInsertPolicy(QComboBox::NoInsert);
    requestAsset->setFont(GUIUtil::fixedPitchFont());
    requestAsset->lineEdit()->setPlaceholderText(tr("Name of an asset"));
    requestAsset->lineEdit()->setMaxLength(40);
    requestAsset->setToolTip(tr("Any asset of the chain, it needn't be yours. Not owner tokens, unique assets and message channels."));
    QLabel* labelAsset = new QLabel(tr("&Asset:"), group);
    labelAsset->setBuddy(requestAsset);
    requestHeight = new QSpinBox(group);
    requestHeight->setObjectName("requestHeight");
    requestHeight->setRange(1, 99999999);
    requestHeight->setToolTip(tr("The holders after this block. It has to be a block that is still to come."));
    QLabel* labelHeight = new QLabel(tr("at &block:"), group);
    labelHeight->setBuddy(requestHeight);
    buttonRequest = CreateButton("buttonRequest", tr("Re&quest snapshot"), tr("This node takes a snapshot when the block comes. Nothing is sent."), group);
    requestText = CreateText("requestText", group);
    QHBoxLayout* requestLayout = new QHBoxLayout();
    requestLayout->addWidget(labelAsset);
    requestLayout->addWidget(requestAsset, 1);
    requestLayout->addWidget(labelHeight);
    requestLayout->addWidget(requestHeight);
    requestLayout->addWidget(buttonRequest);
    QVBoxLayout* groupLayout = new QVBoxLayout(group);
    groupLayout->addLayout(requestLayout);
    groupLayout->addWidget(requestText);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(snapshotText);
    layout->addWidget(snapshotView, 1);
    layout->addLayout(buttons);
    layout->addWidget(group);

    connect(snapshotText, &QLineEdit::textChanged, [this](const QString& text) { snapshotProxy->setText(text); reloadRewards(); });
    connect(snapshotView->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(updateSnapshotButtons()));
    connect(snapshotView, SIGNAL(customContextMenuRequested(QPoint)), this, SLOT(showSnapshotMenu(QPoint)));
    connect(snapshotView, &QTableView::doubleClicked, [this]() { if (buttonHolders->isEnabled()) showHolders(); });
    connect(buttonHolders, SIGNAL(clicked()), this, SLOT(showHolders()));
    connect(buttonDistribute, SIGNAL(clicked()), this, SLOT(distributeSnapshot()));
    connect(buttonCancelSnapshot, SIGNAL(clicked()), this, SLOT(cancelSnapshotClicked()));
    connect(buttonPurgeSnapshot, SIGNAL(clicked()), this, SLOT(purgeSnapshotClicked()));
    connect(requestAsset, SIGNAL(editTextChanged(QString)), this, SLOT(updateRequestForm()));
    connect(requestHeight, SIGNAL(valueChanged(int)), this, SLOT(updateRequestForm()));
    connect(requestAsset->lineEdit(), &QLineEdit::returnPressed, [this]() { if (buttonRequest->isEnabled()) requestClicked(); });
    connect(buttonRequest, SIGNAL(clicked()), this, SLOT(requestClicked()));

    return page;
}

QWidget* RewardsPage::createHolders()
{
    QWidget* page = new QWidget(this);

    holdersTitle = CreateText("holdersTitle", page);
    holdersText = new QLineEdit(page);
    holdersText->setObjectName("holdersText");
    holdersText->setPlaceholderText(tr("Search address"));
    holdersText->setAccessibleName(holdersText->placeholderText());
    holdersText->setClearButtonEnabled(true);

    holderView = CreateView("holderView", tr("Holders"), holderProxy, page);
    holderView->sortByColumn(HOLDER_AMOUNT, Qt::DescendingOrder);
    const int nChar = holderView->fontMetrics().averageCharWidth();
    holderView->setColumnWidth(HOLDER_ADDRESS, nChar * 48);
    holderView->setColumnWidth(HOLDER_AMOUNT, nChar * 28);
    holderView->setEmptyText(tr("Select a snapshot that was taken and choose Show holders."));

    buttonCopyHolders = CreateButton("buttonCopyHolders", tr("Cop&y list"), tr("Copy the addresses and amounts, one holder per line"), page);
    buttonCopyHolders->setEnabled(false);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    buttons->addWidget(buttonCopyHolders);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(holdersTitle);
    layout->addWidget(holdersText);
    layout->addWidget(holderView, 1);
    layout->addLayout(buttons);

    connect(holdersText, &QLineEdit::textChanged, [this](const QString& text) { holderProxy->setText(text); });
    connect(buttonCopyHolders, SIGNAL(clicked()), this, SLOT(copyHolders()));

    return page;
}

QWidget* RewardsPage::createDistribute()
{
    QWidget* page = new QWidget(this);

    formSnapshot = new QComboBox(page);
    formSnapshot->setObjectName("formSnapshot");
    formSnapshot->setToolTip(tr("Only snapshots that were taken can be used"));
    QLabel* labelSnapshot = new QLabel(tr("To the holders of:"), page);
    labelSnapshot->setBuddy(formSnapshot);

    formReward = new QComboBox(page);
    formReward->setObjectName("formReward");
    formReward->setToolTip(tr("The coin, or an asset whose owner token is in this wallet"));
    QLabel* labelReward = new QLabel(tr("Reward:"), page);
    labelReward->setBuddy(formReward);

    formAmount = new QLineEdit(page);
    formAmount->setObjectName("formAmount");
    formAmount->setFont(GUIUtil::fixedPitchFont());
    formAmount->setPlaceholderText(tr("The amount that is divided among all holders"));
    QLabel* labelAmount = new QLabel(tr("Amo&unt:"), page);
    labelAmount->setBuddy(formAmount);
    formAmountText = CreateText("formAmountText", page);
    formAmountText->setWordWrap(false); // a form gives labels that wrap too much room

    formExceptions = new QPlainTextEdit(page);
    formExceptions->setObjectName("formExceptions");
    formExceptions->setFont(GUIUtil::fixedPitchFont());
    formExceptions->setTabChangesFocus(true);
    formExceptions->setPlaceholderText(tr("Addresses that get nothing, for instance your own"));
    formExceptions->setFixedHeight(formExceptions->fontMetrics().lineSpacing() * 2 + 12);
    QLabel* labelExceptions = new QLabel(tr("E&xcept:"), page);
    labelExceptions->setBuddy(formExceptions);

    formChange = new QLineEdit(page);
    formChange->setObjectName("formChange");
    formChange->setFont(GUIUtil::fixedPitchFont());
    formChange->setPlaceholderText(tr("Optional: a new address of this wallet is used"));
    QLabel* labelChange = new QLabel(tr("Chan&ge address:"), page);
    labelChange->setBuddy(formChange);

    buttonPreview = CreateButton("buttonPreview", tr("Pre&view"), tr("Work out what every holder would be paid. Nothing is sent."), page);
    buttonReview = CreateButton("buttonReview", tr("Review and distr&ibute..."), tr("Show the fee and ask before anything is sent"), page);
    QHBoxLayout* previewLayout = new QHBoxLayout();
    previewLayout->addWidget(buttonPreview);
    previewLayout->addWidget(buttonReview);
    previewLayout->addStretch(1);

    paymentView = CreateView("paymentView", tr("What would be paid"), paymentProxy, page);
    paymentView->sortByColumn(HOLDER_REWARD, Qt::DescendingOrder);
    const int nChar = paymentView->fontMetrics().averageCharWidth();
    paymentView->setColumnWidth(HOLDER_ADDRESS, nChar * 42);
    paymentView->setColumnWidth(HOLDER_AMOUNT, nChar * 18);
    paymentView->setColumnWidth(HOLDER_SHARE, nChar * 12);
    paymentView->setMinimumHeight(paymentView->verticalHeader()->defaultSectionSize() * 5);
    paymentView->setEmptyText(tr("The preview lists what every holder would be paid."));

    previewText = CreateText("previewText", page);
    formText = CreateText("formText", page);

    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->addRow(labelSnapshot, formSnapshot);
    form->addRow(labelReward, formReward);
    form->addRow(labelAmount, formAmount);
    form->addRow(QString(), formAmountText);
    form->addRow(labelExceptions, formExceptions);
    form->addRow(labelChange, formChange);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addLayout(previewLayout);
    layout->addWidget(formText);
    layout->addWidget(previewText);
    layout->addWidget(paymentView, 1);

    connect(formSnapshot, SIGNAL(currentIndexChanged(int)), this, SLOT(updateForm()));
    connect(formReward, SIGNAL(currentIndexChanged(int)), this, SLOT(updateForm()));
    connect(formAmount, SIGNAL(textChanged(QString)), this, SLOT(updateForm()));
    connect(formExceptions, SIGNAL(textChanged()), this, SLOT(updateForm()));
    connect(formChange, SIGNAL(textChanged(QString)), this, SLOT(updateForm()));
    connect(formAmount, &QLineEdit::returnPressed, [this]() { if (buttonPreview->isEnabled()) previewClicked(); });
    connect(buttonPreview, SIGNAL(clicked()), this, SLOT(previewClicked()));
    connect(buttonReview, SIGNAL(clicked()), this, SLOT(distributeClicked()));

    return page;
}

QWidget* RewardsPage::createDistributions()
{
    QWidget* page = new QWidget(this);

    distributionView = CreateView("distributionView", tr("Payments"), distributionProxy, page);
    distributionView->sortByColumn(DISTRIBUTION_HEIGHT, Qt::DescendingOrder);
    const int nChar = distributionView->fontMetrics().averageCharWidth();
    distributionView->setColumnWidth(DISTRIBUTION_ASSET, nChar * 26);
    distributionView->setColumnWidth(DISTRIBUTION_HEIGHT, nChar * 12);
    distributionView->setColumnWidth(DISTRIBUTION_AMOUNT, nChar * 24);
    distributionView->setColumnWidth(DISTRIBUTION_REWARD, nChar * 20);
    distributionView->setColumnWidth(DISTRIBUTION_STATE, nChar * 22);
    distributionView->setEmptyText(tr("No rewards were distributed with this node."));

    QGroupBox* group = new QGroupBox(tr("Selected payment"), page);
    distributionText = CreateText("distributionText", group);
    buttonCopyTransactions = CreateButton("buttonCopyTransactions", tr("Cop&y transaction IDs"), tr("Copy the IDs of the transactions that were sent, one per line"), group);
    buttonCancelDistribution = CreateButton("buttonCancelDistribution", tr("Stop..."), tr("Don't send what is still missing. You are asked first."), group);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonCopyTransactions);
    buttons->addStretch(1);
    buttons->addWidget(buttonCancelDistribution);
    QVBoxLayout* groupLayout = new QVBoxLayout(group);
    groupLayout->addWidget(distributionText);
    groupLayout->addLayout(buttons);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(distributionView, 1);
    layout->addWidget(group);

    connect(distributionView->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(updateDistributionDetails()));
    connect(buttonCopyTransactions, SIGNAL(clicked()), this, SLOT(copyTransactions()));
    connect(buttonCancelDistribution, SIGNAL(clicked()), this, SLOT(cancelDistributionClicked()));

    return page;
}

void RewardsPage::setBackend(RewardsBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        connect(backend, &RewardsBackend::statusChanged, this, &RewardsPage::updateStatus);
        connect(backend, &RewardsBackend::rewardsChanged, this, &RewardsPage::reloadRewards);
        connect(backend, &RewardsBackend::walletChanged, this, &RewardsPage::reloadWallet);
        connect(backend, &RewardsBackend::holdersReady, this, &RewardsPage::holdersReady);
        connect(backend, &RewardsBackend::previewReady, this, &RewardsPage::previewReady);
        connect(backend, &RewardsBackend::feeReady, this, &RewardsPage::feeReady);
        connect(backend, &RewardsBackend::distributionStarted, this, &RewardsPage::distributionStarted);
    }
    updateStatus();
}

void RewardsPage::showTab(int index)
{
    tabs()->setCurrentIndex(index);
}

void RewardsPage::focusAsset(const QString& asset)
{
    showTab(TAB_SNAPSHOTS);
    requestAsset->setEditText(asset);
    requestAsset->setFocus();
}

void RewardsPage::showEvent(QShowEvent* event)
{
    AssetPage::showEvent(event);
    updateStatus();
}

void RewardsPage::updateStatus()
{
    if (!backend)
        return;

    setFeatureStatus(backend->status());
    reloadRewards();
    reloadWallet();
}

//
// Snapshots
//

QString RewardsPage::snapshotState(const SnapshotEntry& snapshot) const
{
    const int nHeight = backend ? backend->height() : 0;
    switch (snapshot.state) {
    case SnapshotEntry::Waiting:
        return tr("Waiting, blocks to go: %1").arg(snapshot.height - nHeight);
    case SnapshotEntry::Taken: {
        const int nLeft = backend ? backend->rewardHeight(snapshot.height) - nHeight : 0;
        return nLeft > 0 ? tr("Taken. Rewards can be distributed in %1 blocks").arg(nLeft) : tr("Taken");
    }
    default:
        return tr("Not taken: nobody held the asset, or this node didn't see the block with the request");
    }
}

void RewardsPage::reloadRewards()
{
    if (!backend)
        return;

    const bool fUsable = featureStatus().usable();
    snapshots = fUsable ? backend->snapshots() : QList<SnapshotEntry>();
    distributions = fUsable ? backend->distributions() : QList<DistributionEntry>();

    const int nSnapshot = selectedSnapshot();
    const QString snapshotId = nSnapshot >= 0 ? snapshotModel->row(nSnapshot).id : QString();
    QList<AssetListRow> rows;
    for (const SnapshotEntry& snapshot : snapshots) {
        AssetListRow row;
        row.id = snapshot.id();
        row.texts << snapshot.asset << QString::number(snapshot.height) << snapshotState(snapshot);
        row.keys << QVariant() << (qlonglong)snapshot.height;
        rows.append(row);
    }
    snapshotModel->setRows(rows);
    if (!snapshotId.isEmpty() && selectedSnapshot() < 0 && snapshotModel->rowOf(snapshotId) >= 0)
        snapshotView->selectRow(snapshotProxy->mapFromSource(snapshotModel->index(snapshotModel->rowOf(snapshotId), 0)).row());
    snapshotView->setEmptyText(!fUsable ? QString() : snapshotProxy->isFiltered() ? tr("No snapshot matches the search.") : tr("No snapshots. Enter the name of an asset below and choose a block that is still to come."));

    // The snapshots that rewards can be paid for
    const QString chosen = formSnapshot->currentData().toString();
    const bool fBlocked = formSnapshot->blockSignals(true);
    formSnapshot->clear();
    QList<SnapshotEntry> taken;
    for (const SnapshotEntry& snapshot : snapshots) {
        if (snapshot.state == SnapshotEntry::Taken)
            taken.append(snapshot);
    }
    std::sort(taken.begin(), taken.end(), [](const SnapshotEntry& a, const SnapshotEntry& b) { return a.height > b.height || (a.height == b.height && a.asset < b.asset); });
    for (const SnapshotEntry& snapshot : taken)
        formSnapshot->addItem(tr("%1 at block %2").arg(snapshot.asset).arg(snapshot.height), snapshot.id());
    formSnapshot->setCurrentIndex(formSnapshot->count() ? std::max(0, formSnapshot->findData(chosen)) : -1);
    formSnapshot->blockSignals(fBlocked);

    const int nDistribution = selectedDistribution();
    const QString distributionId = nDistribution >= 0 ? distributionModel->row(nDistribution).id : QString();
    rows.clear();
    for (const DistributionEntry& entry : distributions) {
        AssetListRow row;
        row.id = entry.id;
        row.texts << entry.request.asset << QString::number(entry.request.height) << AssetAmount::format(entry.request.amount, entry.units, true) << entry.request.reward
                  << distributionState(entry) << (entry.transactions ? tr("%1 of %2").arg(entry.confirmed).arg(entry.transactions) : QString::number(entry.confirmed));
        row.keys << QVariant() << (qlonglong)entry.request.height << (qlonglong)entry.request.amount;
        rows.append(row);
    }
    distributionModel->setRows(rows);
    if (!distributionId.isEmpty() && selectedDistribution() < 0 && distributionModel->rowOf(distributionId) >= 0)
        distributionView->selectRow(distributionProxy->mapFromSource(distributionModel->index(distributionModel->rowOf(distributionId), 0)).row());

    updateSnapshotButtons();
    updateRequestForm();
    updateDistributionDetails();
    updateForm();
}

void RewardsPage::reloadWallet()
{
    if (!backend)
        return;

    const bool fUsable = featureStatus().usable();
    sources = fUsable ? backend->rewardSources() : QList<RewardSource>();

    const QString text = requestAsset->currentText();
    bool fBlocked = requestAsset->blockSignals(true);
    requestAsset->clear();
    if (fUsable)
        requestAsset->addItems(backend->assets());
    requestAsset->setCurrentIndex(requestAsset->findText(text, Qt::MatchFixedString | Qt::MatchCaseSensitive));
    requestAsset->setEditText(text);
    requestAsset->blockSignals(fBlocked);

    const QString reward = formReward->currentData().toString();
    fBlocked = formReward->blockSignals(true);
    formReward->clear();
    for (const RewardSource& source : sources)
        formReward->addItem(source.name, source.name);
    formReward->setCurrentIndex(sources.isEmpty() ? -1 : std::max(0, formReward->findData(reward)));
    formReward->blockSignals(fBlocked);

    if (fUsable && requestHeight->value() <= backend->height() && !requestHeight->hasFocus())
        requestHeight->setValue(backend->height() + DEFAULT_SNAPSHOT_DISTANCE);
    updateRequestForm();
    updateForm();
}

int RewardsPage::selectedSnapshot() const
{
    const QModelIndexList rows = snapshotView->selectionModel()->selectedRows();
    return rows.isEmpty() ? -1 : snapshotProxy->mapToSource(rows.first()).row();
}

void RewardsPage::updateSnapshotButtons()
{
    const int n = selectedSnapshot();
    const bool fTaken = n >= 0 && n < snapshots.size() && snapshots[n].state == SnapshotEntry::Taken;
    buttonHolders->setEnabled(fTaken);
    buttonDistribute->setEnabled(fTaken);
    // A snapshot that was taken stays: rewards refer to it
    buttonCancelSnapshot->setEnabled(n >= 0 && n < snapshots.size() && !fTaken);
    // ... until no reward that is under way needs it
    bool fInUse = false;
    if (fTaken) {
        for (const DistributionEntry& d : distributions)
            fInUse |= d.fActive && d.state != DistributionEntry::Complete && d.request.asset == snapshots[n].asset && d.request.height == snapshots[n].height;
    }
    buttonPurgeSnapshot->setEnabled(fTaken && !fInUse);
    buttonPurgeSnapshot->setToolTip(fInUse ? tr("A reward from this snapshot is under way; it can be deleted when that is done.")
                                           : tr("Delete the holders of this snapshot to free disk space. No reward can be paid from it afterwards. You are asked first."));
}

void RewardsPage::updateRequestForm()
{
    const bool fUsable = backend && featureStatus().usable();
    const QString name = requestAsset->currentText().trimmed();
    const int nHeight = fUsable ? backend->height() : 0;
    const bool fHeight = requestHeight->value() > nHeight;

    if (!fUsable)
        requestText->setText(QString());
    else if (!fHeight)
        requestText->setText(tr("The block has to be one that is still to come. The last block is %1.").arg(nHeight));
    else if (requestText->property("result").toString().isEmpty() || !name.isEmpty())
        requestText->setText(tr("The snapshot is taken by this node, in %1 blocks, if it is running then or catches up later. Rewards can be distributed from block %2 on.").arg(requestHeight->value() - nHeight).arg(backend->rewardHeight(requestHeight->value())));
    else
        requestText->setText(requestText->property("result").toString());
    buttonRequest->setEnabled(fUsable && fHeight && name.size() >= 3);
}

void RewardsPage::requestClicked()
{
    updateRequestForm();
    if (!backend || !buttonRequest->isEnabled())
        return;

    const QString name = requestAsset->currentText().trimmed();
    const int nHeight = requestHeight->value();
    QString error;
    if (!backend->requestSnapshot(name, nHeight, error)) {
        QMessageBox::warning(this, tr("Request snapshot"), tr("The snapshot couldn't be requested: %1").arg(error), QMessageBox::Ok);
        return;
    }
    requestText->setProperty("result", tr("Requested a snapshot of %1 at block %2.").arg(name).arg(nHeight));
    requestAsset->setEditText(QString());
    reloadRewards();
}

void RewardsPage::cancelSnapshotClicked()
{
    const int n = selectedSnapshot();
    if (!backend || n < 0 || !buttonCancelSnapshot->isEnabled())
        return;

    const SnapshotEntry snapshot = snapshots[n];
    QMessageBox box(QMessageBox::Question, tr("Cancel request?"), tr("Remove the request for a snapshot of %1 at block %2?").arg(snapshot.asset).arg(snapshot.height), QMessageBox::Yes | QMessageBox::No, this);
    box.setObjectName("cancelSnapshot");
    box.setTextFormat(Qt::PlainText);
    if (snapshot.state == SnapshotEntry::Waiting)
        box.setInformativeText(tr("It can be requested again until the block comes, but not afterwards."));
    box.setDefaultButton(QMessageBox::No);
    box.setEscapeButton(QMessageBox::No);
    if (box.exec() != QMessageBox::Yes)
        return;

    QString error;
    if (!backend->cancelSnapshot(snapshot.asset, snapshot.height, error))
        QMessageBox::warning(this, tr("Cancel request"), tr("The request couldn't be removed: %1").arg(error), QMessageBox::Ok);
    reloadRewards();
}

void RewardsPage::purgeSnapshotClicked()
{
    const int n = selectedSnapshot();
    if (!backend || n < 0 || !buttonPurgeSnapshot->isEnabled())
        return;

    const SnapshotEntry snapshot = snapshots[n];
    QMessageBox box(QMessageBox::Question, tr("Delete snapshot?"), tr("Delete the snapshot of %1 at block %2?").arg(snapshot.asset).arg(snapshot.height), QMessageBox::Yes | QMessageBox::No, this);
    box.setObjectName("purgeSnapshot");
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(tr("The holders at that block are deleted to free disk space, and no reward can be paid from the snapshot "
                              "afterwards. They can't be read again: the block has passed. The request stays in the list as missed; "
                              "cancel it to remove it."));
    box.setDefaultButton(QMessageBox::No);
    box.setEscapeButton(QMessageBox::No);
    if (box.exec() != QMessageBox::Yes)
        return;

    QString error;
    if (!backend->purgeSnapshot(snapshot.asset, snapshot.height, error))
        QMessageBox::warning(this, tr("Delete snapshot"), tr("The snapshot couldn't be deleted: %1").arg(error), QMessageBox::Ok);
    reloadRewards();
}

void RewardsPage::showSnapshotMenu(const QPoint& pos)
{
    if (!snapshotView->indexAt(pos).isValid())
        return;

    QMenu menu(this);
    for (QPushButton* button : {buttonHolders, buttonDistribute, buttonPurgeSnapshot, buttonCancelSnapshot}) {
        QAction* action = menu.addAction(button->text());
        action->setEnabled(button->isEnabled());
        connect(action, SIGNAL(triggered()), button, SLOT(click()));
    }
    menu.addSeparator();
    const int n = selectedSnapshot();
    QAction* details = menu.addAction(tr("&Asset details..."));
    details->setEnabled(n >= 0);
    connect(details, &QAction::triggered, [this, n]() { Q_EMIT assetDetailsRequested(snapshots[n].asset); });
    menu.exec(snapshotView->viewport()->mapToGlobal(pos));
}

//
// Holders
//

void RewardsPage::fillHolders(AssetListModel* model, const QList<HolderEntry>& holders, int units)
{
    qint64 total = 0;
    for (const HolderEntry& holder : holders)
        total += holder.amount;

    QList<AssetListRow> rows;
    for (const HolderEntry& holder : holders) {
        AssetListRow row;
        row.id = holder.address;
        row.texts << holder.address << AssetAmount::format(holder.amount, units, true) << ShareText(holder.amount, total);
        row.keys << QVariant() << (qlonglong)holder.amount << (qlonglong)holder.amount;
        rows.append(row);
    }
    model->setRows(rows);
}

void RewardsPage::showHolders()
{
    const int n = selectedSnapshot();
    if (!backend || n < 0 || !buttonHolders->isEnabled())
        return;

    const SnapshotEntry snapshot = snapshots[n];
    showTab(TAB_HOLDERS);
    if (!backend->startHolders(snapshot.asset, snapshot.height))
        return;
    shownHolders = snapshot.id();
    holderModel->setRows(QList<AssetListRow>());
    buttonCopyHolders->setEnabled(false);
    holdersTitle->setText(tr("Reading the holders of %1 at block %2...").arg(snapshot.asset).arg(snapshot.height));
    updateForm();
}

void RewardsPage::holdersReady(const QString& asset, int height, const QList<HolderEntry>& holders, const QString& error)
{
    if (!error.isEmpty()) {
        holdersTitle->setText(tr("The holders couldn't be read: %1").arg(error));
    } else {
        const int units = backend->unitsOf(asset);
        qint64 total = 0;
        for (const HolderEntry& holder : holders)
            total += holder.amount;
        fillHolders(holderModel, holders, units);
        holdersTitle->setText(tr("%1 at block %2. Holders: %3. Total: %4").arg(asset).arg(height).arg(holders.size()).arg(AssetAmount::format(total, units, true)));
        buttonCopyHolders->setEnabled(!holders.isEmpty());
    }
    updateForm();
}

void RewardsPage::copyHolders()
{
    QStringList lines;
    for (int row = 0; row < holderProxy->rowCount(); row++) {
        // The fraction separator of the text is always a point, thin spaces only confuse a spreadsheet
        QString amount = holderProxy->index(row, HOLDER_AMOUNT).data().toString();
        lines.append(holderProxy->index(row, HOLDER_ADDRESS).data().toString() + "," + amount.remove(QChar(0x2009)));
    }
    GUIUtil::setClipboard(lines.join("\n"));
}

//
// Distribute
//

const RewardSource* RewardsPage::selectedSource() const
{
    const int n = formReward->currentIndex();
    return n >= 0 && n < sources.size() ? &sources[n] : nullptr;
}

QString RewardsPage::formatReward(const QString& reward, int units, qint64 amount) const
{
    for (const RewardSource& source : sources) {
        if (source.name == reward && source.fCoin && backend)
            return backend->formatCoins(amount);
    }
    return AssetAmount::format(amount, units, true) + " " + reward;
}

void RewardsPage::distributeSnapshot()
{
    const int n = selectedSnapshot();
    if (n < 0 || !buttonDistribute->isEnabled())
        return;
    formSnapshot->setCurrentIndex(formSnapshot->findData(snapshots[n].id()));
    showTab(TAB_DISTRIBUTE);
    formAmount->setFocus();
}

RewardRequest RewardsPage::formRequest(QString& problem) const
{
    RewardRequest request;
    problem.clear();
    if (!backend || !featureStatus().usable()) {
        problem = featureStatus().text;
        return request;
    }

    const SnapshotEntry* snapshot = nullptr;
    for (const SnapshotEntry& entry : snapshots) {
        if (entry.state == SnapshotEntry::Taken && entry.id() == formSnapshot->currentData().toString())
            snapshot = &entry;
    }
    if (!snapshot) {
        problem = tr("There is no snapshot yet. Request one on the Snapshots page and wait for its block.");
        return request;
    }
    request.asset = snapshot->asset;
    request.height = snapshot->height;
    const int nLeft = backend->rewardHeight(snapshot->height) - backend->height();
    if (nLeft > 0) {
        problem = tr("Rewards for this snapshot can be distributed in %1 blocks, so that a reorganisation can't change it.").arg(nLeft);
        return request;
    }

    const RewardSource* source = selectedSource();
    if (!source) {
        problem = tr("The wallet isn't available.");
        return request;
    }
    request.reward = source->name;

    if (formAmount->text().trimmed().isEmpty()) {
        problem = tr("Enter the amount that is divided among all holders.");
        return request;
    }
    if (!AssetAmount::parse(formAmount->text(), source->units, request.amount) || request.amount <= 0) {
        problem = tr("This is not an amount of %1. It can have up to %2 decimals.").arg(source->name).arg(source->units);
        return request;
    }
    if (request.amount > source->available) {
        problem = tr("The wallet has %1.").arg(formatReward(source->name, source->units, source->available));
        return request;
    }

    for (const QString& address : formExceptions->toPlainText().split(QRegExp("[\\s,;]+"), QString::SkipEmptyParts)) {
        if (!backend->isValidAddress(address)) {
            problem = tr("%1 is not an address.").arg(address);
            return request;
        }
        if (!request.exceptions.contains(address))
            request.exceptions.append(address);
    }

    request.changeAddress = formChange->text().trimmed();
    if (!request.changeAddress.isEmpty() && !backend->isValidAddress(request.changeAddress))
        problem = tr("The change address is not an address.");
    return request;
}

void RewardsPage::updateForm()
{
    QString problem;
    const RewardRequest request = formRequest(problem);
    const bool fWorking = backend && backend->isWorking();

    const RewardSource* source = selectedSource();
    formAmountText->setText(source ? tr("Available: %1").arg(formatReward(source->name, source->units, source->available)) : QString());

    // The preview only counts for what it was made of
    if (fPreview && (!problem.isEmpty() || !(request == previewed))) {
        fPreview = false;
        preview = RewardPreview();
        paymentModel->setRows(QList<AssetListRow>());
        previewText->clear();
    }

    buttonPreview->setEnabled(problem.isEmpty() && !fWorking);
    buttonReview->setEnabled(fPreview && !fWorking && !preview.payments.isEmpty());

    const bool fSyncing = backend && backend->isSyncing();
    if (!problem.isEmpty())
        formText->setText(problem);
    else if (fWorking)
        formText->setText(tr("Working..."));
    else if (!formText->property("result").toString().isEmpty())
        formText->setText(formText->property("result").toString());
    else if (fPreview && fSyncing)
        formText->setText(tr("The node is still synchronizing. The payments are sent when it has finished."));
    else if (fPreview && backend->isWalletLocked())
        formText->setText(tr("The wallet is locked. You are asked for the passphrase when you go on."));
    else
        formText->setText(QString());
}

void RewardsPage::previewClicked()
{
    QString problem;
    const RewardRequest request = formRequest(problem);
    formText->setProperty("result", QString());
    if (!backend || !problem.isEmpty() || !backend->startPreview(request)) {
        updateForm();
        return;
    }
    fPreview = false;
    updateForm();
}

void RewardsPage::previewReady(const RewardRequest& request, const RewardPreview& _preview, const QString& error)
{
    if (!error.isEmpty()) {
        formText->setProperty("result", tr("The preview failed: %1").arg(error));
        updateForm();
        return;
    }

    previewed = request;
    preview = _preview;
    fPreview = true;

    const int holdUnits = backend->unitsOf(request.asset);
    int rewardUnits = AssetAmount::MAX_DECIMALS;
    for (const RewardSource& source : sources) {
        if (source.name == request.reward)
            rewardUnits = source.units;
    }
    qint64 total = 0;
    for (const RewardPreview::Payment& payment : preview.payments)
        total += payment.amount;
    QList<AssetListRow> rows;
    for (const RewardPreview::Payment& payment : preview.payments) {
        AssetListRow row;
        row.id = payment.address;
        row.texts << payment.address << AssetAmount::format(payment.holds, holdUnits, true) << ShareText(payment.amount, total) << AssetAmount::format(payment.amount, rewardUnits, true);
        row.keys << QVariant() << (qlonglong)payment.holds << (qlonglong)payment.amount << (qlonglong)payment.amount;
        rows.append(row);
    }
    paymentModel->setRows(rows);

    QStringList lines;
    lines << tr("Holders: %1. Excluded: %2. Paid: %3, in transactions: %4.").arg(preview.holders).arg(preview.excluded).arg(preview.payments.size()).arg(preview.transactions);
    lines << tr("Together %1.").arg(formatReward(request.reward, rewardUnits, preview.total));
    if (preview.remainder > 0)
        lines << tr("%1 is not paid and stays in the wallet, because every share is rounded down to what can be sent.").arg(formatReward(request.reward, rewardUnits, preview.remainder));
    const int nNothing = preview.holders - preview.excluded - preview.payments.size();
    if (nNothing > 0)
        lines << tr("Holders whose share is too small to be paid: %1.").arg(nNothing);
    if (!preview.unknown.isEmpty())
        lines << tr("Exceptions that don't hold the asset: %1").arg(QStringList(preview.unknown.mid(0, MAX_SHOWN_ADDRESSES)).join(", ") + (preview.unknown.size() > MAX_SHOWN_ADDRESSES ? ", ..." : ""));
    previewText->setText(lines.join("\n"));
    updateForm();
}

void RewardsPage::distributeClicked()
{
    updateForm();
    if (!backend || !buttonReview->isEnabled())
        return;

    formText->setProperty("result", QString());
    if (backend->isSyncing()) {
        GUIUtil::SyncWarningMessage syncWarning(this);
        if (!syncWarning.showTransactionSyncWarningMessage())
            return;
    }

    unlocked = backend->unlockWallet();
    if (!unlocked)
        return; // the user didn't want to
    if (!backend->startFee(previewed))
        unlocked.reset();
    updateForm();
}

void RewardsPage::feeReady(const RewardRequest& request, qint64 fee, const QString& error)
{
    QString problem;
    if (!error.isEmpty() || !fPreview || !(request == previewed) || !(formRequest(problem) == request)) {
        unlocked.reset();
        if (!error.isEmpty())
            QMessageBox::critical(this, tr("Distribute rewards"), tr("The payments couldn't be created: %1").arg(error), QMessageBox::Ok);
        updateForm();
        return;
    }

    int rewardUnits = AssetAmount::MAX_DECIMALS;
    for (const RewardSource& source : sources) {
        if (source.name == request.reward)
            rewardUnits = source.units;
    }

    QString question = tr("Distribute this reward?");
    question += "<hr /><table>";
    question += QString("<tr><td>%1&nbsp;</td><td><b>%2</b></td></tr>").arg(tr("To the holders of:"), GUIUtil::HtmlEscape(tr("%1 at block %2").arg(request.asset).arg(request.height)));
    question += QString("<tr><td>%1&nbsp;</td><td><b>%2</b></td></tr>").arg(tr("Reward:"), GUIUtil::HtmlEscape(formatReward(request.reward, rewardUnits, preview.total)));
    question += QString("<tr><td>%1&nbsp;</td><td>%2</td></tr>").arg(tr("Addresses paid:"), QString::number(preview.payments.size()));
    question += QString("<tr><td>%1&nbsp;</td><td>%2</td></tr>").arg(tr("Addresses excluded:"), QString::number(preview.excluded));
    question += QString("<tr><td>%1&nbsp;</td><td>%2</td></tr>").arg(tr("Transactions:"), QString::number(preview.transactions));
    question += QString("<tr><td>%1&nbsp;</td><td><b>%2</b></td></tr>").arg(preview.transactions > 1 ? tr("Fee, about:") : tr("Fee:"), GUIUtil::HtmlEscape(backend->formatCoins(fee)));
    question += "</table><hr />";
    question += tr("Payments can't be taken back. What can't be sent now is tried again with every block, while the wallet is unlocked; it can be stopped on the Payments page.");

    SendConfirmationDialog confirmation(tr("Confirm rewards"), question, confirmDelay, this);
    confirmation.setObjectName("confirmRewards");
    confirmation.exec();
    if (confirmation.result() != QMessageBox::Yes || !backend->startDistribution(request))
        unlocked.reset();
    updateForm();
}

void RewardsPage::distributionStarted(const RewardRequest& request, const QString& error)
{
    unlocked.reset();
    if (!error.isEmpty()) {
        updateForm();
        QMessageBox::critical(this, tr("Distribute rewards"), tr("The rewards couldn't be distributed: %1").arg(error), QMessageBox::Ok);
        return;
    }

    formAmount->clear();
    reloadRewards();
    for (int row = 0; row < distributions.size(); row++) {
        if (distributions[row].request == request)
            distributionView->selectRow(distributionProxy->mapFromSource(distributionModel->index(row, 0)).row());
    }
    showTab(TAB_DISTRIBUTIONS);
}

//
// Distributions
//

QString RewardsPage::distributionState(const DistributionEntry& entry)
{
    switch (entry.state) {
    case DistributionEntry::UnderWay: return entry.fActive ? tr("Under way") : tr("Stopped");
    case DistributionEntry::Complete: return tr("Complete");
    case DistributionEntry::NoFunds: return tr("Not enough coins");
    case DistributionEntry::NoFee: return tr("Not enough for the fee");
    case DistributionEntry::NoRewards: return tr("Not enough of the asset");
    case DistributionEntry::Conflict: return tr("Transaction conflict");
    case DistributionEntry::NoNetwork: return tr("No network");
    case DistributionEntry::NotCreated: return tr("Transaction not created");
    case DistributionEntry::NotSent: return tr("Transaction refused");
    default: return tr("Failed");
    }
}

QString RewardsPage::distributionHelp(const DistributionEntry& entry) const
{
    if (entry.state == DistributionEntry::Complete)
        return tr("All payments are in the chain.");
    if (!entry.fActive)
        return tr("An older version left this behind. It doesn't go on by itself; distribute the same reward again to send what is missing.");

    QString text;
    switch (entry.state) {
    case DistributionEntry::UnderWay:
        text = entry.transactions > 0 && entry.txids.size() >= entry.transactions ? tr("All transactions were sent. It is complete when all of them are in a block.") : tr("The payments that are missing are sent with the next block.");
        break;
    case DistributionEntry::NoFunds:
    case DistributionEntry::NoFee:
        text = tr("Send coins to this wallet. It is tried again with every block.");
        break;
    case DistributionEntry::NoRewards:
        text = tr("Send more of %1 to this wallet. It is tried again with every block.").arg(entry.request.reward);
        break;
    case DistributionEntry::Conflict:
        text = tr("A transaction of it conflicts with another one, so it can't go on. Look at the transactions before you stop it and pay the rest yourself.");
        break;
    default:
        text = tr("It is tried again with every block. The log file tells more with debug=rewards.");
        break;
    }
    if (backend && backend->isWalletLocked() && (entry.transactions == 0 || entry.txids.size() < entry.transactions))
        text += " " + tr("The wallet is locked: nothing is sent until it is unlocked (walletpassphrase in the console).");
    return text;
}

int RewardsPage::selectedDistribution() const
{
    const QModelIndexList rows = distributionView->selectionModel()->selectedRows();
    return rows.isEmpty() ? -1 : distributionProxy->mapToSource(rows.first()).row();
}

void RewardsPage::updateDistributionDetails()
{
    const int n = selectedDistribution();
    if (n < 0 || n >= distributions.size()) {
        distributionText->setText(distributions.isEmpty() ? QString() : tr("Select a payment to see its transactions."));
        buttonCopyTransactions->setEnabled(false);
        buttonCancelDistribution->setEnabled(false);
        return;
    }

    const DistributionEntry& entry = distributions[n];
    QStringList lines;
    lines << tr("%1: %2").arg(distributionState(entry), distributionHelp(entry));
    lines << tr("Transactions: %1 sent, %2 in a block, %3 in all.").arg(entry.txids.size()).arg(entry.confirmed).arg(entry.transactions ? QString::number(entry.transactions) : tr("unknown"));
    if (!entry.wallet.isEmpty())
        lines << tr("Paid by the wallet %1.").arg(entry.wallet);
    if (!entry.request.exceptions.isEmpty())
        lines << tr("Excluded addresses: %1").arg(entry.request.exceptions.join(", "));
    for (const QString& txid : entry.txids.mid(0, MAX_SHOWN_ADDRESSES))
        lines << txid;
    if (entry.txids.size() > MAX_SHOWN_ADDRESSES)
        lines << "...";
    distributionText->setText(lines.join("\n"));
    buttonCopyTransactions->setEnabled(!entry.txids.isEmpty());
    buttonCancelDistribution->setEnabled(entry.state != DistributionEntry::Complete);
}

void RewardsPage::copyTransactions()
{
    const int n = selectedDistribution();
    if (n >= 0 && n < distributions.size())
        GUIUtil::setClipboard(distributions[n].txids.join("\n"));
}

void RewardsPage::cancelDistributionClicked()
{
    const int n = selectedDistribution();
    if (!backend || n < 0 || n >= distributions.size() || !buttonCancelDistribution->isEnabled())
        return;

    const DistributionEntry entry = distributions[n];
    QMessageBox box(QMessageBox::Question, tr("Stop payments?"), tr("Stop paying the holders of %1?").arg(entry.request.asset), QMessageBox::Yes | QMessageBox::No, this);
    box.setObjectName("cancelDistribution");
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(tr("Transactions that were sent: %1. They can't be taken back.").arg(entry.txids.size()) + " " +
        tr("Distributing the same reward again later only sends what is missing."));
    box.setDefaultButton(QMessageBox::No);
    box.setEscapeButton(QMessageBox::No);
    if (box.exec() != QMessageBox::Yes)
        return;

    QString error;
    if (!backend->cancelDistribution(entry.id, error))
        QMessageBox::warning(this, tr("Stop payments"), tr("The payments couldn't be stopped: %1").arg(error), QMessageBox::Ok);
    reloadRewards();
}

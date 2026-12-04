// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assetdetailsdialog.h"

#include "assetamount.h"
#include "assetlistmodel.h"
#include "assetupdatepage.h"
#include "ravenunits.h"
#include "guiutil.h"
#include "messagingpage.h"
#include "platformstyle.h"

#include <QAction>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

enum HolderColumn { HOLDER_ADDRESS, HOLDER_AMOUNT, HOLDER_SHARE };
enum HistoryColumn { HISTORY_DATE, HISTORY_TYPE, HISTORY_AMOUNT, HISTORY_ADDRESS, HISTORY_TXID };
enum CoinColumn { COIN_AMOUNT, COIN_STATE, COIN_CONFIRMATIONS, COIN_ADDRESS, COIN_OUTPUT };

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

QLabel* CreateDetail(const QString& name, const QString& title, QFormLayout* layout, QWidget* parent, bool fFixed = false)
{
    QLabel* label = CreateText(name, parent);
    label->setAccessibleName(title);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    if (fFixed)
        label->setFont(GUIUtil::fixedPitchFont());
    layout->addRow(title, label);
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

} // namespace

AssetDetailsPage::AssetDetailsPage(const PlatformStyle* _platformStyle, QWidget* parent) :
    AssetPage(_platformStyle, tr("Asset details"), tr("What the chain and this wallet know about one asset. Nothing is fetched from IPFS."), parent),
    urlOpener([](const QUrl& url) { QDesktopServices::openUrl(url); }),
    backend(nullptr),
    fShown(false),
    fTagged(false)
{
    holderModel = new AssetListModel(QStringList() << tr("Address") << tr("Holds") << tr("Share"), QList<int>() << HOLDER_AMOUNT << HOLDER_SHARE, this);
    holderProxy = new AssetListProxy(this);
    holderProxy->setSourceModel(holderModel);
    historyModel = new AssetListModel(QStringList() << tr("Date") << tr("Type") << tr("Amount") << tr("Address") << tr("Transaction"), QList<int>() << HISTORY_AMOUNT, this);
    historyProxy = new AssetListProxy(this);
    historyProxy->setSourceModel(historyModel);
    coinModel = new AssetListModel(QStringList() << tr("Amount") << tr("State") << tr("Confirmations") << tr("Address") << tr("Output"), QList<int>() << COIN_AMOUNT << COIN_CONFIRMATIONS, this);
    coinProxy = new AssetListProxy(this);
    coinProxy->setSourceModel(coinModel);

    nameBox = new QComboBox(this);
    nameBox->setObjectName("nameBox");
    nameBox->setEditable(true);
    nameBox->setInsertPolicy(QComboBox::NoInsert);
    nameBox->setFont(GUIUtil::fixedPitchFont());
    nameBox->setAccessibleName(tr("Name of an asset"));
    nameBox->lineEdit()->setPlaceholderText(tr("Name of an asset"));
    nameBox->lineEdit()->setMaxLength(40);
    nameBox->setToolTip(tr("Any asset of the chain, it needn't be yours"));
    buttonShow = CreateButton("buttonShow", tr("&Show"), tr("Show this asset"), this);
    problemText = CreateText("problemText", this);
    problemText->hide();
    QHBoxLayout* nameLayout = new QHBoxLayout();
    nameLayout->addWidget(nameBox, 1);
    nameLayout->addWidget(buttonShow);
    addHeader(nameLayout);
    addHeader(problemText);

    addTab(createDetails(), tr("&Details"), true);
    addTab(createHolders(), tr("&Holders"));
    addTab(createHistory(), tr("H&istory"));
    addTab(createCoins(), tr("C&oins"));
    tabs()->setObjectName("assetDetailsTabs");

    connect(nameBox, SIGNAL(activated(int)), this, SLOT(showClicked()));
    connect(nameBox->lineEdit(), SIGNAL(returnPressed()), this, SLOT(showClicked()));
    connect(buttonShow, SIGNAL(clicked()), this, SLOT(showClicked()));
    updateButtons();
}

QWidget* AssetDetailsPage::createDetails()
{
    QWidget* page = new QWidget(this);
    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    detailName = CreateDetail("detailName", tr("Name:"), form, page, true);
    detailKind = CreateDetail("detailKind", tr("Type:"), form, page);
    detailAmount = CreateDetail("detailAmount", tr("In existence:"), form, page, true);
    detailUnits = CreateDetail("detailUnits", tr("Decimals:"), form, page);
    detailReissuable = CreateDetail("detailReissuable", tr("Reissuable:"), form, page);
    detailHeight = CreateDetail("detailHeight", tr("Data from block:"), form, page);
    detailHash = CreateDetail("detailHash", tr("Hash:"), form, page, true);
    buttonCopyHash = CreateButton("buttonCopyHash", tr("&Copy hash"), tr("Copy the IPFS hash or transaction ID of the asset"), page);
    buttonOpen = CreateButton("buttonOpen", tr("Open with &gateway..."), tr("Open the file at the IPFS gateway in your browser. You are asked first."), page);
    QHBoxLayout* hashLayout = new QHBoxLayout();
    hashLayout->addWidget(buttonCopyHash);
    hashLayout->addWidget(buttonOpen);
    hashLayout->addStretch(1);
    form->addRow(QString(), hashLayout);
    detailPermanent = CreateDetail("detailPermanent", tr("Permanent hash:"), form, page, true);
    detailMetadata = CreateDetail("detailMetadata", tr("Metadata:"), form, page);
    detailBurned = CreateDetail("detailBurned", tr("Burned:"), form, page);
    detailRemint = CreateDetail("detailRemint", tr("Reminting:"), form, page);
    detailToll = CreateDetail("detailToll", tr("Toll:"), form, page);
    detailConsume = CreateDetail("detailConsume", tr("Consuming:"), form, page);
    detailExpiry = CreateDetail("detailExpiry", tr("Expiry:"), form, page);
    detailOwner = CreateDetail("detailOwner", tr("Owner token:"), form, page);
    detailRestrictions = CreateDetail("detailRestrictions", tr("Restrictions:"), form, page);
    detailControls = CreateDetail("detailControls", tr("Controls:"), form, page);
    detailBalance = CreateDetail("detailBalance", tr("In this wallet:"), form, page);
    detailLocked = CreateDetail("detailLocked", tr("Locked:"), form, page);
    detailForm = form;

    buttonSnapshot = CreateButton("buttonSnapshot", tr("Re&quest a snapshot..."), tr("Go to the Rewards page, with this asset filled in"), page);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonSnapshot);
    recordButtons = new QWidget(page);
    recordButtons->setObjectName("recordButtons");
    buttonMetadata = CreateButton("buttonMetadata", tr("Change &metadata..."), tr("Go to Manage Assets, with this asset filled in"), recordButtons);
    buttonBurn = CreateButton("buttonBurn", tr("&Burn..."), tr("Go to Manage Assets, with this asset filled in"), recordButtons);
    buttonRemint = CreateButton("buttonRemint", tr("R&emint..."), tr("Go to Manage Assets, with this asset filled in"), recordButtons);
    buttonConsume = CreateButton("buttonConsume", tr("Cons&ume..."), tr("Go to Manage Assets, with this asset filled in"), recordButtons);
    QHBoxLayout* recordLayout = new QHBoxLayout(recordButtons);
    recordLayout->setContentsMargins(0, 0, 0, 0);
    recordLayout->addWidget(buttonMetadata);
    recordLayout->addWidget(buttonBurn);
    recordLayout->addWidget(buttonRemint);
    recordLayout->addWidget(buttonConsume);
    recordButtons->hide();
    buttons->addWidget(recordButtons);
    buttons->addStretch(1);
    connect(buttonMetadata, &QPushButton::clicked, [this]() { Q_EMIT updateRequested(asset.name, AssetUpdatePage::TAB_METADATA); });
    connect(buttonBurn, &QPushButton::clicked, [this]() { Q_EMIT updateRequested(asset.name, AssetUpdatePage::TAB_BURN); });
    connect(buttonRemint, &QPushButton::clicked, [this]() { Q_EMIT updateRequested(asset.name, AssetUpdatePage::TAB_REMINT); });
    connect(buttonConsume, &QPushButton::clicked, [this]() { Q_EMIT updateRequested(asset.name, AssetUpdatePage::TAB_CONSUME); });

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addLayout(buttons);
    layout->addStretch(1);

    connect(buttonCopyHash, SIGNAL(clicked()), this, SLOT(copyHash()));
    connect(buttonOpen, SIGNAL(clicked()), this, SLOT(openWithGateway()));
    connect(buttonSnapshot, &QPushButton::clicked, [this]() { Q_EMIT snapshotRequested(asset.name); });
    return page;
}

QWidget* AssetDetailsPage::createHolders()
{
    QWidget* page = new QWidget(this);
    holdersTitle = CreateText("holdersTitle", page);
    holdersText = new QLineEdit(page);
    holdersText->setObjectName("holdersText");
    holdersText->setPlaceholderText(tr("Search address"));
    holdersText->setAccessibleName(holdersText->placeholderText());
    holdersText->setClearButtonEnabled(true);
    AssetTableView* view = CreateView("holderView", tr("Holders"), holderProxy, page);
    view->sortByColumn(HOLDER_AMOUNT, Qt::DescendingOrder);
    const int nChar = view->fontMetrics().averageCharWidth();
    view->setColumnWidth(HOLDER_ADDRESS, nChar * 46);
    view->setColumnWidth(HOLDER_AMOUNT, nChar * 28);
    buttonHolders = CreateButton("buttonHolders", tr("&Read the holders"), tr("Read who holds the asset now. The node is busy for a moment."), page);
    buttonTagged = CreateButton("buttonTagged", tr("Read the &tagged addresses"), tr("Read the addresses that have this qualifier"), page);
    buttonCopyHolders = CreateButton("buttonCopyHolders", tr("Cop&y list"), tr("Copy the addresses and amounts, one per line"), page);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonHolders);
    buttons->addWidget(buttonTagged);
    buttons->addStretch(1);
    buttons->addWidget(buttonCopyHolders);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(holdersTitle);
    layout->addWidget(holdersText);
    layout->addWidget(view, 1);
    layout->addLayout(buttons);

    connect(holdersText, &QLineEdit::textChanged, [this](const QString& text) { holderProxy->setText(text); });
    connect(buttonHolders, SIGNAL(clicked()), this, SLOT(holdersClicked()));
    connect(buttonTagged, &QPushButton::clicked, [this]() {
        if (backend && backend->startTagged(asset.name)) {
            holdersTitle->setText(tr("Reading..."));
            updateButtons();
        }
    });
    connect(buttonCopyHolders, SIGNAL(clicked()), this, SLOT(copyHolders()));
    return page;
}

QWidget* AssetDetailsPage::createHistory()
{
    QWidget* page = new QWidget(this);
    historyView = CreateView("historyView", tr("Transactions of this wallet"), historyProxy, page);
    historyView->sortByColumn(HISTORY_DATE, Qt::DescendingOrder);
    const int nChar = historyView->fontMetrics().averageCharWidth();
    historyView->setColumnWidth(HISTORY_DATE, nChar * 20);
    historyView->setColumnWidth(HISTORY_TYPE, nChar * 18);
    historyView->setColumnWidth(HISTORY_AMOUNT, nChar * 24);
    historyView->setColumnWidth(HISTORY_ADDRESS, nChar * 40);
    historyView->setEmptyText(tr("This wallet has no transactions with this asset."));
    buttonCopyTxid = CreateButton("buttonCopyTxid", tr("Cop&y transaction ID"), tr("Copy the ID of the selected transaction"), page);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    buttons->addWidget(buttonCopyTxid);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(historyView, 1);
    layout->addLayout(buttons);

    connect(historyView->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(updateButtons()));
    connect(buttonCopyTxid, SIGNAL(clicked()), this, SLOT(copyTxid()));
    return page;
}

QWidget* AssetDetailsPage::createCoins()
{
    QWidget* page = new QWidget(this);
    coinsTitle = CreateText("coinsTitle", page);
    coinView = CreateView("coinView", tr("Coins of this wallet"), coinProxy, page);
    coinView->sortByColumn(COIN_AMOUNT, Qt::DescendingOrder);
    const int nChar = coinView->fontMetrics().averageCharWidth();
    coinView->setColumnWidth(COIN_AMOUNT, nChar * 24);
    coinView->setColumnWidth(COIN_STATE, nChar * 16);
    coinView->setColumnWidth(COIN_CONFIRMATIONS, nChar * 16);
    coinView->setColumnWidth(COIN_ADDRESS, nChar * 40);
    coinView->setEmptyText(tr("This wallet holds nothing of this asset."));
    buttonLock = CreateButton("buttonLock", tr("Lock"), tr("A locked coin isn't sent, until you unlock it or the wallet is restarted"), page);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    buttons->addWidget(buttonLock);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(coinsTitle);
    layout->addWidget(coinView, 1);
    layout->addLayout(buttons);

    connect(coinView->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(updateButtons()));
    connect(buttonLock, SIGNAL(clicked()), this, SLOT(toggleLock()));
    return page;
}

QString AssetDetailsPage::kindText(AssetDetails::Kind kind)
{
    switch (kind) {
    case AssetDetails::Root: return tr("Asset");
    case AssetDetails::Sub: return tr("Sub-asset");
    case AssetDetails::Unique: return tr("Unique asset");
    case AssetDetails::Channel: return tr("Message channel");
    case AssetDetails::Qualifier: return tr("Qualifier: its holder can tag addresses");
    case AssetDetails::SubQualifier: return tr("Sub-qualifier: its holder can tag addresses");
    case AssetDetails::Restricted: return tr("Restricted asset");
    case AssetDetails::Mineable: return tr("Mineable asset: created in blocks by a fixed schedule");
    case AssetDetails::Owner: return tr("Owner token: its holder controls the asset");
    default: return tr("Unknown");
    }
}

void AssetDetailsPage::setBackend(AssetDetailsBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        connect(backend, &AssetDetailsBackend::statusChanged, this, &AssetDetailsPage::updateStatus);
        connect(backend, &AssetDetailsBackend::chainChanged, this, &AssetDetailsPage::changed);
        connect(backend, &AssetDetailsBackend::walletChanged, this, &AssetDetailsPage::changed);
        connect(backend, &AssetDetailsBackend::holdersReady, this, &AssetDetailsPage::holdersReady);
        connect(backend, &AssetDetailsBackend::taggedReady, this, &AssetDetailsPage::taggedReady);
    }
    updateStatus();
}

void AssetDetailsPage::focusName()
{
    nameBox->setFocus();
}

void AssetDetailsPage::showTab(int index)
{
    tabs()->setCurrentIndex(index);
}

void AssetDetailsPage::updateStatus()
{
    if (!backend)
        return;
    setFeatureStatus(backend->status());
    changed();
}

void AssetDetailsPage::changed()
{
    // A window that is closed reads everything again when it is opened
    if (isVisible())
        reload();
}

void AssetDetailsPage::showClicked()
{
    showAsset(nameBox->currentText().trimmed());
}

void AssetDetailsPage::showAsset(const QString& name)
{
    asset = AssetDetails();
    asset.name = name;
    nameBox->setEditText(name);
    fTagged = false;
    holderModel->setRows(QList<AssetListRow>());
    holdersText->clear();
    holdersTitle->clear();
    if (backend)
        setFeatureStatus(backend->status());
    reload();
}

QString AssetDetailsPage::amountText(qint64 amount) const
{
    return AssetAmount::format(amount, asset.units, true);
}

void AssetDetailsPage::reload()
{
    if (!backend)
        return;

    const QString name = asset.name;
    QString error;
    fShown = false;
    if (featureStatus().usable() && !name.isEmpty()) {
        AssetDetails read;
        fShown = backend->details(name, read, error);
        if (fShown)
            asset = read;
    }
    if (!fShown) {
        asset = AssetDetails();
        asset.name = name;
    }
    problemText->setText(error);
    problemText->setVisible(!error.isEmpty());

    detailName->setText(fShown ? asset.name : QString());
    detailKind->setText(fShown ? kindText(asset.kind) : QString());
    detailAmount->setText(fShown ? amountText(asset.amount) : QString());
    detailUnits->setText(fShown ? QString::number(asset.units) : QString());
    detailReissuable->setText(!fShown ? QString() : asset.fReissuable ? tr("Yes: the holder of the owner token can make more, and change the hash and the decimals") : tr("No: amount, hash and decimals are final"));
    detailHeight->setText(asset.height > 0 ? tr("%1 (issued, or last reissued)").arg(asset.height) : QString());
    detailHash->setText(!fShown ? QString() : asset.hash.isEmpty() ? tr("None") : asset.hash);

    // What the next asset rules know
    const AssetRecord& record = asset.record;
    if (fShown && asset.fRecord && record.fIssuedV2 && !asset.fReissuable)
        detailReissuable->setText(tr("No: nothing can be added, and the decimals are final"));
    else if (fShown && asset.fRecord && asset.fReissuable && !record.fMetadataMutable)
        detailReissuable->setText(tr("Yes: the holder of the owner token can make more, and change the decimals"));
    detailPermanent->setText(record.permanentHash.isEmpty() ? tr("None") : record.permanentHash);
    detailMetadata->setText(AssetUpdatePage::metadataText(record));
    detailBurned->setText(record.burnedTotal == 0 ? tr("Nothing since the chain counts it") :
        tr("%1 in all, %2 of it minted again. In circulation: %3").arg(amountText(record.burnedTotal), amountText(record.remintedTotal()), amountText(record.circulating())));
    detailToll->setText(AssetUpdatePage::tollText(record, RavenUnits::formatWithUnit(RavenUnits::RVN, record.tollAmount)));
    detailConsume->setText(AssetUpdatePage::consumeText(record, amountText(record.consumedTotal)));
    detailExpiry->setText(AssetUpdatePage::expiryText(record));
    detailLocked->setText(record.locked > 0 ? tr("%1 can't be spent before a later block").arg(amountText(record.locked)) : QString());
    detailRemint->setText(record.fRemintable ? tr("%1. At most now: %2").arg(AssetUpdatePage::remintText(record), amountText(record.currentlyBurned)) : AssetUpdatePage::remintText(record));
    QStringList controls;
    for (const QString& vault : asset.vaults)
        controls << tr("Token-controlled address %1").arg(vault);
    if (!asset.mineable.isEmpty())
        controls << asset.mineable;
    detailControls->setText(controls.join("\n"));
    auto setRowVisible = [this](QWidget* field, bool fVisible) {
        field->setVisible(fVisible);
        if (QWidget* label = detailForm->labelForField(field))
            label->setVisible(fVisible);
    };
    const bool fRecord = fShown && asset.fRecord;
    setRowVisible(detailPermanent, fRecord);
    setRowVisible(detailMetadata, fRecord);
    setRowVisible(detailBurned, fRecord && record.fBurnable);
    setRowVisible(detailRemint, fRecord && record.fBurnable);
    setRowVisible(detailToll, fRecord && record.fTollData);
    setRowVisible(detailConsume, fRecord && !detailConsume->text().isEmpty());
    setRowVisible(detailExpiry, fRecord && record.expiryHeight > 0);
    setRowVisible(detailLocked, fRecord && record.locked > 0);
    setRowVisible(detailControls, fShown && !controls.isEmpty());
    recordButtons->setVisible(fRecord);
    buttonMetadata->setEnabled(fRecord && record.fOwner);
    buttonBurn->setEnabled(fRecord && record.fBurnable && record.balance > 0);
    buttonRemint->setEnabled(fRecord && record.fOwner && record.fRemintable && record.currentlyBurned > 0);
    buttonConsume->setVisible(fRecord && record.fConsumable);
    buttonConsume->setEnabled(fRecord && record.fConsumable && record.balance > record.locked);

    if (!fShown || asset.ownerToken.isEmpty())
        detailOwner->setText(fShown ? tr("None") : QString());
    else
        detailOwner->setText(asset.fOwner ? tr("%1, in this wallet").arg(asset.ownerToken) : tr("%1, not in this wallet").arg(asset.ownerToken));

    QStringList restrictions;
    if (asset.kind == AssetDetails::Restricted) {
        restrictions << (asset.fFrozen ? tr("Frozen for everyone: nobody can send it.") : tr("Not frozen for everyone. Single addresses can be."));
        // "true" is how the chain writes that there is no condition
        if (asset.verifier.isEmpty() || asset.verifier == "true")
            restrictions << tr("Any address can receive it.");
        else
            restrictions << tr("Addresses need these qualifiers to receive it: %1").arg(asset.verifier);
    } else if (fShown) {
        restrictions << tr("None");
    }
    detailRestrictions->setText(restrictions.join("\n"));

    QString balance;
    if (fShown) {
        balance = amountText(asset.balance);
        if (asset.locked > 0)
            balance += " " + tr("and %1 locked or frozen").arg(amountText(asset.locked));
    }
    detailBalance->setText(balance);

    reloadWallet();
}

void AssetDetailsPage::reloadWallet()
{
    const QString text = nameBox->currentText();
    const bool fBlocked = nameBox->blockSignals(true);
    nameBox->clear();
    if (featureStatus().usable())
        nameBox->addItems(backend->assets());
    nameBox->setCurrentIndex(nameBox->findText(text, Qt::MatchFixedString | Qt::MatchCaseSensitive));
    nameBox->setEditText(text);
    nameBox->blockSignals(fBlocked);

    QList<AssetListRow> rows;
    if (fShown) {
        for (const AssetHistoryEntry& entry : backend->history(asset.name)) {
            AssetListRow row;
            row.id = entry.txid + ":" + QString::number(entry.n);
            row.texts << GUIUtil::dateTimeStr(entry.time) << (entry.fConfirmed ? entry.type : tr("%1 (unconfirmed)").arg(entry.type)) << amountText(entry.amount) << entry.address << entry.txid;
            row.keys << (qlonglong)entry.time << QVariant() << (qlonglong)entry.amount;
            rows.append(row);
        }
    }
    historyModel->setRows(rows);

    coins = fShown ? backend->coins(asset.name) : QList<AssetCoin>();
    rows.clear();
    int nLocked = 0;
    for (const AssetCoin& coin : coins) {
        AssetListRow row;
        row.id = coin.id();
        row.texts << amountText(coin.amount) << (coin.fFrozen ? tr("Frozen") : coin.fLocked ? tr("Locked") : coin.confirmations == 0 ? tr("Unconfirmed") : tr("Available")) << QString::number(coin.confirmations) << coin.address << coin.id();
        row.keys << (qlonglong)coin.amount << QVariant() << (qlonglong)coin.confirmations;
        rows.append(row);
        nLocked += coin.fLocked;
    }
    coinModel->setRows(rows);
    coinsTitle->setText(nLocked ? tr("Coins: %1, locked: %2. Locks are forgotten when the wallet is closed.").arg(coins.size()).arg(nLocked) : tr("Coins: %1").arg(coins.size()));

    updateButtons();
}

int AssetDetailsPage::selectedCoin() const
{
    const QModelIndexList rows = coinView->selectionModel()->selectedRows();
    return rows.isEmpty() ? -1 : coinProxy->mapToSource(rows.first()).row();
}

void AssetDetailsPage::updateButtons()
{
    const bool fWorking = backend && backend->isWorking();
    const bool fIndexed = backend && backend->isIndexed();
    const bool fQualifier = asset.kind == AssetDetails::Qualifier || asset.kind == AssetDetails::SubQualifier;
    const bool fIpfs = fShown && MessageEntry::isIpfsHash(asset.hash);

    buttonShow->setEnabled(featureStatus().usable());
    buttonCopyHash->setEnabled(fShown && !asset.hash.isEmpty());
    buttonOpen->setEnabled(fIpfs);
    buttonOpen->setToolTip(fIpfs || asset.hash.isEmpty() ? tr("Open the file at the IPFS gateway in your browser. You are asked first.") : tr("This is the ID of a transaction, not a file on IPFS"));
    buttonSnapshot->setEnabled(fShown && fIndexed && asset.kind != AssetDetails::Unique && asset.kind != AssetDetails::Owner && asset.kind != AssetDetails::Channel);
    buttonHolders->setEnabled(fShown && fIndexed && !fWorking);
    buttonTagged->setVisible(fQualifier);
    buttonTagged->setEnabled(fShown && !fWorking);
    buttonCopyHolders->setEnabled(holderModel->rowCount() > 0);
    AssetTableView* holderView = findChild<AssetTableView*>("holderView");
    if (holderView)
        holderView->setEmptyText(fIndexed ? tr("The holders are read when you ask for them.") : tr("This node doesn't know the holders: the asset index is off. Start with -assetindex -reindex to have it."));
    buttonCopyTxid->setEnabled(!historyView->selectionModel()->selectedRows().isEmpty());

    const int n = selectedCoin();
    const bool fCoin = n >= 0 && n < coins.size();
    buttonLock->setEnabled(fCoin);
    buttonLock->setText(fCoin && coins[n].fLocked ? tr("Unlock") : tr("Lock"));
}

void AssetDetailsPage::copyHash()
{
    GUIUtil::setClipboard(asset.hash);
}

void AssetDetailsPage::openWithGateway()
{
    if (!backend || !buttonOpen->isEnabled())
        return;

    const QUrl url = MessagingPage::gatewayUrl(backend->gatewayUrl(), asset.hash);
    if (!url.isValid()) {
        QMessageBox::warning(this, tr("Open with gateway"), tr("The IPFS viewer in the options is not a web address that contains %s."), QMessageBox::Ok);
        return;
    }

    QMessageBox box(QMessageBox::Warning, tr("Open with gateway?"), tr("Open this address in your browser?"), QMessageBox::Yes | QMessageBox::No, this);
    box.setObjectName("openWithGateway");
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(url.toString() + "\n\n" +
        tr("Whoever issued %1 chose this file. It hasn't been checked, so treat it like a link from a stranger.").arg(asset.name) + "\n\n" +
        tr("%1 learns your network address and which asset you look at.").arg(url.host()));
    box.setDefaultButton(QMessageBox::No);
    box.setEscapeButton(QMessageBox::No);
    if (box.exec() == QMessageBox::Yes)
        urlOpener(url);
}

void AssetDetailsPage::holdersClicked()
{
    if (!backend || !backend->startHolders(asset.name))
        return;
    holdersTitle->setText(tr("Reading..."));
    updateButtons();
}

void AssetDetailsPage::holdersReady(const QString& name, const QList<HolderEntry>& holders, int count, qint64 total, const QString& error)
{
    // Another asset may have been chosen meanwhile
    if (name == asset.name) {
        fTagged = false;
        QList<AssetListRow> rows;
        for (const HolderEntry& holder : holders) {
            AssetListRow row;
            row.id = holder.address;
            row.texts << holder.address << amountText(holder.amount) << (total > 0 ? QString::number(100.0 * holder.amount / total, 'f', 4) + " %" : QString());
            row.keys << QVariant() << (qlonglong)holder.amount << (qlonglong)holder.amount;
            rows.append(row);
        }
        holderModel->setRows(rows);
        if (!error.isEmpty())
            holdersTitle->setText(tr("The holders couldn't be read: %1").arg(error));
        else if (count > holders.size())
            holdersTitle->setText(tr("Holders: %1, the first %2 are shown. Together: %3").arg(count).arg(holders.size()).arg(amountText(total)));
        else
            holdersTitle->setText(tr("Holders: %1. Together: %2").arg(count).arg(amountText(total)));
    } else {
        holdersTitle->clear();
    }
    updateButtons();
}

void AssetDetailsPage::taggedReady(const QString& name, const QList<HolderEntry>& holders, int count, const QString& error)
{
    if (name == asset.name) {
        fTagged = true;
        QList<AssetListRow> rows;
        for (const HolderEntry& holder : holders) {
            AssetListRow row;
            row.id = holder.address;
            row.texts << holder.address;
            rows.append(row);
        }
        holderModel->setRows(rows);
        if (!error.isEmpty())
            holdersTitle->setText(tr("The tagged addresses couldn't be read: %1").arg(error));
        else if (count > holders.size())
            holdersTitle->setText(tr("Tagged addresses: %1, the first %2 are shown.").arg(count).arg(holders.size()));
        else
            holdersTitle->setText(tr("Tagged addresses: %1").arg(count));
    } else {
        holdersTitle->clear();
    }
    updateButtons();
}

void AssetDetailsPage::copyHolders()
{
    QStringList lines;
    for (int row = 0; row < holderProxy->rowCount(); row++) {
        QString line = holderProxy->index(row, HOLDER_ADDRESS).data().toString();
        if (!fTagged)
            line += "," + holderProxy->index(row, HOLDER_AMOUNT).data().toString().remove(QChar(0x2009));
        lines.append(line);
    }
    GUIUtil::setClipboard(lines.join("\n"));
}

void AssetDetailsPage::copyTxid()
{
    const QModelIndexList rows = historyView->selectionModel()->selectedRows(HISTORY_TXID);
    if (!rows.isEmpty())
        GUIUtil::setClipboard(rows.first().data().toString());
}

void AssetDetailsPage::toggleLock()
{
    const int n = selectedCoin();
    if (!backend || n < 0 || n >= coins.size())
        return;
    backend->setLocked(coins[n], !coins[n].fLocked);
    reload();
}

AssetDetailsDialog::AssetDetailsDialog(const PlatformStyle* platformStyle, AssetDetailsBackend* backend, QWidget* parent) :
    QDialog(parent, Qt::WindowSystemMenuHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint | Qt::WindowMaximizeButtonHint)
{
    setObjectName("assetDetailsDialog");
    setWindowTitle(tr("Asset details"));

    detailsPage = new AssetDetailsPage(platformStyle, this);
    detailsPage->setBackend(backend);

    QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    for (QAbstractButton* button : buttons->buttons())
        static_cast<QPushButton*>(button)->setAutoDefault(false);
    connect(buttons, SIGNAL(rejected()), this, SLOT(reject()));

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, layout->contentsMargins().bottom());
    layout->addWidget(detailsPage, 1);
    QHBoxLayout* buttonLayout = new QHBoxLayout();
    buttonLayout->setContentsMargins(0, 0, layout->spacing() * 2, 0);
    buttonLayout->addWidget(buttons);
    layout->addLayout(buttonLayout);

    const int nChar = fontMetrics().averageCharWidth();
    resize(nChar * 130, fontMetrics().lineSpacing() * 38);
}

void AssetDetailsDialog::showAsset(const QString& name)
{
    detailsPage->showAsset(name);
    detailsPage->showTab(AssetDetailsPage::TAB_DETAILS);
    show();
    raise();
    activateWindow();
    if (name.isEmpty())
        detailsPage->focusName();
}

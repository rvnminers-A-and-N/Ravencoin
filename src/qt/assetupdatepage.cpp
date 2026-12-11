// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assetupdatepage.h"

#include "assetamount.h"
#include "assetwidgets.h"
#include "guiutil.h"
#include "sendcoinsdialog.h"

#include <algorithm>

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace AssetWidgets;

AssetUpdatePage::AssetUpdatePage(const PlatformStyle* _platformStyle, QWidget* parent) :
    AssetPage(_platformStyle, tr("Metadata, burning, reminting, tolls and consuming"), tr("Changes to an asset that the chain keeps for good. Nothing is fetched from IPFS."), parent),
    confirmDelay(SEND_CONFIRM_DELAY),
    backend(nullptr)
{
    nameBox = new QComboBox(this);
    nameBox->setObjectName("updateName");
    nameBox->setEditable(true);
    nameBox->setInsertPolicy(QComboBox::NoInsert);
    nameBox->setFont(GUIUtil::fixedPitchFont());
    nameBox->setAccessibleName(tr("Name of an asset"));
    nameBox->lineEdit()->setPlaceholderText(tr("Name of an asset"));
    nameBox->lineEdit()->setMaxLength(40);
    nameBox->setToolTip(tr("Assets that this wallet controls or holds"));
    recordText = text("recordText", this);
    locksText = text("locksText", this);
    locksText->setVisible(false);
    QLabel* nameLabel = new QLabel(tr("Ass&et:"), this);
    nameLabel->setBuddy(nameBox);
    QHBoxLayout* nameLayout = new QHBoxLayout();
    nameLayout->addWidget(nameLabel);
    nameLayout->addWidget(nameBox, 1);
    addHeader(nameLayout);
    addHeader(recordText);
    addHeader(locksText);

    addTab(createMetadata(), tr("Me&tadata"), true);
    addTab(createBurn(), tr("&Burn"), true);
    addTab(createRemint(), tr("Rem&int"), true);
    addTab(createToll(), tr("To&ll"), true);
    addTab(createConsume(), tr("&Consume"), true);
    addTab(createRenew(), tr("E&xpiry"), true);
    tabs()->setObjectName("updateTabs");

    connect(nameBox, SIGNAL(currentIndexChanged(int)), this, SLOT(reload()));
    connect(nameBox->lineEdit(), SIGNAL(editingFinished()), this, SLOT(reload()));
    updateForms();
}

void AssetUpdatePage::addFooter(int tab, const QString& name, const QString& text, const QString& tip, QWidget* page, QLayout* layout)
{
    warningText[tab] = warning(name + "Warning", page);
    problemText[tab] = AssetWidgets::text(name + "Text", page);
    buttons[tab] = button(name + "Button", text, tip, page);
    connect(buttons[tab], SIGNAL(clicked()), this, SLOT(changeClicked()));
    QHBoxLayout* buttonLayout = new QHBoxLayout();
    buttonLayout->addWidget(buttons[tab]);
    buttonLayout->addStretch(1);
    QVBoxLayout* box = static_cast<QVBoxLayout*>(layout);
    box->addWidget(warningText[tab]);
    box->addWidget(problemText[tab]);
    box->addLayout(buttonLayout);
    box->addStretch(1);
}

QWidget* AssetUpdatePage::createMetadata()
{
    QWidget* page = new QWidget(this);
    metadataState = text("metadataState", page);
    metadataHash = line("metadataHash", tr("New IPFS hash or transaction ID; leave it empty to keep the one there is"), page);
    permanentHash = line("permanentHash", tr("IPFS hash or transaction ID that can never be changed; optional"), page);
    fixMetadata = new QCheckBox(tr("Give up changing the &metadata, for good"), page);
    fixMetadata->setObjectName("fixMetadata");
    fixRemint = new QCheckBox(tr("Give up &reminting, for good"), page);
    fixRemint->setObjectName("fixRemint");

    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("H&ash:"), metadataHash);
    addRow(form, tr("&Permanent hash:"), permanentHash);
    form->addRow(QString(), fixMetadata);
    form->addRow(QString(), fixRemint);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(metadataState);
    layout->addLayout(form);
    addFooter(TAB_METADATA, "metadata", tr("Review and cha&nge..."), tr("Show the fee and ask before anything is sent"), page, layout);

    connect(metadataHash, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(permanentHash, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(fixMetadata, SIGNAL(toggled(bool)), this, SLOT(updateForms()));
    connect(fixRemint, SIGNAL(toggled(bool)), this, SLOT(updateForms()));
    return page;
}

QWidget* AssetUpdatePage::createBurn()
{
    QWidget* page = new QWidget(this);
    burnState = text("burnState", page);
    burnAmount = line("burnAmount", tr("Units of this wallet that are destroyed"), page);
    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("Amo&unt:"), burnAmount);
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(burnState);
    layout->addLayout(form);
    addFooter(TAB_BURN, "burn", tr("Review and bur&n..."), tr("Show the fee and ask before anything is burned"), page, layout);
    connect(burnAmount, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    return page;
}

QWidget* AssetUpdatePage::createRemint()
{
    QWidget* page = new QWidget(this);
    remintState = text("remintState", page);
    remintAmount = line("remintAmount", tr("Burned units that are made again"), page);
    remintTo = line("remintTo", tr("Optional: a new address of this wallet is used"), page);
    remintLast = new QCheckBox(tr("This is the last time: give up &reminting, for good"), page);
    remintLast->setObjectName("remintLast");
    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("Amo&unt:"), remintAmount);
    addRow(form, tr("T&o:"), remintTo);
    form->addRow(QString(), remintLast);
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(remintState);
    layout->addLayout(form);
    addFooter(TAB_REMINT, "remint", tr("Review and remi&nt..."), tr("Show the fee and ask before anything is sent"), page, layout);
    connect(remintAmount, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(remintTo, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(remintLast, SIGNAL(toggled(bool)), this, SLOT(updateForms()));
    return page;
}

QWidget* AssetUpdatePage::createToll()
{
    QWidget* page = new QWidget(this);
    tollState = text("tollState", page);
    tollAmount = line("tollAmount", tr("New toll per unit, in coins; not more than now. Empty: unchanged"), page);
    tollAddress = line("tollAddress", tr("New toll address; empty: unchanged"), page);
    fixTollAmount = new QCheckBox(tr("Fix the toll &amount for good"), page);
    fixTollAmount->setObjectName("fixTollAmount");
    fixTollAddress = new QCheckBox(tr("Fix the toll a&ddress for good"), page);
    fixTollAddress->setObjectName("fixTollAddress");
    tollBps = line("tollBps", tr("New percentage in basis points (100 = 1%); not more than now. Empty: unchanged"), page);
    fixTollBps = new QCheckBox(tr("Fix the toll &percentage for good"), page);
    fixTollBps->setObjectName("fixTollBps");
    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("Toll per &unit:"), tollAmount);
    addRow(form, tr("Toll add&ress:"), tollAddress);
    addRow(form, tr("Percenta&ge (bps):"), tollBps);
    form->addRow(QString(), fixTollAmount);
    form->addRow(QString(), fixTollAddress);
    form->addRow(QString(), fixTollBps);
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(tollState);
    layout->addLayout(form);
    addFooter(TAB_TOLL, "toll", tr("Review and cha&nge..."), tr("Show the fee and ask before anything is sent"), page, layout);
    connect(tollAmount, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(tollAddress, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(fixTollAmount, SIGNAL(toggled(bool)), this, SLOT(updateForms()));
    connect(fixTollAddress, SIGNAL(toggled(bool)), this, SLOT(updateForms()));
    connect(tollBps, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(fixTollBps, SIGNAL(toggled(bool)), this, SLOT(updateForms()));
    return page;
}

QWidget* AssetUpdatePage::createConsume()
{
    QWidget* page = new QWidget(this);
    consumeState = text("consumeState", page);
    consumeAmount = line("consumeAmount", tr("Units of this wallet that are used up"), page);
    consumeMemo = line("consumeMemo", tr("Optional: an IPFS hash, CIDv1 or transaction ID kept with the consumption (a receipt)"), page);
    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("Amo&unt:"), consumeAmount);
    addRow(form, tr("&Memo:"), consumeMemo);
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(consumeState);
    layout->addLayout(form);
    addFooter(TAB_CONSUME, "consume", tr("Revie&w and consume..."), tr("Show the fee and ask before anything is consumed"), page, layout);
    consumeHistory = text("consumeHistory", page);
    consumeHistory->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->insertWidget(layout->count() - 1, consumeHistory); // above the stretch
    connect(consumeAmount, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(consumeMemo, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    return page;
}

QWidget* AssetUpdatePage::createRenew()
{
    QWidget* page = new QWidget(this);
    renewState = text("renewState", page);
    renewBlocks = line("renewBlocks", tr("Blocks to add to the expiry, 1 or more; about 1440 a day"), page);
    renewTo = line("renewTo", tr("Where the unique asset goes; leave it empty for a new address of this wallet"), page);
    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("Bloc&ks:"), renewBlocks);
    addRow(form, tr("Sen&d to:"), renewTo);
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(renewState);
    layout->addLayout(form);
    addFooter(TAB_RENEW, "renew", tr("Re&view and renew..."), tr("Show the fee and the burn and ask before anything is sent"), page, layout);
    connect(renewBlocks, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    connect(renewTo, SIGNAL(textChanged(QString)), this, SLOT(updateForms()));
    return page;
}

int AssetUpdatePage::tabOf(AssetChange::Operation operation)
{
    switch (operation) {
    case AssetChange::Burn: return TAB_BURN;
    case AssetChange::Remint: return TAB_REMINT;
    case AssetChange::Toll: return TAB_TOLL;
    case AssetChange::Consume: return TAB_CONSUME;
    case AssetChange::Renew: return TAB_RENEW;
    default: return TAB_METADATA;
    }
}

QString AssetUpdatePage::tollText(const AssetRecord& record, const QString& amount)
{
    if (!record.fTollData)
        return tr("No toll: transfers pay nothing to the issuer, and no toll can be added");
    if (record.tollAmount == 0)
        return tr("No toll any more: it was lowered to 0, for good");
    QString text = tr("Every transfer pays %1 per unit to %2").arg(amount, record.tollAddress);
    text += ". " + (record.fTollAmountMutable ? tr("The amount can still be lowered, never raised") : tr("The amount is fixed"));
    text += ". " + (record.fTollAddressMutable ? tr("The address can still change") : tr("The address is fixed"));
    if (record.tollBps > 0) {
        // PT-6: the larger of the two
        text += ". " + tr("Or %1% of what the seller receives in the same transaction, if that is more").arg(QString::number(record.tollBps / 100.0, 'f', 2));
        text += ". " + (record.fTollBpsMutable ? tr("The percentage can still be lowered, never raised") : tr("The percentage is fixed"));
    }
    return text;
}

QString AssetUpdatePage::consumeText(const AssetRecord& record, const QString& consumed)
{
    if (!record.fConsumable)
        return record.consumedTotal > 0 ? tr("Not consumable any more; %1 was consumed").arg(consumed) : QString();
    return tr("Consumable: holders can use units up for good. Consumed so far: %1").arg(consumed);
}

QString AssetUpdatePage::expiryText(const AssetRecord& record)
{
    if (record.expiryHeight <= 0)
        return QString();
    if (record.fExpired)
        return tr("Expired at block %1: it can only be burned or consumed, and gives no authority").arg(record.expiryHeight);
    return tr("Expires at block %1").arg(record.expiryHeight);
}

void AssetUpdatePage::setBackend(AssetUpdateBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        connect(backend, &AssetUpdateBackend::statusChanged, this, &AssetUpdatePage::updateStatus);
        connect(backend, &AssetUpdateBackend::changed, this, &AssetUpdatePage::reload);
        connect(backend, &AssetUpdateBackend::prepared, this, &AssetUpdatePage::prepared);
        connect(backend, &AssetUpdateBackend::sent, this, &AssetUpdatePage::sent);
    }
    updateStatus();
}

void AssetUpdatePage::showTab(int index)
{
    tabs()->setCurrentIndex(index);
}

void AssetUpdatePage::showAsset(const QString& name)
{
    nameBox->setEditText(name);
    reload();
}

void AssetUpdatePage::showEvent(QShowEvent* event)
{
    AssetPage::showEvent(event);
    updateStatus();
}

void AssetUpdatePage::updateStatus()
{
    if (!backend)
        return;
    setFeatureStatus(backend->status());
    reload();
}

QString AssetUpdatePage::amountText(qint64 amount) const
{
    return AssetAmount::format(amount, record.units, true);
}

QString AssetUpdatePage::metadataText(const AssetRecord& record)
{
    if (record.fMetadataMutable)
        return tr("The owner can change it");
    if (record.isOldFixed() && !record.fUnique)
        return tr("It is final: the asset was issued as fixed, or fixed later, and stays that way");
    return tr("It is final");
}

QString AssetUpdatePage::remintText(const AssetRecord& record)
{
    if (!record.fBurnable)
        return tr("Not possible for this kind of asset");
    if (record.fRemintable)
        return tr("The owner can mint burned units again, up to what is burned");
    return tr("No: what is burned stays burned");
}

void AssetUpdatePage::reload()
{
    // A page that isn't seen reads everything again when it is shown
    if (!backend || !isVisible())
        return;
    const bool fUsable = featureStatus().usable();
    QList<QPair<QString, QString> > items;
    for (const QString& name : fUsable ? backend->assets() : QStringList())
        items << qMakePair(name, name);
    setItems(nameBox, items);

    const QString name = nameBox->currentText().trimmed();
    if (name != record.name) {
        for (QLineEdit* field : {metadataHash, permanentHash, burnAmount, remintAmount, remintTo, tollAmount, tollAddress, tollBps, consumeAmount, consumeMemo, renewBlocks, renewTo})
            field->clear();
        for (QCheckBox* box : {fixMetadata, fixRemint, remintLast, fixTollAmount, fixTollAddress, fixTollBps})
            box->setChecked(false);
        for (QLabel* label : problemText)
            label->setProperty("result", QVariant());
    }
    AssetRecord read;
    recordError.clear();
    if (fUsable && !name.isEmpty())
        backend->record(name, read, recordError);
    record = read;
    record.name = name;
    recordLocks.clear();
    recordConsumptions.clear();
    consumptionsError.clear();
    if (record.fKnown) {
        recordLocks = backend->locks(name);
        std::stable_sort(recordLocks.begin(), recordLocks.end(), [](const AssetLock& a, const AssetLock& b) { return a.notBefore < b.notBefore; });
        if ((record.fConsumable || record.consumedTotal > 0) && !backend->consumptions(name, recordConsumptions, consumptionsError))
            recordConsumptions.clear();
    }
    updateForms();
}

AssetChange AssetUpdatePage::formChange(int tab, QString& problem, QStringList& warnings) const
{
    AssetChange change;
    problem.clear();
    warnings.clear();
    change.name = record.name;
    change.operation = tab == TAB_BURN ? AssetChange::Burn : tab == TAB_REMINT ? AssetChange::Remint : tab == TAB_TOLL ? AssetChange::Toll :
                       tab == TAB_CONSUME ? AssetChange::Consume : tab == TAB_RENEW ? AssetChange::Renew : AssetChange::Metadata;
    if (!backend || !featureStatus().usable()) {
        problem = backend ? featureStatus().text : tr("Loading...");
        return change;
    }
    if (!record.fKnown) {
        problem = recordError.isEmpty() ? tr("Choose an asset.") : recordError;
        return change;
    }

    if (tab != TAB_BURN && tab != TAB_CONSUME && tab != TAB_RENEW && !record.fOwner) {
        problem = record.ownerToken.isEmpty() ? tr("An asset of this kind can't be changed.") :
                  !record.ownerVault.isEmpty() ? tr("%1 is in the token-controlled address %2. Take it out of the token-controlled address first, or use walletassetauthop in the console.").arg(record.ownerToken, record.ownerVault) :
                                                 tr("Only the holder of %1 can do this, and it is not in this wallet.").arg(record.ownerToken);
        return change;
    }

    auto parse = [this, &problem](QLineEdit* field, qint64& amount) {
        if (field->text().trimmed().isEmpty())
            problem = tr("Enter the amount.");
        else if (!AssetAmount::parse(field->text(), record.units, amount) || amount <= 0)
            problem = tr("This is not an amount. It can have up to %1 decimals.").arg(record.units);
        return problem.isEmpty();
    };

    switch (change.operation) {
    case AssetChange::Metadata:
        change.hash = metadataHash->text().trimmed();
        change.permanentHash = permanentHash->text().trimmed();
        change.fFixMetadata = fixMetadata->isChecked();
        change.fFixRemint = fixRemint->isChecked();
        for (const QString& hash : {change.hash, change.permanentHash}) {
            if (!hash.isEmpty() && !backend->checkHash(hash)) {
                problem = tr("This is not an IPFS hash or transaction ID: %1").arg(hash);
                return change;
            }
        }
        if (change.hash.isEmpty() && change.permanentHash.isEmpty() && !change.fFixMetadata && !change.fFixRemint) {
            problem = tr("Enter what is to change.");
            return change;
        }
        if (!change.permanentHash.isEmpty())
            warnings << tr("The permanent hash can never be changed or removed, by nobody.");
        if (change.fFixMetadata)
            warnings << tr("The metadata can never be changed again. This right can't be had back.");
        if (change.fFixRemint)
            warnings << tr("Burned units can never be minted again. This right can't be had back.");
        break;
    case AssetChange::Burn:
        if (!record.fBurnable) {
            problem = tr("Only main assets, sub-assets and restricted assets are burned like this.");
            return change;
        }
        if (!parse(burnAmount, change.amount))
            return change;
        if (change.amount > record.balance) {
            problem = tr("The wallet has %1.").arg(amountText(record.balance));
            return change;
        }
        warnings << (record.fRemintable ? tr("Burned units are gone from this wallet. Only the owner of the asset can mint as many again, for whoever they choose.")
                                        : tr("Burned units are gone for good: nobody can mint them again."));
        break;
    case AssetChange::Remint:
        if (!parse(remintAmount, change.amount))
            return change;
        if (change.amount > record.currentlyBurned) {
            problem = tr("Not more can be reminted than is burned now: %1.").arg(amountText(record.currentlyBurned));
            return change;
        }
        change.to = remintTo->text().trimmed();
        change.fFixRemint = remintLast->isChecked();
        if (!change.to.isEmpty() && !backend->isValidAddress(change.to)) {
            problem = tr("This is not an address.");
            return change;
        }
        if (change.fFixRemint)
            warnings << tr("Burned units can never be minted again after this. This right can't be had back.");
        break;
    case AssetChange::Toll:
        if (!backend->tollsActive()) {
            problem = tr("Tolls are not active yet.");
            return change;
        }
        if (!record.hasToll()) {
            problem = tollText(record, QString()) + ".";
            return change;
        }
        if (!tollAmount->text().trimmed().isEmpty()) {
            if (!AssetAmount::parse(tollAmount->text(), 8, change.tollAmount) || change.tollAmount < 0) {
                problem = tr("This is not an amount of coins.");
                return change;
            }
            if (change.tollAmount > record.tollAmount) {
                problem = tr("A toll can only be lowered: it is %1 now.").arg(backend->formatCoins(record.tollAmount));
                return change;
            }
        }
        if (!tollBps->text().trimmed().isEmpty()) {
            bool fNumber = false;
            change.tollBps = tollBps->text().trimmed().toInt(&fNumber);
            if (!fNumber || change.tollBps < 0) {
                problem = tr("The percentage is a whole number of basis points: 100 is 1%.");
                return change;
            }
            if (change.tollBps > record.tollBps) {
                problem = tr("A percentage can only be lowered: it is %1 basis points now.").arg(record.tollBps);
                return change;
            }
        }
        change.tollAddress = tollAddress->text().trimmed();
        change.fFixTollAmount = fixTollAmount->isChecked();
        change.fFixTollAddress = fixTollAddress->isChecked();
        change.fFixTollBps = fixTollBps->isChecked();
        if (!change.tollAddress.isEmpty() && !backend->isValidAddress(change.tollAddress)) {
            problem = tr("This is not an address.");
            return change;
        }
        if (change.tollAmount < 0 && change.tollAddress.isEmpty() && !change.fFixTollAmount && !change.fFixTollAddress && change.tollBps < 0 && !change.fFixTollBps) {
            problem = tr("Enter what is to change.");
            return change;
        }
        if (change.tollAmount == 0)
            warnings << tr("A toll of 0 is no toll, for good: it can never be set again.");
        else if (change.tollAmount > 0)
            warnings << tr("The toll can never be raised again above the new amount.");
        if (change.fFixTollAmount)
            warnings << tr("The toll amount can never be changed again. This right can't be had back.");
        if (change.fFixTollAddress)
            warnings << tr("The toll address can never be changed again. This right can't be had back.");
        if (change.tollBps == 0 && record.tollBps > 0)
            warnings << tr("Without a percentage the toll is fixed for good: no percentage can be set again.");
        if (change.fFixTollBps)
            warnings << tr("The toll percentage can never be changed again. This right can't be had back.");
        break;
    case AssetChange::Consume:
        if (!backend->assetsV3Active()) {
            problem = tr("Consumable assets are not active yet.");
            return change;
        }
        if (!record.fConsumable) {
            problem = tr("This asset can't be consumed: only assets issued as consumable can.");
            return change;
        }
        if (!parse(consumeAmount, change.amount))
            return change;
        if (change.amount > record.balance - record.locked) {
            problem = record.locked > 0 ? tr("The wallet has %1 that can be spent now (%2 more is locked).").arg(amountText(record.balance - record.locked), amountText(record.locked))
                                        : tr("The wallet has %1.").arg(amountText(record.balance));
            return change;
        }
        change.memo = consumeMemo->text().trimmed();
        if (!change.memo.isEmpty() && !backend->checkHash(change.memo)) {
            problem = tr("The memo must be an IPFS hash (CIDv0 or CIDv1) or a transaction ID.");
            return change;
        }
        warnings << tr("Consumed units are gone for good: nobody can mint them again. Everyone can see the consumption.");
        break;
    case AssetChange::Renew: {
        if (!backend->assetsV3Active()) {
            problem = tr("Expiring unique assets are not active yet.");
            return change;
        }
        if (!record.fUnique || record.expiryHeight <= 0) {
            problem = tr("Only unique assets that expire can be renewed.");
            return change;
        }
        if (!record.fRenewable) {
            problem = tr("The grace period after the expiry is over: it can't be renewed.");
            return change;
        }
        if (record.balance <= 0) {
            problem = tr("The unique asset is not in this wallet.");
            return change;
        }
        bool fNumber = false;
        const qint64 blocks = renewBlocks->text().trimmed().toLongLong(&fNumber);
        if (!fNumber || blocks < 1 || blocks > 0x7fffffff) {
            problem = tr("Enter the number of blocks: 1 or more.");
            return change;
        }
        change.renewBlocks = (int)blocks;
        change.to = renewTo->text().trimmed();
        if (!change.to.isEmpty() && !backend->isValidAddress(change.to)) {
            problem = tr("This is not an address.");
            return change;
        }
        warnings << tr("Renewing for %1 blocks burns %2. The burn can't be had back.").arg(change.renewBlocks).arg(backend->formatCoins(backend->renewCost(change.renewBlocks)));
        break;
    }
    }
    AssetRecord after;
    if (!backend->check(change, after, problem) && problem.isEmpty())
        problem = tr("This is not possible.");
    return change;
}

void AssetUpdatePage::updateForms()
{
    const bool fKnown = record.fKnown;
    QStringList lines;
    if (fKnown) {
        if (record.fUnique)
            lines << tr("Unique asset");
        else if (record.currentlyBurned > 0)
            lines << tr("Issued: %1. Burned now: %2. In circulation: %3.").arg(amountText(record.total), amountText(record.currentlyBurned), amountText(record.circulating()));
        else
            lines << tr("Issued: %1. In circulation: %2.").arg(amountText(record.total), amountText(record.circulating()));
        lines << tr("In this wallet: %1").arg(amountText(record.balance));
        if (record.locked > 0)
            lines << tr("(%1 of it locked until a later block)").arg(amountText(record.locked));
        const QString expiry = expiryText(record);
        if (!expiry.isEmpty())
            lines << expiry + ".";
    } else {
        lines << (!recordError.isEmpty() ? recordError : tr("Choose an asset of this wallet."));
    }
    recordText->setText(lines.join(" "));
    QStringList lockLines;
    for (const AssetLock& lock : fKnown ? recordLocks : QList<AssetLock>())
        lockLines << tr("Locked: %1 at %2, can be spent from block %3 (in %4)").arg(amountText(lock.amount), lock.address).arg(lock.notBefore)
                         .arg(lock.blocksLeft == 1 ? tr("1 block") : tr("%1 blocks").arg(lock.blocksLeft));
    locksText->setText(lockLines.join("\n"));
    locksText->setVisible(!lockLines.isEmpty());

    // Metadata
    lines.clear();
    if (fKnown) {
        lines << tr("Hash: %1. %2.").arg(record.hash.isEmpty() ? tr("none") : record.hash, metadataText(record));
        lines << tr("Permanent hash: %1.").arg(record.permanentHash.isEmpty() ? tr("none") : record.permanentHash);
        if (record.isOldFixed()) {
            if (!record.permanentHash.isEmpty())
                lines << tr("Nothing about this asset can be changed.");
            else if (!record.hash.isEmpty())
                lines << tr("All that can still be done is to write the hash it has now down as permanent. That changes nothing about what it is.");
            else
                lines << tr("It was issued as fixed without a hash, so nothing can be added.");
        }
        lines << tr("A change burns %1.").arg(backend ? backend->formatCoins(backend->cost(AssetChange::Metadata)) : QString());
    }
    metadataState->setText(lines.join("\n"));
    const bool fOldFixed = record.isOldFixed();
    metadataHash->setEnabled(fKnown && record.fOwner && record.fMetadataMutable);
    permanentHash->setEnabled(fKnown && record.fOwner && record.permanentHash.isEmpty() && !(fOldFixed && record.hash.isEmpty()));
    permanentHash->setPlaceholderText(fOldFixed && !record.hash.isEmpty() ? tr("Only the hash that the asset has now: %1").arg(record.hash) : tr("IPFS hash or transaction ID that can never be changed; optional"));
    // A right that isn't there can't be given up
    fixMetadata->setVisible(fKnown && record.fMetadataMutable);
    fixMetadata->setEnabled(record.fOwner);
    fixRemint->setVisible(fKnown && record.fRemintable);
    fixRemint->setEnabled(record.fOwner);

    // Burn
    lines.clear();
    if (fKnown && record.fBurnable) {
        lines << tr("Burned in all: %1. Minted again: %2. Burned now: %3.").arg(amountText(record.burnedTotal), amountText(record.remintedTotal()), amountText(record.currentlyBurned));
        lines << tr("Reminting: %1.").arg(remintText(record));
        lines << tr("Units are burned by sending them to %1, where nobody can take them. The chain counts them from now on; what was sent there before isn't counted. Burning costs only the fee.").arg(backend ? backend->burnAddress() : QString());
    } else if (fKnown) {
        lines << tr("Only main assets, sub-assets and restricted assets are burned like this.");
    }
    burnState->setText(lines.join("\n"));
    burnAmount->setEnabled(fKnown && record.fBurnable && record.balance > 0);

    // Remint
    lines.clear();
    if (fKnown) {
        lines << tr("Reminting: %1.").arg(remintText(record));
        if (record.fBurnable)
            lines << tr("At most %1 can be reminted now: what is burned and not minted again. It doesn't raise what was issued.").arg(amountText(record.fRemintable ? record.currentlyBurned : 0));
        lines << tr("Reminting burns %1.").arg(backend ? backend->formatCoins(backend->cost(AssetChange::Remint)) : QString());
    }
    remintState->setText(lines.join("\n"));
    const bool fRemint = fKnown && record.fOwner && record.fRemintable && record.currentlyBurned > 0;
    for (QWidget* widget : {(QWidget*)remintAmount, (QWidget*)remintTo, (QWidget*)remintLast})
        widget->setEnabled(fRemint);

    // Toll
    lines.clear();
    if (fKnown) {
        lines << tollText(record, backend ? backend->formatCoins(record.tollAmount) : QString()) + ".";
        if (record.hasToll())
            lines << tr("A change burns %1.").arg(backend ? backend->formatCoins(backend->cost(AssetChange::Toll)) : QString());
    }
    tollState->setText(lines.join("\n"));
    const bool fTollsActive = backend && backend->tollsActive();
    const bool fToll = fKnown && record.fOwner && record.hasToll() && fTollsActive;
    tollAmount->setEnabled(fToll && record.fTollAmountMutable);
    tollAddress->setEnabled(fToll && record.fTollAddressMutable);
    tollBps->setEnabled(fToll && record.tollBps > 0 && record.fTollBpsMutable && backend->assetsV3Active());
    tollBps->setVisible(fKnown && record.tollBps > 0);
    fixTollBps->setVisible(fKnown && record.hasToll() && record.tollBps > 0 && record.fTollBpsMutable);
    fixTollBps->setEnabled(fToll && backend->assetsV3Active());
    fixTollAmount->setVisible(fKnown && record.hasToll() && record.fTollAmountMutable);
    fixTollAmount->setEnabled(fToll);
    fixTollAddress->setVisible(fKnown && record.hasToll() && record.fTollAddressMutable);
    fixTollAddress->setEnabled(fToll);
    tabs()->setTabEnabled(TAB_TOLL, fTollsActive); // hidden until the rules are active

    // Consume
    lines.clear();
    const bool fV3 = backend && backend->assetsV3Active();
    if (fKnown) {
        const QString consumed = consumeText(record, amountText(record.consumedTotal));
        lines << (consumed.isEmpty() ? tr("This asset can't be consumed: only assets issued as consumable can.") : consumed + ".");
        if (record.fConsumable)
            lines << tr("Units are consumed by sending them to %1. Unlike a burn, a consumption is counted in the asset for everyone, can carry a memo, and is never minted again. It costs only the fee.").arg(backend ? backend->consumeAddress() : QString());
    }
    consumeState->setText(lines.join("\n"));
    QStringList history;
    if (fKnown && (record.fConsumable || record.consumedTotal > 0)) {
        static const int SHOWN = 10;
        const int n = recordConsumptions.size();
        if (!consumptionsError.isEmpty())
            history << tr("The consumptions can't be listed: %1").arg(consumptionsError);
        else if (n == 0)
            history << tr("Nothing was consumed yet.");
        else
            history << (n == 1 ? tr("1 consumption:") : tr("%1 consumptions, the newest first:").arg(n));
        for (int i = n - 1; i >= 0 && i >= n - SHOWN; i--) {
            const AssetConsumption& entry = recordConsumptions[i];
            QString line = tr("At block %1: %2").arg(entry.height).arg(amountText(entry.amount));
            if (!entry.memo.isEmpty())
                line += ", " + tr("memo %1").arg(entry.memo);
            history << line;
        }
        if (n > SHOWN)
            history << tr("and %1 before them").arg(n - SHOWN);
    }
    consumeHistory->setText(history.join("\n"));
    const bool fConsume = fKnown && record.fConsumable && record.balance > 0 && fV3;
    consumeAmount->setEnabled(fConsume);
    consumeMemo->setEnabled(fConsume);
    tabs()->setTabEnabled(TAB_CONSUME, fV3); // hidden until the rules are active

    // Renew
    lines.clear();
    if (fKnown) {
        if (!record.fUnique || record.expiryHeight <= 0) {
            lines << tr("Only unique assets that expire can be renewed.");
        } else {
            lines << expiryText(record) + ".";
            lines << (record.fRenewable ? tr("It can be renewed until block %1, the end of the grace period after the expiry. From then on anyone may issue the name again.").arg(record.graceEndHeight)
                                       : tr("The grace period after the expiry ended at block %1: it can't be renewed any more, and anyone may issue the name again.").arg(record.graceEndHeight));
            lines << tr("A renewal sends the unique asset on, to this wallet or to another address, and moves its expiry to the later of the expiry and the next block, plus the blocks given. It burns what issuing it for that long costs.");
        }
    }
    renewState->setText(lines.join("\n"));
    const bool fRenew = fKnown && record.fUnique && record.expiryHeight > 0 && record.fRenewable && record.balance > 0 && fV3;
    renewBlocks->setEnabled(fRenew);
    renewTo->setEnabled(fRenew);
    tabs()->setTabEnabled(TAB_RENEW, fV3); // hidden until the rules are active

    for (int tab : {TAB_METADATA, TAB_BURN, TAB_REMINT, TAB_TOLL, TAB_CONSUME, TAB_RENEW}) {
        QString problem;
        QStringList warnings;
        formChange(tab, problem, warnings);
        if (tab == TAB_REMINT && fKnown && record.fOwner && !fRemint)
            problem = record.fRemintable ? tr("Nothing is burned.") : tr("This asset can't be reminted.");
        const bool fWorking = backend && backend->isWorking();
        setWarning(warningText[tab], warnings.join("\n"));
        if (problem.isEmpty())
            problemText[tab]->setProperty("result", QVariant());
        const QString result = problemText[tab]->property("result").toString();
        problemText[tab]->setText(!result.isEmpty() ? result : !problem.isEmpty() ? (fKnown ? problem : QString()) : fWorking ? tr("Working...") :
                                  backend->isWalletLocked() ? tr("The wallet is locked. You are asked for the passphrase when you go on.") : QString());
        buttons[tab]->setEnabled(problem.isEmpty() && !fWorking);
    }
}

void AssetUpdatePage::changeClicked()
{
    int tab = TAB_METADATA;
    for (int i : {TAB_METADATA, TAB_BURN, TAB_REMINT, TAB_TOLL, TAB_CONSUME, TAB_RENEW}) {
        if (sender() == buttons[i])
            tab = i;
    }
    QString problem;
    QStringList warnings;
    const AssetChange change = formChange(tab, problem, warnings);
    if (!backend || !problem.isEmpty() || !buttons[tab]->isEnabled())
        return;
    unlocked = backend->unlockWallet();
    if (!unlocked)
        return; // the user didn't want to
    if (!backend->startPrepare(change))
        unlocked.reset();
    updateForms();
}

void AssetUpdatePage::prepared(const AssetChange& change, qint64 fee, const QString& error)
{
    const int tab = tabOf(change.operation);
    QString problem;
    QStringList warnings;
    AssetRecord after;
    if (!error.isEmpty() || !(formChange(tab, problem, warnings) == change) || !problem.isEmpty() || !backend->check(change, after, problem)) {
        unlocked.reset();
        updateForms();
        if (!error.isEmpty())
            QMessageBox::critical(this, tabs()->tabText(tab).remove('&'), tr("The transaction couldn't be created: %1").arg(error), QMessageBox::Ok);
        return;
    }

    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Asset:"), change.name);
    QString title, name;
    switch (change.operation) {
    case AssetChange::Metadata:
        title = tr("Change this asset?");
        name = "confirmMetadata";
        if (!change.hash.isEmpty())
            rows << qMakePair(tr("Hash:"), after.hash);
        if (!change.permanentHash.isEmpty())
            rows << qMakePair(tr("Permanent hash:"), after.permanentHash);
        rows << qMakePair(tr("Metadata afterwards:"), metadataText(after));
        if (after.fBurnable)
            rows << qMakePair(tr("Reminting afterwards:"), remintText(after));
        break;
    case AssetChange::Burn:
        title = tr("Burn these units?");
        name = "confirmBurn";
        rows << qMakePair(tr("Burn:"), amountText(change.amount));
        rows << qMakePair(tr("In circulation afterwards:"), amountText(after.circulating()));
        rows << qMakePair(tr("In this wallet afterwards:"), amountText(after.balance));
        break;
    case AssetChange::Remint:
        title = tr("Mint these units again?");
        name = "confirmRemint";
        rows << qMakePair(tr("Remint:"), amountText(change.amount));
        rows << qMakePair(tr("To:"), change.to.isEmpty() ? tr("a new address of this wallet") : change.to);
        rows << qMakePair(tr("Still burned afterwards:"), amountText(after.currentlyBurned));
        rows << qMakePair(tr("Reminting afterwards:"), remintText(after));
        break;
    case AssetChange::Toll:
        title = tr("Change the toll of this asset?");
        name = "confirmToll";
        rows << qMakePair(tr("Toll now:"), tollText(record, backend->formatCoins(record.tollAmount)));
        rows << qMakePair(tr("Toll afterwards:"), tollText(after, backend->formatCoins(after.tollAmount)));
        break;
    case AssetChange::Consume:
        title = tr("Consume these units?");
        name = "confirmConsume";
        rows << qMakePair(tr("Consume:"), amountText(change.amount));
        if (!change.memo.isEmpty())
            rows << qMakePair(tr("Memo:"), change.memo);
        rows << qMakePair(tr("Consumed in all afterwards:"), amountText(after.consumedTotal));
        rows << qMakePair(tr("In circulation afterwards:"), amountText(after.circulating()));
        rows << qMakePair(tr("In this wallet afterwards:"), amountText(after.balance));
        break;
    case AssetChange::Renew:
        title = tr("Renew this unique asset?");
        name = "confirmRenew";
        rows << qMakePair(tr("Renew for:"), tr("%1 blocks").arg(change.renewBlocks));
        rows << qMakePair(tr("Expires afterwards at block:"), QString::number(after.expiryHeight));
        rows << qMakePair(tr("To:"), change.to.isEmpty() ? tr("a new address of this wallet") : change.to);
        break;
    }
    const qint64 cost = change.operation == AssetChange::Renew ? backend->renewCost(change.renewBlocks) : backend->cost(change.operation);
    if (cost > 0)
        rows << qMakePair(tr("Cost, burned:"), backend->formatCoins(cost));
    rows << qMakePair(tr("Fee:"), backend->formatCoins(fee));
    if (change.operation != AssetChange::Burn)
        warnings << tr("It is in the chain for good, for everyone to see.");

    SendConfirmationDialog confirmation(tr("This can't be taken back"), question(title, rows, warnings), confirmDelay, this);
    confirmation.setObjectName(name);
    confirmation.exec();
    if (confirmation.result() != QMessageBox::Yes || !backend->startSend())
        unlocked.reset();
    updateForms();
}

void AssetUpdatePage::sent(const AssetChange& change, const QString& txid, const QString& error)
{
    unlocked.reset();
    const int tab = tabOf(change.operation);
    if (!error.isEmpty()) {
        updateForms();
        QMessageBox::critical(this, tabs()->tabText(tab).remove('&'), tr("The transaction couldn't be sent: %1").arg(error), QMessageBox::Ok);
        return;
    }
    for (QLineEdit* field : {metadataHash, permanentHash, burnAmount, remintAmount, remintTo, tollAmount, tollAddress, tollBps, consumeAmount, consumeMemo, renewBlocks, renewTo})
        field->clear();
    for (QCheckBox* box : {fixMetadata, fixRemint, remintLast, fixTollAmount, fixTollAddress, fixTollBps})
        box->setChecked(false);
    problemText[tab]->setProperty("result", tr("Sent: %1. It counts when it is in a block.").arg(txid));
    reload();
}

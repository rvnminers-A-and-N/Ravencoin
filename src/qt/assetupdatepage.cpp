// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "assetupdatepage.h"

#include "assetamount.h"
#include "assetwidgets.h"
#include "guiutil.h"
#include "sendcoinsdialog.h"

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
    AssetPage(_platformStyle, tr("Metadata, burning and reminting"), tr("Changes to an asset that the chain keeps for good. Nothing is fetched from IPFS."), parent),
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
    QLabel* nameLabel = new QLabel(tr("Ass&et:"), this);
    nameLabel->setBuddy(nameBox);
    QHBoxLayout* nameLayout = new QHBoxLayout();
    nameLayout->addWidget(nameLabel);
    nameLayout->addWidget(nameBox, 1);
    addHeader(nameLayout);
    addHeader(recordText);

    addTab(createMetadata(), tr("Me&tadata"), true);
    addTab(createBurn(), tr("&Burn"), true);
    addTab(createRemint(), tr("Rem&int"), true);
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
        for (QLineEdit* field : {metadataHash, permanentHash, burnAmount, remintAmount, remintTo})
            field->clear();
        for (QCheckBox* box : {fixMetadata, fixRemint, remintLast})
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
    updateForms();
}

AssetChange AssetUpdatePage::formChange(int tab, QString& problem, QStringList& warnings) const
{
    AssetChange change;
    problem.clear();
    warnings.clear();
    change.name = record.name;
    change.operation = tab == TAB_BURN ? AssetChange::Burn : tab == TAB_REMINT ? AssetChange::Remint : AssetChange::Metadata;
    if (!backend || !featureStatus().usable()) {
        problem = backend ? featureStatus().text : tr("Loading...");
        return change;
    }
    if (!record.fKnown) {
        problem = recordError.isEmpty() ? tr("Choose an asset.") : recordError;
        return change;
    }

    if (tab != TAB_BURN && !record.fOwner) {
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
    } else {
        lines << (!recordError.isEmpty() ? recordError : tr("Choose an asset of this wallet."));
    }
    recordText->setText(lines.join(" "));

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

    for (int tab : {TAB_METADATA, TAB_BURN, TAB_REMINT}) {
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
    for (int i : {TAB_METADATA, TAB_BURN, TAB_REMINT}) {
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
    const int tab = change.operation == AssetChange::Burn ? TAB_BURN : change.operation == AssetChange::Remint ? TAB_REMINT : TAB_METADATA;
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
    }
    const qint64 cost = backend->cost(change.operation);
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
    const int tab = change.operation == AssetChange::Burn ? TAB_BURN : change.operation == AssetChange::Remint ? TAB_REMINT : TAB_METADATA;
    if (!error.isEmpty()) {
        updateForms();
        QMessageBox::critical(this, tabs()->tabText(tab).remove('&'), tr("The transaction couldn't be sent: %1").arg(error), QMessageBox::Ok);
        return;
    }
    for (QLineEdit* field : {metadataHash, permanentHash, burnAmount, remintAmount, remintTo})
        field->clear();
    for (QCheckBox* box : {fixMetadata, fixRemint, remintLast})
        box->setChecked(false);
    problemText[tab]->setProperty("result", tr("Sent: %1. It counts when it is in a block.").arg(txid));
    reload();
}

// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "namespage.h"

#include "assetlistmodel.h"
#include "assetwidgets.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "namewidgets.h"
#include "sendcoinsdialog.h"

#include "assets/names.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace AssetWidgets;

enum Column {
    COLUMN_NAME,
    COLUMN_ADDRESS,
    COLUMN_SOURCE,
    COLUMN_RECORD,
    COLUMN_CONFIRMATIONS
};

NamesPage::NamesPage(const PlatformStyle* _platformStyle, QWidget* parent) :
    AssetPage(_platformStyle, tr("Names"),
        tr("A name such as ALICE%1 points to the address that holds its owner token ALICE%1!, or to an address that its holder put in a record. "
           "Names are ordinary assets: they need no fork and don't expire, and whoever holds the owner token decides where the name points.").arg(QString::fromStdString(names::NameSuffix())), parent),
    confirmDelay(SEND_CONFIRM_DELAY)
{
    setObjectName("namesPage");
    addTab(createMine(), tr("My names"), true);
    addTab(createLookup(), tr("Look up"), true);
    addTab(createRegister(), tr("Register"), true);
}

QWidget* NamesPage::createMine()
{
    QWidget* page = new QWidget(this);
    QVBoxLayout* layout = new QVBoxLayout(page);

    model = new AssetListModel({tr("Name"), tr("Points to"), tr("From"), tr("Record"), tr("Confirmations")}, {COLUMN_CONFIRMATIONS}, this);
    proxy = new AssetListProxy(this);
    proxy->setSourceModel(model);
    view = table("namesTable", tr("Names of this wallet"), proxy, page);
    view->setEmptyText(tr("This wallet holds no owner token of a name. Register one, or ask the holder of a name to send you its owner token."));
    layout->addWidget(view, 2);

    details = text("namesDetails", page);
    details->setTextFormat(Qt::RichText);
    layout->addWidget(details);
    detailsWarning = warning("namesDetailsWarning", page);
    detailsWarning->setTextFormat(Qt::RichText); // the warnings are escaped HTML with the differing letters marked
    layout->addWidget(detailsWarning);

    QHBoxLayout* buttons = new QHBoxLayout();
    buttonCopy = button("namesCopy", tr("&Copy address"), tr("Copy the address the name points to"), page);
    buttonDetails = button("namesAssetDetails", tr("Asset &details"), tr("Show the name as an asset"), page);
    buttons->addWidget(buttonCopy);
    buttons->addWidget(buttonDetails);
    buttonRequest = button("namesPaymentRequest", tr("Payment re&quest"), tr("A payment link and QR code with the name instead of an address: whoever pays sees where it points and confirms it"), page);
    buttons->addWidget(buttonRequest);
    buttons->addStretch();
    layout->addLayout(buttons);

    // Record
    recordBox = new QGroupBox(tr("Record"), page);
    recordBox->setObjectName("namesRecordBox");
    QFormLayout* form = new QFormLayout(recordBox);
    QLabel* recordHelp = text("namesRecordHelp", recordBox);
    recordHelp->setText(tr("A record sends the owner token to the address that holds it, with the entries below in the same transaction. It costs only the fee. "
                           "It stops counting when the owner token moves to another address, so after a sale the name points to the buyer."));
    form->addRow(recordHelp);
    QHBoxLayout* addressRow = new QHBoxLayout();
    recordAddress = line("namesRecordAddress", tr("Empty: the name points to the holder"), recordBox);
    recordAddress->setAccessibleName(tr("Points to"));
    buttonNewAddress = button("namesRecordNewAddress", tr("&New address"), tr("Use a new receiving address of this wallet"), recordBox);
    addressRow->addWidget(recordAddress, 1);
    addressRow->addWidget(buttonNewAddress);
    QWidget* addressWidget = new QWidget(recordBox);
    addressWidget->setLayout(addressRow);
    addressRow->setContentsMargins(0, 0, 0, 0);
    addRow(form, tr("Points to:"), addressWidget);
    for (int i = 0; i < OTHER_CHAINS; i++) {
        QHBoxLayout* row = new QHBoxLayout();
        row->setContentsMargins(0, 0, 0, 0);
        recordChain[i] = line(QString("namesRecordChain%1").arg(i), i == 0 ? "BTC" : (i == 1 ? "SIS" : tr("chain")), recordBox);
        recordChain[i]->setMaxLength(10);
        recordChain[i]->setMaximumWidth(recordChain[i]->fontMetrics().averageCharWidth() * 14 + 16);
        recordChain[i]->setAccessibleName(tr("Chain %1").arg(i + 1));
        recordOther[i] = line(QString("namesRecordOther%1").arg(i), tr("Address on that chain"), recordBox);
        recordOther[i]->setAccessibleName(tr("Address on chain %1").arg(i + 1));
        row->addWidget(recordChain[i]);
        row->addWidget(recordOther[i], 1);
        QWidget* w = new QWidget(recordBox);
        w->setLayout(row);
        addRow(form, i == 0 ? tr("Other chains:") : QString(), w);
        connect(recordChain[i], SIGNAL(textChanged(QString)), this, SLOT(updateRecordForm()));
        connect(recordOther[i], SIGNAL(textChanged(QString)), this, SLOT(updateRecordForm()));
    }
    recordHash = line("namesRecordHash", tr("IPFS hash or transaction ID of a longer record (optional)"), recordBox);
    addRow(form, tr("Longer record:"), recordHash);
    recordSize = text("namesRecordSize", recordBox);
    form->addRow(recordSize);
    recordWarning = warning("namesRecordWarning", recordBox);
    form->addRow(recordWarning);
    buttonSaveRecord = button("namesSaveRecord", tr("&Save record"), tr("Send the owner token to its own address with this record"), recordBox);
    form->addRow(buttonSaveRecord);
    layout->addWidget(recordBox);

    // Transfer
    transferBox = new QGroupBox(tr("Pass the name on"), page);
    transferBox->setObjectName("namesTransferBox");
    QFormLayout* tform = new QFormLayout(transferBox);
    transferAddress = line("namesTransferAddress", tr("Address of the new holder"), transferBox);
    addRow(tform, tr("To:"), transferAddress);
    transferAsset = new QCheckBox(tr("Also send the name asset (it controls nothing, but shows the name in the other wallet)"), transferBox);
    transferAsset->setObjectName("namesTransferAsset");
    transferAsset->setChecked(true);
    tform->addRow(transferAsset);
    transferWarning = warning("namesTransferWarning", transferBox);
    tform->addRow(transferWarning);
    buttonTransfer = button("namesTransfer", tr("&Pass on"), tr("Send the owner token to the new holder"), transferBox);
    tform->addRow(buttonTransfer);
    layout->addWidget(transferBox);

    connect(view, SIGNAL(userSelected(QModelIndex)), this, SLOT(updateDetails()));
    connect(view->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(updateDetails()));
    connect(recordAddress, SIGNAL(textChanged(QString)), this, SLOT(updateRecordForm()));
    connect(recordHash, SIGNAL(textChanged(QString)), this, SLOT(updateRecordForm()));
    connect(transferAddress, SIGNAL(textChanged(QString)), this, SLOT(updateTransferForm()));
    connect(buttonNewAddress, SIGNAL(clicked()), this, SLOT(newRecordAddressClicked()));
    connect(buttonSaveRecord, SIGNAL(clicked()), this, SLOT(saveRecordClicked()));
    connect(buttonTransfer, SIGNAL(clicked()), this, SLOT(transferClicked()));
    connect(buttonCopy, &QPushButton::clicked, this, [this]() {
        const int n = selectedName();
        if (n >= 0)
            GUIUtil::setClipboard(names[n].address);
    });
    connect(buttonDetails, &QPushButton::clicked, this, [this]() {
        const int n = selectedName();
        if (n >= 0)
            Q_EMIT assetDetailsRequested(names[n].name);
    });
    connect(buttonRequest, &QPushButton::clicked, this, [this]() {
        const int n = selectedName();
        if (n >= 0)
            Q_EMIT paymentRequestRequested(names[n].name);
    });
    return page;
}

QWidget* NamesPage::createLookup()
{
    QWidget* page = new QWidget(this);
    QVBoxLayout* layout = new QVBoxLayout(page);
    QHBoxLayout* row = new QHBoxLayout();
    lookupName = line("namesLookupName", tr("A name, e.g. alice.rvn"), page, false);
    lookupName->setAccessibleName(tr("Name to look up"));
    buttonLookup = button("namesLookup", tr("&Look up"), tr("Show where the name points"), page);
    row->addWidget(lookupName, 1);
    row->addWidget(buttonLookup);
    layout->addLayout(row);
    lookupResult = text("namesLookupResult", page);
    lookupResult->setTextFormat(Qt::RichText);
    layout->addWidget(lookupResult);
    lookupWarning = warning("namesLookupWarning", page);
    lookupWarning->setTextFormat(Qt::RichText);
    layout->addWidget(lookupWarning);
    layout->addStretch();
    connect(buttonLookup, SIGNAL(clicked()), this, SLOT(lookupClicked()));
    connect(lookupName, SIGNAL(returnPressed()), this, SLOT(lookupClicked()));
    return page;
}

QWidget* NamesPage::createRegister()
{
    QWidget* page = new QWidget(this);
    QFormLayout* form = new QFormLayout(page);
    QLabel* help = text("namesRegisterHelp", page);
    help->setText(tr("Registering issues the name as an asset of one unit and its owner token. Whoever holds the owner token decides where the name points. "
                     "A name like ALICE.RVN costs the burn of a root asset; ALICE.RVN/PAY costs the burn of a sub-asset and needs the owner token of ALICE.RVN."));
    form->addRow(help);
    registerName = line("namesRegisterName", tr("e.g. alice.rvn or alice.rvn/pay"), page, false);
    addRow(form, tr("Name:"), registerName);
    registerAddress = line("namesRegisterAddress", tr("Empty: a new address of this wallet"), page);
    addRow(form, tr("Owner token to:"), registerAddress);
    registerInfo = text("namesRegisterInfo", page);
    form->addRow(registerInfo);
    registerWarning = warning("namesRegisterWarning", page);
    form->addRow(registerWarning);
    buttonRegister = button("namesRegister", tr("&Register"), tr("Issue the name"), page);
    form->addRow(buttonRegister);
    connect(registerName, SIGNAL(textChanged(QString)), this, SLOT(updateRegisterForm()));
    connect(registerAddress, SIGNAL(textChanged(QString)), this, SLOT(updateRegisterForm()));
    connect(buttonRegister, SIGNAL(clicked()), this, SLOT(registerClicked()));
    return page;
}

void NamesPage::setBackend(NamesBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        connect(backend, SIGNAL(namesChanged()), this, SLOT(reload()));
        connect(backend, SIGNAL(resolved(QString,NameInfo,QString)), this, SLOT(resolved(QString,NameInfo,QString)));
        connect(backend, SIGNAL(done(QString,QString,QString,QString)), this, SLOT(done(QString,QString,QString,QString)));
        const QString s = backend->suffix();
        lookupName->setPlaceholderText(tr("A name, e.g. alice%1").arg(s.toLower()));
        registerName->setPlaceholderText(tr("e.g. alice%1 or alice%1/pay").arg(s.toLower()));
    }
    reload();
    updateRegisterForm();
}

void NamesPage::showTab(int index)
{
    tabs()->setCurrentIndex(index);
}

bool NamesPage::selectName(const QString& name)
{
    const int row = model->rowOf(name);
    if (row < 0)
        return false;
    view->selectRow(proxy->mapFromSource(model->index(row, 0)).row());
    updateDetails();
    return true;
}

void NamesPage::reload()
{
    names = backend ? backend->myNames() : QList<NameInfo>();
    QList<AssetListRow> rows;
    for (const NameInfo& info : names) {
        AssetListRow row;
        row.id = info.name;
        QString record = tr("none");
        if (info.recordStatus == "valid")
            record = tr("set");
        else if (info.recordStatus == "unknown_needs_addressindex" || info.recordStatus == "unverifiable")
            record = tr("not checked");
        else if (info.recordStatus.startsWith("ignored"))
            record = tr("ignored");
        row.texts << info.name << info.address << (info.fromRecord() ? tr("record") : tr("owner token")) << record
                  << (info.confirmations >= 0 ? QString::number(info.confirmations) : QString("-"));
        row.keys << info.name << info.address << row.texts[2] << record << info.confirmations;
        row.toolTip = NameTexts::sourceText(info);
        rows << row;
    }
    model->setRows(rows);
    updateDetails();
}

int NamesPage::selectedName() const
{
    const int row = selectedRow(view);
    if (row < 0 || row >= model->rowCount())
        return -1;
    const QString id = model->row(row).id;
    for (int i = 0; i < names.size(); i++)
        if (names[i].name == id)
            return i;
    return -1;
}

QString NamesPage::detailsHtml(const NameInfo& info) const
{
    QStringList lines;
    lines << tr("%1 points to %2 (%3).").arg("<b>" + GUIUtil::HtmlEscape(info.name) + "</b>",
        "<span style='font-family: monospace;'>" + GUIUtil::HtmlEscape(info.address) + "</span>", GUIUtil::HtmlEscape(NameTexts::sourceText(info)));
    lines << tr("Owner token %1 is at %2%3.").arg(GUIUtil::HtmlEscape(info.ownerToken),
        "<span style='font-family: monospace;'>" + GUIUtil::HtmlEscape(info.holder) + "</span>",
        info.confirmations >= 0 ? tr(", moved there %n block(s) ago", "", info.confirmations) : QString());
    if (info.fRecord) {
        QStringList entries;
        if (!info.recordAddress.isEmpty())
            entries << tr("address %1").arg(GUIUtil::HtmlEscape(info.recordAddress));
        for (auto it = info.recordOther.constBegin(); it != info.recordOther.constEnd(); ++it)
            entries << GUIUtil::HtmlEscape(it.key() + ": " + it.value());
        if (!info.recordHash.isEmpty())
            entries << tr("longer record %1 (not fetched)").arg(GUIUtil::HtmlEscape(info.recordHash));
        lines << tr("Record: %1").arg(entries.isEmpty() ? tr("empty (points to the holder)") : entries.join("; "));
    } else if (info.recordStatus == "unknown_needs_addressindex") {
        lines << tr("Record: not checked; this node needs -addressindex to read records of names that this wallet doesn't hold.");
    } else if (!info.recordDetail.isEmpty()) {
        lines << tr("Record: ignored (%1).").arg(GUIUtil::HtmlEscape(info.recordDetail));
    } else {
        lines << tr("Record: none.");
    }
    if (!info.confusables.isEmpty()) {
        QStringList marked;
        for (const QString& c : info.confusables)
            marked << NameTexts::markDifferences(c, info.name);
        lines << tr("Registered names that look alike: %1").arg(marked.join(", "));
    }
    return lines.join("<br />");
}

void NamesPage::updateDetails()
{
    const int n = selectedName();
    const bool fSelected = n >= 0;
    buttonCopy->setEnabled(fSelected);
    buttonDetails->setEnabled(fSelected);
    buttonRequest->setEnabled(fSelected);
    recordBox->setEnabled(fSelected);
    transferBox->setEnabled(fSelected);
    if (!fSelected) {
        details->setText(names.isEmpty() ? QString() : tr("Choose a name to see where it points, to set its record or to pass it on."));
        setWarning(detailsWarning, QString());
    } else {
        const NameInfo& info = names[n];
        details->setText(detailsHtml(info));
        setWarning(detailsWarning, NameTexts::warnings(info, QStringList()).join("<br />"));
        // The form starts with what is set now
        if (recordBox->property("name").toString() != info.name) {
            recordBox->setProperty("name", info.name);
            recordAddress->setText(info.recordAddress);
            int i = 0;
            for (int k = 0; k < OTHER_CHAINS; k++) {
                recordChain[k]->clear();
                recordOther[k]->clear();
            }
            for (auto it = info.recordOther.constBegin(); it != info.recordOther.constEnd() && i < OTHER_CHAINS; ++it, ++i) {
                recordChain[i]->setText(it.key());
                recordOther[i]->setText(it.value());
            }
            recordHash->setText(info.recordHash);
        }
    }
    updateRecordForm();
    updateTransferForm();
}

NameRecordDraft NamesPage::recordDraft() const
{
    NameRecordDraft draft;
    draft.address = recordAddress->text().trimmed();
    for (int i = 0; i < OTHER_CHAINS; i++) {
        const QString chain = recordChain[i]->text().trimmed().toUpper();
        const QString address = recordOther[i]->text().trimmed();
        if (!chain.isEmpty() || !address.isEmpty())
            draft.other.insert(chain, address);
    }
    draft.hash = recordHash->text().trimmed();
    return draft;
}

void NamesPage::updateRecordForm()
{
    const int n = selectedName();
    QString problem;
    if (backend && n >= 0) {
        const NameRecordDraft draft = recordDraft();
        for (int i = 0; i < OTHER_CHAINS; i++) {
            if (recordChain[i]->text().trimmed().isEmpty() != recordOther[i]->text().trimmed().isEmpty())
                problem = tr("Give a chain and an address on each line of other chains, or leave both empty.");
        }
        int bytes = 0;
        if (problem.isEmpty())
            bytes = backend->recordSize(draft, problem);
        if (problem.isEmpty())
            recordSize->setText(tr("%1 of 80 bytes.").arg(bytes));
        else
            recordSize->setText(QString());
        QString warn = problem;
        if (warn.isEmpty() && !draft.address.isEmpty() && draft.address != names[n].holder)
            warn = tr("The name will point to %1, not to the address that holds its owner token. Check that this address is yours or meant to receive.").arg(draft.address);
        setWarning(recordWarning, warn);
    } else {
        recordSize->setText(QString());
        setWarning(recordWarning, QString());
    }
    buttonSaveRecord->setEnabled(backend && n >= 0 && problem.isEmpty() && !backend->isWorking());
}

void NamesPage::updateTransferForm()
{
    const int n = selectedName();
    const QString to = transferAddress->text().trimmed();
    QString problem;
    if (n >= 0 && !to.isEmpty() && backend && !backend->isAddress(to))
        problem = tr("Not an address of this network.");
    if (problem.isEmpty() && n >= 0 && !to.isEmpty())
        problem = tr("After this, %1 points to %2 and its record stops counting. Only the new holder can change that.").arg(names[n].name, to);
    setWarning(transferWarning, problem);
    buttonTransfer->setEnabled(backend && n >= 0 && !to.isEmpty() && backend->isAddress(to) && !backend->isWorking());
}

void NamesPage::newRecordAddressClicked()
{
    if (!backend)
        return;
    const QString address = backend->newAddress();
    if (!address.isEmpty())
        recordAddress->setText(address);
}

void NamesPage::saveRecordClicked()
{
    const int n = selectedName();
    if (!backend || n < 0 || !buttonSaveRecord->isEnabled())
        return;
    const NameInfo info = names[n];
    const NameRecordDraft draft = recordDraft();
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Name:"), info.name);
    rows << qMakePair(tr("Points to:"), draft.address.isEmpty() ? tr("the holder, %1").arg(info.holder) : draft.address);
    for (auto it = draft.other.constBegin(); it != draft.other.constEnd(); ++it)
        rows << qMakePair(it.key() + ":", it.value());
    if (!draft.hash.isEmpty())
        rows << qMakePair(tr("Longer record:"), draft.hash);
    QStringList notes;
    notes << tr("The record is public and stays on the chain. It counts until the owner token moves to another address.");
    notes << tr("The owner token is sent to %1, where it is now. Only the fee is paid.").arg(info.holder);
    if (!recordWarning->text().isEmpty())
        notes << recordWarning->text();
    SendConfirmationDialog confirmation(tr("Confirm record"), question(tr("Set this record?"), rows, notes), confirmDelay, this);
    confirmation.setObjectName("confirmNameRecord");
    confirmation.exec();
    if (confirmation.result() != QMessageBox::Yes)
        return;
    unlocked = backend->unlockWallet();
    if (!unlocked)
        return;
    if (!backend->startSetRecord(info.name, draft))
        unlocked.reset();
    updateRecordForm();
}

void NamesPage::transferClicked()
{
    const int n = selectedName();
    if (!backend || n < 0 || !buttonTransfer->isEnabled())
        return;
    const NameInfo info = names[n];
    const QString to = transferAddress->text().trimmed();
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Name:"), info.name);
    rows << qMakePair(tr("Owner token to:"), to);
    rows << qMakePair(tr("Name asset too:"), transferAsset->isChecked() ? tr("yes") : tr("no"));
    QStringList notes;
    notes << tr("Whoever holds %1 decides where %2 points. This can't be undone by this wallet.").arg(info.ownerToken, info.name);
    notes << tr("The record of this wallet stops counting: the name will point to %1.").arg(to);
    SendConfirmationDialog confirmation(tr("Confirm passing on"), question(tr("Pass %1 on?").arg(info.name), rows, notes), confirmDelay, this);
    confirmation.setObjectName("confirmNameTransfer");
    confirmation.exec();
    if (confirmation.result() != QMessageBox::Yes)
        return;
    unlocked = backend->unlockWallet();
    if (!unlocked)
        return;
    if (!backend->startTransfer(info.name, to, transferAsset->isChecked()))
        unlocked.reset();
    updateTransferForm();
}

void NamesPage::lookupClicked()
{
    if (!backend || lookupName->text().trimmed().isEmpty())
        return;
    lookupAsked = lookupName->text().trimmed();
    lookupResult->setText(tr("Looking up the name..."));
    setWarning(lookupWarning, QString());
    backend->startResolve(lookupAsked);
}

void NamesPage::resolved(const QString& text, const NameInfo& info, const QString& error)
{
    if (text != lookupAsked)
        return;
    lookupAsked.clear();
    if (!error.isEmpty()) {
        lookupResult->setText(QString());
        setWarning(lookupWarning, GUIUtil::HtmlEscape(error));
        return;
    }
    lookupResult->setText(detailsHtml(info));
    setWarning(lookupWarning, NameTexts::warnings(info, backend ? backend->knownNames() : QStringList()).join("<br />"));
}

QString NamesPage::canonicalRegisterName() const
{
    return registerAsked;
}

void NamesPage::updateRegisterForm()
{
    const QString text = registerName->text().trimmed();
    registerState.clear();
    registerLookAlikes.clear();
    registerAsked.clear();
    QString info, warn;
    if (backend && !text.isEmpty()) {
        QString canonical, error;
        bool fFree = false;
        if (!backend->checkAvailable(text, canonical, fFree, registerLookAlikes, error)) {
            registerState = "bad";
            warn = GUIUtil::HtmlEscape(error);
        } else {
            registerAsked = canonical;
            registerState = fFree ? "free" : "taken";
            if (fFree)
                info = tr("%1 is free. Registering burns %2, plus the fee.").arg("<b>" + canonical + "</b>", backend->formatCoins(backend->registerCost(canonical)));
            else
                warn = tr("%1 is registered already.").arg(canonical);
            if (!registerLookAlikes.isEmpty()) {
                QStringList marked;
                for (const QString& c : registerLookAlikes)
                    marked << NameTexts::markDifferences(c, canonical);
                warn += (warn.isEmpty() ? "" : "<br />") + tr("Registered names that look alike: %1. People may mistake one for the other; wallets warn them.").arg(marked.join(", "));
            }
        }
    }
    const QString to = registerAddress->text().trimmed();
    if (!to.isEmpty() && backend && !backend->isAddress(to)) {
        warn += (warn.isEmpty() ? "" : "<br />") + tr("The owner-token address is not an address of this network.");
        registerState = registerState == "free" ? "bad" : registerState;
    }
    registerInfo->setText(info);
    setWarning(registerWarning, warn);
    buttonRegister->setEnabled(backend && registerState == "free" && !backend->isWorking());
}

void NamesPage::registerClicked()
{
    if (!backend || registerState != "free" || !buttonRegister->isEnabled())
        return;
    const QString name = registerAsked;
    QString to = registerAddress->text().trimmed();
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Name:"), name);
    rows << qMakePair(tr("Burned:"), backend->formatCoins(backend->registerCost(name)));
    rows << qMakePair(tr("Owner token to:"), to.isEmpty() ? tr("a new address of this wallet") : to);
    QStringList notes;
    notes << tr("The burned coins can't be had back. The name is an asset of one unit, not reissuable.");
    notes << tr("Keep the owner token safe: whoever holds it decides where the name points.");
    if (name.contains('/'))
        notes << tr("The owner token of %1 moves in this transaction and comes back to the same address, with the record of %1 if it has one: %1 keeps pointing where it does.").arg(name.left(name.indexOf('/')));
    if (!registerLookAlikes.isEmpty())
        notes << tr("Registered names that look alike: %1.").arg(registerLookAlikes.join(", "));
    SendConfirmationDialog confirmation(tr("Confirm registration"), question(tr("Register %1?").arg(name), rows, notes), confirmDelay, this);
    confirmation.setObjectName("confirmNameRegister");
    confirmation.exec();
    if (confirmation.result() != QMessageBox::Yes)
        return;
    unlocked = backend->unlockWallet();
    if (!unlocked)
        return;
    if (to.isEmpty())
        to = backend->newAddress();
    if (!backend->startRegister(name, to))
        unlocked.reset();
    updateRegisterForm();
}

void NamesPage::done(const QString& action, const QString& name, const QString& txid, const QString& error)
{
    unlocked.reset();
    QLabel* target = action == "register" ? registerInfo : (action == "record" ? recordSize : details);
    if (!error.isEmpty()) {
        QMessageBox::critical(this, tr("Names"), tr("%1: %2").arg(name, error), QMessageBox::Ok);
    } else {
        if (action == "register") {
            registerName->clear();
            target->setText(tr("Sent the registration of %1: %2. The name appears under My names once it is in a block.").arg(name, txid));
        } else if (action == "record") {
            recordBox->setProperty("name", QString());
            target->setText(tr("Sent the record of %1: %2. It counts once it is in a block.").arg(name, txid));
        } else {
            transferAddress->clear();
            target->setText(tr("Sent the owner token of %1: %2.").arg(name, txid));
        }
    }
    updateRecordForm();
    updateTransferForm();
    if (action == "register" && error.isEmpty())
        return; // keep the message
    updateRegisterForm();
}

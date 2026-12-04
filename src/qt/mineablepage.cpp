// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "mineablepage.h"

#include "assetamount.h"
#include "assetlistmodel.h"
#include "assetwidgets.h"
#include "guiutil.h"
#include "sendcoinsdialog.h"

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace AssetWidgets;

enum ScheduleColumn { SCHEDULE_NAME, SCHEDULE_STATE, SCHEDULE_NEXT, SCHEDULE_BACKLOG, SCHEDULE_MINTED, SCHEDULE_PAYOUT };
enum ClaimColumn { CLAIM_HEIGHT, CLAIM_TIME, CLAIM_NAME, CLAIM_PAYOUTS, CLAIM_MINED, CLAIM_FUNDED, CLAIM_STATE };

MineablePage::MineablePage(const PlatformStyle* _platformStyle, QWidget* parent) :
    AssetPage(_platformStyle, tr("Mineable assets"), tr("Units of a mineable asset are created in blocks, by a schedule that is fixed when it is registered, and go to the miners who claim them."), parent),
    confirmDelay(SEND_CONFIRM_DELAY),
    backend(nullptr)
{
    scheduleModel = new AssetListModel(QStringList() << tr("Asset") << tr("State") << tr("Next payout") << tr("Backlog") << tr("Created") << tr("Payout"),
        QList<int>() << SCHEDULE_NEXT << SCHEDULE_BACKLOG << SCHEDULE_MINTED << SCHEDULE_PAYOUT, this);
    scheduleProxy = new AssetListProxy(this);
    scheduleProxy->setSourceModel(scheduleModel);
    claimModel = new AssetListModel(QStringList() << tr("Block") << tr("Date") << tr("Asset") << tr("Payouts") << tr("Mined") << tr("Owner's share") << tr("State"),
        QList<int>() << CLAIM_HEIGHT << CLAIM_PAYOUTS << CLAIM_MINED << CLAIM_FUNDED, this);
    claimProxy = new AssetListProxy(this);
    claimProxy->setSourceModel(claimModel);

    addTab(createSchedules(), tr("S&chedules"));
    addTab(createRegister(), tr("&Register"), true);
    addTab(createClaims(), tr("C&laims"));
    tabs()->setObjectName("mineableTabs");

    updateDetails();
    updateForm();
}

QWidget* MineablePage::createSchedules()
{
    QWidget* page = new QWidget(this);
    scheduleHelp = text("scheduleHelp", page);
    scheduleText = line("scheduleText", tr("Search asset or state"), page, false);
    scheduleText->setAccessibleName(scheduleText->placeholderText());
    scheduleText->setClearButtonEnabled(true);
    scheduleView = table("scheduleView", tr("Schedules"), scheduleProxy, page);
    scheduleView->sortByColumn(SCHEDULE_NAME, Qt::AscendingOrder);
    const int nChar = scheduleView->fontMetrics().averageCharWidth();
    scheduleView->setColumnWidth(SCHEDULE_NAME, nChar * 24);
    scheduleView->setColumnWidth(SCHEDULE_STATE, nChar * 22);
    scheduleView->setColumnWidth(SCHEDULE_NEXT, nChar * 24);
    scheduleView->setColumnWidth(SCHEDULE_BACKLOG, nChar * 14);
    scheduleView->setColumnWidth(SCHEDULE_MINTED, nChar * 30);

    QGroupBox* group = new QGroupBox(tr("Selected schedule"), page);
    scheduleDetails = text("scheduleDetails", group);
    scheduleWarning = warning("scheduleWarning", group);
    buttonDetails = button("buttonDetails", tr("Asset &details..."), tr("Show what is known about the asset"), group);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    buttons->addWidget(buttonDetails);
    QVBoxLayout* groupLayout = new QVBoxLayout(group);
    groupLayout->addWidget(scheduleDetails);
    groupLayout->addWidget(scheduleWarning);
    groupLayout->addLayout(buttons);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(scheduleHelp);
    layout->addWidget(scheduleText);
    layout->addWidget(scheduleView, 1);
    layout->addWidget(group);

    connect(scheduleText, &QLineEdit::textChanged, [this](const QString& text) { scheduleProxy->setText(text); reload(); });
    connect(scheduleView->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(updateDetails()));
    connect(buttonDetails, &QPushButton::clicked, [this]() {
        const int n = selectedEntry();
        if (n >= 0)
            Q_EMIT assetDetailsRequested(entries[n].terms.name);
    });
    return page;
}

QWidget* MineablePage::createRegister()
{
    QWidget* page = new QWidget(this);
    formName = new QComboBox(page);
    formName->setObjectName("formName");
    formName->setFont(GUIUtil::fixedPitchFont());
    formName->setToolTip(tr("The assets whose owner tokens are in this wallet. A sub-asset needs the owner token of the main asset too."));
    formTotal = line("formTotal", tr("All that will ever be created"), page);
    formPayout = line("formPayout", tr("The amount of one payout; the total has to be a multiple of it"), page);
    formInterval = new QSpinBox(page);
    formInterval->setObjectName("formInterval");
    formInterval->setRange(1, 10080);
    formInterval->setValue(10);
    formInterval->setToolTip(tr("Blocks from one payout to the next"));
    formUnits = new QSpinBox(page);
    formUnits->setObjectName("formUnits");
    formUnits->setRange(0, 8);
    formFund = line("formFund", tr("Optional: the part of every payout for whoever holds the owner token then"), page);
    formHash = line("formHash", tr("Optional: IPFS hash or transaction ID"), page);
    formRun = text("formRun", page);
    formRun->setTextFormat(Qt::RichText);
    formText = text("formText", page);
    formWarning = warning("formWarning", page);
    buttonRegister = button("buttonRegister", tr("Re&view and register..."), tr("Show the fee and ask before anything is sent"), page);

    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("&Asset:"), formName);
    addRow(form, tr("T&otal:"), formTotal);
    addRow(form, tr("Payo&ut:"), formPayout);
    addRow(form, tr("Every ... &blocks:"), formInterval);
    addRow(form, tr("Deci&mals:"), formUnits);
    addRow(form, tr("Owner'&s share:"), formFund);
    addRow(form, tr("Hash (&IPFS):"), formHash);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonRegister);
    buttons->addStretch(1);

    QGroupBox* group = new QGroupBox(tr("Test run: what this comes to"), page);
    QVBoxLayout* groupLayout = new QVBoxLayout(group);
    groupLayout->addWidget(formRun);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addWidget(group);
    layout->addWidget(formWarning);
    layout->addWidget(formText);
    layout->addLayout(buttons);
    layout->addStretch(1);

    connect(formName, SIGNAL(currentIndexChanged(int)), this, SLOT(updateForm()));
    connect(formTotal, SIGNAL(textChanged(QString)), this, SLOT(updateForm()));
    connect(formPayout, SIGNAL(textChanged(QString)), this, SLOT(updateForm()));
    connect(formInterval, SIGNAL(valueChanged(int)), this, SLOT(updateForm()));
    connect(formUnits, SIGNAL(valueChanged(int)), this, SLOT(updateForm()));
    connect(formFund, SIGNAL(textChanged(QString)), this, SLOT(updateForm()));
    connect(formHash, SIGNAL(textChanged(QString)), this, SLOT(updateForm()));
    connect(buttonRegister, SIGNAL(clicked()), this, SLOT(registerClicked()));
    return page;
}

QWidget* MineablePage::createClaims()
{
    QWidget* page = new QWidget(this);
    claimHelp = text("claimHelp", page);
    claimView = table("claimView", tr("Claims that paid this wallet"), claimProxy, page);
    claimView->sortByColumn(CLAIM_HEIGHT, Qt::DescendingOrder);
    const int nChar = claimView->fontMetrics().averageCharWidth();
    claimView->setColumnWidth(CLAIM_HEIGHT, nChar * 12);
    claimView->setColumnWidth(CLAIM_TIME, nChar * 20);
    claimView->setColumnWidth(CLAIM_NAME, nChar * 22);
    claimView->setColumnWidth(CLAIM_PAYOUTS, nChar * 12);
    claimView->setColumnWidth(CLAIM_MINED, nChar * 20);
    claimView->setColumnWidth(CLAIM_FUNDED, nChar * 20);
    claimView->setEmptyText(tr("No block of this wallet has claimed a mineable asset, and no owner's share was paid to it. A node that mines claims what is due by itself."));

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(claimHelp);
    layout->addWidget(claimView, 1);
    return page;
}

void MineablePage::setBackend(MineableBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        formInterval->setRange(backend->minInterval(), backend->maxInterval());
        scheduleHelp->setText(tr("Payouts that nobody claims don't expire: they roll over into the backlog. One block can claim up to %1 payouts of an asset, so a longer backlog takes several blocks. One block can claim up to %2 assets.").arg(backend->claimLimit()).arg(backend->assetLimit()));
        claimHelp->setText(tr("What was claimed can be sent when the block has matured, like mined coins. One claim is for up to %1 payouts; the rest stays in the backlog for later blocks.").arg(backend->claimLimit()));
        connect(backend, &MineableBackend::statusChanged, this, &MineablePage::updateStatus);
        connect(backend, &MineableBackend::mineableChanged, this, &MineablePage::reload);
        connect(backend, &MineableBackend::prepared, this, &MineablePage::prepared);
        connect(backend, &MineableBackend::registered, this, &MineablePage::registered);
    }
    updateStatus();
}

void MineablePage::showTab(int index)
{
    tabs()->setCurrentIndex(index);
}

void MineablePage::showEvent(QShowEvent* event)
{
    AssetPage::showEvent(event);
    updateStatus();
}

void MineablePage::updateStatus()
{
    if (!backend)
        return;
    setFeatureStatus(backend->status());
    reload();
}

QString MineablePage::durationText(qint64 seconds)
{
    const double days = seconds / 86400.0;
    if (days < 1)
        return tr("%1 hours").arg(QString::number(seconds / 3600.0, 'f', 1));
    if (days < 60)
        return tr("%1 days").arg(QString::number(days, 'f', 1));
    if (days < 730)
        return tr("%1 months").arg(QString::number(days * 12 / 365, 'f', 1));
    return tr("%1 years").arg(QString::number(days / 365, 'f', 1));
}

//
// Schedules and claims
//

int MineablePage::selectedEntry() const
{
    const int n = selectedRow(scheduleView);
    return n < entries.size() ? n : -1;
}

void MineablePage::reload()
{
    if (!backend)
        return;

    const bool fUsable = featureStatus().usable();
    const int n = selectedEntry();
    const QString selected = n >= 0 ? entries[n].terms.name : QString();
    entries = fUsable ? backend->entries() : QList<MineableEntry>();
    claims = fUsable ? backend->claims() : QList<MineableClaim>();

    QList<AssetListRow> rows;
    for (const MineableEntry& entry : entries) {
        AssetListRow row;
        row.id = entry.terms.name;
        QString state = entry.fComplete ? tr("Complete") : entry.backlog > 0 ? tr("Can be claimed") : tr("Waiting");
        QString next = entry.nextHeight < 0 ? tr("None") : tr("%1 (in %2)").arg(entry.nextHeight).arg(entry.nextHeight - backend->height());
        row.texts << entry.terms.name << state << next << QString::number(entry.backlog)
                  << tr("%1 of %2").arg(AssetAmount::format(entry.minted(), entry.terms.units, true), AssetAmount::format(entry.terms.total, entry.terms.units, true))
                  << AssetAmount::format(entry.terms.perPayout, entry.terms.units, true);
        row.keys << QVariant() << QVariant() << (qlonglong)(entry.nextHeight < 0 ? Q_INT64_C(0x7fffffffffff) : entry.nextHeight) << (qlonglong)entry.backlog << (qlonglong)entry.minted() << (qlonglong)entry.terms.perPayout;
        rows.append(row);
    }
    scheduleModel->setRows(rows);
    if (!selected.isEmpty() && selectedEntry() < 0 && scheduleModel->rowOf(selected) >= 0)
        scheduleView->selectRow(scheduleProxy->mapFromSource(scheduleModel->index(scheduleModel->rowOf(selected), 0)).row());
    scheduleView->setEmptyText(!fUsable ? QString() : scheduleProxy->isFiltered() ? tr("No schedule matches the search.") : tr("No mineable asset is registered on this chain."));

    rows.clear();
    for (const MineableClaim& claim : claims) {
        AssetListRow row;
        row.id = claim.txid + ":" + claim.name;
        row.texts << QString::number(claim.height) << GUIUtil::dateTimeStr(claim.time) << claim.name << QString::number(claim.payouts)
                  << (claim.mined ? AssetAmount::format(claim.mined, claim.units, true) : QString("-")) << (claim.funded ? AssetAmount::format(claim.funded, claim.units, true) : QString("-"))
                  << (claim.blocksToMaturity > 0 ? tr("Immature, %1 blocks to go").arg(claim.blocksToMaturity) : tr("Available"));
        row.keys << (qlonglong)claim.height << (qlonglong)claim.time << QVariant() << (qlonglong)claim.payouts << (qlonglong)claim.mined << (qlonglong)claim.funded;
        row.toolTip = claim.txid;
        rows.append(row);
    }
    claimModel->setRows(rows);

    QList<QPair<QString, QString> > items;
    for (const QString& name : fUsable ? backend->names() : QStringList())
        items << qMakePair(name, name);
    setItems(formName, items);

    updateDetails();
    updateForm();
}

void MineablePage::updateDetails()
{
    const int n = selectedEntry();
    buttonDetails->setEnabled(n >= 0);
    if (n < 0 || !backend) {
        scheduleDetails->setText(tr("Select a schedule to see its terms and how far it is."));
        setWarning(scheduleWarning, QString());
        return;
    }

    const MineableEntry& entry = entries[n];
    auto amount = [&entry](qint64 value) { return AssetAmount::format(value, entry.terms.units, true); };
    QStringList lines;
    lines << tr("%1 every %2 blocks, %3 in all. Registered in block %4; the last payout matures at block %5.").arg(amount(entry.terms.perPayout)).arg(entry.terms.interval).arg(amount(entry.terms.total)).arg(entry.startHeight).arg(entry.lastHeight);
    lines << tr("Payouts: %1, matured: %2, claimed: %3. Still to be created: %4.").arg(entry.payouts).arg(entry.matured).arg(entry.claimed).arg(amount(entry.remaining()));
    if (entry.fComplete)
        lines << tr("Everything has been claimed.");
    else if (entry.backlog > entry.claimable)
        lines << tr("The next block can claim %1 of the %2 payouts in the backlog (%3). The rest rolls over to later blocks.").arg(entry.claimable).arg(entry.backlog).arg(amount(entry.claimable * entry.terms.perPayout));
    else if (entry.backlog > 0)
        lines << tr("The next block can claim the whole backlog: %1 payouts (%2). What nobody claims rolls over.").arg(entry.backlog).arg(amount(entry.claimable * entry.terms.perPayout));
    else
        lines << tr("There is nothing to claim in the next block.");
    if (entry.terms.fundAmount > 0)
        lines << tr("Of every payout %1 goes to whoever holds %2 when it is claimed, now %3.").arg(amount(entry.terms.fundAmount), entry.fundToken, entry.fTokenHere ? tr("this wallet (%1)").arg(entry.fundAddress) : entry.fundAddress);
    else
        lines << tr("Everything goes to the miners.");
    if (!entry.terms.hash.isEmpty())
        lines << tr("Hash: %1").arg(entry.terms.hash);
    scheduleDetails->setText(lines.join("\n"));
    setWarning(scheduleWarning, entry.terms.fundAmount > 0 && entry.fTokenHere && !entry.fComplete ?
        tr("If you sell or send %1, the owner's share of every later claim goes to the new holder, the backlog (%2 payouts) included.").arg(entry.fundToken).arg(entry.backlog) : QString());
}

//
// Register
//

MineableTerms MineablePage::formTerms(QString& problem) const
{
    MineableTerms terms;
    problem.clear();
    if (!backend || !featureStatus().usable()) {
        problem = backend ? featureStatus().text : tr("Loading...");
        return terms;
    }
    terms.name = formName->currentData().toString();
    terms.interval = formInterval->value();
    terms.units = formUnits->value();
    if (terms.name.isEmpty()) {
        problem = tr("This wallet holds no owner token of an asset that could be made mineable. Create an asset first; its owner token is what counts.");
        return terms;
    }
    struct { QLineEdit* field; qint64* value; QString name; bool fOptional; } fields[] = {
        {formTotal, &terms.total, tr("total"), false}, {formPayout, &terms.perPayout, tr("payout"), false}, {formFund, &terms.fundAmount, tr("owner's share"), true}};
    for (const auto& field : fields) {
        const QString text = field.field->text().trimmed();
        if (text.isEmpty() && field.fOptional)
            continue;
        if (text.isEmpty()) {
            problem = tr("Enter the %1.").arg(field.name);
            return terms;
        }
        if (!AssetAmount::parse(text, terms.units, *field.value) || *field.value < 0 || (*field.value == 0 && !field.fOptional)) {
            problem = tr("The %1 is not an amount with up to %2 decimals.").arg(field.name).arg(terms.units);
            return terms;
        }
    }
    terms.hash = formHash->text().trimmed();
    if (!terms.hash.isEmpty() && !backend->checkHash(terms.hash))
        problem = tr("This is not an IPFS hash or transaction ID.");
    return terms;
}

QList<QPair<QString, QString> > MineablePage::runRows(const MineableTerms& terms, const MineableTestRun& run) const
{
    auto amount = [&terms](qint64 value) { return AssetAmount::format(value, terms.units, true); };
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Cost, burned:"), backend->formatCoins(run.cost));
    rows << qMakePair(tr("Payouts:"), tr("%1, of %2 each").arg(run.payouts).arg(amount(terms.perPayout)));
    rows << qMakePair(tr("Takes at least:"), tr("%1 blocks, about %2").arg(run.blocks).arg(durationText(run.seconds)));
    rows << qMakePair(tr("Total:"), amount(terms.total));
    rows << qMakePair(tr("To the miners:"), amount(run.toMiners));
    rows << qMakePair(tr("To the holder of the owner token:"), amount(run.toFund));
    return rows;
}

void MineablePage::updateForm()
{
    QString problem;
    const MineableTerms terms = formTerms(problem);
    MineableTestRun run;
    if (problem.isEmpty())
        backend->testRun(terms, run, problem);

    if (problem.isEmpty()) {
        QString html = "<table>";
        for (const QPair<QString, QString>& row : runRows(terms, run))
            html += QString("<tr><td>%1&nbsp;&nbsp;</td><td><b>%2</b></td></tr>").arg(GUIUtil::HtmlEscape(row.first), GUIUtil::HtmlEscape(row.second));
        formRun->setText(html + "</table>");
        formText->setProperty("result", QVariant());
    } else {
        formRun->setText(GUIUtil::HtmlEscape(tr("Fill in the form to see the cost, the duration and who gets how much.")));
    }

    QStringList warnings;
    if (!terms.name.isEmpty() && terms.fundAmount > 0)
        warnings << tr("The owner's share goes to whoever holds %1 when a payout is claimed. If you sell or send the token, the share goes with it, the backlog included.").arg(backend->requiredTokens(terms.name).value(0));
    setWarning(formWarning, warnings.join("\n"));

    const bool fWorking = backend && backend->isWorking();
    const QString result = formText->property("result").toString();
    if (!result.isEmpty())
        formText->setText(result);
    else if (!problem.isEmpty())
        formText->setText(problem);
    else if (fWorking)
        formText->setText(tr("Working..."));
    else if (backend->isWalletLocked())
        formText->setText(tr("The wallet is locked. You are asked for the passphrase when you go on."));
    else
        formText->setText(QString());
    buttonRegister->setEnabled(problem.isEmpty() && !fWorking);
}

void MineablePage::registerClicked()
{
    QString problem;
    const MineableTerms terms = formTerms(problem);
    if (!backend || !problem.isEmpty() || !buttonRegister->isEnabled())
        return;
    unlocked = backend->unlockWallet();
    if (!unlocked)
        return; // the user didn't want to
    if (!backend->startPrepare(terms))
        unlocked.reset();
    updateForm();
}

void MineablePage::prepared(const MineableTerms& terms, qint64 fee, const QString& error)
{
    QString problem;
    MineableTestRun run;
    if (!error.isEmpty() || !(formTerms(problem) == terms) || !backend->testRun(terms, run, problem)) {
        unlocked.reset();
        updateForm();
        if (!error.isEmpty())
            QMessageBox::critical(this, tr("Register"), tr("The registration couldn't be created: %1").arg(error), QMessageBox::Ok);
        return;
    }

    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Asset:"), terms.name);
    rows << runRows(terms, run);
    rows << qMakePair(tr("Fee:"), backend->formatCoins(fee));
    QStringList notes;
    notes << tr("The terms are final: they can't be changed, and nothing can be added to the total. A name can only be registered once. The cost is burned and can't be had back.");
    notes << tr("Payouts that nobody claims roll over and don't expire. One block can claim up to %1 of them.").arg(backend->claimLimit());
    notes << tr("The owner tokens return to the addresses they are at: %1").arg(backend->requiredTokens(terms.name).join(", "));
    if (!formWarning->text().isEmpty())
        notes << formWarning->text();
    SendConfirmationDialog confirmation(tr("Confirm registration"), question(tr("Register this mineable asset?"), rows, notes), confirmDelay, this);
    confirmation.setObjectName("confirmMineable");
    confirmation.exec();
    if (confirmation.result() != QMessageBox::Yes || !backend->startRegister())
        unlocked.reset();
    updateForm();
}

void MineablePage::registered(const MineableTerms& terms, const QString& txid, const QString& error)
{
    unlocked.reset();
    if (!error.isEmpty()) {
        updateForm();
        QMessageBox::critical(this, tr("Register"), tr("The registration couldn't be sent: %1").arg(error), QMessageBox::Ok);
        return;
    }
    formTotal->clear();
    formPayout->clear();
    formFund->clear();
    formHash->clear();
    formText->setProperty("result", tr("Sent the registration of %1: %2. Its schedule starts with the block that it gets into.").arg(terms.name, txid));
    updateForm();
}

// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "vaultspage.h"


#include "assetamount.h"
#include "assetlistmodel.h"
#include "assetwidgets.h"
#include "guiutil.h"
#include "sendcoinsdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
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

using namespace AssetWidgets;

static const int MAX_LISTED = 12; // lines of a question

enum VaultColumn { VAULT_NAME, VAULT_CONTENTS, VAULT_OPENS, VAULT_HELD };
enum TransactionColumn { TX_WHAT, TX_AMOUNT, TX_WHERE, TX_WHY };

//
// What a transaction does
//

VaultTransactionView::VaultTransactionView(const QString& name, QWidget* parent) :
    QWidget(parent)
{
    model = new AssetListModel(QStringList() << tr("What") << tr("Amount") << tr("Address") << tr("Because"), QList<int>() << TX_AMOUNT, this);
    AssetListProxy* proxy = new AssetListProxy(this);
    proxy->setSourceModel(model);
    view = AssetWidgets::table(name, tr("What the transaction does"), proxy, this);
    view->setSortingEnabled(false);
    const int nChar = view->fontMetrics().averageCharWidth();
    view->setColumnWidth(TX_WHAT, nChar * 34);
    view->setColumnWidth(TX_AMOUNT, nChar * 24);
    view->setColumnWidth(TX_WHERE, nChar * 40);
    view->setMinimumHeight(view->verticalHeader()->defaultSectionSize() * 6);
    view->setEmptyText(tr("The exact list of what is taken out of token-controlled addresses, and where it goes, is shown here before anything is signed or sent."));
    summary = AssetWidgets::text(name + "Summary", this);

    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(summary);
    layout->addWidget(view, 1);
    clear();
}

void VaultTransactionView::clear()
{
    model->setRows(QList<AssetListRow>());
    summary->clear();
    summary->hide();
}

void VaultTransactionView::setTransaction(const VaultTransaction& transaction, const VaultsBackend* backend)
{
    auto amount = [backend](const QString& asset, int units, qint64 value) {
        return asset.isEmpty() ? backend->formatCoins(value) : AssetAmount::format(value, units, true) + " " + asset;
    };

    QList<AssetListRow> rows;
    auto add = [&rows](const QString& id, const QString& what, const QString& amount, const QString& where, const QString& why) {
        AssetListRow row;
        row.id = id;
        row.texts << what << amount << where << why;
        row.toolTip = why.isEmpty() ? id : why + "\n" + id;
        rows.append(row);
    };
    // The vaults first: that is what a signature is about
    for (bool fVault : {true, false}) {
        for (const VaultTransaction::Input& input : transaction.inputs) {
            if (input.fVault != fVault)
                continue;
            QString what, why;
            if (!input.fKnown) {
                what = tr("Unknown input");
                why = tr("This node doesn't know it. It may be spent, or the node is behind.");
            } else if (input.fVault) {
                what = input.fKey ? tr("Out of a token-controlled address, a token") : tr("Out of a token-controlled address");
                why = input.names.isEmpty() ? tr("The tokens of this token-controlled address are not known here.")
                                            : tr("Needs %1 of %2. Moved here: %3").arg(input.required).arg(input.names.join(", "), input.moved.isEmpty() ? tr("none") : input.moved.join(", "));
            } else if (input.fKey) {
                what = input.fMine ? tr("Token of this wallet") : tr("Token of another holder");
                why = tr("Moving it authorises the token-controlled addresses above that name it.");
            } else {
                what = input.fMine ? tr("From this wallet") : tr("From somebody else");
            }
            add("in " + input.outpoint, what, input.fKnown ? amount(input.asset, input.units, input.amount) : QString(), input.address, why);
        }
    }
    int n = 0;
    for (const VaultTransaction::Output& output : transaction.outputs)
        add(QString("out %1").arg(n++), output.fVault ? tr("Into a token-controlled address") : output.fMine ? tr("To this wallet") : output.address.isEmpty() ? tr("Data") : tr("To somebody else"),
            output.address.isEmpty() && output.amount == 0 ? QString() : amount(output.asset, output.units, output.amount), output.address, QString());
    model->setRows(rows);

    QStringList lines;
    lines << tr("Token-controlled inputs: %1. Fee: %2. %3").arg(transaction.vaultInputs().size()).arg(transaction.fee >= 0 ? backend->formatCoins(transaction.fee) : tr("not known"),
        transaction.fComplete ? tr("Completely signed.") : tr("Signatures are missing."));
    if (transaction.fPsbt)
        lines.first() += " " + tr("A partially signed transaction (PSBT).");
    if (!transaction.problem.isEmpty())
        lines << tr("It is not valid as it is: %1").arg(transaction.problem);
    summary->setText(lines.join("\n"));
    summary->show();
}

//
// The page
//

VaultsPage::VaultsPage(const PlatformStyle* _platformStyle, QWidget* parent) :
    AssetPage(_platformStyle, tr("Token-controlled addresses"), tr("A token-controlled address is opened by moving the tokens it names. Whoever holds the tokens controls what is in it. Token-controlled addresses are not part of the balance of this wallet."), parent),
    confirmDelay(SEND_CONFIRM_DELAY),
    backend(nullptr),
    previewRequired(0),
    fSendingSpend(false)
{
    vaultModel = new AssetListModel(QStringList() << tr("Address") << tr("Contents") << tr("Opened by") << tr("This wallet"), QList<int>(), this);
    vaultProxy = new AssetListProxy(this);
    vaultProxy->setSourceModel(vaultModel);

    addTab(createVaultsTab(), tr("&My addresses"));
    addTab(createCreateTab(), tr("C&reate"), true);
    addTab(createDepositTab(), tr("&Deposit"), true);
    addTab(createSpendTab(), tr("S&pend"), true);
    addTab(createCosignTab(), tr("Co-si&gn"), true);
    tabs()->setObjectName("vaultsTabs");

    updateVaultDetails();
    updateCreate();
    updateDeposit();
    updateSpend();
    updateCosign();
}

QWidget* VaultsPage::createVaultsTab()
{
    QWidget* page = new QWidget(this);
    vaultText = line("vaultText", tr("Search name, address, token or contents"), page, false);
    vaultText->setAccessibleName(vaultText->placeholderText());
    vaultText->setClearButtonEnabled(true);
    showEmpty = new QCheckBox(tr("Show &empty ones"), page);
    showEmpty->setObjectName("showEmpty");
    showEmpty->setToolTip(tr("Every owner token and unique asset has a token-controlled address of its own, which is empty until something is sent to it"));
    QHBoxLayout* filters = new QHBoxLayout();
    filters->addWidget(vaultText, 1);
    filters->addWidget(showEmpty);

    vaultView = table("vaultView", tr("Token-controlled addresses"), vaultProxy, page);
    vaultView->sortByColumn(VAULT_NAME, Qt::AscendingOrder);
    const int nChar = vaultView->fontMetrics().averageCharWidth();
    vaultView->setColumnWidth(VAULT_NAME, nChar * 34);
    vaultView->setColumnWidth(VAULT_CONTENTS, nChar * 34);
    vaultView->setColumnWidth(VAULT_OPENS, nChar * 34);

    QGroupBox* group = new QGroupBox(tr("Selected address"), page);
    vaultDetails = text("vaultDetails", group);
    buttonDepositVault = button("buttonDepositVault", tr("Deposi&t..."), tr("Fill in the form for a deposit to this token-controlled address. Nothing is sent yet."), group);
    buttonSpendVault = button("buttonSpendVault", tr("Spe&nd..."), tr("Fill in the form for taking something out of this token-controlled address. Nothing is sent yet."), group);
    buttonCopyAddress = button("buttonCopyAddress", tr("Copy &address"), tr("Copy the address of the token-controlled address"), group);
    buttonCopyBackup = button("buttonCopyBackup", tr("Copy &backup"), tr("Copy what is needed to find this token-controlled address again: its tokens and how many are needed"), group);
    buttonRescan = button("buttonRescan", tr("Look for earlier deposits..."), tr("Read the blocks again for transactions of the token-controlled address. You are asked first."), group);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonDepositVault);
    buttons->addWidget(buttonSpendVault);
    buttons->addStretch(1);
    buttons->addWidget(buttonCopyAddress);
    buttons->addWidget(buttonCopyBackup);
    buttons->addWidget(buttonRescan);
    QVBoxLayout* groupLayout = new QVBoxLayout(group);
    groupLayout->addWidget(vaultDetails);
    groupLayout->addLayout(buttons);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(filters);
    layout->addWidget(vaultView, 1);
    layout->addWidget(group);

    connect(vaultText, &QLineEdit::textChanged, [this](const QString& text) { vaultProxy->setText(text); reload(); });
    connect(showEmpty, &QCheckBox::toggled, this, &VaultsPage::reload);
    connect(vaultView->selectionModel(), SIGNAL(selectionChanged(QItemSelection,QItemSelection)), this, SLOT(updateVaultDetails()));
    connect(vaultView, &QTableView::doubleClicked, [this]() { if (buttonSpendVault->isEnabled()) spendSelected(); });
    connect(vaultView, &QWidget::customContextMenuRequested, [this](const QPoint& pos) {
        if (!vaultView->indexAt(pos).isValid())
            return;
        QMenu menu(this);
        for (QPushButton* button : {buttonDepositVault, buttonSpendVault, buttonCopyAddress, buttonCopyBackup}) {
            QAction* action = menu.addAction(button->text());
            action->setEnabled(button->isEnabled());
            connect(action, SIGNAL(triggered()), button, SLOT(click()));
        }
        menu.exec(vaultView->viewport()->mapToGlobal(pos));
    });
    connect(buttonDepositVault, SIGNAL(clicked()), this, SLOT(depositSelected()));
    connect(buttonSpendVault, SIGNAL(clicked()), this, SLOT(spendSelected()));
    connect(buttonCopyAddress, SIGNAL(clicked()), this, SLOT(copyAddress()));
    connect(buttonCopyBackup, SIGNAL(clicked()), this, SLOT(copyBackup()));
    connect(buttonRescan, SIGNAL(clicked()), this, SLOT(rescanClicked()));
    return page;
}

QWidget* VaultsPage::createCreateTab()
{
    QWidget* page = new QWidget(this);
    createTemplate = new QComboBox(page);
    createTemplate->setObjectName("createTemplate");
    createTemplate->addItem(tr("Single owner: one token opens it"), SINGLE_OWNER);
    createTemplate->addItem(tr("Council: several of some tokens open it"), COUNCIL);
    createTemplate->addItem(tr("Treasurer: a unique asset opens it"), TREASURER);
    createHelp = text("createHelp", page);

    createToken = new QComboBox(page);
    createToken->setObjectName("createToken");
    createToken->setEditable(true);
    createToken->setInsertPolicy(QComboBox::NoInsert);
    createToken->setFont(GUIUtil::fixedPitchFont());
    createToken->lineEdit()->setPlaceholderText(tr("NAME! or NAME#TAG"));
    createToken->lineEdit()->setMaxLength(40);
    createToken->setToolTip(tr("An owner token or a unique asset. It needn't be in this wallet."));
    buttonAddToken = button("buttonAddToken", tr("Add t&o the list"), tr("Add this token to the tokens of the council"), page);
    QHBoxLayout* tokenLayout = new QHBoxLayout();
    tokenLayout->addWidget(createToken, 1);
    tokenLayout->addWidget(buttonAddToken);
    QWidget* tokenRow = new QWidget(page);
    tokenRow->setLayout(tokenLayout);
    tokenLayout->setContentsMargins(0, 0, 0, 0);
    tokenRow->setFocusProxy(createToken);

    createTokens = new QPlainTextEdit(page);
    createTokens->setObjectName("createTokens");
    createTokens->setFont(GUIUtil::fixedPitchFont());
    createTokens->setTabChangesFocus(true);
    createTokens->setPlaceholderText(tr("One token per line. The order doesn't matter."));
    createTokens->setFixedHeight(createTokens->fontMetrics().lineSpacing() * 4 + 12);
    createRequired = new QSpinBox(page);
    createRequired->setObjectName("createRequired");
    createRequired->setRange(1, 15);
    createRequired->setValue(2);
    createRequired->setToolTip(tr("How many of the tokens have to move together"));
    createWithOwner = new QCheckBox(tr("The owner token can open it too, to replace the treasurer"), page);
    createWithOwner->setObjectName("createWithOwner");
    createWithOwner->setChecked(true);
    createLabel = line("createLabel", tr("Optional: a name for this wallet only"), page, false);
    createAddress = text("createAddress", page);
    createAddress->setFont(GUIUtil::fixedPitchFont());
    createWarning = warning("createWarning", page);
    createText = text("createText", page);
    buttonCreate = button("buttonCreate", tr("Review and &add..."), tr("Show what the token-controlled address means and ask before it is added. Nothing is sent: a token-controlled address is made by the first deposit."), page);

    createForm = new QFormLayout();
    createForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(createForm, tr("&Kind:"), createTemplate);
    addRow(createForm, tr("&Token:"), tokenRow);
    addRow(createForm, tr("Token&s:"), createTokens);
    addRow(createForm, tr("N&eeded:"), createRequired);
    createForm->addRow(QString(), createWithOwner);
    addRow(createForm, tr("&Name:"), createLabel);
    addRow(createForm, tr("Address:"), createAddress);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonCreate);
    buttons->addStretch(1);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addWidget(createHelp);
    layout->addLayout(createForm);
    layout->addWidget(createWarning);
    layout->addWidget(createText);
    layout->addLayout(buttons);
    layout->addStretch(1);

    connect(createTemplate, SIGNAL(currentIndexChanged(int)), this, SLOT(reload()));
    connect(createToken, SIGNAL(editTextChanged(QString)), this, SLOT(updateCreate()));
    connect(createToken, SIGNAL(currentIndexChanged(int)), this, SLOT(updateCreate()));
    connect(buttonAddToken, SIGNAL(clicked()), this, SLOT(addTokenClicked()));
    connect(createTokens, SIGNAL(textChanged()), this, SLOT(updateCreate()));
    connect(createRequired, SIGNAL(valueChanged(int)), this, SLOT(updateCreate()));
    connect(createWithOwner, SIGNAL(toggled(bool)), this, SLOT(updateCreate()));
    connect(buttonCreate, SIGNAL(clicked()), this, SLOT(createClicked()));
    return page;
}

QWidget* VaultsPage::createDepositTab()
{
    QWidget* page = new QWidget(this);
    depositVault = new QComboBox(page);
    depositVault->setObjectName("depositVault");
    depositAsset = new QComboBox(page);
    depositAsset->setObjectName("depositAsset");
    depositAmount = line("depositAmount", tr("How much is moved from this wallet into the token-controlled address"), page);
    depositAvailable = text("depositAvailable", page);
    depositAvailable->setWordWrap(false);
    depositWarning = warning("depositWarning", page);
    depositText = text("depositText", page);
    buttonDeposit = button("buttonDeposit", tr("Review and deposi&t..."), tr("Show the fee and ask before anything is sent"), page);

    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("Token-&controlled:"), depositVault);
    addRow(form, tr("&Asset:"), depositAsset);
    addRow(form, tr("Amo&unt:"), depositAmount);
    form->addRow(QString(), depositAvailable);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonDeposit);
    buttons->addStretch(1);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addWidget(depositWarning);
    layout->addWidget(depositText);
    layout->addLayout(buttons);
    layout->addStretch(1);

    connect(depositVault, SIGNAL(currentIndexChanged(int)), this, SLOT(updateDeposit()));
    connect(depositAsset, SIGNAL(currentIndexChanged(int)), this, SLOT(updateDeposit()));
    connect(depositAmount, SIGNAL(textChanged(QString)), this, SLOT(updateDeposit()));
    connect(buttonDeposit, SIGNAL(clicked()), this, SLOT(depositClicked()));
    return page;
}

QWidget* VaultsPage::createSpendTab()
{
    QWidget* page = new QWidget(this);
    spendVault = new QComboBox(page);
    spendVault->setObjectName("spendVault");
    spendAsset = new QComboBox(page);
    spendAsset->setObjectName("spendAsset");
    spendAmount = line("spendAmount", tr("How much is taken out"), page);
    buttonSpendAll = button("buttonSpendAll", tr("All of &it"), tr("Enter everything there is of it in the token-controlled address"), page);
    QHBoxLayout* amountLayout = new QHBoxLayout();
    amountLayout->setContentsMargins(0, 0, 0, 0);
    amountLayout->addWidget(spendAmount, 1);
    amountLayout->addWidget(buttonSpendAll);
    QWidget* amountRow = new QWidget(page);
    amountRow->setLayout(amountLayout);
    amountRow->setFocusProxy(spendAmount);
    spendAvailable = text("spendAvailable", page);
    spendAvailable->setWordWrap(false);
    spendTo = line("spendTo", tr("The address that gets it"), page);
    spendFeeFromWallet = new QCheckBox(tr("This wallet pa&ys the fee, not the token-controlled address"), page);
    spendFeeFromWallet->setObjectName("spendFeeFromWallet");

    spendMissing = new QGroupBox(tr("Tokens of other holders"), page);
    QLabel* missingHelp = text("spendMissingHelp", spendMissing);
    missingHelp->setText(tr("This wallet can't open the token-controlled address alone. Enter the places of the tokens that other holders will sign for, one per line: the token, a space, and its place (transaction:number). The holders find theirs on the Co-sign page; this node can look for them too."));
    spendRoots = new QPlainTextEdit(spendMissing);
    spendRoots->setObjectName("spendRoots");
    spendRoots->setFont(GUIUtil::fixedPitchFont());
    spendRoots->setTabChangesFocus(true);
    spendRoots->setAccessibleName(tr("Places of the tokens of other holders"));
    spendRoots->setFixedHeight(spendRoots->fontMetrics().lineSpacing() * 3 + 12);
    buttonFindTokens = button("buttonFindTokens", tr("&Look for the tokens"), tr("Read all unspent outputs of the chain. This can take minutes."), spendMissing);
    QHBoxLayout* missingButtons = new QHBoxLayout();
    missingButtons->addWidget(buttonFindTokens);
    missingButtons->addStretch(1);
    QVBoxLayout* missingLayout = new QVBoxLayout(spendMissing);
    missingLayout->addWidget(missingHelp);
    missingLayout->addWidget(spendRoots);
    missingLayout->addLayout(missingButtons);

    buttonReviewSpend = button("buttonReviewSpend", tr("R&eview"), tr("Make and sign the transaction and show exactly what it does. Nothing is sent."), page);
    spendPsbt = new QCheckBox(tr("As a partially signed transaction (PSBT) instead of te&xt"), page);
    spendPsbt->setObjectName("spendPsbt");
    spendPsbt->setToolTip(tr("Other wallets that read partially signed transactions can sign it too; this wallet reads both forms"));
    spendPsbt->setChecked(true);
    buttonProposal = button("buttonProposal", tr("Prepare for c&o-signers"), tr("Make the transaction without signatures, for the other holders. Nothing is sent."), page);
    buttonSendSpend = button("buttonSendSpend", tr("Se&nd..."), tr("Ask, and send the transaction that is shown"), page);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonReviewSpend);
    buttons->addWidget(buttonProposal);
    buttons->addWidget(spendPsbt);
    buttons->addStretch(1);
    buttons->addWidget(buttonSendSpend);
    spendText = text("spendText", page);
    spendWarning = warning("spendWarning", page);
    spendView = new VaultTransactionView("spendView", page);

    QFormLayout* form = new QFormLayout();
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    addRow(form, tr("Token-&controlled:"), spendVault);
    addRow(form, tr("&Asset:"), spendAsset);
    addRow(form, tr("Amo&unt:"), amountRow);
    form->addRow(QString(), spendAvailable);
    addRow(form, tr("&To:"), spendTo);
    form->addRow(QString(), spendFeeFromWallet);
    form->addRow(QString(), spendPsbt); // on its own line: with large fonts the buttons fill the width

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(form);
    layout->addWidget(spendMissing);
    layout->addLayout(buttons);
    layout->addWidget(spendText);
    layout->addWidget(spendWarning);
    layout->addWidget(spendView, 1);

    connect(spendVault, SIGNAL(currentIndexChanged(int)), this, SLOT(updateSpend()));
    connect(spendAsset, SIGNAL(currentIndexChanged(int)), this, SLOT(updateSpend()));
    connect(spendAmount, SIGNAL(textChanged(QString)), this, SLOT(updateSpend()));
    connect(spendTo, SIGNAL(textChanged(QString)), this, SLOT(updateSpend()));
    connect(spendFeeFromWallet, SIGNAL(toggled(bool)), this, SLOT(updateSpend()));
    connect(spendRoots, SIGNAL(textChanged()), this, SLOT(updateSpend()));
    connect(spendPsbt, SIGNAL(toggled(bool)), this, SLOT(updateSpend()));
    connect(buttonSpendAll, SIGNAL(clicked()), this, SLOT(spendAllClicked()));
    connect(buttonFindTokens, SIGNAL(clicked()), this, SLOT(findTokensClicked()));
    connect(buttonReviewSpend, SIGNAL(clicked()), this, SLOT(reviewSpendClicked()));
    connect(buttonProposal, SIGNAL(clicked()), this, SLOT(proposalClicked()));
    connect(buttonSendSpend, SIGNAL(clicked()), this, SLOT(sendSpendClicked()));
    return page;
}

QWidget* VaultsPage::createCosignTab()
{
    QWidget* page = new QWidget(this);
    cosignKeys = text("cosignKeys", page);
    // long outpoints don't make the page wider than the window: they are cut, Copy my token places has them whole
    cosignKeys->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    cosignKeys->setMinimumWidth(100);
    buttonCopyKeys = button("buttonCopyKeys", tr("Copy m&y token places"), tr("Copy where the tokens of this wallet are, for a holder who prepares a transaction"), page);
    QHBoxLayout* keysLayout = new QHBoxLayout();
    keysLayout->addWidget(cosignKeys, 1);
    keysLayout->addWidget(buttonCopyKeys, 0, Qt::AlignTop);

    cosignInput = new QPlainTextEdit(page);
    cosignInput->setObjectName("cosignInput");
    cosignInput->setFont(GUIUtil::fixedPitchFont());
    cosignInput->setTabChangesFocus(true);
    cosignInput->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere); // a PSBT has no spaces
    cosignInput->setPlaceholderText(tr("Paste the text that another holder sent you"));
    cosignInput->setAccessibleName(tr("Transaction of another holder"));
    cosignInput->setFixedHeight(cosignInput->fontMetrics().lineSpacing() * 4 + 12);
    buttonReview = button("buttonReview", tr("Re&view"), tr("Show exactly what the transaction does. Nothing is signed."), page);
    buttonCombine = button("buttonCombine", tr("&Add its signatures"), tr("Add the signatures of this text to the transaction that is shown"), page);
    buttonOpenPsbt = button("buttonOpenPsbt", tr("Open file..."), tr("Open a partially signed transaction"), page);
    QHBoxLayout* inputButtons = new QHBoxLayout();
    inputButtons->addWidget(buttonReview);
    inputButtons->addWidget(buttonCombine);
    inputButtons->addWidget(buttonOpenPsbt);
    inputButtons->addStretch(1);

    cosignView = new VaultTransactionView("cosignView", page);
    cosignWarning = warning("cosignWarning", page);
    cosignConsent = new QCheckBox(tr("I have chec&ked the list. I agree to everything that my tokens authorise."), page);
    cosignConsent->setObjectName("cosignConsent");
    buttonSign = button("buttonSign", tr("&Sign"), tr("Add the signatures of this wallet. Nothing is sent."), page);
    buttonCopyCosign = button("buttonCopyCosign", tr("&Copy text"), tr("Copy the transaction with its signatures, for the other holders"), page);
    buttonSavePsbt = button("buttonSavePsbt", tr("Save file..."), tr("Save a partially signed transaction"), page);
    buttonSendCosign = button("buttonSendCosign", tr("Se&nd..."), tr("Ask, and send the transaction. It has to be signed completely."), page);
    QHBoxLayout* buttons = new QHBoxLayout();
    buttons->addWidget(buttonSign);
    buttons->addWidget(buttonCopyCosign);
    buttons->addWidget(buttonSavePsbt);
    buttons->addStretch(1);
    buttons->addWidget(buttonSendCosign);
    cosignText = text("cosignText", page);

    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->addLayout(keysLayout);
    layout->addWidget(cosignInput);
    layout->addLayout(inputButtons);
    layout->addWidget(cosignText);
    layout->addWidget(cosignView, 1);
    layout->addWidget(cosignWarning);
    layout->addWidget(cosignConsent);
    layout->addLayout(buttons);

    connect(buttonCopyKeys, &QPushButton::clicked, [this]() {
        QStringList lines;
        for (const VaultKey& key : backend ? backend->keys() : QList<VaultKey>())
            lines << key.name + " " + key.outpoint;
        GUIUtil::setClipboard(lines.join("\n"));
    });
    connect(cosignInput, SIGNAL(textChanged()), this, SLOT(updateCosign()));
    connect(cosignConsent, SIGNAL(toggled(bool)), this, SLOT(updateCosign()));
    connect(buttonReview, SIGNAL(clicked()), this, SLOT(reviewClicked()));
    connect(buttonCombine, SIGNAL(clicked()), this, SLOT(combineClicked()));
    connect(buttonOpenPsbt, SIGNAL(clicked()), this, SLOT(openPsbtClicked()));
    connect(buttonSign, SIGNAL(clicked()), this, SLOT(signClicked()));
    connect(buttonCopyCosign, SIGNAL(clicked()), this, SLOT(copyCosignText()));
    connect(buttonSavePsbt, SIGNAL(clicked()), this, SLOT(savePsbtClicked()));
    connect(buttonSendCosign, SIGNAL(clicked()), this, SLOT(sendCosignClicked()));
    return page;
}

void VaultsPage::setBackend(VaultsBackend* _backend)
{
    if (backend)
        disconnect(backend, 0, this, 0);
    backend = _backend;
    if (backend) {
        createRequired->setMaximum(backend->maxTokens());
        connect(backend, &VaultsBackend::statusChanged, this, &VaultsPage::updateStatus);
        connect(backend, &VaultsBackend::vaultsChanged, this, &VaultsPage::reload);
        connect(backend, &VaultsBackend::previewReady, this, &VaultsPage::previewReady);
        connect(backend, &VaultsBackend::added, this, &VaultsPage::added);
        connect(backend, &VaultsBackend::depositReady, this, &VaultsPage::depositReady);
        connect(backend, &VaultsBackend::depositSent, this, &VaultsPage::depositSent);
        connect(backend, &VaultsBackend::spendReady, this, &VaultsPage::spendReady);
        connect(backend, &VaultsBackend::proposalReady, this, &VaultsPage::proposalReady);
        connect(backend, &VaultsBackend::tokensFound, this, &VaultsPage::tokensFound);
        connect(backend, &VaultsBackend::reviewReady, this, &VaultsPage::reviewReady);
        connect(backend, &VaultsBackend::signedReady, this, &VaultsPage::signedReady);
        connect(backend, &VaultsBackend::sent, this, &VaultsPage::sent);
        connect(backend, &VaultsBackend::rescanned, this, &VaultsPage::rescanned);
    }
    updateStatus();
}

void VaultsPage::showTab(int index)
{
    tabs()->setCurrentIndex(index);
}

void VaultsPage::showEvent(QShowEvent* event)
{
    AssetPage::showEvent(event);
    updateStatus();
}

void VaultsPage::updateStatus()
{
    if (!backend)
        return;
    setFeatureStatus(backend->status());
    reload();
}

bool VaultsPage::confirm(const QString& name, const QString& title, const QString& question)
{
    SendConfirmationDialog confirmation(title, question, confirmDelay, this);
    confirmation.setObjectName(name);
    confirmation.exec();
    return confirmation.result() == QMessageBox::Yes;
}

void VaultsPage::fail(const QString& title, const QString& text)
{
    QMessageBox::critical(this, title, text, QMessageBox::Ok);
}

//
// Texts
//

QString VaultsPage::vaultName(const VaultEntry& vault)
{
    return vault.label.isEmpty() ? vault.names().join(", ") : vault.label;
}

QString VaultsPage::contentText(const VaultContent& content, const VaultsBackend* backend)
{
    return content.isCoin() ? backend->formatCoins(content.amount) : AssetAmount::format(content.amount, content.units, true) + " " + content.asset;
}

QString VaultsPage::opensText(const VaultEntry& vault)
{
    return vault.tokens.size() == 1 ? vault.tokens.first().name : tr("%1 of %2").arg(vault.required).arg(vault.names().join(", "));
}

QString VaultsPage::placeText(const VaultToken& token, bool fHoldersKnown)
{
    switch (token.place) {
    case VaultToken::Here:
        return token.address.isEmpty() ? tr("in this wallet") : tr("in this wallet, at %1").arg(token.address);
    case VaultToken::InVault:
        return tr("in the token-controlled address %1").arg(token.address);
    case VaultToken::NotIssued:
        return tr("not issued: whoever issues it will hold it");
    default:
        if (!token.address.isEmpty())
            return tr("held by %1").arg(token.address);
        return fHoldersKnown ? tr("not in this wallet") : tr("not in this wallet (who holds it is not known without the asset index)");
    }
}

QString VaultsPage::amountText(const QString& asset, int units, qint64 amount) const
{
    if (asset.isEmpty())
        return backend ? backend->formatCoins(amount) : QString();
    return AssetAmount::format(amount, units, true) + " " + asset;
}

QList<QPair<QString, QString> > VaultsPage::takenRows(const VaultTransaction& transaction) const
{
    QList<QPair<QString, QString> > rows;
    const QList<VaultTransaction::Input> inputs = transaction.vaultInputs();
    for (int i = 0; i < inputs.size() && i < MAX_LISTED; i++)
        rows << qMakePair(tr("From %1:").arg(inputs[i].address), amountText(inputs[i].asset, inputs[i].units, inputs[i].amount));
    if (inputs.size() > MAX_LISTED) {
        // The whole list is on the page; here what it comes to
        QMap<QString, QPair<int, qint64> > sums;
        for (const VaultTransaction::Input& input : inputs) {
            sums[input.asset].first = input.units;
            sums[input.asset].second += input.amount;
        }
        rows << qMakePair(tr("Further inputs:"), QString::number(inputs.size() - MAX_LISTED));
        for (auto it = sums.constBegin(); it != sums.constEnd() && rows.size() < 2 * MAX_LISTED; ++it)
            rows << qMakePair(tr("Out of token-controlled addresses in all:"), amountText(it.key(), it.value().first, it.value().second));
    }
    int n = 0;
    for (const VaultTransaction::Output& output : transaction.outputs) {
        if (output.fMine || output.address.isEmpty() || ++n > MAX_LISTED)
            continue;
        rows << qMakePair(output.fVault ? tr("Into the token-controlled address %1:").arg(output.address) : tr("To %1:").arg(output.address), amountText(output.asset, output.units, output.amount));
    }
    if (n > MAX_LISTED)
        rows << qMakePair(tr("Further outputs to others:"), QString::number(n - MAX_LISTED));
    if (transaction.fee >= 0)
        rows << qMakePair(tr("Fee:"), backend->formatCoins(transaction.fee));
    return rows;
}

//
// My vaults
//

const VaultEntry* VaultsPage::findVault(const QString& address) const
{
    for (const VaultEntry& vault : vaults) {
        if (vault.address == address)
            return &vault;
    }
    return nullptr;
}

const VaultEntry* VaultsPage::selectedVault() const
{
    const int n = selectedRow(vaultView);
    return n >= 0 && n < vaultModel->rowCount() ? findVault(vaultModel->row(n).id) : nullptr;
}

void VaultsPage::reload()
{
    if (!backend)
        return;

    const bool fUsable = featureStatus().usable();
    const VaultEntry* selected = selectedVault();
    const QString selectedAddress = selected ? selected->address : QString();
    vaults = fUsable ? backend->vaults() : QList<VaultEntry>();
    sources = fUsable ? backend->sources() : QList<VaultSource>();

    QList<AssetListRow> rows;
    QList<QPair<QString, QString> > all, filled;
    for (const VaultEntry& vault : vaults) {
        QStringList contents;
        for (const VaultContent& content : vault.contents)
            contents << contentText(content, backend);
        const QString title = vaultName(vault) + (vault.contents.isEmpty() ? "" : "  (" + contents.first() + (contents.size() > 1 ? ", ..." : "") + ")");
        all << qMakePair(title, vault.address);
        if (!vault.isEmpty())
            filled << qMakePair(title, vault.address);
        // A vault of one token is there without anybody having made it
        if (vault.isEmpty() && vault.isDerived() && vault.label.isEmpty() && !showEmpty->isChecked())
            continue;
        AssetListRow row;
        row.id = vault.address;
        row.texts << vaultName(vault) << (contents.isEmpty() ? tr("Empty") : contents.join(", ")) << opensText(vault)
                  << (vault.fOpens ? tr("Can open it") : vault.held() > 0 ? tr("Holds %1 of the %2 needed").arg(vault.held()).arg(vault.required) : tr("Can't open it"));
        row.toolTip = vault.address;
        rows.append(row);
    }
    vaultModel->setRows(rows);
    if (!selectedAddress.isEmpty() && !selectedVault() && vaultModel->rowOf(selectedAddress) >= 0)
        vaultView->selectRow(vaultProxy->mapFromSource(vaultModel->index(vaultModel->rowOf(selectedAddress), 0)).row());
    vaultView->setEmptyText(!fUsable ? QString() : vaultProxy->isFiltered() ? tr("No address matches the search.") : tr("No token-controlled addresses with anything in them. Create one, or show the empty ones of your tokens."));

    setItems(depositVault, all);
    setItems(spendVault, filled);
    QList<QPair<QString, QString> > items;
    for (const VaultSource& source : sources)
        items << (source.asset.isEmpty() ? qMakePair(tr("Coins"), QString(" ")) : qMakePair(source.asset, source.asset));
    setItems(depositAsset, items);

    items.clear();
    const bool fTreasurer = createTemplate->currentData().toInt() == TREASURER;
    QStringList places;
    for (const VaultKey& key : fUsable ? backend->keys() : QList<VaultKey>()) {
        places << key.name + "  " + key.outpoint;
        if (!fTreasurer || key.fUnique)
            items << qMakePair(key.name, key.name);
    }
    const QString token = createToken->currentText();
    setItems(createToken, items);
    createToken->blockSignals(true);
    createToken->setEditText(token);
    createToken->blockSignals(false);
    cosignKeys->setText(places.isEmpty() ? tr("This wallet holds no token that could open a token-controlled address.") : tr("Tokens of this wallet and their places:") + "\n" + QStringList(places.mid(0, 4)).join("\n") + (places.size() > 4 ? "\n..." : ""));
    buttonCopyKeys->setEnabled(!places.isEmpty());

    updateVaultDetails();
    updateCreate();
    updateDeposit();
    updateSpend();
    updateCosign();
}

void VaultsPage::updateVaultDetails()
{
    const VaultEntry* vault = selectedVault();
    const bool fWorking = backend && backend->isWorking();
    QStringList lines;
    if (vault) {
        lines << tr("Address: %1").arg(vault->address);
        lines << (vault->tokens.size() == 1 ? tr("It is opened by moving this token:") : tr("It is opened by moving %1 of these %2 tokens in one transaction:").arg(vault->required).arg(vault->tokens.size()));
        for (const VaultToken& token : vault->tokens)
            lines << "    " + token.name + ": " + placeText(token, backend->knowsHolders());
        if (vault->contents.isEmpty())
            lines << tr("It is empty.");
        for (const VaultContent& content : vault->contents)
            lines << tr("Holds %1 (outputs: %2)").arg(contentText(content, backend)).arg(content.outputs);
        if (!vault->isDerived())
            lines << tr("Keep a backup: the wallet's words don't bring back a token-controlled address of several tokens.");
    } else {
        lines << tr("Select a token-controlled address to see its tokens, who holds them, and what is in it.");
    }
    vaultDetails->setText(lines.join("\n"));
    buttonDepositVault->setEnabled(vault);
    buttonSpendVault->setEnabled(vault && !vault->isEmpty());
    buttonCopyAddress->setEnabled(vault);
    buttonCopyBackup->setEnabled(vault);
    buttonRescan->setEnabled(backend && featureStatus().usable() && !fWorking && !vaults.isEmpty());
}

void VaultsPage::depositSelected()
{
    const VaultEntry* vault = selectedVault();
    if (!vault)
        return;
    depositVault->setCurrentIndex(depositVault->findData(vault->address));
    showTab(TAB_DEPOSIT);
    depositAmount->setFocus();
}

void VaultsPage::spendSelected()
{
    const VaultEntry* vault = selectedVault();
    if (!vault || vault->isEmpty())
        return;
    spendVault->setCurrentIndex(spendVault->findData(vault->address));
    showTab(TAB_SPEND);
    spendAmount->setFocus();
}

void VaultsPage::copyAddress()
{
    if (const VaultEntry* vault = selectedVault())
        GUIUtil::setClipboard(vault->address);
}

void VaultsPage::copyBackup()
{
    const VaultEntry* vault = selectedVault();
    if (!vault)
        return;
    QStringList lines;
    if (!vault->label.isEmpty())
        lines << tr("Token-controlled address: %1").arg(vault->label);
    lines << tr("Address: %1").arg(vault->address);
    lines << tr("Tokens needed: %1").arg(vault->required);
    lines << tr("Tokens: %1").arg(vault->names().join(" "));
    lines << tr("Preimage: %1").arg(vault->preimage);
    GUIUtil::setClipboard(lines.join("\n"));
}

void VaultsPage::rescanClicked()
{
    if (!backend || !buttonRescan->isEnabled())
        return;
    QMessageBox box(QMessageBox::Question, tr("Look for earlier deposits?"), tr("Read all blocks again for transactions of the token-controlled addresses?"), QMessageBox::Yes | QMessageBox::No, this);
    box.setObjectName("rescanVaults");
    box.setTextFormat(Qt::PlainText);
    box.setInformativeText(tr("This is needed when a token-controlled address was added that had been used before. It can take hours, and the wallet can't be used meanwhile."));
    box.setDefaultButton(QMessageBox::No);
    box.setEscapeButton(QMessageBox::No);
    if (box.exec() == QMessageBox::Yes && backend->startRescan(0))
        updateVaultDetails();
}

void VaultsPage::rescanned(const QString& error)
{
    updateVaultDetails();
    if (!error.isEmpty())
        fail(tr("Look for earlier deposits"), tr("The blocks couldn't be read: %1").arg(error));
}

//
// Create
//

QStringList VaultsPage::formTokens(int& required, QString& problem) const
{
    QStringList names;
    required = 1;
    problem.clear();
    const int kind = createTemplate->currentData().toInt();
    const QString token = createToken->currentText().trimmed();
    if (kind == COUNCIL) {
        for (const QString& name : createTokens->toPlainText().split(QRegExp("[\\s,;]+"), QString::SkipEmptyParts)) {
            if (names.contains(name)) {
                problem = tr("%1 is in the list twice.").arg(name);
                return names;
            }
            names << name;
        }
        required = createRequired->value();
        if (names.size() < 2) {
            problem = tr("Enter at least two tokens, one per line. For one token choose a single owner.");
            return names;
        }
        if (backend && names.size() > backend->maxTokens()) {
            problem = tr("A token-controlled address can have up to %1 tokens.").arg(backend->maxTokens());
            return names;
        }
        if (required > names.size()) {
            problem = tr("There are only %1 tokens in the list.").arg(names.size());
            return names;
        }
    } else {
        if (token.isEmpty()) {
            problem = kind == TREASURER ? tr("Choose the unique asset of the treasurer. Create one first if there is none.") : tr("Choose the token that opens the token-controlled address.");
            return names;
        }
        names << token;
        if (kind == TREASURER) {
            const int n = token.indexOf('#');
            if (n <= 0) {
                problem = tr("The treasurer's token has to be a unique asset, NAME#TAG.");
                return names;
            }
            if (createWithOwner->isChecked())
                names << token.left(n) + "!";
        }
    }
    for (const QString& name : names) {
        if (backend && !backend->isTokenName(name)) {
            problem = tr("%1 can't open a token-controlled address. Only owner tokens (NAME!) and unique assets (NAME#TAG) can.").arg(name);
            return names;
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

void VaultsPage::addTokenClicked()
{
    const QString token = createToken->currentText().trimmed();
    if (token.isEmpty())
        return;
    const QString before = createTokens->toPlainText().trimmed();
    createTokens->setPlainText(before.isEmpty() ? token : before + "\n" + token);
    createToken->setEditText(QString());
}

void VaultsPage::updateCreate()
{
    const int kind = createTemplate->currentData().toInt();
    auto setRowVisible = [this](QWidget* field, bool fVisible) {
        field->setVisible(fVisible);
        if (QWidget* label = createForm->labelForField(field))
            label->setVisible(fVisible);
    };
    setRowVisible(createTokens, kind == COUNCIL);
    setRowVisible(createRequired, kind == COUNCIL);
    createWithOwner->setVisible(kind == TREASURER);
    buttonAddToken->setVisible(kind == COUNCIL);
    buttonAddToken->setEnabled(!createToken->currentText().trimmed().isEmpty());
    switch (kind) {
    case COUNCIL:
        createHelp->setText(tr("Several holders decide together, for instance two of three owner tokens. Nobody can open the token-controlled address alone, and it can still be opened when some of the tokens are lost. Everybody signs the same transaction, see Co-sign."));
        break;
    case TREASURER:
        createHelp->setText(tr("Give somebody a unique asset and they can spend from the token-controlled address, without getting the owner token. Unique assets can't be made again: if the owner token can't open the token-controlled address and the unique asset is lost, so is the token-controlled address."));
        break;
    default:
        createHelp->setText(tr("The holder of one token controls the token-controlled address. If the token is sold or sent, so is the token-controlled address; if it is lost, so is the token-controlled address."));
    }

    int required = 1;
    QString problem;
    const QStringList names = formTokens(required, problem);
    const bool fUsable = backend && featureStatus().usable();
    const bool fSame = required == previewRequired && names == previewNames;
    if (!fSame) {
        previewAddress.clear();
        previewWarnings.clear();
        previewError.clear();
        previewNames.clear();
        createText->setProperty("result", QVariant());
        if (fUsable && problem.isEmpty() && backend->startPreview(required, names)) {
            previewRequired = required;
            previewNames = names;
        }
    }

    createAddress->setText(problem.isEmpty() ? previewAddress : QString());
    QStringList warnings;
    if (problem.isEmpty() && fUsable)
        warnings = previewWarnings;
    if (!warnings.isEmpty())
        warnings << tr("Whoever issues a name that is not issued will control the token-controlled address. Nothing can be deposited until it is issued.");
    setWarning(createWarning, warnings.join("\n"));

    const VaultEntry* known = previewAddress.isEmpty() ? nullptr : findVault(previewAddress);
    const bool fHidden = known && known->isEmpty() && known->isDerived() && known->label.isEmpty();
    if (!problem.isEmpty())
        createText->setText(problem);
    else if (!previewError.isEmpty())
        createText->setText(tr("This is not possible: %1").arg(previewError));
    else if (!createText->property("result").toString().isEmpty())
        createText->setText(createText->property("result").toString());
    else if (known)
        createText->setText(tr("This wallet knows this token-controlled address already."));
    else
        createText->setText(QString());
    buttonCreate->setEnabled(fUsable && problem.isEmpty() && !previewAddress.isEmpty() && (!known || fHidden) && !backend->isWorking());
}

void VaultsPage::previewReady(int required, const QStringList& names, const QString& address, const QStringList& warnings, const QString& error)
{
    if (required == previewRequired && names == previewNames) {
        previewAddress = address;
        previewWarnings = warnings;
        previewError = error;
    }
    updateCreate(); // asks again if the form has changed meanwhile
}

void VaultsPage::createClicked()
{
    updateCreate();
    if (!backend || !buttonCreate->isEnabled())
        return;

    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Address:"), previewAddress);
    rows << qMakePair(tr("Opened by:"), previewNames.size() == 1 ? previewNames.first() : tr("%1 of %2").arg(previewRequired).arg(previewNames.join(", ")));
    QStringList notes = previewWarnings;
    notes << tr("Whoever holds these tokens controls everything that is sent to this address. The tokens of a token-controlled address can't be changed later; its contents can be moved to another token-controlled address.");
    if (previewNames.size() > 1)
        notes << tr("Copy the backup afterwards: the wallet's words don't bring back a token-controlled address of several tokens.");
    if (confirm("confirmVault", tr("Add a token-controlled address"), question(tr("Add this token-controlled address?"), rows, notes)) && backend->startAdd(previewRequired, previewNames, createLabel->text().trimmed()))
        updateCreate();
}

void VaultsPage::added(const QString& address, const QString& error)
{
    if (!error.isEmpty()) {
        updateCreate();
        fail(tr("Add a token-controlled address"), tr("The token-controlled address couldn't be added: %1").arg(error));
        return;
    }
    createLabel->clear();
    createText->setProperty("result", tr("Added. Copy the backup on My token-controlled addresses, and look there for earlier deposits if the token-controlled address was used before."));
    reload();
    const int n = vaultModel->rowOf(address);
    if (n >= 0)
        vaultView->selectRow(vaultProxy->mapFromSource(vaultModel->index(n, 0)).row());
}

//
// Deposit
//

VaultDeposit VaultsPage::formDeposit(QString& problem, QString& warning) const
{
    VaultDeposit deposit;
    problem.clear();
    warning.clear();
    if (!backend || !featureStatus().usable()) {
        problem = backend ? featureStatus().text : tr("Loading...");
        return deposit;
    }
    const VaultEntry* vault = findVault(depositVault->currentData().toString());
    if (!vault) {
        problem = tr("There is no token-controlled address yet. Create one first.");
        return deposit;
    }
    deposit.vault = vault->address;
    const int n = depositAsset->currentIndex();
    if (n < 0 || n >= sources.size()) {
        problem = tr("The wallet isn't available.");
        return deposit;
    }
    const VaultSource& source = sources[n];
    deposit.asset = source.asset;
    for (const VaultToken& token : vault->tokens) {
        if (token.place == VaultToken::NotIssued) {
            problem = tr("%1 is not issued. Whoever issues it would control the deposit, so nothing can be sent to this token-controlled address.").arg(token.name);
            return deposit;
        }
    }

    // A token must not be locked up with itself
    if (backend->isTokenName(source.asset)) {
        int others = 0;
        bool fNamed = false;
        for (const VaultToken& token : vault->tokens) {
            if (token.name == source.asset)
                fNamed = true;
            else if (!(token.place == VaultToken::InVault && token.address == vault->address))
                others++;
        }
        if (fNamed && others < vault->required) {
            problem = tr("%1 is needed to open this token-controlled address. If it were in it, the token-controlled address could never be opened again.").arg(source.asset);
            return deposit;
        }
        warning = tr("%1 is a token. While it is in the token-controlled address, only the token-controlled address can use it, and whoever opens the token-controlled address can take it.").arg(source.asset);
        for (const VaultEntry& other : vaults) {
            if (other.address != vault->address && !other.isEmpty() && other.names().contains(source.asset))
                warning += " " + tr("It opens the token-controlled address %1 too.").arg(vaultName(other));
        }
    }

    if (depositAmount->text().trimmed().isEmpty()) {
        problem = tr("Enter the amount.");
        return deposit;
    }
    if (!AssetAmount::parse(depositAmount->text(), source.units, deposit.amount) || deposit.amount <= 0) {
        problem = tr("This is not an amount. It can have up to %1 decimals.").arg(source.units);
        return deposit;
    }
    if (deposit.amount > source.available)
        problem = tr("The wallet has %1.").arg(amountText(source.asset, source.units, source.available));
    else if (warning.isEmpty() && !vault->fOpens)
        warning = tr("This wallet can't open this token-controlled address alone. What you deposit can only be taken out with the tokens of the other holders.");
    return deposit;
}

void VaultsPage::updateDeposit()
{
    QString problem, warning;
    const VaultDeposit deposit = formDeposit(problem, warning);
    const int n = depositAsset->currentIndex();
    depositAvailable->setText(n >= 0 && n < sources.size() ? tr("Available: %1").arg(amountText(sources[n].asset, sources[n].units, sources[n].available)) : QString());
    setWarning(depositWarning, warning);
    const bool fWorking = backend && backend->isWorking();
    if (problem.isEmpty())
        depositText->setProperty("result", QVariant());
    if (!depositText->property("result").toString().isEmpty())
        depositText->setText(depositText->property("result").toString());
    else
        depositText->setText(!problem.isEmpty() ? problem : fWorking ? tr("Working...") : QString());
    buttonDeposit->setEnabled(problem.isEmpty() && !fWorking);
}

void VaultsPage::depositClicked()
{
    QString problem, warning;
    const VaultDeposit deposit = formDeposit(problem, warning);
    if (!backend || !problem.isEmpty() || !buttonDeposit->isEnabled())
        return;
    unlocked = backend->unlockWallet();
    if (!unlocked)
        return; // the user didn't want to
    if (!backend->startDeposit(deposit))
        unlocked.reset();
    updateDeposit();
}

void VaultsPage::depositReady(const VaultDeposit& deposit, qint64 fee, const QString& error)
{
    QString problem, warning;
    if (!error.isEmpty() || !(formDeposit(problem, warning) == deposit)) {
        unlocked.reset();
        updateDeposit();
        if (!error.isEmpty())
            fail(tr("Deposit"), tr("The deposit couldn't be created: %1").arg(error));
        return;
    }

    const VaultEntry* vault = findVault(deposit.vault);
    int units = AssetAmount::MAX_DECIMALS;
    for (const VaultSource& source : sources) {
        if (source.asset == deposit.asset)
            units = source.units;
    }
    QList<QPair<QString, QString> > rows;
    rows << qMakePair(tr("Deposit:"), amountText(deposit.asset, units, deposit.amount));
    rows << qMakePair(tr("Into the token-controlled address:"), deposit.vault);
    rows << qMakePair(tr("Opened by:"), vault ? opensText(*vault) : QString());
    rows << qMakePair(tr("Fee:"), backend->formatCoins(fee));
    QStringList notes;
    notes << tr("It leaves the balance of this wallet. Whoever holds the tokens of the token-controlled address can take it out.");
    if (!warning.isEmpty())
        notes << warning;
    if (!confirm("confirmDeposit", tr("Confirm deposit"), question(tr("Send this deposit?"), rows, notes)) || !backend->startSendDeposit())
        unlocked.reset();
    updateDeposit();
}

void VaultsPage::depositSent(const VaultDeposit& deposit, const QString& txid, const QString& error)
{
    Q_UNUSED(deposit);
    unlocked.reset();
    if (!error.isEmpty()) {
        updateDeposit();
        fail(tr("Deposit"), tr("The deposit couldn't be sent: %1").arg(error));
        return;
    }
    depositAmount->clear();
    depositText->setProperty("result", tr("Sent: %1").arg(txid));
    updateDeposit();
}

//
// Spend
//

VaultSpend VaultsPage::formSpend(QString& problem, QStringList& missing) const
{
    VaultSpend spend;
    problem.clear();
    missing.clear();
    if (!backend || !featureStatus().usable()) {
        problem = backend ? featureStatus().text : tr("Loading...");
        return spend;
    }
    const VaultEntry* vault = findVault(spendVault->currentData().toString());
    if (!vault || vault->isEmpty()) {
        problem = tr("There is nothing in a token-controlled address yet.");
        return spend;
    }
    spend.vault = vault->address;
    spend.fFeeFromWallet = spendFeeFromWallet->isChecked();
    spend.fPsbt = spendPsbt->isChecked() && backend->hasPsbt();
    if (!vault->fOpens) {
        for (const VaultToken& token : vault->tokens) {
            if (token.place == VaultToken::Elsewhere)
                missing << token.name;
        }
        for (const QString& text : spendRoots->toPlainText().split('\n', QString::SkipEmptyParts)) {
            const QStringList parts = text.simplified().split(' ');
            if (parts.size() != 2 || !missing.contains(parts[0])) {
                problem = tr("This is not a token of the token-controlled address and its place: %1").arg(text.trimmed());
                return spend;
            }
            spend.roots[parts[0]] = parts[1];
        }
    }

    const VaultContent* content = nullptr;
    for (const VaultContent& entry : vault->contents) {
        if (entry.asset == spendAsset->currentData().toString().trimmed())
            content = &entry;
    }
    if (!content) {
        problem = tr("Choose what is taken out.");
        return spend;
    }
    spend.asset = content->asset;
    if (spendAmount->text().trimmed().isEmpty()) {
        problem = tr("Enter the amount.");
        return spend;
    }
    if (!AssetAmount::parse(spendAmount->text(), content->units, spend.amount) || spend.amount <= 0) {
        problem = tr("This is not an amount. It can have up to %1 decimals.").arg(content->units);
        return spend;
    }
    if (spend.amount > content->amount) {
        problem = tr("The token-controlled address has %1.").arg(contentText(*content, backend));
        return spend;
    }
    spend.to = spendTo->text().trimmed();
    if (spend.to.isEmpty())
        problem = tr("Enter the address that gets it.");
    else if (!backend->isValidAddress(spend.to))
        problem = tr("This is not an address.");
    else if (!vault->fOpens && vault->held() + spend.roots.size() < vault->required)
        problem = tr("The token-controlled address needs %1 tokens. Enter the places of at least %2 tokens of other holders.").arg(vault->required).arg(vault->required - vault->held());
    return spend;
}

void VaultsPage::dropPreparedSpend()
{
    preparedSpend = VaultSpend();
    preparedTransaction = VaultTransaction();
    spendView->clear();
}

void VaultsPage::updateSpend()
{
    const VaultEntry* vault = findVault(spendVault->currentData().toString());
    QList<QPair<QString, QString> > items;
    if (vault) {
        for (const VaultContent& content : vault->contents)
            items << (content.isCoin() ? qMakePair(tr("Coins"), QString(" ")) : qMakePair(content.asset, content.asset));
    }
    setItems(spendAsset, items);

    QString problem, available;
    QStringList missing;
    const VaultSpend spend = formSpend(problem, missing);
    if (vault) {
        for (const VaultContent& content : vault->contents) {
            if (content.asset == spendAsset->currentData().toString().trimmed())
                available = tr("In the token-controlled address: %1").arg(contentText(content, backend));
        }
    }
    spendAvailable->setText(available);
    buttonSpendAll->setEnabled(!available.isEmpty());
    spendMissing->setVisible(vault && !vault->fOpens);
    buttonFindTokens->setEnabled(!missing.isEmpty() && !backend->isWorking());

    // What was prepared only counts for what the form says
    if (!preparedTransaction.isNull() && !(spend == preparedSpend))
        dropPreparedSpend();

    const bool fWorking = backend && backend->isWorking();
    const bool fOpens = vault && vault->fOpens;
    buttonReviewSpend->setEnabled(problem.isEmpty() && fOpens && !fWorking);
    buttonReviewSpend->setVisible(!vault || fOpens);
    buttonProposal->setEnabled(problem.isEmpty() && !fWorking);
    buttonSendSpend->setVisible(!vault || fOpens);
    spendPsbt->setVisible(backend && backend->hasPsbt());
    buttonSendSpend->setEnabled(!preparedTransaction.isNull() && preparedTransaction.fComplete && !fWorking);
    if (problem.isEmpty())
        spendText->setProperty("result", QVariant());
    if (!spendText->property("result").toString().isEmpty())
        spendText->setText(spendText->property("result").toString());
    else if (!problem.isEmpty())
        spendText->setText(problem);
    else if (fWorking)
        spendText->setText(tr("Working..."));
    else if (backend->isWalletLocked() && fOpens)
        spendText->setText(tr("The wallet is locked. You are asked for the passphrase when you go on."));
    else
        spendText->setText(QString());

    QStringList warnings;
    if (vault && problem.isEmpty()) {
        if (!spend.asset.isEmpty() && backend->isTokenName(spend.asset)) {
            for (const VaultEntry& other : vaults) {
                if (!other.isEmpty() && other.names().contains(spend.asset))
                    warnings << tr("%1 opens the token-controlled address %2. Whoever gets the token can open it.").arg(spend.asset, vaultName(other));
            }
        }
        // A transaction must not be signed for more than it needs
        if (!preparedTransaction.isNull()) {
            for (const VaultTransaction::Input& input : preparedTransaction.vaultInputs()) {
                if (input.address != spend.vault) {
                    warnings << tr("To open this token-controlled address, a token leaves the token-controlled address %1 and returns to it.").arg(input.address);
                    break;
                }
            }
        }
    }
    warnings.removeDuplicates();
    setWarning(spendWarning, warnings.join("\n"));
}

void VaultsPage::spendAllClicked()
{
    const VaultEntry* vault = findVault(spendVault->currentData().toString());
    if (!vault)
        return;
    for (const VaultContent& content : vault->contents) {
        if (content.asset == spendAsset->currentData().toString().trimmed()) {
            if (content.isCoin())
                spendFeeFromWallet->setChecked(true); // nothing would be left for it
            spendAmount->setText(AssetAmount::format(content.amount, content.units));
        }
    }
}

void VaultsPage::reviewSpendClicked()
{
    QString problem;
    QStringList missing;
    const VaultSpend spend = formSpend(problem, missing);
    if (!backend || !problem.isEmpty() || !buttonReviewSpend->isEnabled())
        return;
    unlocked = backend->unlockWallet();
    if (!unlocked)
        return; // the user didn't want to
    dropPreparedSpend();
    if (!backend->startSpend(spend))
        unlocked.reset();
    updateSpend();
}

void VaultsPage::spendReady(const VaultSpend& spend, const VaultTransaction& transaction, const QString& error)
{
    unlocked.reset(); // it is signed
    QString problem;
    QStringList missing;
    const bool fSame = formSpend(problem, missing) == spend;
    if (error.isEmpty() && fSame) {
        preparedSpend = spend;
        preparedTransaction = transaction;
        spendView->setTransaction(transaction, backend);
    }
    updateSpend();
    if (!error.isEmpty())
        fail(tr("Spend from a token-controlled address"), tr("The transaction couldn't be created: %1").arg(error));
}

void VaultsPage::sendSpendClicked()
{
    updateSpend();
    if (!backend || !buttonSendSpend->isEnabled())
        return;
    QStringList notes;
    notes << tr("The tokens %1 move, which authorises every token-controlled input of the list. It can't be taken back.").arg([this]() {
        QStringList keys;
        for (const VaultTransaction::Input& input : preparedTransaction.inputs) {
            if (input.fKey)
                keys << input.asset;
        }
        return keys.join(", ");
    }());
    if (!spendWarning->text().isEmpty())
        notes << spendWarning->text();
    if (confirm("confirmSpend", tr("Confirm spending from a token-controlled address"), question(tr("Send this transaction?"), takenRows(preparedTransaction), notes)) && backend->startSend(preparedTransaction))
        fSendingSpend = true;
    updateSpend();
}

void VaultsPage::findTokensClicked()
{
    QString problem;
    QStringList missing;
    formSpend(problem, missing);
    if (backend && !missing.isEmpty() && backend->startFindTokens(missing))
        updateSpend();
}

void VaultsPage::tokensFound(const QMap<QString, QString>& places, const QString& error)
{
    QStringList lines;
    for (auto it = places.constBegin(); it != places.constEnd(); ++it)
        lines << it.key() + " " + it.value();
    if (!lines.isEmpty()) {
        // Not more than are needed: everybody who is asked has to sign
        const VaultEntry* vault = findVault(spendVault->currentData().toString());
        if (vault)
            lines = lines.mid(0, vault->required - vault->held());
        spendRoots->setPlainText(lines.join("\n"));
    }
    updateSpend();
    if (!error.isEmpty())
        fail(tr("Look for the tokens"), error);
    else if (lines.isEmpty())
        fail(tr("Look for the tokens"), tr("None of the tokens was found with a holder that can sign. They may be in token-controlled addresses, or have moved since the last block."));
}

void VaultsPage::proposalClicked()
{
    QString problem;
    QStringList missing;
    const VaultSpend spend = formSpend(problem, missing);
    if (backend && problem.isEmpty() && buttonProposal->isEnabled() && backend->startProposal(spend))
        updateSpend();
}

void VaultsPage::proposalReady(const VaultSpend& spend, const VaultTransaction& transaction, const QString& error)
{
    Q_UNUSED(spend);
    updateSpend();
    if (!error.isEmpty()) {
        fail(tr("Prepare for co-signers"), tr("The transaction couldn't be created: %1").arg(error));
        return;
    }
    cosignInput->clear();
    showCosign(transaction);
    cosignText->setProperty("result", tr("Prepared. Sign it if this wallet holds one of the tokens, then copy the text and send it to the other holders."));
    updateCosign();
    showTab(TAB_COSIGN);
}

//
// Co-sign
//

void VaultsPage::showCosign(const VaultTransaction& transaction)
{
    cosign = transaction;
    cosignConsent->setChecked(false);
    if (cosign.isNull())
        cosignView->clear();
    else
        cosignView->setTransaction(cosign, backend);
}

void VaultsPage::updateCosign()
{
    const bool fUsable = backend && featureStatus().usable();
    const bool fWorking = backend && backend->isWorking();
    const bool fInput = !cosignInput->toPlainText().trimmed().isEmpty();
    const bool fShown = !cosign.isNull();
    const QStringList keys = cosign.ownKeys();

    QString warning;
    if (fShown && !cosign.isKnown())
        warning = tr("This node doesn't know every input, so it can't tell what would be authorised. It won't sign this. Wait until it is synchronized, or ask the sender.");
    else if (fShown && !cosign.problem.isEmpty())
        warning = tr("The transaction is not valid: %1. It may miss tokens that have to move.").arg(cosign.problem);
    else if (fShown && !cosign.fComplete && !keys.isEmpty())
        warning = tr("Signing moves %1. That authorises every token-controlled input of the list (%2), not only the one you were told about.").arg(keys.join(", ")).arg(cosign.vaultInputs().size());
    setWarning(cosignWarning, warning);

    bool fSignable = false;
    for (const VaultTransaction::Input& input : cosign.inputs)
        fSignable = fSignable || (input.fMine && !input.fVault);
    const bool fSign = fUsable && fShown && cosign.isKnown() && !cosign.fComplete && fSignable && cosign.problem.isEmpty();
    cosignConsent->setVisible(fSign && !keys.isEmpty());
    buttonReview->setEnabled(fUsable && fInput && !fWorking);
    buttonCombine->setEnabled(fUsable && fInput && fShown && !fWorking);
    const bool fPsbt = backend && backend->hasPsbt();
    buttonOpenPsbt->setVisible(fPsbt);
    buttonSavePsbt->setVisible(fPsbt);
    buttonOpenPsbt->setEnabled(fUsable && !fWorking);
    buttonSavePsbt->setEnabled(fShown && cosign.fPsbt);
    buttonSign->setEnabled(fSign && !fWorking && (keys.isEmpty() || cosignConsent->isChecked()));
    buttonCopyCosign->setEnabled(fShown);
    buttonSendCosign->setEnabled(fUsable && fShown && cosign.fComplete && !fWorking);

    const QString result = cosignText->property("result").toString();
    if (fWorking)
        cosignText->setText(tr("Working..."));
    else if (!result.isEmpty())
        cosignText->setText(result);
    else if (fShown && !cosign.fComplete && !fSignable && cosign.isKnown())
        cosignText->setText(tr("This wallet can't add a signature: it holds none of the inputs."));
    else
        cosignText->setText(QString());
}

void VaultsPage::reviewClicked()
{
    if (!backend || !buttonReview->isEnabled())
        return;
    cosignText->setProperty("result", QVariant());
    if (backend->startReview(cosignInput->toPlainText()))
        updateCosign();
}

void VaultsPage::reviewReady(const VaultTransaction& transaction, const QString& error)
{
    showCosign(error.isEmpty() ? transaction : VaultTransaction());
    updateCosign();
    if (!error.isEmpty())
        fail(tr("Review"), error);
}

void VaultsPage::signClicked()
{
    updateCosign();
    if (!backend || !buttonSign->isEnabled())
        return;
    cosignText->setProperty("result", QVariant());
    unlocked = backend->unlockWallet();
    if (!unlocked)
        return; // the user didn't want to
    if (!backend->startSign(cosign))
        unlocked.reset();
    updateCosign();
}

void VaultsPage::signedReady(const VaultTransaction& transaction, const QString& error)
{
    unlocked.reset();
    if (error.isEmpty() && !transaction.isNull()) {
        showCosign(transaction);
        cosignInput->clear();
        cosignText->setProperty("result", transaction.fComplete ? tr("Completely signed. Any holder can send it now.") : tr("Signed. Copy the text and send it to the next holder."));
    }
    updateCosign();
    if (!error.isEmpty())
        fail(tr("Sign"), tr("The transaction couldn't be signed: %1").arg(error));
}

void VaultsPage::combineClicked()
{
    if (!backend || !buttonCombine->isEnabled())
        return;
    cosignText->setProperty("result", QVariant());
    if (backend->startCombine(cosign, cosignInput->toPlainText()))
        updateCosign();
}

void VaultsPage::copyCosignText()
{
    if (!cosign.isNull())
        GUIUtil::setClipboard(cosign.text);
}

void VaultsPage::sendCosignClicked()
{
    updateCosign();
    if (!backend || !buttonSendCosign->isEnabled())
        return;
    const QStringList notes(tr("It can't be taken back."));
    if (confirm("confirmCosign", tr("Confirm spending from a token-controlled address"), question(tr("Send this transaction?"), takenRows(cosign), notes)) && backend->startSend(cosign))
        fSendingSpend = false;
    updateCosign();
}

void VaultsPage::sent(const QString& txid, const QString& error)
{
    if (!error.isEmpty()) {
        updateSpend();
        updateCosign();
        fail(tr("Send"), tr("The transaction was refused: %1").arg(error));
        return;
    }
    if (fSendingSpend) {
        dropPreparedSpend();
        spendAmount->clear();
        spendText->setProperty("result", tr("Sent: %1").arg(txid));
    } else {
        showCosign(VaultTransaction());
        cosignInput->clear();
        cosignText->setProperty("result", tr("Sent: %1").arg(txid));
    }
    updateSpend();
    updateCosign();
}

void VaultsPage::savePsbtClicked()
{
    if (!backend || cosign.isNull() || !backend->hasPsbt())
        return;
    const QString name = GUIUtil::getSaveFileName(this, tr("Save partially signed transaction"), QString(), tr("Partially signed transaction (*.psbt)"), nullptr);
    if (name.isEmpty())
        return;
    QByteArray data;
    QString error;
    QFile file(name);
    if (!backend->toPsbt(cosign, data, error))
        fail(tr("Save file"), error);
    else if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size())
        fail(tr("Save file"), file.errorString());
}

void VaultsPage::openPsbtClicked()
{
    if (!backend || !backend->hasPsbt())
        return;
    const QString name = GUIUtil::getOpenFileName(this, tr("Open partially signed transaction"), QString(), tr("Partially signed transaction (*.psbt)"), nullptr);
    if (name.isEmpty())
        return;
    QFile file(name);
    QString text, error;
    if (!file.open(QIODevice::ReadOnly)) {
        fail(tr("Open file"), file.errorString());
    } else if (!backend->fromPsbt(file.readAll(), text, error)) {
        fail(tr("Open file"), error);
    } else {
        cosignInput->setPlainText(text);
        reviewClicked();
    }
}

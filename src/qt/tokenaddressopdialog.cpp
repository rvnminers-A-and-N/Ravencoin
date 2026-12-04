// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "tokenaddressopdialog.h"

#include "assetwidgets.h"
#include "assetworker.h"
#include "corejson.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"
#include "psbtdialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegExp>
#include <QSpinBox>
#include <QVBoxLayout>

#include <univalue.h>

using namespace AssetWidgets;

static void warn(QLabel* label, const QString& text)
{
    label->setText(text);
    label->setStyleSheet(STRING_LABEL_COLOR_WARNING);
}

CoreTokenAddressOpBackend::CoreTokenAddressOpBackend(const CoreCaller& caller) : call(caller)
{
}

QList<TokenAddressHolding> CoreTokenAddressOpBackend::fromList(const UniValue& value)
{
    QList<TokenAddressHolding> list;
    for (size_t i = 0; value.isArray() && i < value.size(); i++) {
        const UniValue& entry = value[i];
        TokenAddressHolding h;
        h.address = CoreJson::str(entry, "address");
        h.required = CoreJson::integer(entry, "nrequired");
        h.names = CoreJson::strings(find_value(entry, "owner_assets"));
        h.heldByWallet = CoreJson::strings(find_value(entry, "held_by_wallet"));
        h.balance = CoreJson::amount(entry, "balance", 0);
        const UniValue& assets = find_value(entry, "assets");
        if (assets.isObject()) {
            for (const std::string& key : assets.getKeys())
                h.assets[QString::fromStdString(key)] = CoreJson::amount(assets[key]);
        }
        if (!h.address.isEmpty())
            list << h;
    }
    return list;
}

bool CoreTokenAddressOpBackend::holdings(QList<TokenAddressHolding>& result, QString& error)
{
    UniValue reply;
    if (!call("listassetauthaddresses", UniValue(UniValue::VARR), reply, error))
        return false;
    result = fromList(reply);
    return true;
}

UniValue CoreTokenAddressOpBackend::params(const TokenAddressOp& op, bool fBroadcast)
{
    UniValue args(UniValue::VOBJ);
    const std::string name = op.name.trimmed().toStdString();
    const std::string to = op.to.trimmed().toStdString();
    if (op.op == "issue") {
        args.pushKV("asset_name", name);
        args.pushKV("qty", CoreJson::value(op.qty));
        args.pushKV("to_address", to);
        args.pushKV("units", op.units);
        args.pushKV("reissuable", UniValue(op.fReissuable));
        if (!op.ipfs.trimmed().isEmpty())
            args.pushKV("ipfs_hash", op.ipfs.trimmed().toStdString());
    } else if (op.op == "issueunique") {
        args.pushKV("root_name", name);
        UniValue tags(UniValue::VARR);
        for (const QString& tag : op.tags)
            tags.push_back(tag.toStdString());
        args.pushKV("asset_tags", tags);
        args.pushKV("to_address", to);
    } else if (op.op == "reissue") {
        args.pushKV("asset_name", name);
        args.pushKV("qty", CoreJson::value(op.qty));
        args.pushKV("to_address", to);
        args.pushKV("reissuable", UniValue(op.fReissuable));
        if (!op.ipfs.trimmed().isEmpty())
            args.pushKV("new_ipfs", op.ipfs.trimmed().toStdString());
    } else if (op.op == "tag" || op.op == "untag") {
        args.pushKV("tag_name", name);
        args.pushKV("address", to);
    } else if (op.op == "freeze" || op.op == "unfreeze") {
        args.pushKV("asset_name", name);
        args.pushKV("address", to);
    } else if (op.op == "freezeall" || op.op == "unfreezeall") {
        args.pushKV("asset_name", name);
    } else if (op.op == "message") {
        args.pushKV("channel", name);
        args.pushKV("ipfs_hash", op.ipfs.trimmed().toStdString());
    }
    UniValue options(UniValue::VOBJ);
    if (op.fFeeFromWallet)
        options.pushKV("fee_from", "wallet");
    if (!op.roots.isEmpty()) {
        UniValue roots(UniValue::VOBJ);
        for (auto it = op.roots.constBegin(); it != op.roots.constEnd(); ++it) {
            UniValue place(UniValue::VOBJ);
            place.pushKV("txid", it.value().section(':', 0, 0).toStdString());
            place.pushKV("vout", it.value().section(':', 1, 1).toInt());
            roots.pushKV(it.key().toStdString(), place);
        }
        options.pushKV("roots", roots);
    }
    if (!fBroadcast)
        options.pushKV("broadcast", UniValue(false));

    UniValue params(UniValue::VARR);
    params.push_back(op.address.trimmed().toStdString());
    params.push_back(op.op.toStdString());
    params.push_back(args);
    params.push_back(options);
    return params;
}

TokenAddressOpResult CoreTokenAddressOpBackend::fromResult(const UniValue& value)
{
    TokenAddressOpResult result;
    if (value.isStr()) {
        result.txid = QString::fromStdString(value.get_str());
        result.fComplete = true;
        return result;
    }
    // The form that Vaults > Co-sign reads
    UniValue text(UniValue::VOBJ);
    text.pushKV("hex", find_value(value, "hex"));
    text.pushKV("prevtxs", find_value(value, "prevtxs"));
    result.proposal = QString::fromStdString(text.write());
    result.fComplete = CoreJson::flag(value, "complete");
    result.required = CoreJson::strings(find_value(value, "required_tokens"));
    result.fee = CoreJson::amount(value, "fee", -1);
    return result;
}

bool CoreTokenAddressOpBackend::run(const TokenAddressOp& op, bool fBroadcast, TokenAddressOpResult& result, QString& error)
{
    UniValue reply;
    if (!call("walletassetauthop", params(op, fBroadcast), reply, error))
        return false;
    result = fromResult(reply);
    return true;
}

// The operations, with the label of the name field
struct OpInfo {
    const char* op;
    const char* title;
    const char* nameLabel;
    const char* namePlaceholder;
};
static const OpInfo OPS[] = {
    {"reissue", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Reissue an asset"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "&Asset:"), "ACME"},
    {"issue", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Issue a sub-asset"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "&Sub-asset:"), "ACME/SUB"},
    {"issueunique", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Issue unique assets"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "&Root asset:"), "ACME"},
    {"tag", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Tag an address"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "&Tag:"), "#KYC"},
    {"untag", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Remove a tag"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "&Tag:"), "#KYC"},
    {"freeze", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Freeze an address"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Restricted &asset:"), "$ACME"},
    {"unfreeze", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Unfreeze an address"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Restricted &asset:"), "$ACME"},
    {"freezeall", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Freeze all of an asset"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Restricted &asset:"), "$ACME"},
    {"unfreezeall", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Unfreeze all of an asset"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Restricted &asset:"), "$ACME"},
    {"message", QT_TRANSLATE_NOOP("TokenAddressOpDialog", "Send a message"), QT_TRANSLATE_NOOP("TokenAddressOpDialog", "&Channel:"), "ACME!"},
};

QString TokenAddressOpDialog::tokenFor(const QString& op, const QString& rawName)
{
    const QString name = rawName.trimmed();
    if (name.isEmpty())
        return QString();
    if (op == "tag" || op == "untag")
        return name;                                    // the qualifier itself
    if (op == "message")
        return name;                                    // an owner token or a channel
    if (op == "issue")
        return name.section('/', 0, -2) + "!";          // the parent's owner token
    QString base = name;
    if (base.startsWith('$'))
        base = base.mid(1);
    return base + "!";
}

bool TokenAddressOpDialog::parseRoots(const QString& text, QMap<QString, QString>& roots, QString& error)
{
    roots.clear();
    for (const QString& rawLine : text.split('\n')) {
        const QString line = rawLine.simplified();
        if (line.isEmpty() || line.endsWith(':') || line == "...")
            continue;   // the heading and the end of what Vaults > Co-sign shows
        const QStringList words = line.split(' ');
        if (words.size() != 2 || !words[0].endsWith('!') || !QRegExp("[0-9a-fA-F]{64}:[0-9]+").exactMatch(words[1])) {
            error = tr("\"%1\" is not a token and its place (NAME! transaction:number).").arg(line);
            return false;
        }
        roots[words[0]] = words[1];
    }
    return true;
}

TokenAddressOpDialog::TokenAddressOpDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent), worker(new AssetWorker(this))
{
    setObjectName("tokenAddressOpDialog");
    setWindowTitle(tr("Use a token at a token-controlled address"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("tokenOpIntro", this);
    intro->setText(tr("An owner token or a tag held at a token-controlled address can still be used: it leaves the address and "
                      "returns to it in the same transaction. The tokens that open the address authorise it. If this wallet doesn't "
                      "hold enough of them, prepare the transaction here and let the other holders sign it in Vaults > Co-sign."));
    layout->addWidget(intro);

    form = new QFormLayout();
    address = new QComboBox(this);
    address->setObjectName("tokenOpAddress");
    address->setEditable(true);
    address->setFont(GUIUtil::fixedPitchFont());
    addRow(form, tr("Token-controlled a&ddress:"), address);
    holding = text("tokenOpHolding", this);
    form->addRow(QString(), holding);
    operation = new QComboBox(this);
    operation->setObjectName("tokenOpOperation");
    for (const OpInfo& info : OPS)
        operation->addItem(tr(info.title), QString(info.op));
    addRow(form, tr("&Operation:"), operation);
    name = line("tokenOpName", QString(), this, false);
    addRow(form, tr("&Asset:"), name);
    qty = line("tokenOpQty", "100", this, false);
    addRow(form, tr("&Quantity:"), qty);
    units = new QSpinBox(this);
    units->setObjectName("tokenOpUnits");
    units->setRange(0, 8);
    addRow(form, tr("Deci&mals:"), units);
    reissuable = new QCheckBox(tr("Can be reiss&ued later"), this);
    reissuable->setObjectName("tokenOpReissuable");
    reissuable->setChecked(true);
    form->addRow(QString(), reissuable);
    tags = line("tokenOpTags", tr("SEAT-1 SEAT-2"), this, false);
    addRow(form, tr("Unique ta&gs:"), tags);
    to = line("tokenOpTo", tr("An address"), this);
    addRow(form, tr("Recei&ving address:"), to);
    ipfs = line("tokenOpIpfs", tr("Optional"), this);
    addRow(form, tr("&IPFS hash or txid:"), ipfs);
    feeFromWallet = new QCheckBox(tr("Pay the burn and the fee from this wa&llet, not from the address"), this);
    feeFromWallet->setObjectName("tokenOpFeeFromWallet");
    form->addRow(QString(), feeFromWallet);
    roots = new QPlainTextEdit(this);
    roots->setObjectName("tokenOpRoots");
    roots->setTabChangesFocus(true);
    roots->setFont(GUIUtil::fixedPitchFont());
    roots->setPlaceholderText(tr("Only if other holders sign: their tokens and places, one per line (NAME! transaction:number), as Vaults > Co-sign copies them"));
    roots->setAccessibleName(tr("Tokens of other holders"));
    roots->setFixedHeight(roots->fontMetrics().lineSpacing() * 3 + 12);
    addRow(form, tr("To&kens of other holders:"), roots);
    layout->addLayout(form);

    hint = text("tokenOpHint", this);
    layout->addWidget(hint);
    result = text("tokenOpResult", this);
    layout->addWidget(result);
    proposal = new QPlainTextEdit(this);
    proposal->setObjectName("tokenOpProposal");
    proposal->setReadOnly(true);
    proposal->setTabChangesFocus(true);
    proposal->setFont(GUIUtil::fixedPitchFont());
    proposal->setAccessibleName(tr("Transaction for the other holders"));
    proposal->hide();
    layout->addWidget(proposal, 1);

    QHBoxLayout* buttons = new QHBoxLayout();
    buttonPrepare = button("buttonTokenOpPrepare", tr("&Prepare for co-signers"), tr("Sign what this wallet can, and show the transaction for the other holders. Nothing is sent."), this);
    buttonCopy = button("buttonTokenOpCopy", tr("Cop&y text"), tr("Copy the prepared transaction for the other holders"), this);
    buttonCosign = button("buttonTokenOpCosign", tr("Open in Co-sig&n"), tr("Show the prepared transaction in Vaults > Co-sign"), this);
    buttonSend = button("buttonTokenOpSend", tr("S&end..."), tr("Ask, then sign and send it. This wallet's tokens must authorise it alone."), this);
    QPushButton* close = button("buttonTokenOpClose", tr("Close"), tr("Close this window"), this);
    if (platformStyle && platformStyle->getImagesOnButtons())
        buttonSend->setIcon(platformStyle->SingleColorIcon(":/icons/send"));
    buttons->addWidget(buttonPrepare);
    buttons->addWidget(buttonCopy);
    buttons->addWidget(buttonCosign);
    buttons->addStretch();
    buttons->addWidget(buttonSend);
    buttons->addWidget(close);
    layout->addLayout(buttons);

    connect(operation, SIGNAL(currentIndexChanged(int)), this, SLOT(opChanged()));
    connect(address, SIGNAL(currentTextChanged(QString)), this, SLOT(addressChanged()));
    for (QLineEdit* edit : {name, qty, to, tags, ipfs})
        connect(edit, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(roots, SIGNAL(textChanged()), this, SLOT(inputChanged()));
    connect(buttonSend, SIGNAL(clicked()), this, SLOT(sendClicked()));
    connect(buttonPrepare, SIGNAL(clicked()), this, SLOT(prepareClicked()));
    connect(buttonCopy, &QPushButton::clicked, [this]() { GUIUtil::setClipboard(proposal->toPlainText()); });
    connect(buttonCosign, &QPushButton::clicked, [this]() { Q_EMIT cosignRequested(proposal->toPlainText()); });
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(720, 640);
    opChanged();
}

void TokenAddressOpDialog::setBackend(TokenAddressOpBackend* _backend)
{
    backend = _backend;
    if (!backend)
        return;
    TokenAddressOpBackend* b = backend;
    worker->start([b, this]() -> AssetWorker::Result {
        QList<TokenAddressHolding> list;
        QString error;
        const bool fOk = b->holdings(list, error);
        return [this, fOk, list, error]() {
            if (!fOk) {
                warn(result, error);
            } else {
                holdingList = list;
                const QString typed = address->currentText();
                address->blockSignals(true);
                address->clear();
                for (const TokenAddressHolding& h : list) {
                    if (!h.assets.isEmpty())   // something to use is held there
                        address->addItem(h.address);
                }
                address->setCurrentText(typed.isEmpty() && address->count() ? address->itemText(0) : typed);
                address->blockSignals(false);
                if (address->count() == 0)
                    result->setText(tr("No token-controlled address of this wallet holds a token. Send an owner token or a tag to one first."));
            }
            addressChanged();
        };
    });
}

bool TokenAddressOpDialog::isWorking() const
{
    return worker->isWorking();
}

void TokenAddressOpDialog::showHolding()
{
    const QString a = address->currentText().trimmed();
    for (const TokenAddressHolding& h : holdingList) {
        if (h.address != a)
            continue;
        QStringList held;
        for (auto it = h.assets.constBegin(); it != h.assets.constEnd(); ++it)
            held << it.key();
        holding->setText(tr("Opened by %1 of %2; this wallet holds %3. Held there: %4.")
                             .arg(h.required).arg(h.names.join(", "))
                             .arg(h.heldByWallet.isEmpty() ? tr("none") : h.heldByWallet.join(", "))
                             .arg(held.isEmpty() ? tr("nothing but coins") : held.join(", ")));
        return;
    }
    holding->setText(a.isEmpty() ? QString() : tr("Not a token-controlled address of this wallet."));
}

void TokenAddressOpDialog::addressChanged()
{
    showHolding();
    inputChanged();
}

void TokenAddressOpDialog::opChanged()
{
    const QString op = operation->currentData().toString();
    for (const OpInfo& info : OPS) {
        if (op == info.op) {
            if (QLabel* label = qobject_cast<QLabel*>(form->labelForField(name)))
                label->setText(tr(info.nameLabel));
            name->setPlaceholderText(info.namePlaceholder);
        }
    }
    const bool fIssue = op == "issue" || op == "reissue";
    auto show = [this](QWidget* field, bool fShow) {
        field->setVisible(fShow);
        if (QWidget* label = form->labelForField(field))
            label->setVisible(fShow);
    };
    show(qty, fIssue);
    show(units, op == "issue");
    show(reissuable, fIssue);
    show(tags, op == "issueunique");
    show(to, op != "freezeall" && op != "unfreezeall" && op != "message");
    show(ipfs, op == "issue" || op == "reissue" || op == "message");
    if (QLabel* label = qobject_cast<QLabel*>(form->labelForField(to)))
        label->setText(op == "issue" || op == "reissue" || op == "issueunique" ? tr("Recei&ving address:") : tr("Address to &change:"));
    if (QLabel* label = qobject_cast<QLabel*>(form->labelForField(ipfs)))
        label->setText(op == "message" ? tr("&Message (IPFS hash or txid):") : tr("&IPFS hash or txid:"));
    inputChanged();
}

bool TokenAddressOpDialog::currentOp(TokenAddressOp& op, QString& error) const
{
    op.address = address->currentText().trimmed();
    op.op = operation->currentData().toString();
    op.name = name->text().trimmed();
    op.to = to->text().trimmed();
    op.ipfs = ipfs->text().trimmed();
    op.units = units->value();
    op.fReissuable = reissuable->isChecked();
    op.fFeeFromWallet = feeFromWallet->isChecked();
    op.tags = tags->text().split(QRegExp("[\\s,]+"), QString::SkipEmptyParts);
    if (op.address.isEmpty()) {
        error = tr("Choose a token-controlled address.");
        return false;
    }
    if (op.name.isEmpty()) {
        error = tr("Enter the name.");
        return false;
    }
    if (op.op == "issue" && !op.name.contains('/')) {
        error = tr("A sub-asset name has the parent, a slash and its own name: %1/NAME.").arg(op.name);
        return false;
    }
    if ((op.op == "tag" || op.op == "untag") && !op.name.startsWith('#')) {
        error = tr("A tag starts with #.");
        return false;
    }
    if (op.op.contains("freeze") && !op.name.startsWith('$')) {
        error = tr("Freezes are for restricted assets, whose names start with $.");
        return false;
    }
    if (op.op == "issue" || op.op == "reissue") {
        CAmount amount = 0;
        if (!ParseFixedPoint(qty->text().trimmed().toStdString(), 8, &amount) || amount <= 0) {
            error = tr("Enter a quantity.");
            return false;
        }
        op.qty = amount;
    }
    if (op.op == "issueunique" && op.tags.isEmpty()) {
        error = tr("Enter at least one unique tag.");
        return false;
    }
    if (to->isVisible() && op.to.isEmpty() && op.op != "freezeall" && op.op != "unfreezeall" && op.op != "message") {
        error = tr("Enter the address.");
        return false;
    }
    if (op.op == "message" && op.ipfs.isEmpty()) {
        error = tr("Enter the IPFS hash or txid of the message.");
        return false;
    }
    if (!parseRoots(roots->toPlainText(), op.roots, error))
        return false;
    return true;
}

void TokenAddressOpDialog::inputChanged()
{
    TokenAddressOp op;
    QString error;
    const bool fValid = currentOp(op, error);
    const bool fIdle = backend && !worker->isWorking();
    buttonSend->setEnabled(fIdle && fValid);
    buttonPrepare->setEnabled(fIdle && fValid);
    buttonCopy->setEnabled(!proposal->toPlainText().isEmpty());
    buttonCosign->setEnabled(!proposal->toPlainText().isEmpty());
    const QString token = tokenFor(op.op, name->text());
    hint->setText(fValid ? tr("Uses %1, held at the address; it comes back to it.").arg(token) : error);
}

void TokenAddressOpDialog::run(bool fBroadcast)
{
    TokenAddressOp op;
    QString error;
    if (!backend || worker->isWorking())
        return;
    if (!currentOp(op, error)) {
        warn(result, error);
        return;
    }
    if (fBroadcast) {
        const QString token = tokenFor(op.op, op.name);
        QList<QPair<QString, QString> > rows;
        rows << qMakePair(tr("Operation"), operation->currentText()) << qMakePair(tr("Name"), op.name)
             << qMakePair(tr("From the address"), op.address) << qMakePair(tr("Token used"), token);
        if (!op.to.isEmpty())
            rows << qMakePair(tr("Address"), op.to);
        const QString text = question(tr("Use %1?").arg(token), rows,
                                      QStringList() << tr("The burn and the fee come from %1.").arg(op.fFeeFromWallet ? tr("this wallet") : tr("the address")));
        if (QMessageBox::question(this, tr("Use a token at a token-controlled address"), text, QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;
    }
    TokenAddressOpBackend* b = backend;
    result->setStyleSheet(QString());
    result->setText(fBroadcast ? tr("Sending...") : tr("Preparing..."));
    worker->start([b, op, fBroadcast, this]() -> AssetWorker::Result {
        TokenAddressOpResult r;
        QString error;
        const bool fOk = b->run(op, fBroadcast, r, error);
        return [this, fOk, r, error, fBroadcast]() {
            if (!fOk) {
                warn(result, (fBroadcast ? tr("Not sent: %1") : tr("Not prepared: %1")).arg(error));
            } else if (fBroadcast) {
                proposal->clear();
                proposal->hide();
                result->setText(tr("Sent: %1").arg(r.txid));
            } else {
                proposal->setPlainText(r.proposal);
                proposal->show();
                result->setText(r.fComplete ? tr("This wallet signed it completely; it can be sent from Vaults > Co-sign. Nothing is sent yet.")
                                            : tr("Signed by this wallet as far as it can. %1 must authorise it: send this text to the other holders, or open it in Co-sign. Nothing is sent yet.")
                                                  .arg(r.required.join(", ")));
            }
            inputChanged();
        };
    });
    inputChanged();
}

void TokenAddressOpDialog::sendClicked()
{
    run(true);
}

void TokenAddressOpDialog::prepareClicked()
{
    run(false);
}

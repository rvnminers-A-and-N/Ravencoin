// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "multisigdialog.h"

#include "assetwidgets.h"
#include "assetworker.h"
#include "corejson.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"

#include "utilstrencodings.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QVBoxLayout>

#include <univalue.h>

using namespace AssetWidgets;

//! The most keys a standard P2SH multisig script can have
static const int MAX_MULTISIG_KEYS = 15;

QString MultisigSetup::toText() const
{
    UniValue object(UniValue::VOBJ), array(UniValue::VARR);
    object.pushKV("required", required);
    for (const QString& key : keys)
        array.push_back(key.toStdString());
    object.pushKV("keys", array);
    if (!address.isEmpty())
        object.pushKV("address", address.toStdString());
    if (!redeemScript.isEmpty())
        object.pushKV("redeemScript", redeemScript.toStdString());
    if (!label.isEmpty())
        object.pushKV("label", label.toStdString());
    return QString::fromStdString(object.write(2));
}

bool MultisigSetup::fromText(const QString& text, MultisigSetup& setup, QString& error)
{
    UniValue object;
    if (!object.read(text.trimmed().toStdString()) || !object.isObject()) {
        error = QObject::tr("This is not a multisig setup (a JSON object with \"required\" and \"keys\")");
        return false;
    }
    const UniValue& required = find_value(object, "required");
    const UniValue& keys = find_value(object, "keys");
    if (!required.isNum() || !keys.isArray() || keys.empty()) {
        error = QObject::tr("The setup needs \"required\" and \"keys\"");
        return false;
    }
    for (size_t i = 0; i < keys.size(); i++) {
        if (!keys[i].isStr()) {
            error = QObject::tr("The keys of the setup have to be text");
            return false;
        }
    }
    MultisigSetup read;
    read.required = required.get_int();
    read.keys = CoreJson::strings(keys);
    read.address = CoreJson::str(object, "address");
    read.redeemScript = CoreJson::str(object, "redeemScript");
    read.label = CoreJson::str(object, "label");
    if (read.required < 1 || read.required > read.keys.size() || read.keys.size() != (int)keys.size()) {
        error = QObject::tr("The setup needs between 1 and %1 signatures").arg(keys.size());
        return false;
    }
    setup = read;
    return true;
}

CoreMultisigBackend::CoreMultisigBackend(const CoreCaller& caller) : call(caller)
{
}

bool CoreMultisigBackend::ownKey(QString& pubkey, QString& error)
{
    UniValue address, info;
    if (!call("getnewaddress", UniValue(UniValue::VARR), address, error))
        return false;
    UniValue params(UniValue::VARR);
    params.push_back(address);
    if (!call("validateaddress", params, info, error))
        return false;
    pubkey = CoreJson::str(info, "pubkey");
    if (pubkey.isEmpty()) {
        error = QObject::tr("The wallet gave no public key");
        return false;
    }
    return true;
}

bool CoreMultisigBackend::create(MultisigSetup& setup, bool fRescan, QString& error)
{
    UniValue keys(UniValue::VARR);
    for (const QString& key : setup.keys)
        keys.push_back(key.toStdString());
    UniValue params(UniValue::VARR), made, added, imported;
    params.push_back(setup.required);
    params.push_back(keys);
    if (!call("createmultisig", params, made, error))
        return false;
    const QString address = CoreJson::str(made, "address");
    const QString script = CoreJson::str(made, "redeemScript");
    if (!setup.address.isEmpty() && setup.address != address) {
        error = QObject::tr("These keys make %1, not %2 as the setup says. Is the order of the keys the same?").arg(address, setup.address);
        return false;
    }
    UniValue addParams(UniValue::VARR);
    addParams.push_back(setup.required);
    addParams.push_back(keys);
    addParams.push_back(setup.label.toStdString());
    if (!call("addmultisigaddress", addParams, added, error))
        return false;
    // Watch it, so that its coins count and Send can spend them through PSBT
    UniValue importParams(UniValue::VARR);
    importParams.push_back(script.toStdString());
    importParams.push_back(setup.label.toStdString());
    importParams.push_back(UniValue(fRescan));
    importParams.push_back(UniValue(true));
    if (!call("importaddress", importParams, imported, error))
        return false;
    setup.address = address;
    setup.redeemScript = script;
    return true;
}

MultisigDialog::MultisigDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent), worker(new AssetWorker(this))
{
    setObjectName("multisigDialog");
    setWindowTitle(tr("Multisig address"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("multisigIntro", this);
    intro->setText(tr("An address that needs several signatures to spend from, for example 2 of 3. Every signer adds the same keys in "
                      "the same order. To spend: Send > Create unsigned makes a PSBT, each signer signs it in File > Load PSBT, the "
                      "last one sends it."));
    layout->addWidget(intro);

    QFormLayout* form = new QFormLayout();
    required = new QSpinBox(this);
    required->setObjectName("multisigRequired");
    required->setRange(1, MAX_MULTISIG_KEYS);
    required->setValue(2);
    addRow(form, tr("Signatures &needed:"), required);
    keys = new QPlainTextEdit(this);
    keys->setObjectName("multisigKeys");
    keys->setTabChangesFocus(true);
    keys->setPlaceholderText(tr("The public keys of all signers, one per line"));
    keys->setFont(GUIUtil::fixedPitchFont());
    keys->setFixedHeight(keys->fontMetrics().lineSpacing() * 6);
    addRow(form, tr("Public &keys:"), keys);
    label = line("multisigLabel", tr("Optional"), this, false);
    addRow(form, tr("La&bel:"), label);
    rescan = new QCheckBox(tr("L&ook for its past payments (rescans the chain, can take long)"), this);
    rescan->setObjectName("multisigRescan");
    form->addRow(QString(), rescan);
    layout->addLayout(form);
    summary = text("multisigSummary", this);
    layout->addWidget(summary);

    setupText = new QPlainTextEdit(this);
    setupText->setObjectName("multisigSetup");
    setupText->setAccessibleName(tr("Setup for the other signers"));
    setupText->setReadOnly(true);
    setupText->setFont(GUIUtil::fixedPitchFont());
    setupText->setVisible(false);
    layout->addWidget(setupText, 1);
    result = text("multisigResult", this);
    layout->addWidget(result);

    QHBoxLayout* buttons = new QHBoxLayout();
    buttonOwnKey = button("buttonOwnKey", tr("&Add a key of this wallet"), tr("Add a new public key of this wallet to the list"), this);
    QPushButton* buttonPaste = button("buttonPasteSetup", tr("&Paste setup"), tr("Fill in a setup that another signer copied"), this);
    buttonCreate = button("buttonCreateMultisig", tr("&Create"), tr("Make the address and watch it in this wallet"), this);
    buttonCopy = button("buttonCopySetup", tr("Cop&y setup"), tr("Copy what the other signers need"), this);
    QPushButton* close = button("buttonCloseMultisig", tr("Close"), tr("Close this window"), this);
    buttonCopy->setVisible(false);
    if (platformStyle->getImagesOnButtons()) {
        buttonOwnKey->setIcon(platformStyle->SingleColorIcon(":/icons/add"));
        buttonCopy->setIcon(platformStyle->SingleColorIcon(":/icons/editcopy"));
    }
    buttons->addWidget(buttonOwnKey);
    buttons->addWidget(buttonPaste);
    buttons->addStretch();
    buttons->addWidget(buttonCreate);
    buttons->addWidget(buttonCopy);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(required, SIGNAL(valueChanged(int)), this, SLOT(inputChanged()));
    connect(keys, SIGNAL(textChanged()), this, SLOT(inputChanged()));
    connect(buttonOwnKey, SIGNAL(clicked()), this, SLOT(addOwnKey()));
    connect(buttonPaste, SIGNAL(clicked()), this, SLOT(pasteSetup()));
    connect(buttonCreate, SIGNAL(clicked()), this, SLOT(createClicked()));
    connect(buttonCopy, SIGNAL(clicked()), this, SLOT(copySetup()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(700, 520);
    inputChanged();
}

void MultisigDialog::setBackend(MultisigBackend* _backend)
{
    backend = _backend;
    inputChanged();
}

bool MultisigDialog::isWorking() const
{
    return worker->isWorking();
}

QStringList MultisigDialog::parseKeys(const QString& text)
{
    QStringList result;
    for (const QString& key : text.split(QRegularExpression("[\\s,;]+"), QString::SkipEmptyParts)) {
        const QString k = key.trimmed().remove('"');
        if (!k.isEmpty() && !result.contains(k))
            result << k;
    }
    return result;
}

void MultisigDialog::showResult(const QString& text, bool fError)
{
    result->setText(text);
    result->setStyleSheet(fError ? STRING_LABEL_COLOR_WARNING : QString());
}

void MultisigDialog::inputChanged()
{
    const QStringList list = parseKeys(keys->toPlainText());
    QString problem;
    for (const QString& key : list) {
        const std::string k = key.toStdString();
        if (!IsHex(k) || !((k.size() == 66 && (k.substr(0, 2) == "02" || k.substr(0, 2) == "03")) || (k.size() == 130 && k.substr(0, 2) == "04"))) {
            problem = tr("%1 is not a public key in hex.").arg(key.left(20));
            break;
        }
    }
    if (problem.isEmpty() && list.size() > MAX_MULTISIG_KEYS)
        problem = tr("At most %1 keys.").arg(MAX_MULTISIG_KEYS);
    if (problem.isEmpty() && !list.isEmpty() && required->value() > list.size())
        problem = tr("%1 signatures of %2 keys can't be made.").arg(required->value()).arg(list.size());
    const bool fValid = problem.isEmpty() && list.size() >= 2;
    summary->setText(!problem.isEmpty() ? problem : list.size() < 2 ? tr("Add at least two keys.") : tr("%1 of %2: any %1 of these keys can spend.").arg(required->value()).arg(list.size()));
    summary->setStyleSheet(problem.isEmpty() ? QString() : STRING_LABEL_COLOR_WARNING);
    const bool fIdle = backend && !worker->isWorking();
    buttonOwnKey->setEnabled(fIdle);
    buttonCreate->setEnabled(fIdle && fValid);
}

void MultisigDialog::addOwnKey()
{
    if (!backend)
        return;
    QString pubkey, error;
    if (!backend->ownKey(pubkey, error)) {
        showResult(tr("No key: %1").arg(error), true);
        return;
    }
    QString text = keys->toPlainText().trimmed();
    keys->setPlainText(text.isEmpty() ? pubkey : text + "\n" + pubkey);
    showResult(tr("Added a key of this wallet. Give it to the other signers."), false);
}

void MultisigDialog::pasteSetup()
{
    MultisigSetup setup;
    QString error;
    if (!MultisigSetup::fromText(QApplication::clipboard()->text(), setup, error)) {
        showResult(error, true);
        return;
    }
    current = setup;
    required->setValue(setup.required);
    keys->setPlainText(setup.keys.join("\n"));
    label->setText(setup.label);
    rescan->setChecked(true);
    showResult(setup.address.isEmpty() ? tr("Filled in.") : tr("Filled in; it should make %1.").arg(setup.address), false);
}

void MultisigDialog::createClicked()
{
    if (!backend || worker->isWorking())
        return;
    MultisigSetup setup;
    setup.required = required->value();
    setup.keys = parseKeys(keys->toPlainText());
    setup.label = label->text().trimmed();
    // An address that came with a pasted setup is checked
    if (current.keys == setup.keys && current.required == setup.required)
        setup.address = current.address;
    const bool fRescan = rescan->isChecked();
    MultisigBackend* b = backend;
    showResult(fRescan ? tr("Making the address and looking for past payments...") : tr("Making the address..."), false);
    worker->start([b, setup, fRescan, this]() -> AssetWorker::Result {
        MultisigSetup made = setup;
        QString error;
        const bool fOk = b->create(made, fRescan, error);
        return [this, fOk, made, error]() {
            if (!fOk) {
                showResult(tr("Not made: %1").arg(error), true);
            } else {
                current = made;
                setupText->setPlainText(made.toText());
                setupText->setVisible(true);
                buttonCopy->setVisible(true);
                showResult(tr("%1 is watched in this wallet now. Copy the setup to the other signers.").arg(made.address), false);
            }
            inputChanged();
        };
    });
    inputChanged();
}

void MultisigDialog::copySetup()
{
    GUIUtil::setClipboard(setupText->toPlainText());
}

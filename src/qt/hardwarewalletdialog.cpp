// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "hardwarewalletdialog.h"

#include "assetwidgets.h"
#include "assetworker.h"
#include "addressreuse.h"
#include "corejson.h"
#include "guiconstants.h"
#include "platformstyle.h"

#include "base58.h"
#include "chainparams.h"
#include "hash.h"
#include "psbt.h"
#include "pubkey.h"
#include "utilstrencodings.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>

#include <univalue.h>

using namespace AssetWidgets;

static const char* const SETTING_SIGNER = "strExternalSigner";
static const char* const DEST_KEY = "hw";

ExternalSigner::ExternalSigner(const SignerRunner& runner, const QString& _chain) : run(runner), chain(_chain)
{
}

QString ExternalSigner::chainName()
{
    const std::string network = GetParams().NetworkIDString();
    return network == "main" ? "main" : network == "regtest" ? "regtest" : "test";
}

/** A command line in words: spaces separate them, double quotes keep them together */
static QStringList SplitCommand(const QString& command)
{
    QStringList words;
    QString word;
    bool fQuoted = false, fWord = false;
    for (const QChar c : command) {
        if (c == '"') {
            fQuoted = !fQuoted;
            fWord = true;
        } else if (c.isSpace() && !fQuoted) {
            if (fWord)
                words << word;
            word.clear();
            fWord = false;
        } else {
            word += c;
            fWord = true;
        }
    }
    if (fWord)
        words << word;
    return words;
}

SignerRunner ExternalSigner::processRunner(const QString& command, int timeoutMs)
{
    const QStringList words = SplitCommand(command);
    return [words, timeoutMs](const QStringList& args, QByteArray& out, QString& error) {
        if (words.isEmpty()) {
            error = QObject::tr("No signer program is set");
            return false;
        }
        QProcess process;
        process.start(words.first(), words.mid(1) + args);
        if (!process.waitForStarted(10000)) {
            error = QObject::tr("The signer program can't be started: %1").arg(process.errorString());
            return false;
        }
        process.closeWriteChannel();
        if (!process.waitForFinished(timeoutMs)) {
            process.kill();
            process.waitForFinished(1000);
            error = QObject::tr("The signer program gave no answer in time");
            return false;
        }
        out = process.readAllStandardOutput();
        if (process.exitStatus() != QProcess::NormalExit || (process.exitCode() != 0 && out.trimmed().isEmpty())) {
            error = QObject::tr("The signer program failed: %1").arg(QString::fromUtf8(process.readAllStandardError()).trimmed().left(300));
            return false;
        }
        return true;
    };
}

bool ExternalSigner::call(const QString& fingerprint, const QStringList& args, UniValue& reply, QString& error)
{
    QStringList all;
    if (!fingerprint.isEmpty())
        all << "--fingerprint" << fingerprint;
    all << "--chain" << chain << args;
    QByteArray out;
    if (!run(all, out, error))
        return false;
    if (!reply.read(out.trimmed().toStdString())) {
        error = QObject::tr("The signer program gave no JSON: %1").arg(QString::fromUtf8(out).trimmed().left(200));
        return false;
    }
    if (reply.isObject() && find_value(reply, "error").isStr()) {
        error = CoreJson::str(reply, "error");
        return false;
    }
    return true;
}

bool ExternalSigner::enumerate(QList<SignerDevice>& devices, QString& error)
{
    UniValue reply;
    if (!call(QString(), {"enumerate"}, reply, error))
        return false;
    if (!reply.isArray()) {
        error = QObject::tr("The signer program did not list devices");
        return false;
    }
    devices.clear();
    for (size_t i = 0; i < reply.size(); i++) {
        SignerDevice device;
        device.fingerprint = CoreJson::str(reply[i], "fingerprint");
        device.model = CoreJson::str(reply[i], "model");
        if (device.model.isEmpty())
            device.model = CoreJson::str(reply[i], "type");
        device.error = CoreJson::str(reply[i], "error");
        devices << device;
    }
    return true;
}

bool ExternalSigner::getxpub(const QString& fingerprint, const QString& path, QString& xpub, QString& error)
{
    UniValue reply;
    if (!call(fingerprint, {"getxpub", path}, reply, error))
        return false;
    xpub = CoreJson::str(reply, "xpub");
    if (xpub.isEmpty())
        error = QObject::tr("The device gave no extended public key");
    return !xpub.isEmpty();
}

bool ExternalSigner::signtx(const QString& fingerprint, const QString& psbt, QString& signedPsbt, QString& error)
{
    UniValue reply;
    if (!call(fingerprint, {"signtx", psbt}, reply, error))
        return false;
    signedPsbt = CoreJson::str(reply, "psbt");
    if (signedPsbt.isEmpty())
        error = QObject::tr("The device gave no PSBT back");
    return !signedPsbt.isEmpty();
}

bool ExternalSigner::displayaddress(const QString& fingerprint, const QString& path, QString& address, QString& error)
{
    UniValue reply;
    if (!call(fingerprint, {"displayaddress", "--path", path}, reply, error))
        return false;
    address = CoreJson::str(reply, "address");
    return true;
}

QString DeviceKeys::accountPath(int coinType, int account)
{
    return QString("m/44'/%1'/%2'").arg(coinType).arg(account);
}

bool DeviceKeys::parsePath(const QString& path, std::vector<uint32_t>& numbers)
{
    numbers.clear();
    const QStringList parts = path.split('/');
    if (parts.isEmpty() || parts.first() != "m")
        return false;
    for (int i = 1; i < parts.size(); i++) {
        QString part = parts[i];
        uint32_t hardened = 0;
        if (part.endsWith('\'') || part.endsWith('h') || part.endsWith('H')) {
            hardened = 0x80000000;
            part.chop(1);
        }
        bool fOk = false;
        const uint32_t n = part.toUInt(&fOk);
        if (!fOk || n >= 0x80000000)
            return false;
        numbers.push_back(n | hardened);
    }
    return true;
}

bool DeviceKeys::decodeBase58Check(const QString& text, std::vector<unsigned char>& data)
{
    // DecodeBase58Check of base58.h is declared inline, so it can't be called from here
    std::vector<unsigned char> raw;
    if (!DecodeBase58(text.trimmed().toStdString(), raw) || raw.size() < 4)
        return false;
    const uint256 hash = Hash(raw.begin(), raw.end() - 4);
    if (memcmp(hash.begin(), &raw[raw.size() - 4], 4) != 0)
        return false;
    data.assign(raw.begin(), raw.end() - 4);
    return true;
}

bool DeviceKeys::derive(const QString& xpub, const QString& accountPath, bool fChange, int from, int count, QList<DeviceKey>& keys, QString& error)
{
    std::vector<unsigned char> data;
    if (!decodeBase58Check(xpub, data) || data.size() != 4 + BIP32_EXTKEY_SIZE) {
        error = QObject::tr("This is not an extended public key");
        return false;
    }
    CExtPubKey account, branch;
    account.Decode(data.data() + 4);
    if (!account.Derive(branch, fChange ? 1 : 0)) {
        error = QObject::tr("The keys can't be derived");
        return false;
    }
    for (int i = from; i < from + count; i++) {
        CExtPubKey child;
        if (!branch.Derive(child, i))
            continue;
        DeviceKey key;
        key.pubkey = QString::fromStdString(HexStr(child.pubkey.begin(), child.pubkey.end()));
        key.address = QString::fromStdString(EncodeDestination(child.pubkey.GetID()));
        key.path = QString("%1/%2/%3").arg(accountPath).arg(fChange ? 1 : 0).arg(i);
        key.fChange = fChange;
        keys << key;
    }
    return true;
}

CoreHardwareBackend::CoreHardwareBackend(CWallet* _wallet, const CoreCaller& caller, const SignerRunner& _runner) :
    wallet(_wallet), call(caller), runner(_runner)
{
}

bool CoreHardwareBackend::enumerate(QList<SignerDevice>& devices, QString& error)
{
    return ExternalSigner(runner, ExternalSigner::chainName()).enumerate(devices, error);
}

bool CoreHardwareBackend::watch(const SignerDevice& device, int count, int& added, QString& error)
{
    added = 0;
    if (!wallet)
        return false;
    const QString account = DeviceKeys::accountPath(GetParams().ExtCoinType());
    QString xpub;
    if (!ExternalSigner(runner, ExternalSigner::chainName()).getxpub(device.fingerprint, account, xpub, error))
        return false;
    QList<DeviceKey> keys;
    if (!DeviceKeys::derive(xpub, account, false, 0, count, keys, error) || !DeviceKeys::derive(xpub, account, true, 0, count, keys, error))
        return false;
    for (const DeviceKey& key : keys) {
        const CTxDestination dest = DecodeDestination(key.address.toStdString());
        {
            LOCK(wallet->cs_wallet);
            if (wallet->GetDestData(dest, DEST_KEY, nullptr))
                continue;
        }
        UniValue params(UniValue::VARR), reply;
        params.push_back(key.pubkey.toStdString());
        params.push_back(key.fChange ? std::string() : (device.model + " " + device.fingerprint).toStdString());
        params.push_back(UniValue(false));
        if (!call("importpubkey", params, reply, error))
            return false;
        LOCK(wallet->cs_wallet);
        wallet->AddDestData(dest, DEST_KEY, (device.fingerprint + "|" + key.path + "|" + key.pubkey).toStdString());
        added++;
    }
    if (added > 0) {
        UniValue reply;
        if (!call("rescanblockchain", UniValue(UniValue::VARR), reply, error))
            return false;
    }
    return true;
}

bool CoreHardwareBackend::display(const SignerDevice& device, QString& address, QString& error)
{
    if (!wallet)
        return false;
    // The first receiving key of the device that was not paid yet
    QString path, expected;
    int best = -1;
    {
        LOCK(wallet->cs_wallet);
        for (const auto& item : wallet->mapAddressBook) {
            std::string value;
            if (!wallet->GetDestData(item.first, DEST_KEY, &value))
                continue;
            const QStringList parts = QString::fromStdString(value).split('|');
            if (parts.size() != 3 || parts[0] != device.fingerprint || parts[1].section('/', -2, -2) != "0")
                continue;
            const int index = parts[1].section('/', -1).toInt();
            const QString candidate = QString::fromStdString(EncodeDestination(item.first));
            if ((best < 0 || index < best) && AddressReuse::paymentsTo(wallet, candidate) == 0) {
                best = index;
                path = parts[1];
                expected = candidate;
            }
        }
    }
    if (path.isEmpty()) {
        error = QObject::tr("This wallet watches no unused address of this device yet");
        return false;
    }
    if (!ExternalSigner(runner, ExternalSigner::chainName()).displayaddress(device.fingerprint, path, address, error))
        return false;
    if (!address.isEmpty() && address != expected) {
        error = QObject::tr("The device shows %1, but this wallet expected %2 for %3").arg(address, expected, path);
        return false;
    }
    address = expected;
    return true;
}

QStringList CoreHardwareBackend::knownDevices()
{
    QStringList result;
    if (!wallet)
        return result;
    LOCK(wallet->cs_wallet);
    for (const std::string& value : wallet->GetDestValues(DEST_KEY)) {
        const QString fingerprint = QString::fromStdString(value).section('|', 0, 0);
        if (!fingerprint.isEmpty() && !result.contains(fingerprint))
            result << fingerprint;
    }
    return result;
}

int CoreHardwareBackend::addOrigins(CWallet* wallet, QString& psbt, QString& fingerprint, QString& error)
{
    PartiallySignedTransaction decoded;
    std::string strError;
    if (!DecodeBase64PSBT(decoded, psbt.toStdString(), strError)) {
        error = QString::fromStdString(strError);
        return -1;
    }
    int added = 0;
    auto origin = [&](const CScript& script, std::map<CPubKey, KeyOriginInfo>& keypaths) {
        CTxDestination dest;
        std::string value;
        if (!ExtractDestination(script, dest) || !wallet->GetDestData(dest, DEST_KEY, &value))
            return;
        const QStringList parts = QString::fromStdString(value).split('|');
        std::vector<uint32_t> path;
        const std::vector<unsigned char> fp = ParseHex(parts.value(0).toStdString());
        const std::vector<unsigned char> pub = ParseHex(parts.value(2).toStdString());
        if (parts.size() != 3 || fp.size() != 4 || !DeviceKeys::parsePath(parts[1], path))
            return;
        const CPubKey pubkey(pub.begin(), pub.end());
        if (!pubkey.IsFullyValid() || keypaths.count(pubkey))
            return;
        KeyOriginInfo info;
        std::copy(fp.begin(), fp.end(), info.fingerprint);
        info.path = path;
        keypaths[pubkey] = info;
        if (fingerprint.isEmpty())
            fingerprint = parts[0];
        added++;
    };
    {
        LOCK(wallet->cs_wallet);
        for (size_t i = 0; i < decoded.inputs.size() && decoded.tx; i++) {
            PSBTInput& input = decoded.inputs[i];
            const COutPoint& prevout = decoded.tx->vin[i].prevout;
            if (input.non_witness_utxo && prevout.n < input.non_witness_utxo->vout.size())
                origin(input.non_witness_utxo->vout[prevout.n].scriptPubKey, input.hd_keypaths);
            else if (!input.witness_utxo.IsNull())
                origin(input.witness_utxo.scriptPubKey, input.hd_keypaths);
        }
        for (size_t i = 0; i < decoded.outputs.size() && decoded.tx; i++)
            origin(decoded.tx->vout[i].scriptPubKey, decoded.outputs[i].hd_keypaths);
    }
    psbt = QString::fromStdString(EncodeBase64PSBT(decoded));
    return added;
}

bool CoreHardwareBackend::signWithDevice(CWallet* wallet, const SignerRunner& runner, const QString& psbt, QString& signedPsbt, QString& error)
{
    if (!wallet)
        return false;
    QString annotated = psbt, fingerprint;
    const int added = addOrigins(wallet, annotated, fingerprint, error);
    if (added < 0)
        return false;
    if (fingerprint.isEmpty()) {
        error = QObject::tr("No input of this PSBT belongs to a hardware wallet that this wallet watches");
        return false;
    }
    return ExternalSigner(runner, ExternalSigner::chainName()).signtx(fingerprint, annotated, signedPsbt, error);
}

HardwareWalletDialog::HardwareWalletDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent), worker(new AssetWorker(this))
{
    setObjectName("hardwareWalletDialog");
    setWindowTitle(tr("Hardware wallet"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("hardwareIntro", this);
    intro->setText(tr("Uses a hardware wallet through a signer program with the command line of HWI. Its addresses are watched "
                      "here; Send > Create unsigned makes the transaction, and File > Load PSBT signs it on the device with "
                      "\"Sign with device\". No key leaves the device."));
    layout->addWidget(intro);
    QFormLayout* form = new QFormLayout();
    commandLine = line("signerCommand", tr("For example: hwi"), this, false);
    commandLine->setText(savedCommand());
    addRow(form, tr("Signer &program:"), commandLine);
    deviceBox = new QComboBox(this);
    deviceBox->setObjectName("signerDevice");
    addRow(form, tr("&Device:"), deviceBox);
    countBox = new QSpinBox(this);
    countBox->setObjectName("signerKeyCount");
    countBox->setRange(1, 1000);
    countBox->setValue(20);
    addRow(form, tr("&Keys to watch:"), countBox);
    layout->addLayout(form);
    known = text("signerKnown", this);
    layout->addWidget(known);
    result = text("signerResult", this);
    layout->addWidget(result);
    layout->addStretch();
    QHBoxLayout* buttons = new QHBoxLayout();
    buttonFind = button("buttonFindDevices", tr("Fi&nd devices"), tr("Ask the signer program for connected devices"), this);
    buttonWatch = button("buttonWatchDevice", tr("Watch its &addresses"), tr("Watch the receiving and change addresses of the device, then look for their payments"), this);
    buttonDisplay = button("buttonDisplayAddress", tr("&Show an address on it"), tr("Show the next receiving address on the device to compare it"), this);
    QPushButton* close = button("buttonCloseHardware", tr("Close"), tr("Close this window"), this);
    buttons->addWidget(buttonFind);
    buttons->addWidget(buttonWatch);
    buttons->addWidget(buttonDisplay);
    buttons->addStretch();
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(commandLine, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(deviceBox, SIGNAL(currentIndexChanged(int)), this, SLOT(inputChanged()));
    connect(buttonFind, SIGNAL(clicked()), this, SLOT(findDevices()));
    connect(buttonWatch, SIGNAL(clicked()), this, SLOT(watchClicked()));
    connect(buttonDisplay, SIGNAL(clicked()), this, SLOT(displayClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(620, 360);
    inputChanged();
}

QString HardwareWalletDialog::savedCommand()
{
    return QSettings().value(SETTING_SIGNER).toString();
}

void HardwareWalletDialog::saveCommand(const QString& command)
{
    QSettings().setValue(SETTING_SIGNER, command);
}

void HardwareWalletDialog::setBackendFactory(const std::function<HardwareBackend*(const QString&)>& _factory)
{
    factory = _factory;
    backend.reset();
    inputChanged();
}

bool HardwareWalletDialog::isWorking() const
{
    return worker->isWorking();
}

QString HardwareWalletDialog::command() const
{
    return commandLine->text().trimmed();
}

HardwareBackend* HardwareWalletDialog::currentBackend()
{
    if (!factory || command().isEmpty())
        return nullptr;
    if (!backend || backendCommand != command()) {
        backend.reset(factory(command()));
        backendCommand = command();
    }
    return backend.get();
}

void HardwareWalletDialog::showResult(const QString& text, bool fError)
{
    result->setText(text);
    result->setStyleSheet(fError ? STRING_LABEL_COLOR_WARNING : QString());
}

void HardwareWalletDialog::inputChanged()
{
    const bool fIdle = factory && !worker->isWorking();
    const int index = deviceBox->currentIndex();
    const bool fDevice = index >= 0 && index < devices.size() && devices[index].error.isEmpty() && !devices[index].fingerprint.isEmpty();
    buttonFind->setEnabled(fIdle && !command().isEmpty());
    buttonWatch->setEnabled(fIdle && fDevice);
    buttonDisplay->setEnabled(fIdle && fDevice);
    HardwareBackend* b = fIdle ? currentBackend() : nullptr;
    const QStringList list = b ? b->knownDevices() : QStringList();
    known->setText(list.isEmpty() ? tr("This wallet watches no hardware wallet yet.") : tr("This wallet watches the keys of: %1").arg(list.join(", ")));
}

void HardwareWalletDialog::findDevices()
{
    HardwareBackend* b = currentBackend();
    if (!b || worker->isWorking())
        return;
    saveCommand(command());
    showResult(tr("Looking for devices..."), false);
    worker->start([b, this]() -> AssetWorker::Result {
        QList<SignerDevice> found;
        QString error;
        const bool fOk = b->enumerate(found, error);
        return [this, fOk, found, error]() {
            devices = fOk ? found : QList<SignerDevice>();
            deviceBox->clear();
            for (const SignerDevice& device : devices)
                deviceBox->addItem(device.error.isEmpty() ? QString("%1 (%2)").arg(device.model, device.fingerprint) : QString("%1: %2").arg(device.model, device.error));
            if (!fOk)
                showResult(tr("No devices: %1").arg(error), true);
            else
                showResult(devices.isEmpty() ? tr("No device is connected (or it is locked).") : tr("Found %1 device(s).").arg(devices.size()), devices.isEmpty());
            inputChanged();
        };
    });
    inputChanged();
}

void HardwareWalletDialog::watchClicked()
{
    HardwareBackend* b = currentBackend();
    const int index = deviceBox->currentIndex();
    if (!b || worker->isWorking() || index < 0 || index >= devices.size())
        return;
    const SignerDevice device = devices[index];
    const int count = countBox->value();
    showResult(tr("Reading the keys of the device and looking for their payments..."), false);
    worker->start([b, device, count, this]() -> AssetWorker::Result {
        int added = 0;
        QString error;
        const bool fOk = b->watch(device, count, added, error);
        return [this, fOk, added, error]() {
            if (!fOk)
                showResult(tr("Not watched: %1").arg(error), true);
            else
                showResult(added ? tr("Watching %1 more addresses of the device.").arg(added) : tr("These addresses are watched already."), false);
            inputChanged();
        };
    });
    inputChanged();
}

void HardwareWalletDialog::displayClicked()
{
    HardwareBackend* b = currentBackend();
    const int index = deviceBox->currentIndex();
    if (!b || worker->isWorking() || index < 0 || index >= devices.size())
        return;
    const SignerDevice device = devices[index];
    showResult(tr("Confirm on the device..."), false);
    worker->start([b, device, this]() -> AssetWorker::Result {
        QString address, error;
        const bool fOk = b->display(device, address, error);
        return [this, fOk, address, error]() {
            showResult(fOk ? tr("The device shows %1, as this wallet expects.").arg(address) : tr("Not shown: %1").arg(error), !fOk);
            inputChanged();
        };
    });
    inputChanged();
}

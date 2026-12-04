// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_HARDWAREWALLETDIALOG_H
#define RAVEN_QT_HARDWAREWALLETDIALOG_H

#include "corepsbtbackend.h"

#include <QByteArray>
#include <QDialog>
#include <QList>
#include <QStringList>

#include <functional>
#include <memory>

class AssetWorker;
class CWallet;
class PlatformStyle;
class UniValue;

QT_BEGIN_NAMESPACE
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
QT_END_NAMESPACE

/** A device as an HWI-compatible signer lists it */
struct SignerDevice
{
    QString fingerprint;
    QString model;
    QString error;
};

/** A key of the device: where it is below the master key, and its address */
struct DeviceKey
{
    QString address;
    QString pubkey;
    QString path;           //!< like m/44'/175'/0'/0/5
    bool fChange = false;
};

/** Runs the signer program: arguments in, what it printed out */
typedef std::function<bool(const QStringList& args, QByteArray& out, QString& error)> SignerRunner;

/** A program that speaks the command line of HWI (enumerate, getxpub, signtx, displayaddress), as Bitcoin Core's -signer does */
class ExternalSigner
{
public:
    ExternalSigner(const SignerRunner& runner, const QString& chain);

    bool enumerate(QList<SignerDevice>& devices, QString& error);
    bool getxpub(const QString& fingerprint, const QString& path, QString& xpub, QString& error);
    bool signtx(const QString& fingerprint, const QString& psbt, QString& signedPsbt, QString& error);
    bool displayaddress(const QString& fingerprint, const QString& path, QString& address, QString& error);

    /** A runner for a command line (program and its own arguments), with a time limit */
    static SignerRunner processRunner(const QString& command, int timeoutMs = 120000);
    /** The --chain of HWI for the chain this wallet runs on */
    static QString chainName();

private:
    bool call(const QString& fingerprint, const QStringList& args, UniValue& reply, QString& error);

    SignerRunner run;
    QString chain;
};

/** The device's keys of BIP44 account 0 for this chain, as this wallet's watch-only keys with their origins */
class DeviceKeys
{
public:
    /** m/44'/<coin type>'/<account>' */
    static QString accountPath(int coinType, int account = 0);
    /** Receiving (0) or change (1) keys from an account xpub (any version bytes) */
    static bool derive(const QString& xpub, const QString& accountPath, bool fChange, int from, int count, QList<DeviceKey>& keys, QString& error);
    /** "m/44'/175'/0'/0/5" in numbers for a key origin; false if it can't be read */
    static bool parsePath(const QString& path, std::vector<uint32_t>& numbers);
    static bool decodeBase58Check(const QString& text, std::vector<unsigned char>& data);
};

class HardwareBackend
{
public:
    virtual ~HardwareBackend() {}
    virtual bool enumerate(QList<SignerDevice>& devices, QString& error) = 0;
    /** Watch the first keys of the device; their origins are kept for signing */
    virtual bool watch(const SignerDevice& device, int count, int& added, QString& error) = 0;
    /** Show a receiving address on the device so that it can be compared */
    virtual bool display(const SignerDevice& device, QString& address, QString& error) = 0;
    /** The fingerprints of devices whose keys this wallet watches */
    virtual QStringList knownDevices() = 0;
};

/** Watch-only keys through importpubkey; origins in the address book data ("hw" -> fingerprint|path|pubkey) */
class CoreHardwareBackend : public HardwareBackend
{
public:
    CoreHardwareBackend(CWallet* wallet, const CoreCaller& caller, const SignerRunner& runner);
    bool enumerate(QList<SignerDevice>& devices, QString& error) override;
    bool watch(const SignerDevice& device, int count, int& added, QString& error) override;
    bool display(const SignerDevice& device, QString& address, QString& error) override;
    QStringList knownDevices() override;

    /** Adds the origins of the device keys this wallet knows to the inputs and the change of the PSBT, then the device signs */
    static bool signWithDevice(CWallet* wallet, const SignerRunner& runner, const QString& psbt, QString& signedPsbt, QString& error);
    /** Adds the key origins that the wallet has for the inputs and outputs; returns how many it added */
    static int addOrigins(CWallet* wallet, QString& psbt, QString& fingerprint, QString& error);

private:
    CWallet* wallet;
    CoreCaller call;
    SignerRunner runner;
};

/**
 * Use a hardware wallet through an external signer program that speaks the command line of HWI: watch its addresses here, spend
 * them with Send > Create unsigned, and sign in File > Load PSBT with "Sign with device". No key leaves the device.
 */
class HardwareWalletDialog : public QDialog
{
    Q_OBJECT

public:
    HardwareWalletDialog(const PlatformStyle* platformStyle, QWidget* parent = nullptr);
    /** The backend stays with the caller; the factory makes one for a command line */
    void setBackendFactory(const std::function<HardwareBackend*(const QString& command)>& factory);
    bool isWorking() const;
    QString command() const;

    /** The signer command line that the wallet keeps (settings) */
    static QString savedCommand();
    static void saveCommand(const QString& command);

public Q_SLOTS:
    void findDevices();
    void watchClicked();
    void displayClicked();
    void inputChanged();

private:
    HardwareBackend* currentBackend();
    void showResult(const QString& text, bool fError);

    std::function<HardwareBackend*(const QString&)> factory;
    std::unique_ptr<HardwareBackend> backend;
    QString backendCommand;
    AssetWorker* worker;
    QList<SignerDevice> devices;
    QLineEdit* commandLine;
    QComboBox* deviceBox;
    QSpinBox* countBox;
    QLabel* known;
    QLabel* result;
    QPushButton* buttonFind;
    QPushButton* buttonWatch;
    QPushButton* buttonDisplay;
};

#endif // RAVEN_QT_HARDWAREWALLETDIALOG_H

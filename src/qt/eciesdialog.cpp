// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "eciesdialog.h"

#include "assetwidgets.h"
#include "corecall.h"
#include "guiconstants.h"
#include "guiutil.h"
#include "platformstyle.h"
#include "walletmodel.h"

#include "base58.h"
#include "crypto/aes.h"
#include "crypto/hmac_sha256.h"
#include "crypto/sha512.h"
#include "key.h"
#include "pubkey.h"
#include "support/cleanse.h"
#include "utilstrencodings.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <secp256k1.h>

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

#include <cstring>

using namespace AssetWidgets;

namespace Ecies {

static const unsigned char MAGIC[4] = {'B', 'I', 'E', '1'};

/** The compressed point pubkey * secret */
static bool SharedPoint(const CPubKey& pubkey, const unsigned char secret[32], unsigned char out[33])
{
    static secp256k1_context* context = secp256k1_context_create(SECP256K1_CONTEXT_VERIFY);
    secp256k1_pubkey point;
    if (!secp256k1_ec_pubkey_parse(context, &point, pubkey.begin(), pubkey.size()))
        return false;
    if (!secp256k1_ec_pubkey_tweak_mul(context, &point, secret))
        return false;
    size_t size = 33;
    return secp256k1_ec_pubkey_serialize(context, out, &size, &point, SECP256K1_EC_COMPRESSED) && size == 33;
}

/** IV, AES key and MAC key from the shared point */
static void Keys(const unsigned char shared[33], unsigned char keys[64])
{
    CSHA512().Write(shared, 33).Finalize(keys);
}

bool encrypt(const CPubKey& pubkey, const std::string& message, std::string& base64, const CKey* fixedEphemeral)
{
    if (!pubkey.IsFullyValid())
        return false;
    CKey ephemeral;
    if (fixedEphemeral)
        ephemeral = *fixedEphemeral;
    else
        ephemeral.MakeNewKey(true);
    unsigned char shared[33], keys[64];
    if (!SharedPoint(pubkey, ephemeral.begin(), shared))
        return false;
    Keys(shared, keys);
    const CPubKey ephemeralPub = ephemeral.GetPubKey();

    std::vector<unsigned char> data(MAGIC, MAGIC + 4);
    data.insert(data.end(), ephemeralPub.begin(), ephemeralPub.end());
    // AES-128-CBC with PKCS#7 padding
    const size_t pad = AES_BLOCKSIZE - message.size() % AES_BLOCKSIZE;
    std::vector<unsigned char> plain(message.begin(), message.end());
    plain.insert(plain.end(), pad, (unsigned char)pad);
    AES128Encrypt aes(keys + 16);
    unsigned char block[AES_BLOCKSIZE], previous[AES_BLOCKSIZE];
    memcpy(previous, keys, AES_BLOCKSIZE);
    for (size_t i = 0; i < plain.size(); i += AES_BLOCKSIZE) {
        for (int j = 0; j < AES_BLOCKSIZE; j++)
            block[j] = plain[i + j] ^ previous[j];
        aes.Encrypt(previous, block);
        data.insert(data.end(), previous, previous + AES_BLOCKSIZE);
    }
    unsigned char mac[CHMAC_SHA256::OUTPUT_SIZE];
    CHMAC_SHA256(keys + 32, 32).Write(data.data(), data.size()).Finalize(mac);
    data.insert(data.end(), mac, mac + sizeof(mac));
    base64 = EncodeBase64(data.data(), data.size());
    memory_cleanse(keys, sizeof(keys));
    memory_cleanse(shared, sizeof(shared));
    memory_cleanse(plain.data(), plain.size());
    return true;
}

bool decrypt(const CKey& key, const std::string& base64, std::string& message, QString& error)
{
    bool fInvalid = false;
    std::string cleaned;
    for (char c : base64)
        if (!isspace((unsigned char)c))
            cleaned += c;
    const std::vector<unsigned char> data = DecodeBase64(cleaned.c_str(), &fInvalid);
    if (fInvalid || data.size() < 4 + 33 + AES_BLOCKSIZE + 32 || (data.size() - 4 - 33 - 32) % AES_BLOCKSIZE != 0) {
        error = QObject::tr("This is not an encrypted message");
        return false;
    }
    if (memcmp(data.data(), MAGIC, 4) != 0) {
        error = QObject::tr("This is not an encrypted message of this kind (BIE1)");
        return false;
    }
    const CPubKey ephemeral(data.begin() + 4, data.begin() + 37);
    unsigned char shared[33], keys[64];
    if (!ephemeral.IsFullyValid() || !SharedPoint(ephemeral, key.begin(), shared)) {
        error = QObject::tr("The message has a bad key in it");
        return false;
    }
    Keys(shared, keys);
    unsigned char mac[CHMAC_SHA256::OUTPUT_SIZE];
    CHMAC_SHA256(keys + 32, 32).Write(data.data(), data.size() - 32).Finalize(mac);
    if (memcmp(mac, data.data() + data.size() - 32, 32) != 0) {
        memory_cleanse(keys, sizeof(keys));
        error = QObject::tr("This message is not for this key, or it was changed");
        return false;
    }
    AES128Decrypt aes(keys + 16);
    std::vector<unsigned char> plain;
    const unsigned char* previous = keys;
    unsigned char block[AES_BLOCKSIZE];
    for (size_t i = 37; i < data.size() - 32; i += AES_BLOCKSIZE) {
        aes.Decrypt(block, data.data() + i);
        for (int j = 0; j < AES_BLOCKSIZE; j++)
            plain.push_back(block[j] ^ previous[j]);
        previous = data.data() + i;
    }
    memory_cleanse(keys, sizeof(keys));
    const unsigned char pad = plain.empty() ? 0 : plain.back();
    if (pad < 1 || pad > AES_BLOCKSIZE || pad > plain.size() || std::any_of(plain.end() - pad, plain.end(), [pad](unsigned char c) { return c != pad; })) {
        error = QObject::tr("The message can't be read (bad padding)");
        return false;
    }
    message.assign(plain.begin(), plain.end() - pad);
    memory_cleanse(plain.data(), plain.size());
    return true;
}

} // namespace Ecies

CoreEciesBackend::CoreEciesBackend(WalletModel* _model) : model(_model)
{
}

bool CoreEciesBackend::publicKey(const QString& addressOrKey, QString& pubkey, QString& error)
{
    const std::string text = addressOrKey.trimmed().toStdString();
    if (IsHex(text) && (text.size() == 66 || text.size() == 130)) {
        const std::vector<unsigned char> bytes = ParseHex(text);
        if (!CPubKey(bytes.begin(), bytes.end()).IsFullyValid()) {
            error = QObject::tr("This is not a valid public key");
            return false;
        }
        pubkey = QString::fromStdString(text);
        return true;
    }
    const CTxDestination dest = DecodeDestination(text);
    const CKeyID* keyID = boost::get<CKeyID>(&dest);
    if (!keyID) {
        error = QObject::tr("Give a public key in hex, or an address of this wallet");
        return false;
    }
    CWallet* wallet = model ? model->getWallet() : nullptr;
    CPubKey key;
    if (!wallet || !wallet->GetPubKey(*keyID, key)) {
        error = QObject::tr("The public key of this address is not known: an address only has a hash of it. Ask for the public key.");
        return false;
    }
    pubkey = QString::fromStdString(HexStr(key.begin(), key.end()));
    return true;
}

bool CoreEciesBackend::encrypt(const QString& pubkeyHex, const QString& message, QString& encrypted, QString& error)
{
    const std::vector<unsigned char> bytes = ParseHex(pubkeyHex.toStdString());
    std::string out;
    if (!Ecies::encrypt(CPubKey(bytes.begin(), bytes.end()), message.toStdString(), out)) {
        error = QObject::tr("This is not a valid public key");
        return false;
    }
    encrypted = QString::fromStdString(out);
    return true;
}

bool CoreEciesBackend::decrypt(const QString& address, const QString& encrypted, QString& message, QString& error)
{
    const CTxDestination dest = DecodeDestination(address.trimmed().toStdString());
    const CKeyID* keyID = boost::get<CKeyID>(&dest);
    CWallet* wallet = model ? model->getWallet() : nullptr;
    if (!keyID || !wallet) {
        error = QObject::tr("Not an address of this wallet");
        return false;
    }
    std::shared_ptr<void> unlocked = UnlockWalletModel(model);
    if (!unlocked) {
        error = QObject::tr("The wallet has to be unlocked");
        return false;
    }
    CKey key;
    {
        LOCK(wallet->cs_wallet);
        if (!wallet->GetKey(*keyID, key)) {
            error = QObject::tr("This wallet doesn't have the key of this address");
            return false;
        }
    }
    std::string plain;
    if (!Ecies::decrypt(key, encrypted.toStdString(), plain, error))
        return false;
    message = QString::fromStdString(plain);
    memory_cleanse(&plain[0], plain.size());
    return true;
}

EciesDialog::EciesDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent)
{
    setObjectName("eciesDialog");
    setWindowTitle(tr("Encrypt or decrypt a message"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    tabWidget = new QTabWidget(this);
    tabWidget->setObjectName("eciesTabs");
    layout->addWidget(tabWidget, 1);

    QWidget* encryptPage = new QWidget(tabWidget);
    QVBoxLayout* e = new QVBoxLayout(encryptPage);
    QLabel* encryptIntro = text("encryptIntro", encryptPage);
    encryptIntro->setText(tr("Only the owner of the public key can read the message. It works with Electrum's \"Encrypt/decrypt message\"."));
    e->addWidget(encryptIntro);
    QFormLayout* ef = new QFormLayout();
    encryptTo = line("encryptTo", tr("The public key in hex, or an address of this wallet"), encryptPage);
    addRow(ef, tr("Public &key:"), encryptTo);
    plainIn = new QPlainTextEdit(encryptPage);
    plainIn->setObjectName("encryptMessage");
    plainIn->setTabChangesFocus(true);
    addRow(ef, tr("&Message:"), plainIn);
    encryptedOut = new QPlainTextEdit(encryptPage);
    encryptedOut->setObjectName("encryptOutput");
    encryptedOut->setReadOnly(true);
    encryptedOut->setTabChangesFocus(true);
    encryptedOut->setFont(GUIUtil::fixedPitchFont());
    addRow(ef, tr("Encr&ypted:"), encryptedOut);
    e->addLayout(ef);
    encryptResult = text("encryptResult", encryptPage);
    e->addWidget(encryptResult);
    QHBoxLayout* eb = new QHBoxLayout();
    buttonEncrypt = button("buttonEncrypt", tr("Encrypt &now"), tr("Encrypt the message to the public key"), encryptPage);
    eb->addStretch();
    eb->addWidget(buttonEncrypt);
    e->addLayout(eb);
    tabWidget->addTab(encryptPage, tr("&Encrypt"));

    QWidget* decryptPage = new QWidget(tabWidget);
    QVBoxLayout* d = new QVBoxLayout(decryptPage);
    QLabel* decryptIntro = text("decryptIntro", decryptPage);
    decryptIntro->setText(tr("Read a message that was encrypted to the public key of an address of this wallet. Give that public key to "
                             "whoever is to write to you."));
    d->addWidget(decryptIntro);
    QFormLayout* df = new QFormLayout();
    decryptWith = line("decryptAddress", tr("An address of this wallet"), decryptPage);
    addRow(df, tr("&Address:"), decryptWith);
    encryptedIn = new QPlainTextEdit(decryptPage);
    encryptedIn->setObjectName("decryptInput");
    encryptedIn->setTabChangesFocus(true);
    encryptedIn->setFont(GUIUtil::fixedPitchFont());
    addRow(df, tr("Encrypted te&xt:"), encryptedIn);
    plainOut = new QPlainTextEdit(decryptPage);
    plainOut->setObjectName("decryptOutput");
    plainOut->setReadOnly(true);
    plainOut->setTabChangesFocus(true);
    addRow(df, tr("&Plain text:"), plainOut);
    d->addLayout(df);
    decryptResult = text("decryptResult", decryptPage);
    d->addWidget(decryptResult);
    QHBoxLayout* db = new QHBoxLayout();
    buttonShowKey = button("buttonShowPublicKey", tr("Show its p&ublic key"), tr("Show and copy the public key of this address, for the writer"), decryptPage);
    buttonDecrypt = button("buttonDecrypt", tr("Decrypt n&ow"), tr("Decrypt the message with the key of the address"), decryptPage);
    db->addWidget(buttonShowKey);
    db->addStretch();
    db->addWidget(buttonDecrypt);
    d->addLayout(db);
    tabWidget->addTab(decryptPage, tr("&Decrypt"));

    QHBoxLayout* buttons = new QHBoxLayout();
    QPushButton* close = button("buttonCloseEcies", tr("Close"), tr("Close this window"), this);
    buttons->addStretch();
    buttons->addWidget(close);
    layout->addLayout(buttons);
    if (platformStyle->getImagesOnButtons()) {
        buttonEncrypt->setIcon(platformStyle->SingleColorIcon(":/icons/lock_closed"));
        buttonDecrypt->setIcon(platformStyle->SingleColorIcon(":/icons/lock_open"));
    }
    connect(encryptTo, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(plainIn, SIGNAL(textChanged()), this, SLOT(inputChanged()));
    connect(decryptWith, SIGNAL(textChanged(QString)), this, SLOT(inputChanged()));
    connect(encryptedIn, SIGNAL(textChanged()), this, SLOT(inputChanged()));
    connect(buttonEncrypt, SIGNAL(clicked()), this, SLOT(encryptClicked()));
    connect(buttonDecrypt, SIGNAL(clicked()), this, SLOT(decryptClicked()));
    connect(buttonShowKey, SIGNAL(clicked()), this, SLOT(showKeyClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(640, 480);
    inputChanged();
}

void EciesDialog::setBackend(EciesBackend* _backend)
{
    backend = _backend;
    inputChanged();
}

void EciesDialog::showResult(QLabel* label, const QString& value, bool fError)
{
    label->setText(value);
    label->setStyleSheet(fError ? STRING_LABEL_COLOR_WARNING : QString());
}

void EciesDialog::inputChanged()
{
    buttonEncrypt->setEnabled(backend && !encryptTo->text().trimmed().isEmpty());
    buttonDecrypt->setEnabled(backend && !decryptWith->text().trimmed().isEmpty() && !encryptedIn->toPlainText().trimmed().isEmpty());
    buttonShowKey->setEnabled(backend && !decryptWith->text().trimmed().isEmpty());
}

void EciesDialog::encryptClicked()
{
    if (!backend)
        return;
    QString pubkey, encrypted, error;
    if (!backend->publicKey(encryptTo->text(), pubkey, error) || !backend->encrypt(pubkey, plainIn->toPlainText(), encrypted, error)) {
        encryptedOut->clear();
        showResult(encryptResult, error, true);
        return;
    }
    encryptedOut->setPlainText(encrypted);
    GUIUtil::setClipboard(encrypted);
    showResult(encryptResult, tr("Encrypted to %1 and copied.").arg(pubkey.left(16) + "..."), false);
}

void EciesDialog::decryptClicked()
{
    if (!backend)
        return;
    QString message, error;
    if (!backend->decrypt(decryptWith->text(), encryptedIn->toPlainText(), message, error)) {
        plainOut->clear();
        showResult(decryptResult, error, true);
        return;
    }
    plainOut->setPlainText(message);
    showResult(decryptResult, tr("Decrypted."), false);
}

void EciesDialog::showKeyClicked()
{
    if (!backend)
        return;
    QString pubkey, error;
    if (!backend->publicKey(decryptWith->text(), pubkey, error)) {
        showResult(decryptResult, error, true);
        return;
    }
    GUIUtil::setClipboard(pubkey);
    showResult(decryptResult, tr("Public key (copied): %1").arg(pubkey), false);
}

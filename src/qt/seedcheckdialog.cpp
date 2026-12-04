// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "seedcheckdialog.h"

#include "assetwidgets.h"
#include "corecall.h"
#include "guiconstants.h"
#include "platformstyle.h"
#include "walletmodel.h"

#include "support/cleanse.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

using namespace AssetWidgets;

CoreSeedBackend::CoreSeedBackend(WalletModel* _model) : model(_model)
{
}

bool CoreSeedBackend::hasWords()
{
    return model && model->hd44Enabled();
}

QString CoreSeedBackend::normalise(const QString& words)
{
    return words.toLower().split(QRegularExpression("\\s+"), QString::SkipEmptyParts).join(" ");
}

SeedCheck CoreSeedBackend::compare(const QString& typed, const QString& passphrase, const QString& words, const QString& walletPassphrase)
{
    SeedCheck check;
    const QStringList mine = normalise(typed).split(' ', QString::SkipEmptyParts);
    const QStringList theirs = normalise(words).split(' ', QString::SkipEmptyParts);
    check.wordCount = mine.size();
    if (mine != theirs) {
        check.result = SeedCheck::WrongWords;
        for (int i = 0; i < std::min(mine.size(), theirs.size()); i++) {
            if (mine[i] != theirs[i]) {
                check.firstWrong = i + 1;
                break;
            }
        }
        return check;
    }
    // The passphrase is taken as it is: BIP39 doesn't change its case
    check.result = passphrase == walletPassphrase ? SeedCheck::Match : SeedCheck::WrongPassphrase;
    return check;
}

SeedCheck CoreSeedBackend::check(const QString& typed, const QString& passphrase)
{
    SeedCheck check;
    if (!hasWords())
        return check;
    std::shared_ptr<void> unlocked = UnlockWalletModel(model);
    CWallet* wallet = model->getWallet();
    if (!unlocked || wallet->IsLocked()) {
        check.result = SeedCheck::Locked;
        return check;
    }
    std::vector<unsigned char> vchWords, vchPassphrase, vchSeed;
    uint256 hash;
    {
        LOCK2(cs_main, wallet->cs_wallet);
        wallet->GetBip39Data(hash, vchWords, vchPassphrase, vchSeed);
    }
    QString words = QString::fromUtf8(reinterpret_cast<const char*>(vchWords.data()), vchWords.size());
    QString walletPassphrase = QString::fromUtf8(reinterpret_cast<const char*>(vchPassphrase.data()), vchPassphrase.size());
    memory_cleanse(vchWords.data(), vchWords.size());
    memory_cleanse(vchPassphrase.data(), vchPassphrase.size());
    memory_cleanse(vchSeed.data(), vchSeed.size());
    check = words.isEmpty() ? SeedCheck() : compare(typed, passphrase, words, walletPassphrase);
    words.fill(' ');
    walletPassphrase.fill(' ');
    return check;
}

SeedCheckDialog::SeedCheckDialog(const PlatformStyle* platformStyle, QWidget* parent) : QDialog(parent)
{
    setObjectName("seedCheckDialog");
    setWindowTitle(tr("Check my words"));
    QVBoxLayout* layout = new QVBoxLayout(this);
    QLabel* intro = text("seedIntro", this);
    intro->setText(tr("Type the 12 words of your backup, and its passphrase if you set one. The wallet tells you whether they are "
                      "the words it was made from, without showing them. Nothing is changed or saved."));
    layout->addWidget(intro);
    QFormLayout* form = new QFormLayout();
    words = new QPlainTextEdit(this);
    words->setObjectName("seedWords");
    words->setTabChangesFocus(true);
    words->setPlaceholderText(tr("word1 word2 word3 ..."));
    words->setFixedHeight(words->fontMetrics().lineSpacing() * 4);
    addRow(form, tr("W&ords:"), words);
    passphrase = line("seedPassphrase", tr("Leave empty if there is none"), this, false);
    passphrase->setEchoMode(QLineEdit::Password);
    addRow(form, tr("&Passphrase:"), passphrase);
    layout->addLayout(form);
    result = text("seedResult", this);
    layout->addWidget(result);
    layout->addStretch();
    QHBoxLayout* buttons = new QHBoxLayout();
    buttonCheck = button("buttonCheckSeed", tr("&Check"), tr("Compare these words with the wallet"), this);
    QPushButton* close = button("buttonCloseSeed", tr("Close"), tr("Close this window and forget what was typed"), this);
    if (platformStyle->getImagesOnButtons())
        buttonCheck->setIcon(platformStyle->SingleColorIcon(":/icons/key"));
    buttons->addStretch();
    buttons->addWidget(buttonCheck);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(words, SIGNAL(textChanged()), this, SLOT(inputChanged()));
    connect(buttonCheck, SIGNAL(clicked()), this, SLOT(checkClicked()));
    connect(close, SIGNAL(clicked()), this, SLOT(reject()));
    resize(560, 320);
    inputChanged();
}

SeedCheckDialog::~SeedCheckDialog()
{
    words->clear();
    passphrase->clear();
}

void SeedCheckDialog::setBackend(SeedBackend* _backend)
{
    backend = _backend;
    if (backend && !backend->hasWords()) {
        result->setText(tr("This wallet was not made from words, so there are none to check. Back up the wallet file instead."));
        result->setStyleSheet(STRING_LABEL_COLOR_WARNING);
    }
    inputChanged();
}

void SeedCheckDialog::inputChanged()
{
    buttonCheck->setEnabled(backend && backend->hasWords() && !words->toPlainText().trimmed().isEmpty());
}

void SeedCheckDialog::checkClicked()
{
    if (!backend)
        return;
    const SeedCheck check = backend->check(words->toPlainText(), passphrase->text());
    QString text;
    bool fGood = false;
    switch (check.result) {
    case SeedCheck::Match:
        text = tr("These are the words of this wallet. Keep the backup safe and offline.");
        fGood = true;
        break;
    case SeedCheck::WrongPassphrase:
        text = tr("The words are right, but the passphrase is not. Without the right passphrase the words make other keys.");
        break;
    case SeedCheck::WrongWords:
        if (check.wordCount != 12 && check.wordCount != 24)
            text = tr("These are %1 words; the backup has 12.").arg(check.wordCount);
        else if (check.firstWrong > 0)
            text = tr("These are not the words of this wallet. Word %1 is the first that differs.").arg(check.firstWrong);
        else
            text = tr("These are not the words of this wallet.");
        break;
    case SeedCheck::Locked:
        text = tr("The wallet has to be unlocked for the check.");
        break;
    case SeedCheck::NoWords:
        text = tr("This wallet was not made from words, so there are none to check.");
        break;
    }
    result->setText(text);
    result->setStyleSheet(fGood ? QString() : STRING_LABEL_COLOR_WARNING);
}

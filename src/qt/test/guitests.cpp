// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "guitests.h"

#include "qt/assetfilterproxy.h"
#include "qt/assettablemodel.h"
#include "qt/darkstyle.h"
#include "qt/guiconstants.h"
#include "qt/optionsmodel.h"
#include "qt/platformstyle.h"
#include "qt/transactionrecord.h"

#include "assets/assets.h"
#include "base58.h"
#include "key.h"
#include "script/sign.h"
#include "script/standard.h"
#include "test/test_raven.h"
#include "validation.h"
#include "wallet/wallet.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardItemModel>

#include <cmath>

namespace {

double Luminance(const QColor& color)
{
    auto part = [](double c) { return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    return 0.2126 * part(color.redF()) + 0.7152 * part(color.greenF()) + 0.0722 * part(color.blueF());
}

/** The contrast of WCAG 2, 1 to 21 */
double Contrast(const QColor& a, const QColor& b)
{
    const double la = Luminance(a), lb = Luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

void AddWallet(CWallet& wallet, const CMutableTransaction& tx)
{
    CWalletTx wtx(&wallet, MakeTransactionRef(tx));
    wallet.mapWallet.insert(std::make_pair(wtx.GetHash(), wtx));
    wallet.mapWallet.at(wtx.GetHash()).BindWallet(&wallet);
}

} // namespace

void GuiTests::initTestCase()
{
    QVERIFY(settingsDir.isValid());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
}

void GuiTests::contrastTest()
{
    QVERIFY(std::abs(Contrast(Qt::black, Qt::white) - 21) < 0.001);
    QVERIFY(std::abs(Contrast(QColor("#777777"), Qt::white) - 4.48) < 0.01);

    std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    const bool fBefore = darkModeEnabled;
    for (bool fDark : {false, true}) {
        darkModeEnabled = fDark;
        auto check = [fDark](const char* what, const QColor& text, const QColor& background, double least = 4.5) {
            const double contrast = Contrast(text, background);
            QVERIFY2(contrast >= least, qPrintable(QString("%1, %2 mode: %3 on %4 is %5").arg(what, fDark ? "dark" : "light", text.name(), background.name()).arg(contrast, 0, 'f', 2)));
        };

        // The left bar, at both ends of its gradient
        for (const QColor& background : {style->LightBlueColor(), style->DarkBlueColor()}) {
            check("left bar", style->ToolBarNotSelectedTextColor(), background);
            check("left bar, selected", style->ToolBarSelectedTextColor(), background);
            check("left bar, below the pointer", style->ToolBarHoverTextColor(), background);
        }

        // Where labels are: the bar with the market price, the pages and their frames, and the lists
        QPalette palette;
        if (fDark)
            DarkStyle().polish(palette);
        else
            palette = QPalette(QColor("#efefef"), QColor("#efefef"));
        const QColor base = fDark ? palette.color(QPalette::Base) : QColor(Qt::white);
        const QColor alternate = fDark ? palette.color(QPalette::AlternateBase) : QColor("#f5f5f5");
        const QColor window = palette.color(QPalette::Window);
        const QList<QColor> places = {style->TopWidgetBackGroundColor(), style->MainBackGroundColor(), style->WidgetBackGroundColor(), style->SendEntriesBackGroundColor(), window, base, alternate};
        for (const QColor& background : places) {
            check("label", COLOR_LABELS, background);
            check("unit", COLOR_UNIT, background);
            check("price, down", COLOR_NEGATIVE, background);
            check("price, up", COLOR_POSITIVE, background);
            check("warning", COLOR_WARNING, background);
            check("unconfirmed", COLOR_UNCONFIRMED, background);
            check("address without a label", COLOR_BAREADDRESS, background);
            check("abandoned", COLOR_TX_STATUS_DANGER, background);
            check("asset name", style->AssetTxColor(), background);
            check("open transaction, a mark", COLOR_TX_STATUS_OPENUNTILDATE, background, 3);
        }
        QVERIFY(QString(STRING_LABEL_COLOR).contains(COLOR_LABELS.name()));
        QVERIFY(QString(STRING_LABEL_COLOR_WARNING).contains(COLOR_WARNING.name()));

        // The cards of the assets
        if (fDark) {
            check("card", COLOR_TOOLBAR_SELECTED_TEXT_DARK_MODE, COLOR_ADMIN_CARD_DARK);
            check("card", COLOR_TOOLBAR_SELECTED_TEXT_DARK_MODE, COLOR_REGULAR_CARD_LIGHT_BLUE_DARK_MODE);
            check("card", COLOR_TOOLBAR_SELECTED_TEXT_DARK_MODE, COLOR_REGULAR_CARD_DARK_BLUE_DARK_MODE);
            check("text", palette.color(QPalette::WindowText), window);
            check("text", palette.color(QPalette::Text), alternate);
            check("link", palette.color(QPalette::Link), window);
            check("selection", palette.color(QPalette::HighlightedText), palette.color(QPalette::Highlight));
            check("button", palette.color(QPalette::ButtonText), palette.color(QPalette::Button));
            check("tool tip", palette.color(QPalette::ToolTipText), palette.color(QPalette::ToolTipBase));
        } else {
            check("card", COLOR_ADMIN_CARD_TEXT, COLOR_LIGHT_ORANGE);
            check("card", COLOR_ADMIN_CARD_TEXT, COLOR_DARK_ORANGE);
            check("card", COLOR_WHITE, COLOR_LIGHT_BLUE);
            check("card", COLOR_WHITE, COLOR_DARK_BLUE);
        }
    }
    darkModeEnabled = fBefore;
}

void GuiTests::webSitesTest()
{
    QSettings().clear();
    {
        OptionsModel model;
        QVERIFY(model.getFetchPrice());
        QVERIFY(model.getCheckUpdates());

        QSignalSpy price(&model, SIGNAL(fetchPriceChanged(bool)));
        QSignalSpy updates(&model, SIGNAL(checkUpdatesChanged(bool)));
        const QModelIndex priceIndex = model.index(OptionsModel::FetchPrice, 0);
        const QModelIndex updatesIndex = model.index(OptionsModel::CheckUpdates, 0);
        QVERIFY(model.setData(priceIndex, model.getFetchPrice()));
        QCOMPARE(price.count(), 0); // nothing changed
        QVERIFY(model.setData(priceIndex, !model.getFetchPrice()));
        QVERIFY(model.setData(updatesIndex, false));
        QCOMPARE(price.count(), 1);
        QCOMPARE(updates.count(), 1);
        QCOMPARE(updates.first().at(0).toBool(), false);
        QCOMPARE(model.data(updatesIndex, Qt::EditRole).toBool(), false);
    }
    // It is remembered
    OptionsModel model;
    QVERIFY(!model.getFetchPrice());
    QVERIFY(!model.getCheckUpdates());
    QSettings().clear();
}

void GuiTests::assetFeeTest()
{
    TestingSetup setup(CBaseChainParams::REGTEST);
    CAssetsCache* cacheBefore = passets;
    CAssetsCache cache;
    passets = &cache;
    {
        CWallet wallet;
        LOCK2(cs_main, wallet.cs_wallet);
        CKey key, other;
        key.MakeNewKey(true);
        other.MakeNewKey(true);
        wallet.AddKeyPubKey(key, key.GetPubKey());
        const CScript mine = GetScriptForDestination(key.GetPubKey().GetID());
        const CScript theirs = GetScriptForDestination(other.GetPubKey().GetID());

        CMutableTransaction funding;
        funding.vout.push_back(CTxOut(10 * COIN, mine));
        AddWallet(wallet, funding);

        // An asset is sent to somebody, and the coins come back but for the fee
        CMutableTransaction send;
        send.vin.push_back(CTxIn(COutPoint(funding.GetHash(), 0)));
        CScript assetScript = theirs;
        CAssetTransfer("FEE", 5 * COIN).ConstructTransaction(assetScript);
        send.vout.push_back(CTxOut(0, assetScript));
        send.vout.push_back(CTxOut(9 * COIN, mine));
        CWalletTx wtx(&wallet, MakeTransactionRef(send));
        QList<TransactionRecord> records = TransactionRecord::decomposeTransaction(&wallet, wtx);
        QVERIFY(records.size() >= 1);
        QCOMPARE(records[0].type, TransactionRecord::AssetFee);
        QCOMPARE((qint64)(records[0].credit + records[0].debit), (qint64)-COIN);
        QVERIFY(!records[0].isAsset());
        bool fSent = false;
        for (const TransactionRecord& record : records) {
            QVERIFY(record.type != TransactionRecord::SendToSelf);
            if (record.type == TransactionRecord::TransferTo) {
                fSent = true;
                QVERIFY(record.isAsset());
                QCOMPARE(QString::fromStdString(record.assetName), QString("FEE"));
                QVERIFY(record.fromAddress.empty());
            }
        }
        QCOMPARE(fSent, AreAssetsDeployed()); // the asset has a record of its own, where assets are active from the first block

        // Without assets it is a payment to yourself, as before
        send.vout.erase(send.vout.begin());
        records = TransactionRecord::decomposeTransaction(&wallet, CWalletTx(&wallet, MakeTransactionRef(send)));
        QCOMPARE(records.size(), 1);
        QCOMPARE(records[0].type, TransactionRecord::SendToSelf);
    }
    passets = cacheBefore;
}

void GuiTests::sourceAddressTest()
{
    TestingSetup setup(CBaseChainParams::REGTEST);
    CWallet wallet;
    LOCK2(cs_main, wallet.cs_wallet);
    CBasicKeyStore keystore;
    CKey key, other;
    key.MakeNewKey(true);
    other.MakeNewKey(true);
    wallet.AddKeyPubKey(key, key.GetPubKey());
    keystore.AddKey(other);
    const CScript mine = GetScriptForDestination(key.GetPubKey().GetID());
    const CScript theirs = GetScriptForDestination(other.GetPubKey().GetID());

    // Somebody pays this wallet; what they spend isn't in the wallet
    CMutableTransaction unknown;
    unknown.vout.push_back(CTxOut(10 * COIN, theirs));
    CMutableTransaction payment;
    payment.vin.push_back(CTxIn(COutPoint(unknown.GetHash(), 0)));
    payment.vout.push_back(CTxOut(9 * COIN, mine));
    QVERIFY(SignSignature(keystore, CTransaction(unknown), payment, 0, SIGHASH_ALL));

    bool fUnknown;
    std::vector<std::string> from = TransactionRecord::sourceAddresses(&wallet, CWalletTx(&wallet, MakeTransactionRef(payment)), fUnknown);
    QCOMPARE(from.size(), (size_t)1);
    QCOMPARE(from[0], EncodeDestination(other.GetPubKey().GetID()));
    QVERIFY(!fUnknown);
    QList<TransactionRecord> records = TransactionRecord::decomposeTransaction(&wallet, CWalletTx(&wallet, MakeTransactionRef(payment)));
    QCOMPARE(records.size(), 1);
    QCOMPARE(records[0].type, TransactionRecord::RecvWithAddress);
    QCOMPARE(records[0].fromAddress, from[0]);

    // Known from the wallet, whatever the input looks like
    AddWallet(wallet, unknown);
    payment.vin[0].scriptSig = CScript();
    from = TransactionRecord::sourceAddresses(&wallet, CWalletTx(&wallet, MakeTransactionRef(payment)), fUnknown);
    QCOMPARE(from.size(), (size_t)1);
    QVERIFY(!fUnknown);

    // Inputs that tell nothing: empty, a lone signature, junk of the right shape, something that isn't a key
    const std::vector<unsigned char> signature(71, 0x30), junk(33, 0x02 + 0x40), short_(5, 1);
    for (const CScript& script : {CScript(), CScript() << signature, CScript() << signature << junk, CScript() << short_ << ToByteVector(other.GetPubKey()), CScript() << signature << ToByteVector(other.GetPubKey()) << OP_1}) {
        payment.vin[0].prevout.hash = uint256S("01");
        payment.vin[0].scriptSig = script;
        from = TransactionRecord::sourceAddresses(&wallet, CWalletTx(&wallet, MakeTransactionRef(payment)), fUnknown);
        QVERIFY(from.empty());
        QVERIFY(fUnknown);
    }
}

void GuiTests::assetFilterTest()
{
    QStandardItemModel model;
    for (const QString& name : {"$ONE", "$TWO", "ONE", "#ONE"}) {
        QStandardItem* item = new QStandardItem(name);
        item->setData(name, AssetTableModel::AssetNameRole);
        model.appendRow(item);
    }
    AssetFilterProxy proxy;
    proxy.setSourceModel(&model);
    proxy.setAssetNamePrefix("$");
    QCOMPARE(proxy.rowCount(), 2);
    proxy.setAssetNameContains("one"); // the search doesn't bring back assets of another kind
    QCOMPARE(proxy.rowCount(), 1);
    QCOMPARE(proxy.index(0, 0).data().toString(), QString("$ONE"));
    proxy.setAssetNameContains("");
    QCOMPARE(proxy.rowCount(), 2);
    proxy.setAssetNamePrefix("");
    proxy.setAssetNameContains("ONE");
    QCOMPARE(proxy.rowCount(), 3);
}

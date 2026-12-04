// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_WALLETPLUSTESTS_H
#define RAVEN_QT_TEST_WALLETPLUSTESTS_H

#include <QObject>
#include <QTest>

/** The wallet tools that Electrum has (feat/qt-wallet-plus), with fake backends */
class WalletPlusTests : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // PSBT
    void psbtInfoTest();
    void psbtCallsTest();
    void psbtFileTest();
    void psbtDialogTest();
    void psbtErrorTest();
    void psbtAccessibilityTest();
    void psbtSendButtonTest();
    void psbtScreenshots();
    // Addresses
    void addressFilterTest();
    void addressLabelTest();
    void addressAccessibilityTest();
    void addressScreenshots();
    // Wallet information
    void walletInfoTest();
    void walletInfoScreenshots();
    // Transaction detail
    void transactionDetailTest();
    void transactionDetailScreenshots();
    // Payment requests and invoices
    void requestExpiryTest();
    void invoiceRecordTest();
    void invoicesDialogTest();
    void invoicesScreenshots();
    // Watch-only
    void watchOnlyCallTest();
    void watchOnlyDialogTest();
    void watchOnlyScreenshots();
    // CPFP
    void cpfpFeeTest();
    void cpfpDialogTest();
    void cpfpScreenshots();
    // Labels (BIP329)
    void bip329Test();
    void labelsDialogTest();
    void labelsScreenshots();
    // Address reuse
    void addressReuseTest();
    // Seed check
    void seedCompareTest();
    void seedDialogTest();
    void seedScreenshots();
    // Sweep
    void sweepParseTest();
    void sweepDialogTest();
    void sweepScreenshots();
    // Multisig
    void multisigSetupTest();
    void multisigCallsTest();
    void multisigDialogTest();
    void multisigScreenshots();
    // Hardware wallet
    void deviceKeysTest();
    void externalSignerTest();
    void hardwareDialogTest();
    void hardwareScreenshots();
    // Message encryption
    void eciesTest();
    void eciesDialogTest();
    void eciesScreenshots();
    // Merge small coins
    void consolidateCallsTest();
    void consolidateDialogTest();
    void consolidateScreenshots();
    // Tags and freezes
    void tagLookupCallsTest();
    void tagLookupDialogTest();
    void tagLookupScreenshots();
    // Several unique assets
    void uniqueBatchTest();
    void uniqueBatchDialogTest();
    void uniqueBatchScreenshots();
    // Options: the asset index
    void assetIndexOptionTest();

    void qrDecodeTest();
    void qrSendEntryTest();
    void immatureAssetTest();
    void psbtTokenControlledTest();

    void tokenAddressOpCallsTest();
    void tokenAddressOpDialogTest();
    void tokenAddressOpScreenshots();
    void xpubDeriveTest();
    void xpubWatchDialogTest();
    void walletManagerTest();
};

#endif // RAVEN_QT_TEST_WALLETPLUSTESTS_H

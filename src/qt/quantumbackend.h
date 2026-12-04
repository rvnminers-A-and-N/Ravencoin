// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_QUANTUMBACKEND_H
#define RAVEN_QT_QUANTUMBACKEND_H

#include <QList>
#include <QString>
#include <QStringList>

/**
 * What the quantum-safety screens need from the wallet, without core types, so that tests and
 * screenshots can use a fake (qt/test/quantumtests.cpp). CoreQuantumBackend implements it on CWallet.
 */
class QuantumBackend
{
public:
    /** One address whose public key (or script) is already known */
    struct ExposedAddress {
        QString address;
        QString label;
        qint64 amount = 0;          //!< coin still there, in the smallest unit
        int utxos = 0;              //!< unspent outputs there, coin and assets
        QStringList assets;         //!< "NAME amount" for each asset still there
        bool onChain = false;       //!< spent from, or a pay-to-pubkey output
        bool signedMessage = false; //!< its key signed a message
        bool sisterChain = false;   //!< exposed on the sister chain (imported hashes)
        int received = 0;           //!< payments received there; more than one: the address was reused
    };

    /** A move of everything on exposed addresses to one new address, planned (dry run) or done */
    struct MovePlan {
        bool ok = false;
        QString error;
        qint64 amount = 0;          //!< coin taken from exposed addresses
        int utxos = 0;              //!< coin outputs spent
        int assetUtxos = 0;         //!< asset outputs left where they are
        qint64 fee = 0;             //!< taken from the amount
        int bytes = 0;              //!< transaction size
        int vbytes = 0;             //!< virtual size, what the fee pays for
        QString to;                 //!< the new address (after the move)
        QString txid;               //!< after the move
    };

    virtual ~QuantumBackend() {}

    //! Exposed addresses that still hold something. Returns false when the wallet is busy; ask again later.
    virtual bool exposedAddresses(QList<ExposedAddress>& out) = 0;
    //! How many payments an address of this wallet received, and whether its key is exposed (-1: busy)
    virtual int addressUse(const QString& address, bool& exposed) = 0;
    //! Dry run: exact size and fee, nothing is sent, no passphrase needed
    virtual MovePlan planMove() = 0;
    //! Send it (asks for the passphrase of an encrypted wallet)
    virtual MovePlan move() = 0;
};

#endif // RAVEN_QT_QUANTUMBACKEND_H

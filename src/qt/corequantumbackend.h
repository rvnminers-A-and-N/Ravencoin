// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREQUANTUMBACKEND_H
#define RAVEN_QT_COREQUANTUMBACKEND_H

#include "quantumbackend.h"

class WalletModel;

/** QuantumBackend on the wallet of a WalletModel. Reads use TRY_LOCK so the GUI thread never waits on the node. */
class CoreQuantumBackend : public QuantumBackend
{
public:
    explicit CoreQuantumBackend(WalletModel* model) : model(model) {}

    bool exposedAddresses(QList<ExposedAddress>& out) override;
    int addressUse(const QString& address, bool& exposed) override;
    MovePlan planMove() override;
    MovePlan move() override;
    PQState pqState() override;
    QString newPQAddress(bool wrapped, QString& error) override;
    bool isPQAddress(const QString& address) override;
    Migration planMigration() override;
    Migration migrate() override;

private:
    WalletModel* model;
    MovePlan run(bool fDryRun);
    Migration runMigration(bool fDryRun);
};

#endif // RAVEN_QT_COREQUANTUMBACKEND_H

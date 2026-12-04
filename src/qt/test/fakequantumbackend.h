// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TEST_FAKEQUANTUMBACKEND_H
#define RAVEN_QT_TEST_FAKEQUANTUMBACKEND_H

#include "qt/quantumbackend.h"

/** A wallet that answers from fields, for tests and screenshots */
class FakeQuantumBackend : public QuantumBackend
{
public:
    QList<ExposedAddress> rows;
    MovePlan plan, done;
    bool busy = false;
    int planCalls = 0, moveCalls = 0;

    bool exposedAddresses(QList<ExposedAddress>& out) override
    {
        if (busy)
            return false;
        out = rows;
        return true;
    }
    int addressUse(const QString& address, bool& exposed) override
    {
        exposed = false;
        for (const ExposedAddress& a : rows)
            if (a.address == address) {
                exposed = true;
                return a.received;
            }
        return 0;
    }
    MovePlan planMove() override { planCalls++; return plan; }
    MovePlan move() override { moveCalls++; return done; }

    PQState pq;
    Migration migrationPlan, migrationDone;
    int newCalls = 0, migrateCalls = 0;
    bool lastWrapped = false;
    PQState pqState() override { return pq; }
    QString newPQAddress(bool wrapped, QString& error) override
    {
        newCalls++;
        lastWrapped = wrapped;
        if (!pq.active) {
            error = "not active";
            return QString();
        }
        pq.handedOut++;
        return wrapped ? QString("2N1LGaGg836mqSQqiuUBLfcyGBhyZbremDX") : QString("rcrt1zxlq0gjaq5lmd8fgvsn5mlz2mpxcjle2grrp6hg6lmhg6vukm9xws6l7jcs");
    }
    bool isPQAddress(const QString& address) override { return address.startsWith("rcrt1z"); }
    Migration planMigration() override { return migrationPlan; }
    Migration migrate() override { migrateCalls++; return migrationDone; }
};

#endif // RAVEN_QT_TEST_FAKEQUANTUMBACKEND_H

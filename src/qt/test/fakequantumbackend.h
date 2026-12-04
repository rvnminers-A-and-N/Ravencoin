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
};

#endif // RAVEN_QT_TEST_FAKEQUANTUMBACKEND_H

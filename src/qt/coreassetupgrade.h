// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_COREASSETUPGRADE_H
#define RAVEN_QT_COREASSETUPGRADE_H

#include "assetupgrade.h"

class ClientModel;

QT_BEGIN_NAMESPACE
class QTimer;
QT_END_NAMESPACE

/** The state of the activation, from the chain of this node. */
class CoreAssetUpgradeBackend : public AssetUpgradeBackend
{
    Q_OBJECT

public:
    explicit CoreAssetUpgradeBackend(QObject* parent = nullptr);

    void setClientModel(ClientModel* clientModel);

    AssetUpgradeState state() const override { return current; }

public Q_SLOTS:
    void update();

private:
    ClientModel* clientModel;
    QTimer* timer;
    AssetUpgradeState current;
};

#endif // RAVEN_QT_COREASSETUPGRADE_H

// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_QUANTUMDIALOG_H
#define RAVEN_QT_QUANTUMDIALOG_H

#include "quantumbackend.h"

#include <functional>

#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTabWidget;

/**
 * Quantum safety: the wallet's exposed addresses (public key already known: spent from, signed a message,
 * or exposed on the sister chain), reused addresses, and a helper that moves the coin to a fresh address.
 * Talks to the wallet only through QuantumBackend.
 */
class QuantumDialog : public QDialog
{
    Q_OBJECT

public:
    explicit QuantumDialog(QuantumBackend* backend, QWidget* parent = nullptr);

    //! Asks the user; tests replace it. Returns true for yes.
    std::function<bool(const QString& title, const QString& text)> confirm;
    //! Tells the user; tests replace it.
    std::function<void(const QString& title, const QString& text, bool error)> inform;

    QTableWidget* exposedTable() const { return table; }
    QPushButton* moveButton() const { return btnMove; }
    QTabWidget* tabWidget() const { return tabs; }

    //! Text of the confirmation for a planned move (also used by tests)
    QString moveConfirmationText(const QuantumBackend::MovePlan& plan) const;
    //! Text of the confirmation for a planned migration to post-quantum addresses
    QString migrationConfirmationText(const QuantumBackend::Migration& plan, const QuantumBackend::PQState& st) const;
    //! The post-quantum tab, or null while pq_v2 is not active
    QWidget* pqTab() const { return pqTabIndex >= 0 ? pqPage : nullptr; }
    QLineEdit* pqAddressField() const { return pqAddress; }
    QPushButton* newPQButton() const { return btnNewPQ; }
    QPushButton* migrateButton() const { return btnMigrate; }
    QCheckBox* pqWrappedBox() const { return pqWrapped; }

public Q_SLOTS:
    //! Unit for amounts (RavenUnits)
    void setDisplayUnit(int unit);
    void refresh();
    void moveClicked();
    void newPQClicked();
    void migrateClicked();

protected:
    QuantumBackend* backend;
    QTabWidget* tabs;
    int unit;
    QString formatAmount(qint64 amount) const;

private:
    QTableWidget* table;
    QLabel* summary;
    QLabel* emptyText;
    QPushButton* btnRefresh;
    QPushButton* btnMove;
    // pq_v2 tab, shown only while active
    QWidget* pqPage;
    int pqTabIndex = -1;
    QLabel* pqExplain;
    QCheckBox* pqWrapped;
    QLineEdit* pqAddress;
    QPushButton* btnNewPQ;
    QPushButton* btnCopyPQ;
    QPushButton* btnMigrate;
    void updatePQ();
};

#endif // RAVEN_QT_QUANTUMDIALOG_H

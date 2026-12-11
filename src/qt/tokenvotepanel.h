// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_TOKENVOTEPANEL_H
#define RAVEN_QT_TOKENVOTEPANEL_H

#include "votingbackend.h"

#include <QWidget>

#include <functional>

QT_BEGIN_NAMESPACE
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QScrollArea;
class QPushButton;
class QSpinBox;
class QStandardItemModel;
class QTableView;
QT_END_NAMESPACE

/**
 * The vote tokens of the chain (consensus votes BASE^PART, doc/vote-tokens.md): the list, the wallet's rights and tokens,
 * claiming, casting, passing tokens on, and the count that every node keeps.
 */
class TokenVotePanel : public QWidget
{
    Q_OBJECT

public:
    explicit TokenVotePanel(QWidget* parent = nullptr);
    void setBackend(VotingBackend* backend);

    /** Asks the user; replaced in tests. Returns true for yes. */
    std::function<bool(const QString& title, const QString& text)> confirm;

    QTableView* table() const { return view; }
    void selectVote(const QString& name);
    QString currentName() const { return current; }

    static QString stateText(const QString& state);
    static QString amountText(qint64 amount);
    /** One or two sentences on the deployment, for the box shown until it is active */
    static QString activationText(const TokenVoteActivation& a, int tipHeight);
    QWidget* activationBox() const { return activation; }
    QWidget* voteContent() const { return content; }
    QProgressBar* activationBar() const { return activationProgress; }

public Q_SLOTS:
    void refresh();

Q_SIGNALS:
    void message(const QString& title, const QString& message, unsigned int style);

private Q_SLOTS:
    void selectionChanged();
    void claimClicked();
    void castClicked();
    void delegateClicked();
    void updateButtons();
    void countClicked();
    void countFinished(const TokenVoteResult& result, const QString& error);

private:
    VotingBackend* backend;
    QList<TokenVote> votes;
    QString current;

    QWidget* activation;
    QLabel* activationLabel;
    QProgressBar* activationProgress;
    QWidget* content;
    QScrollArea* contentArea;
    QLabel* intro;
    QLabel* balanceText;
    QTableView* view;
    QStandardItemModel* model;
    QLabel* details;
    QTableView* optionView;
    QStandardItemModel* optionModel;
    QLabel* rightsText;
    QPushButton* buttonClaim;
    QComboBox* castOption;
    QDoubleSpinBox* castAmount;
    QPushButton* buttonCast;
    QLineEdit* delegateAddress;
    QDoubleSpinBox* delegateAmount;
    QPushButton* buttonDelegate;
    QLabel* resultText;
    QPushButton* buttonCount;
    QLabel* countText;
    QString counting;   //!< the vote being counted

    const TokenVote* currentVote() const;
    void showResult(const QString& text);
};

/** The form for a new vote token, part of the New proposal tab */
class TokenVoteForm : public QWidget
{
    Q_OBJECT

public:
    explicit TokenVoteForm(QWidget* parent = nullptr);
    void setBackend(VotingBackend* backend);
    TokenVoteDraft draft() const;
    /** Empty if the form can be sent */
    QString problem() const;

    std::function<bool(const QString& title, const QString& text)> confirm;

    QComboBox* sourceBox() const { return source; }
    QLineEdit* partEdit() const { return part; }
    QPushButton* sendButton() const { return buttonSend; }
    QLabel* resultLabel() const { return resultText; }

public Q_SLOTS:
    void refresh();
    void updateForm();

Q_SIGNALS:
    void sent(const QString& name, const QString& txid);

private Q_SLOTS:
    void sendClicked();

private:
    VotingBackend* backend;
    QComboBox* source;
    QLineEdit* part;
    QLabel* nameText;
    QLineEdit* document;
    QSpinBox* options;
    QSpinBox* snapshot;
    QSpinBox* length;
    QDoubleSpinBox* quorum;
    QDoubleSpinBox* threshold;
    QLabel* explanation;
    QPushButton* buttonSend;
    QLabel* resultText;
};

#endif // RAVEN_QT_TOKENVOTEPANEL_H

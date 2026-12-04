// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_VOTINGPAGE_H
#define RAVEN_QT_VOTINGPAGE_H

#include "assetpage.h"
#include "voteproposalmodel.h"
#include "votingbackend.h"
#include "tokenvotepanel.h"

#include <QMap>

#include <functional>

QT_BEGIN_NAMESPACE
class QAbstractButton;
class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QStandardItemModel;
class QUrl;
class QVBoxLayout;
QT_END_NAMESPACE

/** The document of a proposal, after its hash was checked. */
struct VoteDocument
{
    QString title;
    QString text;
    QStringList options;    //!< labels; empty if the document has none

    /** Read the recommended form (JSON). False if it is another kind of file, which is fine. */
    static bool parse(const QByteArray& data, VoteDocument& document);
};

/** Proposals to the holders of assets, voting, counting, and making proposals. */
class VotingPage : public AssetPage
{
    Q_OBJECT

public:
    explicit VotingPage(const PlatformStyle* platformStyle, QWidget* parent = nullptr);

    /** The page doesn't own the backend */
    void setBackend(VotingBackend* backend);

    VoteProposalModel* getModel() const { return model; }
    /** Vote tokens (consensus votes): the tab and the form in New proposal */
    TokenVotePanel* tokenPanel() const { return tokenVotes; }
    TokenVoteForm* tokenForm() const { return tokenVoteForm; }
    QComboBox* proposalKind() const { return formKind; }
    /** The proposal the tabs are about, null if there is none */
    const VoteProposal* currentProposal() const;
    void selectProposal(const QString& txid);

    /** What opens an address after the user agreed. Replaced in tests. */
    std::function<void(const QUrl&)> urlOpener;
    /** Asks for a file to read or write. Replaced in tests. */
    std::function<QString(bool fSave, const QString& title)> fileChooser;
    /** The seconds that a confirmation has to be shown. Replaced in tests. */
    int confirmDelay;

    /** The IPFS name that a file with this SHA256 has if it was added as one raw block */
    static QString documentCid(const QString& documentHash);
    /** The address of the document at the gateway; invalid if the gateway can't be used */
    static QUrl documentUrl(const QString& gateway, const QString& documentHash);
    /** An amount of an asset without zeros at the end */
    static QString amountText(qint64 amount);
    /** Text from strangers: one line, nothing invisible, not too long */
    static QString cleanText(const QString& text, int maxLength);
    static QString ballotStatusText(const QString& status);

public Q_SLOTS:
    void showTab(int index);

Q_SIGNALS:
    /** Fired when a message should be reported to the user */
    void message(const QString& title, const QString& message, unsigned int style);

protected:
    void showEvent(QShowEvent* event) override;

private Q_SLOTS:
    void updateStatus();
    void reloadProposals();
    void walletChanged();
    void workProgressed(int percent);

    void filterProposals();
    void proposalSelected();
    void updateProposal();
    void showProposalMenu(const QPoint& pos);
    void searchClicked();
    void searchFinished(int found, const QString& error);
    void lookupClicked();
    void lookupFinished(const QString& txid, const QString& error);
    void copyDocumentHash();
    void copyProposal();
    void openDocument();
    void checkDocument();

    void weightsClicked();
    void weightsFinished(const VoteWeights& weights, const QString& error);
    void updateBallot();
    void voteClicked();

    void countClicked();
    void auditClicked();
    void countFinished(const VoteCount& count, const QString& error);
    void updateResult();
    void loadBallots();
    void saveResult();

    void chooseDocument();
    void kindChanged();
    /** The kind chooser (ballots or vote tokens) is shown only once vote tokens are active */
    void updateKinds();
    void updateForm();
    void createClicked();

private:
    /** A line with what is being done, how far it is, and a button to stop it */
    struct WorkLine {
        QLabel* text;
        QProgressBar* bar;
        QPushButton* cancel;
        QWidget* widget;
    };
    enum Work {
        NoWork,
        Search,
        Lookup,
        Weights,
        Count
    };

    VotingBackend* backend;
    VoteProposalModel* model;
    VoteProposalProxy* proxy;
    QString currentTxid;
    Work work;
    bool fListChanging;
    QMap<QString, VoteDocument> documents;
    QMap<QString, VoteWeights> weights;
    QMap<QString, VoteCount> counts;
    QMap<QString, QString> signedBallots;   //!< to be counted, for each proposal
    QMap<QString, QStringList> unticked;    //!< addresses that don't vote, for each proposal
    QMap<QString, QString> ownSigned;       //!< signed by this wallet, for each proposal

    // Proposals
    AssetTableView* proposalView;
    QComboBox* proposalFilter;
    QLineEdit* proposalText;
    QSpinBox* searchHeight;
    QPushButton* buttonSearch;
    QPushButton* buttonLookup;
    QGroupBox* detailBox;
    QLabel* detailState;
    QLabel* detailAsset;
    QLabel* detailRules;
    QLabel* detailHeights;
    QLabel* detailDocument;
    QLabel* detailDocumentText;
    QLabel* detailId;
    QPushButton* buttonCopyHash;
    QPushButton* buttonOpenDocument;
    QPushButton* buttonCheckDocument;
    QPushButton* buttonCopyId;
    QPushButton* buttonVote;
    QPushButton* buttonResult;
    WorkLine searchLine;

    // Ballot
    QLabel* ballotTitle;
    QLabel* ballotWarning;
    QLabel* weightText;
    AssetTableView* addressView;
    QStandardItemModel* addressModel;
    QPushButton* buttonWeights;
    WorkLine weightsLine;
    QGroupBox* choiceBox;
    QVBoxLayout* choiceLayout;
    QWidget* choiceWidget;
    QList<QAbstractButton*> choiceButtons;  //!< the options, and abstain at the end
    QString choiceShown;                    //!< what the buttons were made for
    QPushButton* buttonCast;
    QLabel* ballotText;
    QPlainTextEdit* signedText;
    QPushButton* buttonCopySigned;
    QPushButton* buttonSaveSigned;

    // Result
    QLabel* resultTitle;
    QLabel* resultState;
    QPushButton* buttonCount;
    QPushButton* buttonAudit;
    QCheckBox* liveCount;
    WorkLine countLine;
    QGroupBox* signedBox;
    QPlainTextEdit* signedInput;
    QPushButton* buttonLoadBallots;
    AssetTableView* optionView;
    QStandardItemModel* optionModel;
    QLabel* resultText;
    QLabel* resultHash;
    QPushButton* buttonCopyTally;
    QLineEdit* expectedHash;
    QLabel* expectedText;
    QGroupBox* auditBox;
    AssetTableView* countedView;
    QStandardItemModel* countedModel;
    QPushButton* buttonSaveAudit;
    QString auditNote;

    // New proposal
    QComboBox* formKind;
    QLabel* formKindLabel;
    QLabel* formKindText;
    QStackedWidget* formStack;
    TokenVoteForm* tokenVoteForm;
    TokenVotePanel* tokenVotes;
    QComboBox* formAsset;
    QLabel* formAssetText;
    QCheckBox* formOfficial;
    QLineEdit* formDocument;
    QPushButton* buttonChooseDocument;
    QLabel* formDocumentText;
    QSpinBox* formOptions;
    QComboBox* formMethod;
    QComboBox* formBallots;
    QLabel* formBallotsText;
    QComboBox* formSnapshot;
    QSpinBox* formSnapshotHeight;
    QLabel* formSnapshotText;
    QSpinBox* formLength;
    QLabel* formLengthText;
    QDoubleSpinBox* formQuorum;
    QLabel* formQuorumText;
    QDoubleSpinBox* formThreshold;
    QLabel* formTimes;
    QPushButton* buttonCreate;
    QLabel* formText;

    QWidget* createProposals();
    QWidget* createBallot();
    QWidget* createResult();
    QWidget* createForm();
    WorkLine createWorkLine(const QString& name, QWidget* parent);
    void setWork(Work work, const QString& text);
    /** Tell how the work has ended */
    void endWork(WorkLine& line, const QString& text);
    void updateButtons();
    void keepSelection();
    void updateEmptyTexts();
    void updateChoices();

    VoteProposal::State currentState() const;
    QString optionText(const VoteProposal& proposal, int option) const;
    QString choiceText(const VoteProposal& proposal, quint16 choice) const;
    QString proposalTitle(const VoteProposal& proposal) const;
    QString weightsText(const VoteProposal& proposal, const VoteWeights& weights) const;
    /** Why this wallet can't vote now, empty if it can */
    QString ballotProblem() const;
    /** Why the proposal can't be counted, empty if it can */
    QString countProblem() const;
    QString formProblem() const;
    QStringList checkedAddresses() const;
    bool currentChoice(quint16& choice) const;
    ProposalDraft draft() const;
    void startCount(bool fAudit);
    bool saveText(const QString& title, const QString& text);
    bool warnSyncing();
};

#endif // RAVEN_QT_VOTINGPAGE_H

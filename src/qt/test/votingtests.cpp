// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "votingtests.h"

#include "qt/corevotingbackend.h"
#include "qt/darkstyle.h"
#include "qt/guiutil.h"
#include "qt/platformstyle.h"
#include "qt/sendcoinsdialog.h"
#include "qt/votingpage.h"
#include "qt/optionsmodel.h"
#include "qt/walletmodel.h"
#include "wallet/wallet.h"

#include "chainparams.h"
#include "test/test_raven.h"
#include "validation.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTableView>
#include <QStandardItemModel>
#include <QTabWidget>
#include <QTimer>
#include <QUrl>

#include <limits>

Q_DECLARE_METATYPE(VoteWeights)
Q_DECLARE_METATYPE(VoteCount)

static const int TIP = 100000;
static const QByteArray DOCUMENT = "{\"title\": \"New logo\", \"text\": \"Shall we take the new logo?\", \"options\": [\"Yes, take it\", \"No & keep the old one\", \"Ask again\"]}";
static const QString TALLY_HASH = QString("c0ffee").repeated(10) + "abcd";

namespace {

QString Txid(int n)
{
    return QString("%1").arg(n, 64, 16, QChar('0')).replace(0, 6, "ab12cd");
}

QString DocumentHash()
{
    return QString::fromLatin1(QCryptographicHash::hash(DOCUMENT, QCryptographicHash::Sha256).toHex());
}

VoteProposal MakeProposal(int n, const QString& asset, int first, int length)
{
    VoteProposal entry;
    entry.txid = Txid(n);
    entry.height = first - 60;
    entry.blockHash = Txid(1000 + n);
    entry.asset = asset;
    entry.options = 3;
    entry.snapshotHeight = first - 61;
    entry.firstHeight = first;
    entry.endHeight = first + length - 1;
    entry.finalHeight = entry.endHeight + 60;
    entry.quorum = 1000;
    entry.threshold = 5000;
    entry.documentHash = DocumentHash();
    return entry;
}

/** A backend without a node. */
class FakeBackend : public VotingBackend
{
public:
    AssetFeatureStatus currentStatus;
    int tip = TIP;
    QList<VoteProposal> list;
    int from = 1;
    QStringList assets;
    QStringList owners; //!< assets whose owner token it holds
    bool fCurrent = true;
    bool fLocked = false;
    bool fUnlock = true;
    bool fWorking = false;
    bool fCancelled = false;
    QString lastWork;
    QString lastBallots;
    QString prepareError, sendError, signError;
    qint64 funding = 0;
    ProposalDraft lastDraft;
    QStringList sent;
    QString gateway = "https://gateway.example/ipfs/%s";

    AssetFeatureStatus status() const override { return currentStatus; }
    bool isSyncing() const override { return currentStatus.state == AssetFeatureStatus::Syncing; }
    int tipHeight() const override { return tip; }
    QList<VoteProposal> proposals() const override { return list; }
    int searchedFrom() const override { return from; }
    QStringList votableAssets() const override { return assets; }
    bool ownsToken(const QString& asset) const override { return owners.contains(asset); }
    bool isCurrent(const VoteCount&) const override { return fCurrent; }
    bool isCurrent(const VoteWeights&) const override { return fCurrent; }
    bool start(const QString& text) { if (fWorking) return false; lastWork = text; fCancelled = false; return fWorking = true; }
    bool startSearch(int fromHeight) override { return start(QString("search %1").arg(fromHeight)); }
    bool startLookup(const QString& txid, int height) override { return start(QString("lookup %1 %2").arg(txid).arg(height)); }
    bool startWeights(const VoteProposal& proposal) override { return start("weights " + proposal.txid); }
    bool startCount(const VoteProposal& proposal, const QString& ballots, bool fAudit) override
    {
        lastBallots = ballots;
        return start((fAudit ? "audit " : "count ") + proposal.txid);
    }
    void cancelWork() override { fCancelled = true; }
    bool isWorking() const override { return fWorking; }
    bool isWalletLocked() const override { return fLocked; }
    std::shared_ptr<void> unlockWallet() override { return fUnlock ? std::make_shared<int>(1) : nullptr; }
    std::unique_ptr<PendingVote> prepareBallots(const VoteProposal& proposal, quint16 choice, const QStringList& addresses, QString& error) override
    {
        error = prepareError;
        if (!error.isEmpty())
            return nullptr;
        std::unique_ptr<PendingVote> pending(new PendingVote);
        pending->fee = 1234567;
        pending->funding = funding;
        pending->fEstimated = funding > 0;
        pending->transactions = funding ? 2 : 1;
        prepared = QString("ballot %1 %2 %3").arg(proposal.txid).arg(choice).arg(addresses.join(","));
        return pending;
    }
    std::unique_ptr<PendingVote> prepareProposal(const ProposalDraft& draft, QString& error) override
    {
        error = prepareError;
        if (!error.isEmpty())
            return nullptr;
        lastDraft = draft;
        std::unique_ptr<PendingVote> pending(new PendingVote);
        pending->fee = 7654321;
        pending->snapshotHeight = draft.snapshotHeight ? draft.snapshotHeight : tip;
        pending->firstHeight = std::max(pending->snapshotHeight, tip + 1) + 60;
        pending->endHeight = pending->firstHeight + draft.length - 1;
        pending->finalHeight = pending->endHeight + 60;
        prepared = "proposal " + draft.asset;
        return pending;
    }
    bool send(PendingVote&, QStringList& txids, QString& error) override
    {
        error = sendError;
        if (!error.isEmpty())
            return false;
        sent.append(prepared);
        txids.append(Txid(999));
        return true;
    }
    bool signBallots(const VoteProposal& proposal, quint16 choice, const QStringList& addresses, QString& ballots, QString& error) override
    {
        error = signError;
        if (!error.isEmpty())
            return false;
        ballots = QString("[{\"address\":\"%1\",\"choice\":%2}]").arg(addresses.join(",")).arg(choice);
        sent.append("signed " + proposal.txid);
        return true;
    }
    // Vote tokens
    bool fTokensActive = true;
    QList<TokenVote> tokens;
    QStringList tokenSources;
    QString tokenError;
    QStringList tokenCalls;
    bool tokenVotesActive() const override { return fTokensActive; }
    TokenVoteActivation activation = StartedActivation();
    static TokenVoteActivation StartedActivation()
    {
        TokenVoteActivation a;
        a.state = "started";
        a.period = 144;
        a.threshold = 108;
        a.elapsed = 60;
        a.count = 40;
        a.sinceHeight = 288;
        a.fAssetsV2Active = true;
        return a;
    }
    TokenVoteActivation tokenVoteActivation() const override
    {
        TokenVoteActivation a = activation;
        if (fTokensActive) {
            a.state = "active";
            a.fAssetsV2Active = true;
        }
        return a;
    }
    QList<TokenVote> tokenVotes() const override { return tokens; }
    QStringList tokenVoteSources() const override { return tokenSources; }
    bool issueTokenVote(const TokenVoteDraft& draft, QString& txid, QString& error) override
    {
        error = tokenError;
        if (!error.isEmpty())
            return false;
        tokenCalls << QString("issue %1 %2 %3 %4 %5 %6 %7").arg(draft.source, draft.part).arg(draft.options).arg(draft.snapshotHeight).arg(draft.length).arg(draft.quorum).arg(draft.threshold);
        txid = Txid(777);
        return true;
    }
    bool claimTokens(const QString& name, QString& txid, qint64& minted, QString& error) override
    {
        error = tokenError;
        if (!error.isEmpty())
            return false;
        tokenCalls << "claim " + name;
        txid = Txid(778);
        minted = 30000000000;
        return true;
    }
    bool castTokens(const QString& name, int option, qint64 amount, QString& txid, QString& error) override
    {
        error = tokenError;
        if (!error.isEmpty())
            return false;
        tokenCalls << QString("cast %1 %2 %3").arg(name).arg(option).arg(amount);
        txid = Txid(779);
        return true;
    }
    bool delegateTokens(const QString& name, const QString& address, qint64 amount, QString& txid, QString& error) override
    {
        error = tokenError;
        if (!error.isEmpty())
            return false;
        tokenCalls << QString("delegate %1 %2 %3").arg(name, address).arg(amount);
        txid = Txid(780);
        return true;
    }
    void walletHasChanged() { Q_EMIT walletChanged(); }
    QStringList resultCalls;
    bool startTokenResult(const QString& name) override { resultCalls << name; return true; }
    void finishTokenResult(const TokenVoteResult& r, const QString& error = QString()) { Q_EMIT tokenResultFinished(r, error); }
    QString formatAmount(qint64 amount) const override { return QString::number(amount / 100000000.0, 'f', 8) + " COIN"; }
    QString gatewayUrl() const override { return gateway; }

    void changed() { Q_EMIT statusChanged(); }
    void newBlock(int blocks = 1) { tip += blocks; Q_EMIT proposalsChanged(); }
    void progress(int percent) { Q_EMIT workProgress(percent); }
    void finishSearch(int found, const QString& error = QString()) { fWorking = false; Q_EMIT searchFinished(found, error); }
    void finishLookup(const QString& txid, const QString& error = QString()) { fWorking = false; Q_EMIT lookupFinished(txid, error); }
    void finishWeights(const VoteWeights& weights, const QString& error = QString()) { fWorking = false; Q_EMIT weightsFinished(weights, error); }
    void finishCount(const VoteCount& count, const QString& error = QString()) { fWorking = false; Q_EMIT countFinished(count, error); }

private:
    QString prepared;
};

static const QString ADDRESS_1 = "mAddressOne1111111111111111111111";
static const QString ADDRESS_2 = "mAddressTwo2222222222222222222222";
static const QString ADDRESS_3 = "mAddressThree33333333333333333333";

enum { NOT_OPEN = 1, OPEN, CLOSING, FINAL, INVALID, SIGNED, APPROVAL };

void FillBackend(FakeBackend& backend)
{
    VoteProposal open = MakeProposal(OPEN, "ALPHA", TIP - 1000, 43200);
    open.fOfficial = true;
    open.fMine = true;
    VoteProposal notOpen = MakeProposal(NOT_OPEN, "ALPHA", TIP + 30, 1440);
    notOpen.fMine = true;
    VoteProposal closing = MakeProposal(CLOSING, "BETA/SUB", TIP - 500, 470);
    closing.quorum = 0;
    VoteProposal final = MakeProposal(FINAL, "ALPHA", TIP - 5000, 1000);
    final.fOfficial = true;
    final.fMine = true;
    VoteProposal invalid = MakeProposal(INVALID, "BETA#", TIP - 100, 10);
    invalid.error = "ends-before-voting-opens";
    VoteProposal collected = MakeProposal(SIGNED, "$GAMMA", TIP - 100, 5000);
    collected.fSigned = true;
    VoteProposal approval = MakeProposal(APPROVAL, "#MEMBER", TIP - 100, 5000);
    approval.fApproval = true;
    backend.list = {notOpen, open, closing, final, invalid, collected, approval};
    backend.assets = QStringList({"ALPHA", "BETA#"});
    backend.owners = QStringList({"ALPHA"});

    TokenVote board;
    board.name = "ALPHA^BOARD";
    board.source = "ALPHA";
    board.state = "open";
    board.options = 3;
    board.registrationHeight = board.snapshotHeight = TIP - 100;
    board.endHeight = TIP + 43100;
    board.finalHeight = board.endHeight + 60;
    board.quorum = 1000;
    board.threshold = 5000;
    board.minted = 70000000000;
    board.tallies = {10000000000, 40000000000, 0};
    board.tallyAddresses = QStringList({"mTallyZero111111111111111111111111", "mTallyOne2222222222222222222222222", "mTallyTwo3333333333333333333333333"});
    board.held = 5000000000;
    board.claimable = 30000000000;
    board.fOwner = true;
    TokenVote old = board;
    old.name = "BETA^OLD";
    old.source = "BETA#";
    old.state = "expired";
    old.endHeight = TIP - 10;
    old.held = 0;
    old.claimable = 0;
    old.tallies = {300000000, 100000000};
    old.tallyAddresses = QStringList({"mOldZero", "mOldOne"});
    old.options = 2;
    old.minted = 500000000;
    backend.tokens = {board, old};
    backend.tokenSources = QStringList({"ALPHA", "ALPHA#"});
}

VoteWeights MakeWeights(int n)
{
    VoteWeights weights;
    weights.proposal = Txid(n);
    weights.snapshotBlock = Txid(2000 + n);
    weights.weight = 15050000000;
    weights.eligible = 100000000000;
    weights.reason = VoteWeights::None;
    VoteAddress one, two, frozen;
    one.address = ADDRESS_1;
    one.amount = 10000000000;
    two.address = ADDRESS_2;
    two.amount = 5050000000;
    frozen.address = ADDRESS_3;
    frozen.amount = 700000000;
    frozen.kind = VoteAddress::Frozen;
    weights.frozen = frozen.amount;
    weights.addresses = {one, two, frozen};
    return weights;
}

VoteCount MakeCount(const FakeBackend& backend, int n, bool fFinal)
{
    VoteCount count;
    count.proposal = Txid(n);
    for (const VoteProposal& proposal : backend.list) {
        if (proposal.txid == count.proposal)
            count.countedThrough = std::min(backend.tip, proposal.endHeight);
    }
    count.fFinal = fFinal;
    count.tipHash = Txid(3000);
    count.snapshotBlock = Txid(2000 + n);
    count.total = 120000000000;
    count.eligible = 100000000000;
    count.frozen = 700000000;
    count.options = {30000000000, 10000000000, 0};
    count.passed = {true, false, false};
    count.abstained = 5000000000;
    count.cast = 45000000000;
    count.voters = 3;
    count.fQuorum = true;
    count.winner = 0;
    count.fPassed = true;
    count.tallyHash = TALLY_HASH;
    count.text = "assetvote-tally 1\nresult passed\n";
    auto ballot = [&count](const QString& address, quint16 choice, qint64 weight, int height, const QString& status) {
        CountedBallot entry;
        entry.address = address;
        entry.choice = choice;
        entry.weight = weight;
        entry.height = height;
        entry.id = Txid(height);
        entry.status = status;
        count.ballots.append(entry);
    };
    ballot(ADDRESS_1, 1, 30000000000, 99100, "superseded");
    ballot(ADDRESS_1, 0, 30000000000, 99200, "counted");
    ballot(ADDRESS_2, 1, 10000000000, 99300, "counted");
    ballot(ADDRESS_3, 0, 0, 99301, "frozen");
    ballot(QString(), 7, 0, 99302, "bad-choice");
    ballot(ADDRESS_3, VoteProposal::ABSTAIN, 5000000000, 99400, "counted");
    return count;
}

std::unique_ptr<const PlatformStyle>& Style()
{
    static std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    return style;
}

template <typename T>
T* Find(QWidget& page, const QString& name)
{
    T* widget = page.findChild<T*>(name);
    if (!widget)
        qFatal("no widget %s", qPrintable(name));
    return widget;
}

struct TestPage
{
    FakeBackend backend;
    VotingPage page;
    QList<QUrl> opened;
    QString file;

    TestPage() : page(Style().get())
    {
        page.urlOpener = [this](const QUrl& url) { opened.append(url); };
        page.fileChooser = [this](bool, const QString&) { return file; };
        page.confirmDelay = 0;
        FillBackend(backend);
        page.setBackend(&backend);
    }
    QPushButton* button(const char* name) { return Find<QPushButton>(page, name); }
    QString text(const char* name) { return Find<QLabel>(page, name)->text(); }
    AssetTableView* view(const char* name) { return Find<AssetTableView>(page, name); }
    QString cell(const char* name, int row, int column) { return view(name)->model()->index(row, column).data().toString(); }
    /** Select the row as the user does */
    void select(int n)
    {
        AssetTableView* table = view("proposalView");
        for (int row = 0; row < table->model()->rowCount(); row++) {
            if (table->model()->index(row, 0).data(VoteProposalModel::TxidRole).toString() == Txid(n)) {
                table->selectRow(row);
                return;
            }
        }
        QFAIL("no such proposal in the list");
    }
    QAbstractButton* choice(int option) { return Find<QAbstractButton>(page, QString("choice%1").arg(option)); }
    void writeFile(const QTemporaryDir& dir, const QByteArray& data)
    {
        file = dir.path() + "/document.json";
        QFile out(file);
        QVERIFY(out.open(QIODevice::WriteOnly));
        out.write(data);
    }
    void checkDocument(const QTemporaryDir& dir)
    {
        writeFile(dir, DOCUMENT);
        button("buttonCheckDocument")->click();
    }
};

/** Answer the next message box, and keep its texts */
void AnswerBox(QMessageBox::StandardButton answer, QString* text = nullptr, QMessageBox::StandardButton* defaultButton = nullptr)
{
    QTimer::singleShot(0, qApp, [answer, text, defaultButton]() {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            QMessageBox* box = qobject_cast<QMessageBox*>(widget);
            if (!box || !box->isVisible())
                continue;
            if (text)
                *text = box->text() + "\n" + box->informativeText();
            if (defaultButton)
                *defaultButton = box->standardButton(box->defaultButton());
            QAbstractButton* button = box->button(answer);
            if (!button)
                button = box->buttons().first();
            button->setEnabled(true);
            button->click();
            return;
        }
        qWarning("no message box");
    });
}

QStringList Assets(const QAbstractItemModel* model)
{
    QStringList names;
    for (int row = 0; row < model->rowCount(); row++)
        names.append(model->index(row, 0).data().toString());
    names.sort();
    return names;
}

} // namespace

void VotingTests::initTestCase()
{
    qRegisterMetaType<VoteWeights>();
    qRegisterMetaType<VoteCount>();
    QVERIFY(settingsDir.isValid());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
}

void VotingTests::init()
{
    QSettings().clear();
}

void VotingTests::modelTest()
{
    FakeBackend backend;
    FillBackend(backend);
    VoteProposalModel model;
    model.setProposals(backend.list, TIP);
    QCOMPARE(model.rowCount(), 7);
    QCOMPARE(model.columnCount(), (int)VoteProposalModel::ColumnCount);

    const QList<VoteProposal::State> states = {VoteProposal::NotOpen, VoteProposal::Open, VoteProposal::Closing, VoteProposal::Final, VoteProposal::Invalid, VoteProposal::Open, VoteProposal::Open};
    for (int row = 0; row < model.rowCount(); row++) {
        QCOMPARE(model.state(row), states.at(row));
        QCOMPARE(model.index(row, VoteProposalModel::State).data().toString(), VoteProposalModel::stateText(states.at(row)));
    }
    QCOMPARE(model.index(1, VoteProposalModel::Kind).data().toString(), VoteProposalModel::tr("Official"));
    QVERIFY(model.index(1, VoteProposalModel::Kind).data(Qt::FontRole).value<QFont>().bold());
    QCOMPARE(model.index(0, VoteProposalModel::Kind).data().toString(), VoteProposalModel::tr("Not official"));
    QCOMPARE(model.index(0, VoteProposalModel::Quorum).data().toString(), QString("10%"));
    QCOMPARE(model.index(2, VoteProposalModel::Quorum).data().toString(), VoteProposalModel::tr("None"));
    QCOMPARE(model.index(0, VoteProposalModel::Threshold).data().toString(), QString("50%"));
    QVERIFY(model.index(5, VoteProposalModel::Ballots).data().toString().contains("weaker"));
    // A screen reader is told the mark and the state
    QVERIFY(model.index(1, 0).data(Qt::AccessibleTextRole).toString().contains(VoteProposalModel::tr("official")));

    // The states change with the blocks: the first and the last block for ballots
    const VoteProposal& proposal = model.proposal(0);
    QCOMPARE(proposal.stateAt(proposal.firstHeight - 2), VoteProposal::NotOpen);
    QCOMPARE(proposal.stateAt(proposal.firstHeight - 1), VoteProposal::Open); // a ballot sent now can be in the first block
    QCOMPARE(proposal.stateAt(proposal.endHeight - 1), VoteProposal::Open);
    QCOMPARE(proposal.stateAt(proposal.endHeight), VoteProposal::Closing);
    QCOMPARE(proposal.stateAt(proposal.finalHeight - 1), VoteProposal::Closing);
    QCOMPARE(proposal.stateAt(proposal.finalHeight), VoteProposal::Final);

    // Changes keep the rows
    QPersistentModelIndex kept = model.index(3, 0);
    QSignalSpy reset(&model, SIGNAL(modelReset()));
    QList<VoteProposal> list = backend.list;
    list.removeAt(0);
    list[0].fOrphaned = true;
    VoteProposal sent = MakeProposal(50, "NEW", TIP + 60, 100);
    sent.height = -1;
    list.prepend(sent);
    model.setProposals(list, TIP + 1);
    QCOMPARE(reset.count(), 0);
    QVERIFY(kept.isValid());
    QCOMPARE(kept.data(VoteProposalModel::TxidRole).toString(), Txid(FINAL));
    QCOMPARE(model.rowOf(Txid(NOT_OPEN)), -1);
    QCOMPARE(model.state(model.rowOf(Txid(OPEN))), VoteProposal::Orphaned);
    QCOMPARE(model.state(model.rowOf(Txid(50))), VoteProposal::Unconfirmed);
    for (const VoteProposal& entry : list)
        QVERIFY(!VoteProposalModel::stateDetail(entry, TIP).isEmpty());
}

void VotingTests::filterTest()
{
    TestPage test;
    QAbstractItemModel* model = test.view("proposalView")->model();
    QComboBox* filter = Find<QComboBox>(test.page, "proposalFilter");
    QCOMPARE(model->rowCount(), 7);
    filter->setCurrentIndex(filter->findData(VoteProposalProxy::Mine));
    QCOMPARE(Assets(model), QStringList({"ALPHA", "ALPHA", "ALPHA"}));
    filter->setCurrentIndex(filter->findData(VoteProposalProxy::Official));
    QCOMPARE(model->rowCount(), 2);
    filter->setCurrentIndex(filter->findData(VoteProposalProxy::OpenNow));
    QCOMPARE(Assets(model), QStringList({"#MEMBER", "$GAMMA", "ALPHA"}));
    filter->setCurrentIndex(filter->findData(VoteProposalProxy::Ended));
    QCOMPARE(Assets(model), QStringList({"ALPHA", "BETA/SUB"}));
    filter->setCurrentIndex(0);
    QLineEdit* text = Find<QLineEdit>(test.page, "proposalText");
    text->setText("beta");
    QCOMPARE(Assets(model), QStringList({"BETA#", "BETA/SUB"}));
    text->setText(Txid(OPEN));
    QCOMPARE(model->rowCount(), 1);
    text->setText("nothing");
    QCOMPARE(model->rowCount(), 0);
    QVERIFY(!test.view("proposalView")->shownEmptyText().isEmpty());
}

void VotingTests::textTest()
{
    QCOMPARE(VotingPage::amountText(0), QString("0"));
    QCOMPARE(VotingPage::amountText(100000000), QString("1"));
    QCOMPARE(VotingPage::amountText(15050000000), QString("150.5"));
    QCOMPARE(VotingPage::amountText(1), QString("0.00000001"));
    QCOMPARE(VotingPage::amountText(2100000000000000000), QString("21000000000"));
    QCOMPARE(VoteProposalModel::percentText(1000), QString("10%"));
    QCOMPARE(VoteProposalModel::percentText(1250), QString("12.5%"));
    QCOMPARE(VoteProposalModel::percentText(10000), QString("100%"));
    QCOMPARE(VoteProposalModel::percentText(0), QString("0%"));
    QCOMPARE(VoteProposalModel::percentText(6667), QString("66.67%"));
    // Nothing from strangers that plays with lines or directions
    QCOMPARE(VotingPage::cleanText(QString("a\n\tb") + QChar(0x202e) + "c" + QChar(0x200b) + "d", 100), QString("a bcd"));
    QCOMPARE(VotingPage::cleanText("abcdef", 3), QString("abc..."));
    for (const char* status : {"counted", "superseded", "no-weight", "frozen", "conflict", "wrong-snapshot", "bad-choice", "not-signed", "bad-signature"})
        QVERIFY(!VotingPage::ballotStatusText(status).isEmpty());

    // ipfs add --cid-version=1 of "hello world" without a line end
    QCOMPARE(VotingPage::documentCid("b94d27b9934d3e08a52e52d7da7dabfac484efe37a5380ee9088f7ace2efcde9"), QString("bafkreifzjut3te2nhyekklss27nh3k72ysco7y32koao5eei66wof36n5e"));
    QCOMPARE(VotingPage::documentCid("b94d"), QString());
}

void VotingTests::documentTest()
{
    VoteDocument document;
    QVERIFY(VoteDocument::parse(DOCUMENT, document));
    QCOMPARE(document.title, QString("New logo"));
    QCOMPARE(document.options.size(), 3);
    VoteDocument other;
    QVERIFY(!VoteDocument::parse("just text", other));
    QVERIFY(!VoteDocument::parse("[1, 2]", other));
    QVERIFY(!VoteDocument::parse("{\"title\": 5}", other));

    TestPage test;
    QTemporaryDir dir;
    test.select(OPEN);
    QCOMPARE(test.choice(0)->text(), VotingPage::tr("Option %1").arg(0));
    QVERIFY(test.text("ballotWarning").contains("checked the document"));

    // Another file is refused
    QString text;
    test.writeFile(dir, DOCUMENT + " ");
    AnswerBox(QMessageBox::Ok, &text);
    test.button("buttonCheckDocument")->click();
    QVERIFY(text.contains("not the document"));
    QCOMPARE(test.choice(0)->text(), VotingPage::tr("Option %1").arg(0));

    test.checkDocument(dir);
    QVERIFY(test.text("detailDocumentText").contains("New logo"));
    QVERIFY(test.text("detailDocumentText").contains("Shall we take"));
    QCOMPARE(test.choice(0)->text(), QString("Option 0: Yes, take it"));
    QCOMPARE(test.choice(1)->text(), QString("Option 1: No && keep the old one")); // shown as one &
    QVERIFY(test.text("ballotWarning").isEmpty());
    QVERIFY(test.text("ballotTitle").contains("New logo"));
    // It belongs to this proposal
    test.select(CLOSING);
    QCOMPARE(test.choice(0)->text(), VotingPage::tr("Option %1").arg(0));

    // Nothing was chosen
    test.file.clear();
    test.button("buttonCheckDocument")->click();
}

void VotingTests::pageStatesTest()
{
    TestPage test;
    QVERIFY(test.page.banner()->text().isEmpty());
    QVERIFY(test.page.tabs()->isEnabled());

    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, "syncing");
    test.backend.changed();
    QVERIFY(test.page.tabs()->isEnabled());
    QCOMPARE(test.page.banner()->text(), QString("syncing"));

    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, "not active");
    test.backend.changed();
    QVERIFY(!test.page.tabs()->isEnabled());
    QCOMPARE(test.page.getModel()->rowCount(), 0);
    QVERIFY(test.view("proposalView")->shownEmptyText().isEmpty());

    // Pruned: usable, with a text
    test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::Ready, "pruned");
    test.backend.list[1].fPruned = true;
    test.backend.changed();
    QVERIFY(test.page.tabs()->isEnabled());
    QCOMPARE(test.page.banner()->text(), QString("pruned"));
    test.select(OPEN);
    QVERIFY(test.text("detailState").contains("pruned"));
    QVERIFY(test.text("ballotText").contains("pruned"));
    QVERIFY(test.text("resultState").contains("pruned"));
    QVERIFY(!test.button("buttonWeights")->isEnabled());
    QVERIFY(!test.button("buttonCount")->isEnabled());

    // Nothing yet
    test.backend.currentStatus = AssetFeatureStatus();
    test.backend.list.clear();
    test.backend.from = -1;
    test.backend.changed();
    QVERIFY(test.view("proposalView")->shownEmptyText().contains("reading the blocks"));
    QVERIFY(!test.button("buttonVote")->isEnabled());
    QVERIFY(!test.button("buttonCast")->isEnabled());
    test.backend.from = 500;
    test.backend.changed();
    QVERIFY(test.view("proposalView")->shownEmptyText().contains("500"));

    // No backend at all
    VotingPage page(Style().get());
    QVERIFY(!Find<QPushButton>(page, "buttonSearch")->isEnabled());
}

void VotingTests::searchTest()
{
    TestPage test;
    QSpinBox* height = Find<QSpinBox>(test.page, "searchHeight");
    QCOMPARE(height->value(), TIP - 43200);
    test.page.show();
    test.button("buttonSearch")->click();
    QCOMPARE(test.backend.lastWork, QString("search %1").arg(TIP - 43200));
    QVERIFY(!test.button("buttonSearch")->isEnabled());
    QProgressBar* bar = Find<QProgressBar>(test.page, "searchProgress");
    QVERIFY(bar->isVisible());
    test.backend.progress(42);
    QCOMPARE(bar->value(), 42);
    QVERIFY(test.button("searchCancel")->isVisible());
    test.button("searchCancel")->click();
    QVERIFY(test.backend.fCancelled);
    test.backend.finishSearch(2, "Cancelled");
    QVERIFY(!bar->isVisible());
    QVERIFY(test.text("searchText").contains("2"));
    QVERIFY(test.button("buttonSearch")->isEnabled());
    test.button("buttonSearch")->click();
    test.backend.finishSearch(0, "This node is pruned.");
    QVERIFY(test.text("searchText").contains("pruned"));

    // By its transaction
    QLineEdit* text = Find<QLineEdit>(test.page, "proposalText");
    QVERIFY(!test.button("buttonLookup")->isEnabled());
    text->setText(Txid(77));
    QVERIFY(test.button("buttonLookup")->isEnabled());
    test.button("buttonLookup")->click();
    QCOMPARE(test.backend.lastWork, QString("lookup %1 -1").arg(Txid(77)));
    test.backend.finishLookup(Txid(77), "not found");
    QVERIFY(test.text("searchText").contains("not found"));
    text->setText(Txid(77) + ":1234");
    test.button("buttonLookup")->click();
    QCOMPARE(test.backend.lastWork, QString("lookup %1 1234").arg(Txid(77)));
    test.backend.list.append(MakeProposal(77, "FOUND", TIP - 10, 100));
    test.backend.finishLookup(Txid(77));
    QVERIFY(test.page.currentProposal());
    QCOMPARE(test.page.currentProposal()->asset, QString("FOUND"));
}

void VotingTests::detailsTest()
{
    TestPage test;
    test.select(OPEN);
    QVERIFY(test.text("detailAsset").contains("official, from the owner"));
    QVERIFY(test.text("detailState").contains("Open"));
    QVERIFY(test.text("detailRules").contains("10%"));
    QVERIFY(test.text("detailRules").contains("50%"));
    QCOMPARE(test.text("detailDocument"), DocumentHash());
    QCOMPARE(test.text("detailId"), Txid(OPEN));
    test.button("buttonCopyHash")->click();
    QCOMPARE(QApplication::clipboard()->text(), DocumentHash());
    test.button("buttonCopyId")->click();
    QCOMPARE(QApplication::clipboard()->text(), Txid(OPEN));
    test.select(CLOSING);
    QVERIFY(test.text("detailAsset").contains("not official"));
    QVERIFY(test.text("detailRules").contains("No quorum"));
    QVERIFY(test.text("detailState").contains("Closing"));
    test.button("buttonResult")->click();
    QCOMPARE(test.page.tabs()->currentIndex(), 2);
    test.button("buttonVote")->click();
    QCOMPARE(test.page.tabs()->currentIndex(), 1);

    // The selection outlives a new list and a filter
    test.backend.newBlock();
    QCOMPARE(test.page.currentProposal()->txid, Txid(CLOSING));
    Find<QLineEdit>(test.page, "proposalText")->setText("ALPHA");
    QCOMPARE(test.page.currentProposal()->txid, Txid(CLOSING));
}

void VotingTests::gatewayTest()
{
    const QString hash = DocumentHash();
    QVERIFY(VotingPage::documentUrl("https://gateway.example/ipfs/%s", hash).toString().startsWith("https://gateway.example/ipfs/bafkrei"));
    for (const char* bad : {"", "https://gateway.example/", "file:///%s", "javascript:%s", "%s"})
        QVERIFY(!VotingPage::documentUrl(bad, hash).isValid());
    QVERIFY(!VotingPage::documentUrl("https://gateway.example/%s", "zz").isValid());

    TestPage test;
    test.select(OPEN);
    QVERIFY(test.opened.isEmpty()); // nothing is fetched by itself
    QString text;
    QMessageBox::StandardButton defaultButton;
    AnswerBox(QMessageBox::No, &text, &defaultButton);
    test.button("buttonOpenDocument")->click();
    QVERIFY(test.opened.isEmpty());
    QCOMPARE(defaultButton, QMessageBox::No);
    QVERIFY(text.contains(VotingPage::documentCid(hash)));
    QVERIFY(text.contains("gateway.example learns your network address"));
    AnswerBox(QMessageBox::Yes);
    test.button("buttonOpenDocument")->click();
    QCOMPARE(test.opened.size(), 1);

    test.backend.gateway = "nonsense";
    AnswerBox(QMessageBox::Ok, &text);
    test.button("buttonOpenDocument")->click();
    QCOMPARE(test.opened.size(), 1);
}

void VotingTests::weightsTest()
{
    TestPage test;
    test.page.show();
    test.select(NOT_OPEN);
    test.page.showTab(1);
    // Can be worked out before voting opens, as the snapshot is there
    QVERIFY(test.button("buttonWeights")->isEnabled());
    test.select(OPEN);
    QVERIFY(test.text("weightText").contains("needs no index"));
    QVERIFY(!test.button("buttonCast")->isEnabled());
    test.button("buttonWeights")->click();
    QCOMPARE(test.backend.lastWork, "weights " + Txid(OPEN));
    QProgressBar* bar = Find<QProgressBar>(test.page, "weightsProgress");
    QVERIFY(bar->isVisible());
    test.backend.progress(10);
    QCOMPARE(bar->value(), 10);
    test.button("weightsCancel")->click();
    QVERIFY(test.backend.fCancelled);
    test.backend.finishWeights(VoteWeights(), "Cancelled");
    QCOMPARE(test.text("weightsText"), VotingPage::tr("Cancelled."));
    QVERIFY(!bar->isVisible());

    test.button("buttonWeights")->click();
    test.backend.finishWeights(MakeWeights(OPEN));
    QVERIFY(test.text("weightText").contains("150.5 ALPHA"));
    QVERIFY(test.text("weightText").contains("15.05%"));
    QVERIFY(test.text("weightText").contains("7 were frozen"));
    QCOMPARE(test.view("addressView")->model()->rowCount(), 3);
    QVERIFY(test.cell("addressView", 2, 2).contains("Frozen"));
    // One that can't vote can't be ticked
    QVERIFY(test.view("addressView")->model()->index(0, 0).flags() & Qt::ItemIsUserCheckable);
    QVERIFY(!(test.view("addressView")->model()->index(2, 0).flags() & Qt::ItemIsUserCheckable));

    // Why there are none
    const QList<QPair<VoteWeights::Reason, QString> > reasons = {
        {VoteWeights::AllFrozen, "frozen"}, {VoteWeights::WatchOnlyWallet, "only watches"}, {VoteWeights::SentBefore, "had sent it on"},
        {VoteWeights::ReceivedLater, "received it after the snapshot"}, {VoteWeights::NeverHeld, "held no ALPHA"}};
    for (const QPair<VoteWeights::Reason, QString>& reason : reasons) {
        VoteWeights weights = MakeWeights(OPEN);
        weights.weight = 0;
        weights.addresses.clear();
        weights.reason = reason.first;
        test.button("buttonWeights")->click();
        test.backend.finishWeights(weights);
        QVERIFY2(test.text("weightText").contains(reason.second), qPrintable(test.text("weightText")));
        QVERIFY(test.text("weightText").contains("index"));
        QVERIFY(!test.button("buttonCast")->isEnabled());
        QVERIFY(!test.view("addressView")->isVisible());
    }

    // Sent on since: the votes stay
    VoteWeights weights = MakeWeights(OPEN);
    weights.fSentSince = true;
    test.button("buttonWeights")->click();
    test.backend.finishWeights(weights);
    QVERIFY(test.text("weightText").contains("sent on since then"));

    // An error
    test.button("buttonWeights")->click();
    test.backend.finishWeights(VoteWeights(), "Block 5 is not available");
    QVERIFY(test.text("weightsText").contains("Block 5"));
    QVERIFY(test.text("weightText").contains("150.5")); // what was known stays
}

void VotingTests::ballotTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(1);
    test.select(OPEN);
    test.backend.finishWeights(MakeWeights(OPEN));
    QPushButton* cast = test.button("buttonCast");
    QVERIFY(!cast->isEnabled());
    QCOMPARE(test.text("ballotText"), VotingPage::tr("Choose an option."));
    test.choice(1)->click();
    QVERIFY(cast->isEnabled());
    test.choice(0)->click();
    QVERIFY(!test.choice(1)->isChecked());

    // Without addresses
    QStandardItemModel* addresses = static_cast<QStandardItemModel*>(test.view("addressView")->model());
    addresses->item(0)->setCheckState(Qt::Unchecked);
    addresses->item(1)->setCheckState(Qt::Unchecked);
    QVERIFY(!cast->isEnabled());
    addresses->item(1)->setCheckState(Qt::Checked);
    QVERIFY(cast->isEnabled());

    // Refused, at each step
    test.backend.fUnlock = false;
    cast->click();
    QVERIFY(test.backend.sent.isEmpty());
    test.backend.fUnlock = true;
    test.backend.prepareError = "no money";
    QString text;
    AnswerBox(QMessageBox::Ok, &text);
    cast->click();
    QVERIFY(text.contains("no money"));
    test.backend.prepareError.clear();
    QMessageBox::StandardButton defaultButton = QMessageBox::NoButton;
    AnswerBox(QMessageBox::Cancel, &text, &defaultButton);
    cast->click();
    QVERIFY(test.backend.sent.isEmpty());
    QCOMPARE(defaultButton, QMessageBox::Cancel);
    QVERIFY(text.contains("Option 0"));
    QVERIFY(text.contains("50.5"));
    QVERIFY(text.contains("0.01234567 COIN"));
    QVERIFY(text.contains("public"));
    QVERIFY(!text.contains("belong together"));
    test.backend.sendError = "rejected";
    AnswerBox(QMessageBox::Yes);
    QTimer::singleShot(50, qApp, []() { AnswerBox(QMessageBox::Ok); });
    cast->click();
    QVERIFY(test.backend.sent.isEmpty());
    test.backend.sendError.clear();

    // Sent
    AnswerBox(QMessageBox::Yes);
    cast->click();
    QCOMPARE(test.backend.sent, QStringList({QString("ballot %1 0 %2").arg(Txid(OPEN), ADDRESS_2)}));
    QVERIFY(test.text("ballotText").contains(Txid(999)));
    QVERIFY(test.cell("addressView", 1, 2).contains("not in a block yet"));
    QCOMPARE(test.cell("addressView", 0, 2), VotingPage::tr("None"));
    QVERIFY(test.text("weightText").contains("You can change your vote"));

    // The text about the sending stays with its proposal
    test.select(APPROVAL);
    QVERIFY(!test.text("ballotText").contains(Txid(999)));
    test.select(OPEN);
    QVERIFY(test.text("ballotText").contains(Txid(999)));

    // A block: the ballots are looked for again, the ticks stay
    test.backend.newBlock();
    QCOMPARE(test.backend.lastWork, "weights " + Txid(OPEN));
    VoteWeights weights = MakeWeights(OPEN);
    OwnBallot ballot;
    ballot.txid = Txid(999);
    ballot.height = TIP + 1;
    ballot.choice = 0;
    ballot.addresses = QStringList({ADDRESS_2});
    weights.ballots.append(ballot);
    test.backend.finishWeights(weights);
    QCOMPARE(test.cell("addressView", 1, 2), VotingPage::tr("Option %1").arg(0));
    QCOMPARE(addresses->item(0)->checkState(), Qt::Unchecked);
    QCOMPARE(addresses->item(1)->checkState(), Qt::Checked);

    // Change of the vote, with two addresses and a payment first
    addresses->item(0)->setCheckState(Qt::Checked);
    Find<QAbstractButton>(test.page, "choiceAbstain")->click();
    test.backend.funding = 1000000;
    AnswerBox(QMessageBox::Yes, &text);
    cast->click();
    QVERIFY(text.contains("Change your vote"));
    QVERIFY(text.contains("Abstain"));
    QVERIFY(text.contains("about "));
    QVERIFY(text.contains("paid a small amount first"));
    QVERIFY(text.contains("belong together"));
    QVERIFY(text.contains("replaces your earlier ballot"));
    QCOMPARE(test.backend.sent.last(), QString("ballot %1 65535 %2,%3").arg(Txid(OPEN), ADDRESS_1, ADDRESS_2));

    // Locked
    test.backend.fLocked = true;
    test.select(APPROVAL);
    test.backend.finishWeights(MakeWeights(APPROVAL));
    test.choice(0)->click();
    QVERIFY(test.text("ballotText").contains("locked"));
    QVERIFY(cast->isEnabled());
}

void VotingTests::approvalTest()
{
    TestPage test;
    test.page.showTab(1);
    test.select(APPROVAL);
    test.backend.finishWeights(MakeWeights(APPROVAL));
    QVERIFY(qobject_cast<QCheckBox*>(test.choice(0)));
    test.choice(0)->click();
    test.choice(2)->click();
    QVERIFY(test.choice(0)->isChecked());
    AnswerBox(QMessageBox::Yes);
    test.button("buttonCast")->click();
    QVERIFY(test.backend.sent.last().contains(QString("%1 5 ").arg(Txid(APPROVAL))));
    // Abstaining and choosing exclude each other
    QAbstractButton* abstain = Find<QAbstractButton>(test.page, "choiceAbstain");
    abstain->click();
    QVERIFY(!test.choice(0)->isChecked() && !test.choice(2)->isChecked());
    AnswerBox(QMessageBox::Yes);
    test.button("buttonCast")->click();
    QVERIFY(test.backend.sent.last().contains(QString("%1 0 ").arg(Txid(APPROVAL))));
    test.choice(1)->click();
    QVERIFY(!abstain->isChecked());
}

void VotingTests::signedTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(1);
    test.select(SIGNED);
    QVERIFY(test.text("ballotWarning").contains("weaker"));
    test.backend.finishWeights(MakeWeights(SIGNED));
    test.choice(2)->click();
    QString text;
    AnswerBox(QMessageBox::Yes, &text);
    test.button("buttonCast")->click();
    QVERIFY(text.contains("Nothing is sent"));
    QVERIFY(text.contains("weaker"));
    QCOMPARE(test.backend.sent.last(), "signed " + Txid(SIGNED));
    QPlainTextEdit* ballots = Find<QPlainTextEdit>(test.page, "signedText");
    QVERIFY(ballots->isVisible());
    QVERIFY(ballots->toPlainText().contains(ADDRESS_1));
    test.button("buttonCopySigned")->click();
    QCOMPARE(QApplication::clipboard()->text(), ballots->toPlainText());
    QTemporaryDir dir;
    test.file = dir.path() + "/ballots.json";
    test.button("buttonSaveSigned")->click();
    QFile saved(test.file);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QVERIFY(saved.readAll().contains(ADDRESS_2.toLatin1()));
    // They belong to their proposal
    test.select(OPEN);
    QVERIFY(!ballots->isVisible());
    test.select(SIGNED);
    QVERIFY(ballots->isVisible());
    QVERIFY(!test.button("buttonCast")->isEnabled()); // a choice isn't kept
    test.choice(1)->click();
    test.backend.signError = "no key";
    QTimer::singleShot(50, qApp, []() { AnswerBox(QMessageBox::Ok); });
    AnswerBox(QMessageBox::Yes);
    test.button("buttonCast")->click();

    // Counting needs the list
    test.page.showTab(2);
    QPlainTextEdit* input = Find<QPlainTextEdit>(test.page, "signedInput");
    QVERIFY(input->isVisible());
    QVERIFY(!Find<QCheckBox>(test.page, "liveCount")->isVisible());
    test.button("buttonLoadBallots")->click();
    QVERIFY(input->toPlainText().contains(ADDRESS_2));
    test.select(OPEN);
    QVERIFY(!input->isVisible());
    QVERIFY(input->toPlainText().isEmpty());
    test.select(SIGNED);
    test.button("buttonCount")->click();
    QVERIFY(test.backend.lastBallots.contains(ADDRESS_2));
    test.backend.finishCount(MakeCount(test.backend, SIGNED, false));
    QVERIFY(test.text("resultState").contains("no others"));
}

void VotingTests::countTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(2);
    QVERIFY(test.page.currentProposal()); // the first one in the list
    test.select(NOT_OPEN);
    QVERIFY(!test.button("buttonCount")->isEnabled());
    QVERIFY(test.text("resultState").contains("Not open"));
    test.select(OPEN);
    QVERIFY(test.text("resultState").contains("Not counted yet"));
    QVERIFY(!test.button("buttonCopyTally")->isEnabled());
    test.button("buttonCount")->click();
    QCOMPARE(test.backend.lastWork, "count " + Txid(OPEN));
    QVERIFY(Find<QProgressBar>(test.page, "countProgress")->isVisible());
    QVERIFY(!test.button("buttonAudit")->isEnabled());
    test.button("countCancel")->click();
    QVERIFY(test.backend.fCancelled);
    test.backend.finishCount(VoteCount(), "Cancelled");
    QCOMPARE(test.text("countText"), VotingPage::tr("Cancelled."));

    test.button("buttonCount")->click();
    test.backend.finishCount(MakeCount(test.backend, OPEN, false));
    QVERIFY(test.text("resultState").contains("Preliminary"));
    QVERIFY(test.text("resultText").contains("Would pass now: Option 0"));
    QVERIFY(test.text("resultText").contains("450 of 1000"));
    QVERIFY(test.text("resultText").contains("45.00%"));
    QVERIFY(test.text("resultText").contains("somebody has to act"));
    QCOMPARE(test.cell("optionView", 0, 1), QString("300"));
    QCOMPARE(test.cell("optionView", 0, 2), QString("75.00%"));
    QCOMPARE(test.cell("optionView", 0, 3), VotingPage::tr("Would pass now"));
    QCOMPARE(test.cell("optionView", 3, 1), QString("50")); // abstained
    QCOMPARE(test.text("resultHash"), TALLY_HASH);
    test.button("buttonCopyTally")->click();
    QCOMPARE(QApplication::clipboard()->text(), TALLY_HASH);

    // A published hash
    QLineEdit* expected = Find<QLineEdit>(test.page, "expectedHash");
    expected->setText(TALLY_HASH.toUpper());
    QVERIFY(test.text("expectedText").contains("the same"));
    expected->setText(QString(64, '0'));
    QVERIFY(test.text("expectedText").contains("isn't final"));
    expected->setText("12");
    QVERIFY(test.text("expectedText").contains("64"));
    expected->clear();

    // Each way not to pass
    VoteCount count = MakeCount(test.backend, OPEN, false);
    count.fPassed = false;
    test.backend.finishCount(count);
    QVERIFY(test.text("resultText").contains("threshold"));
    count.winner = -1;
    test.backend.finishCount(count);
    QVERIFY(test.text("resultText").contains("no single option"));
    count.fQuorum = false;
    test.backend.finishCount(count);
    QVERIFY(test.text("resultText").contains("quorum isn't reached"));

    // The states after the end
    test.select(CLOSING);
    test.backend.finishCount(MakeCount(test.backend, CLOSING, false));
    QVERIFY(test.text("resultState").contains("reorganisation could still change"));
    test.select(FINAL);
    test.backend.finishCount(MakeCount(test.backend, FINAL, true));
    QVERIFY(test.text("resultState").contains("Final result"));
    QVERIFY(test.text("resultText").contains("Passed: Option 0"));
    QCOMPARE(test.cell("optionView", 0, 3), VotingPage::tr("Passed"));
    expected->setText(QString(64, '0'));
    QVERIFY(test.text("expectedText").contains("wrong"));
    // The counts belong to their proposals
    test.select(OPEN);
    QVERIFY(test.text("resultText").contains("quorum isn't reached"));
}

void VotingTests::liveTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(2);
    test.select(OPEN);
    test.backend.newBlock();
    QVERIFY(test.backend.lastWork.isEmpty()); // the first count is the user's
    test.backend.finishCount(MakeCount(test.backend, OPEN, false));
    test.backend.newBlock();
    QCOMPARE(test.backend.lastWork, "count " + Txid(OPEN));
    test.backend.newBlock(); // one at a time
    test.backend.finishCount(MakeCount(test.backend, OPEN, false));
    // Not on another tab, and not if it is switched off
    test.backend.lastWork.clear();
    test.page.showTab(0);
    test.backend.newBlock();
    QVERIFY(test.backend.lastWork.isEmpty());
    test.page.showTab(2);
    Find<QCheckBox>(test.page, "liveCount")->setChecked(false);
    test.backend.newBlock();
    QVERIFY(test.backend.lastWork.isEmpty());

    // After the end only once more, when it is final
    Find<QCheckBox>(test.page, "liveCount")->setChecked(true);
    test.select(CLOSING);
    test.backend.finishCount(MakeCount(test.backend, CLOSING, false));
    test.backend.newBlock();
    QVERIFY(test.backend.lastWork.isEmpty());
    test.backend.newBlock(60);
    QCOMPARE(test.backend.lastWork, "count " + Txid(CLOSING));
    test.backend.finishCount(MakeCount(test.backend, CLOSING, true));
    test.backend.lastWork.clear();
    test.backend.newBlock();
    QVERIFY(test.backend.lastWork.isEmpty());
}

void VotingTests::reorgTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(2);
    test.select(CLOSING);
    Find<QCheckBox>(test.page, "liveCount")->setChecked(false);
    test.backend.finishCount(MakeCount(test.backend, CLOSING, false));
    test.backend.fCurrent = false;
    test.backend.newBlock();
    QVERIFY(test.text("resultState").contains("reorganised after this count"));
    Find<QCheckBox>(test.page, "liveCount")->setChecked(true);
    test.backend.newBlock();
    QCOMPARE(test.backend.lastWork, "count " + Txid(CLOSING));
    test.backend.fCurrent = true;
    test.backend.finishCount(MakeCount(test.backend, CLOSING, false));
    QVERIFY(!test.text("resultState").contains("after this count"));

    // The snapshot block was replaced
    test.page.showTab(1);
    test.select(OPEN);
    test.backend.finishWeights(MakeWeights(OPEN));
    test.choice(0)->click();
    QVERIFY(test.button("buttonCast")->isEnabled());
    test.backend.fCurrent = false;
    test.backend.newBlock();
    QVERIFY(!test.button("buttonCast")->isEnabled());
    QVERIFY(test.text("ballotText").contains("reorganised"));
    test.backend.fCurrent = true;

    // The proposal itself is gone
    test.backend.list[1].fOrphaned = true;
    test.backend.newBlock();
    QVERIFY(test.text("detailState").contains("replaced"));
    QVERIFY(!test.button("buttonCast")->isEnabled());
    QVERIFY(!test.button("buttonCount")->isEnabled());
    test.backend.list.removeAt(1);
    test.backend.newBlock();
    QVERIFY(!test.page.currentProposal());
    QVERIFY(!test.button("buttonCast")->isEnabled());
}

void VotingTests::auditTest()
{
    TestPage test;
    test.page.show();
    test.page.showTab(2);
    test.select(FINAL);
    test.backend.finishCount(MakeCount(test.backend, FINAL, true));
    QVERIFY(!test.view("countedView")->isVisible());
    test.button("buttonAudit")->click();
    QCOMPARE(test.backend.lastWork, "audit " + Txid(FINAL));
    VoteCount audit = MakeCount(test.backend, FINAL, true);
    audit.fAudit = true;
    test.backend.finishCount(audit);
    QVERIFY(test.view("countedView")->isVisible());
    QVERIFY(test.text("resultText").contains("same tally hash"));
    QCOMPARE(test.view("countedView")->model()->rowCount(), 6);
    QCOMPARE(test.cell("countedView", 0, 3), VotingPage::ballotStatusText("superseded"));
    QCOMPARE(test.cell("countedView", 1, 1), QString("Option 0"));
    QCOMPARE(test.cell("countedView", 4, 0), VotingPage::tr("Unknown"));
    QCOMPARE(test.cell("countedView", 5, 1), VotingPage::tr("Abstain"));
    QTemporaryDir dir;
    test.file = dir.path() + "/tally.txt";
    test.button("buttonSaveAudit")->click();
    QFile saved(test.file);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), audit.text.toUtf8()); // the bytes that the hash covers

    test.button("buttonAudit")->click();
    audit.tallyHash = QString(64, 'd');
    test.backend.finishCount(audit);
    QVERIFY(test.text("resultText").contains("another tally hash"));
}

void VotingTests::formTest()
{
    TestPage test;
    test.page.showTab(3);
    QComboBox* asset = Find<QComboBox>(test.page, "formAsset");
    QLineEdit* document = Find<QLineEdit>(test.page, "formDocument");
    QPushButton* create = test.button("buttonCreate");
    QCOMPARE(asset->count(), 2);
    // What the owner of the project decided
    QCOMPARE(Find<QDoubleSpinBox>(test.page, "formQuorum")->value(), 10.0);
    QCOMPARE(Find<QDoubleSpinBox>(test.page, "formThreshold")->value(), 50.0);
    QCOMPARE(Find<QSpinBox>(test.page, "formLength")->value(), 43200);
    QVERIFY(!create->isEnabled());

    // Official only with the owner token
    QCheckBox* official = Find<QCheckBox>(test.page, "formOfficial");
    asset->setEditText("ALPHA");
    QVERIFY(official->isEnabled());
    asset->setEditText("OTHER");
    QVERIFY(!official->isEnabled());
    QVERIFY(test.text("formAssetText").contains("isn't shown as official"));

    document->setText("12");
    QVERIFY(!create->isEnabled());
    QVERIFY(!document->styleSheet().isEmpty());
    document->setText(DocumentHash().toUpper());
    QVERIFY(create->isEnabled());
    asset->setEditText("");
    QVERIFY(!create->isEnabled());
    asset->setEditText("ALPHA");

    // A file fills in the hash and the options
    document->clear();
    QTemporaryDir dir;
    test.writeFile(dir, DOCUMENT);
    test.button("buttonChooseDocument")->click();
    QCOMPARE(document->text(), DocumentHash());
    QCOMPARE(Find<QSpinBox>(test.page, "formOptions")->value(), 3);
    QVERIFY(test.text("formDocumentText").contains("New logo"));
    test.writeFile(dir, "plain text");
    test.button("buttonChooseDocument")->click();
    QVERIFY(test.text("formDocumentText").contains("recommended form"));

    // The rules of the snapshot in words
    QComboBox* snapshot = Find<QComboBox>(test.page, "formSnapshot");
    QSpinBox* height = Find<QSpinBox>(test.page, "formSnapshotHeight");
    QVERIFY(!height->isEnabled());
    QVERIFY(test.text("formSnapshotText").contains("nobody can buy votes after seeing"));
    QVERIFY(test.text("formTimes").contains(QString::number(TIP + 61)));
    QVERIFY(test.text("formTimes").contains(QString::number(TIP + 61 + 43199)));
    QVERIFY(test.text("formTimes").contains(QString::number(TIP + 61 + 43199 + 60)));
    snapshot->setCurrentIndex(1);
    QVERIFY(height->isEnabled());
    height->setValue(TIP + 100);
    QVERIFY(test.text("formSnapshotText").contains("buy or borrow"));
    QVERIFY(test.text("formTimes").contains(QString::number(TIP + 160)));
    height->setValue(TIP - 100);
    QVERIFY(test.text("formSnapshotText").contains("already know"));
    height->setValue(TIP + 600000);
    QVERIFY(!create->isEnabled());
    snapshot->setCurrentIndex(0);
    QVERIFY(create->isEnabled());

    Find<QDoubleSpinBox>(test.page, "formQuorum")->setValue(0);
    QVERIFY(test.text("formQuorumText").contains("No quorum"));
    Find<QSpinBox>(test.page, "formLength")->setValue(1440);
    QVERIFY(test.text("formLengthText").contains("24"));
    QComboBox* ballots = Find<QComboBox>(test.page, "formBallots");
    ballots->setCurrentIndex(1);
    QVERIFY(test.text("formBallotsText").contains("weaker"));
    // What was typed survives new assets in the wallet
    test.backend.assets.append("NEWER");
    Q_EMIT test.backend.walletChanged();
    QCOMPARE(asset->currentText(), QString("ALPHA"));
    QCOMPARE(asset->count(), 3);
}

void VotingTests::createTest()
{
    TestPage test;
    test.page.showTab(3);
    Find<QComboBox>(test.page, "formAsset")->setEditText("ALPHA");
    Find<QLineEdit>(test.page, "formDocument")->setText(DocumentHash().toUpper());
    Find<QCheckBox>(test.page, "formOfficial")->setChecked(true);
    Find<QSpinBox>(test.page, "formOptions")->setValue(4);
    Find<QComboBox>(test.page, "formMethod")->setCurrentIndex(1);
    Find<QDoubleSpinBox>(test.page, "formQuorum")->setValue(12.5);
    Find<QDoubleSpinBox>(test.page, "formThreshold")->setValue(66.67);
    QPushButton* create = test.button("buttonCreate");
    QVERIFY2(create->isEnabled(), qPrintable(test.text("formText")));

    test.backend.fUnlock = false;
    create->click();
    test.backend.fUnlock = true;
    QString text;
    test.backend.prepareError = "The asset does not exist";
    AnswerBox(QMessageBox::Ok, &text);
    create->click();
    QVERIFY(text.contains("does not exist"));
    test.backend.prepareError.clear();
    AnswerBox(QMessageBox::Cancel, &text);
    create->click();
    QVERIFY(test.backend.sent.isEmpty());
    for (const char* part : {"ALPHA", "official", "any number per ballot", "12.5%", "66.67%", "0.07654321 COIN", "nothing forces anyone"})
        QVERIFY2(text.contains(part), part);
    QVERIFY(text.contains(DocumentHash()));
    AnswerBox(QMessageBox::Yes);
    create->click();
    QCOMPARE(test.backend.sent, QStringList({"proposal ALPHA"}));
    const ProposalDraft& draft = test.backend.lastDraft;
    QCOMPARE(draft.documentHash, DocumentHash());
    QCOMPARE(draft.options, 4);
    QVERIFY(draft.fApproval && draft.fOfficial && !draft.fSigned);
    QCOMPARE(draft.quorum, 1250);
    QCOMPARE(draft.threshold, 6667);
    QCOMPARE(draft.length, 43200);
    QCOMPARE(draft.snapshotHeight, 0);
    QVERIFY(test.text("formText").contains(Txid(999)));
    QVERIFY(!create->isEnabled()); // the document is empty again, so that nothing is sent twice
}

void VotingTests::accessibilityTest()
{
    TestPage test;
    test.select(OPEN);
    QVERIFY(!test.page.accessibleName().isEmpty());

    // Everything that takes the focus has a name, from itself, its text or a label
    for (QWidget* widget : test.page.findChildren<QWidget*>()) {
        if (!widget->objectName().startsWith("qt_") && widget->focusPolicy() != Qt::NoFocus && !widget->objectName().isEmpty()) {
            bool fNamed = !widget->accessibleName().isEmpty();
            if (QAbstractButton* button = qobject_cast<QAbstractButton*>(widget))
                fNamed |= !button->text().isEmpty();
            for (QLabel* label : test.page.findChildren<QLabel*>())
                fNamed |= label->buddy() == widget;
            if (qobject_cast<QTabWidget*>(widget) || qobject_cast<QLabel*>(widget))
                fNamed = true;
            QVERIFY2(fNamed, qPrintable(widget->objectName() + " " + widget->metaObject()->className()));
        }
    }

    // No key is used twice on one tab, nor one of the menus
    for (int tab = 0; tab < test.page.tabs()->count(); tab++) {
        QStringList keys = {"Alt+F", "Alt+W", "Alt+H"};
        for (int i = 0; i < test.page.tabs()->count(); i++)
            keys.append(QKeySequence::mnemonic(test.page.tabs()->tabText(i)).toString());
        QStringList texts;
        for (QAbstractButton* button : test.page.tabs()->widget(tab)->findChildren<QAbstractButton*>())
            texts.append(button->text());
        for (QLabel* label : test.page.tabs()->widget(tab)->findChildren<QLabel*>()) {
            if (label->buddy())
                texts.append(label->text());
        }
        for (const QString& text : texts) {
            const QString key = QKeySequence::mnemonic(text).toString();
            QVERIFY2(key.isEmpty() || !keys.contains(key), qPrintable(text));
            keys.append(key);
        }
    }

    for (const char* name : {"proposalView", "addressView", "optionView", "countedView"})
        QVERIFY(!test.view(name)->tabKeyNavigation());
}

void VotingTests::parseBallotsTest()
{
    std::vector<voting::SignedBallot> ballots;
    QString error;
    const QString one = "{\"address\":\"a\",\"choice\":1,\"sequence\":5,\"signatures\":[\"AA==\"]}";
    QVERIFY(CoreVotingBackend::parseBallots("", ballots, error));
    QVERIFY(ballots.empty());
    QVERIFY(CoreVotingBackend::parseBallots(one, ballots, error));
    QCOMPARE((int)ballots.size(), 1);
    QCOMPARE((int)ballots[0].nSequence, 5);
    QVERIFY(CoreVotingBackend::parseBallots("[" + one + "," + one + "]", ballots, error));
    QCOMPARE((int)ballots.size(), 2);
    QVERIFY(CoreVotingBackend::parseBallots(one + "\n\n[" + one + "]\n", ballots, error));
    QCOMPARE((int)ballots.size(), 2);
    for (const char* bad : {"nonsense", "5", "[5]", "{}", "[{\"address\":1}]", "{\"address\":\"a\",\"choice\":70000,\"sequence\":5,\"signatures\":[]}"}) {
        error.clear();
        QVERIFY2(!CoreVotingBackend::parseBallots(bad, ballots, error), bad);
        QVERIFY(!error.isEmpty());
    }
}

void VotingTests::walletGoneTest()
{
    // At shutdown the wallet model goes while the update timer is armed: the timer must not reach the freed wallet
    // (exit 139 after stop: tokenVoteSources locked cs_wallet of a freed wallet)
    TestingSetup setup(CBaseChainParams::REGTEST);
    bitdb.MakeMock();
    // The wallet model's restricted-asset table reads this database; the test setup has none
    std::unique_ptr<CMyRestrictedDB> restricted;
    if (!pmyrestricteddb) {
        restricted.reset(new CMyRestrictedDB(1 << 20, true, true));
        pmyrestricteddb = restricted.get();
    }
    {
        std::unique_ptr<CWalletDBWrapper> dbw(new CWalletDBWrapper(&bitdb, "wallet_gone.dat"));
        std::unique_ptr<CWallet> wallet(new CWallet(std::move(dbw)));
        bool firstRun;
        wallet->LoadWallet(firstRun);
        std::unique_ptr<const PlatformStyle> platformStyle(PlatformStyle::instantiate("other"));
        OptionsModel optionsModel;
        CoreVotingBackend backend;
        QSignalSpy updates(&backend, SIGNAL(proposalsChanged()));

        // Armed by the wallet, then the model and the wallet go before the timer fires
        WalletModel* model = new WalletModel(platformStyle.get(), wallet.get(), &optionsModel);
        backend.setWalletModel(model);
        delete model;
        wallet.reset();
        QTest::qWait(1000);
        QCOMPARE(updates.count(), 0);
        QVERIFY(backend.tokenVoteSources().isEmpty());
        QVERIFY(!backend.isWalletLocked());
        QVERIFY(!backend.unlockWallet());

        // Unloaded the usual way: the timer stops as well
        std::unique_ptr<CWalletDBWrapper> dbw2(new CWalletDBWrapper(&bitdb, "wallet_gone2.dat"));
        CWallet wallet2(std::move(dbw2));
        wallet2.LoadWallet(firstRun);
        WalletModel model2(platformStyle.get(), &wallet2, &optionsModel);
        backend.setWalletModel(&model2);
        backend.setWalletModel(nullptr);
        QTest::qWait(1000);
        QCOMPARE(updates.count(), 0);
    }
    bitdb.Flush(true);
    bitdb.Reset();
    if (restricted)
        pmyrestricteddb = nullptr;
}

void VotingTests::coreBackendTest()
{
    TestingSetup setup(CBaseChainParams::REGTEST);
    CoreVotingBackend backend;
    // Nothing without a chain model and a wallet
    QVERIFY(backend.proposals().isEmpty());
    QVERIFY(backend.votableAssets().isEmpty());
    QVERIFY(!backend.ownsToken("ALPHA"));
    const AssetFeatureStatus::State state = backend.status().state;
    QVERIFY(state == AssetFeatureStatus::NotActive || state == AssetFeatureStatus::Syncing);
    QVERIFY(!backend.startWeights(MakeProposal(1, "ALPHA", 100, 100)));
    QVERIFY(!backend.startCount(MakeProposal(1, "ALPHA", 100, 100), QString(), false));
    QString error;
    QVERIFY(!backend.prepareBallots(MakeProposal(1, "ALPHA", 100, 100), 0, {ADDRESS_1}, error));
    QVERIFY(!backend.prepareProposal(ProposalDraft(), error));
    QVERIFY(!backend.unlockWallet());
    QVERIFY(!backend.isWalletLocked());

    // A search of a chain that has no proposals
    QSignalSpy search(&backend, SIGNAL(searchFinished(int,QString)));
    QVERIFY(backend.startSearch(0));
    QVERIFY(backend.isWorking());
    QVERIFY(!backend.startSearch(0)); // one at a time
    QVERIFY(search.count() || search.wait());
    QCOMPARE(search.first().at(0).toInt(), 0);
    QCOMPARE(search.first().at(1).toString(), QString());
    QVERIFY(!backend.isWorking());
    QCOMPARE(backend.searchedFrom(), 0);

    QSignalSpy lookup(&backend, SIGNAL(lookupFinished(QString,QString)));
    QVERIFY(backend.startLookup(Txid(5), -1));
    QVERIFY(lookup.count() || lookup.wait());
    QVERIFY(!lookup.first().at(1).toString().isEmpty());

    // What a count says about itself
    VoteCount count;
    count.tipHash = QString::fromStdString(GetParams().GenesisBlock().GetHash().GetHex());
    QVERIFY(backend.isCurrent(count));
    count.tipHash = Txid(1);
    QVERIFY(!backend.isCurrent(count));
}

extern bool darkModeEnabled;

/** Pictures of the page, for a review: set VOTING_SCREENSHOTS to a directory */
void VotingTests::screenshots()
{
    const QString dir = QString::fromLocal8Bit(qgetenv("VOTING_SCREENSHOTS"));
    if (dir.isEmpty())
        QSKIP("VOTING_SCREENSHOTS is not set");
    QVERIFY(QDir().mkpath(dir));
    QTemporaryDir files;

    const QFont font = QApplication::font();
    for (bool fDark : {false, true}) {
        if (fDark)
            QApplication::setStyle(new DarkStyle);
        darkModeEnabled = fDark;
        for (bool fLarge : {false, true}) {
            QFont testFont("Open Sans");
            testFont.setPointSizeF(fLarge ? 16 : 10);
            QApplication::setFont(testFont);

            const QString prefix = QString("%1/%2-%3-").arg(dir, fDark ? "dark" : "light", fLarge ? "large" : "normal");
            TestPage test;
            test.page.resize(1150, 760);
            auto shot = [&test, &prefix](const QString& name) {
                QTest::qWait(50);
                QVERIFY(test.page.grab().save(prefix + name + ".png"));
            };
            auto grabBox = [&prefix](const QString& box, const QString& name) {
                QTimer::singleShot(80, qApp, [&prefix, box, name]() {
                    for (QWidget* widget : QApplication::topLevelWidgets()) {
                        if (widget->objectName() == box) {
                            widget->grab().save(prefix + name + ".png");
                            widget->close();
                        }
                    }
                });
            };
            test.page.show();
            test.select(OPEN);
            shot("proposals");
            test.checkDocument(files);
            shot("proposals-document");
            grabBox("openWithGateway", "gateway");
            test.button("buttonOpenDocument")->click();
            test.button("buttonSearch")->click();
            test.backend.progress(37);
            shot("proposals-search");
            test.backend.finishSearch(0);

            test.page.showTab(1);
            shot("ballot-before");
            test.button("buttonWeights")->click();
            test.backend.progress(64);
            shot("ballot-working");
            VoteWeights weights = MakeWeights(OPEN);
            OwnBallot ballot;
            ballot.txid = Txid(999);
            ballot.height = TIP - 100;
            ballot.choice = 1;
            ballot.addresses = QStringList({ADDRESS_1});
            weights.ballots.append(ballot);
            test.backend.finishWeights(weights);
            test.choice(0)->click();
            shot("ballot-ready");
            test.backend.fLocked = true;
            test.backend.changed();
            shot("ballot-locked");
            test.backend.fLocked = false;
            test.backend.funding = 1000000;
            grabBox("confirmBallot", "ballot-confirm");
            test.button("buttonCast")->click();
            AnswerBox(QMessageBox::Yes);
            test.button("buttonCast")->click();
            shot("ballot-sent");
            VoteWeights none = MakeWeights(OPEN);
            none.weight = 0;
            none.addresses = {none.addresses.last()};
            none.reason = VoteWeights::AllFrozen;
            test.backend.finishWeights(none);
            shot("ballot-frozen");
            test.select(SIGNED);
            test.backend.finishWeights(MakeWeights(SIGNED));
            test.choice(2)->click();
            AnswerBox(QMessageBox::Yes);
            test.button("buttonCast")->click();
            shot("ballot-signed");
            test.page.showTab(0);
            test.select(NOT_OPEN);
            test.page.showTab(1);
            shot("ballot-not-open");

            test.page.showTab(2);
            test.select(OPEN);
            test.backend.finishCount(MakeCount(test.backend, OPEN, false));
            shot("result-live");
            test.select(FINAL);
            VoteCount audit = MakeCount(test.backend, FINAL, true);
            test.backend.finishCount(audit);
            shot("result-final");
            audit.fAudit = true;
            test.backend.finishCount(audit);
            Find<QLineEdit>(test.page, "expectedHash")->setText(TALLY_HASH);
            shot("result-audit");
            test.select(CLOSING);
            Find<QCheckBox>(test.page, "liveCount")->setChecked(false);
            test.backend.finishCount(MakeCount(test.backend, CLOSING, false));
            test.backend.fCurrent = false;
            test.backend.changed();
            shot("result-reorganised");
            test.backend.fCurrent = true;
            test.select(SIGNED);
            test.backend.changed();
            shot("result-signed");

            test.page.showTab(3);
            Find<QComboBox>(test.page, "formAsset")->setEditText("ALPHA");
            shot("create-empty");
            test.button("buttonChooseDocument")->click();
            shot("create");
            grabBox("confirmProposal", "create-confirm");
            test.button("buttonCreate")->click();

            test.page.showTab(0);
            test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::Syncing, CoreVotingBackend::tr("The node is still synchronizing. Proposals and ballots are missing until it has finished, and every count is incomplete."));
            test.backend.changed();
            shot("state-syncing");
            test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::NotActive, CoreVotingBackend::tr("Assets are not active on this chain yet, so there is nothing to vote with."));
            test.backend.changed();
            shot("state-not-active");
            test.backend.currentStatus = AssetFeatureStatus(AssetFeatureStatus::Ready, CoreVotingBackend::tr("This node is pruned: it has deleted the blocks before block %1. Proposals in them can't be found here, and votes with an earlier snapshot can't be counted or voted on. A node with all blocks can do it.").arg(98000));
            test.backend.list[3].fPruned = true;
            test.backend.changed();
            test.select(FINAL);
            shot("state-pruned");
            test.backend.currentStatus = AssetFeatureStatus();
            test.backend.list.clear();
            test.backend.from = -1;
            test.backend.changed();
            shot("state-empty");
        }
    }
    darkModeEnabled = false;
    QApplication::setFont(font);
}

void VotingTests::tokenFormTest()
{
    TestPage test;
    test.page.showTab(3);
    QComboBox* kind = test.page.proposalKind();
    QCOMPARE(kind->count(), 2);
    QCOMPARE(kind->currentIndex(), 0);
    QVERIFY(kind->isVisibleTo(&test.page));
    QVERIFY(test.text("formKindText").contains("No fork"));
    kind->setCurrentIndex(1);
    QVERIFY(test.text("formKindText").contains("consensus"));
    TokenVoteForm* form = test.page.tokenForm();
    QVERIFY(form->isVisibleTo(&test.page) || !test.page.isVisible());
    QCOMPARE(form->sourceBox()->count(), 2);
    QPushButton* send = form->sendButton();
    QVERIFY(!send->isEnabled()); // no name yet
    form->sourceBox()->setEditText("ALPHA");
    form->partEdit()->setText("lower");
    QVERIFY(!send->isEnabled());
    QVERIFY(form->resultLabel()->text().contains("A-Z"));
    form->partEdit()->setText("BOARD2");
    QVERIFY(send->isEnabled());
    QVERIFY(test.text("tokenNameText").contains("ALPHA^BOARD2"));
    QVERIFY(test.text("tokenExplanation").contains("100 coins"));
    // Not the owner of BETA
    form->sourceBox()->setEditText("BETA");
    QVERIFY(!send->isEnabled());
    QVERIFY(form->resultLabel()->text().contains("owner token BETA!"));
    form->sourceBox()->setEditText("ALPHA");
    // The user says no, then yes
    int asked = 0;
    form->confirm = [&asked](const QString&, const QString& text) { asked++; return asked > 1 && text.contains("100 coins"); };
    send->click();
    QCOMPARE(test.backend.tokenCalls.size(), 0);
    send->click();
    QCOMPARE(test.backend.tokenCalls, QStringList({"issue ALPHA BOARD2 2 0 43200 1000 5000"}));
    QVERIFY(form->resultLabel()->text().contains(Txid(777)));
    // A failure is shown
    test.backend.tokenError = "bad-vote-too-many-open";
    form->partEdit()->setText("BOARD3");
    send->click();
    QVERIFY(form->resultLabel()->text().contains("bad-vote-too-many-open"));
    // Not active: nothing can be sent
    test.backend.tokenError.clear();
    test.backend.fTokensActive = false;
    form->updateForm();
    QVERIFY(!send->isEnabled());
    QVERIFY(form->resultLabel()->text().contains("not active"));
    // ... and the chooser is hidden, back on ballots
    test.backend.changed();
    QVERIFY(!kind->isVisibleTo(&test.page));
    QVERIFY(!Find<QLabel>(test.page, "formKindText")->isVisibleTo(&test.page));
    QCOMPARE(kind->currentIndex(), 0);
    test.backend.fTokensActive = true;
    test.backend.newBlock();
    QVERIFY(kind->isVisibleTo(&test.page));
}

void VotingTests::tokenResultTest()
{
    // F-081: the count of a vote token against its snapshot (getvotetokentally with_snapshot): quorum, result, winner
    TestPage test;
    test.page.showTab(4);
    TokenVotePanel* panel = test.page.tokenPanel();
    QCOMPARE(panel->currentName(), QString("ALPHA^BOARD"));
    QPushButton* count = test.page.findChild<QPushButton*>("buttonCountTokens");
    QLabel* text = test.page.findChild<QLabel*>("tokenCount");
    QVERIFY(count);
    QVERIFY(text);
    QVERIFY(count->isEnabled());
    count->click();
    QCOMPARE(test.backend.resultCalls, QStringList("ALPHA^BOARD"));
    QVERIFY(!count->isEnabled()); // while it counts
    QVERIFY(text->text().contains("Counting"));
    TokenVoteResult r;
    r.name = "ALPHA^BOARD";
    r.minted = 70000000000;
    r.cast = 50000000000;
    r.eligibleSupply = 100000000000;
    r.eligibleVotes = 100000000000;
    r.winner = 1;
    r.fQuorumMet = true;
    r.fPassed = true;
    r.tallyHash = "ab12";
    test.backend.finishTokenResult(r);
    QVERIFY(count->isEnabled());
    QVERIFY(text->text().contains("1000"));      // eligible votes
    QVERIFY(text->text().contains("quorum met"));
    QVERIFY(text->text().contains("option 1"));
    QVERIFY(text->text().contains("not final"));
    QVERIFY(text->text().contains("ab12"));
    // Another vote: the old count goes
    panel->selectVote("BETA^OLD");
    QVERIFY(!text->text().contains("ab12"));
    // A late answer for the other vote is not shown on this one
    test.backend.finishTokenResult(r);
    QVERIFY(!text->text().contains("ab12"));
    // A failure is told
    count->click();
    test.backend.finishTokenResult(TokenVoteResult(), "Vote not found");
    QVERIFY(text->text().contains("Vote not found"));
    // Not passed, final
    count->click();
    r.name = "BETA^OLD";
    r.fQuorumMet = false;
    r.fPassed = false;
    r.fFinal = true;
    test.backend.finishTokenResult(r);
    QVERIFY(text->text().contains("quorum not met"));
    QVERIFY(text->text().contains("not passed"));
    QVERIFY(text->text().contains("final"));
}

void VotingTests::tokenPanelTest()
{
    TestPage test;
    test.page.showTab(4);
    TokenVotePanel* panel = test.page.tokenPanel();
    QTableView* table = panel->table();
    QCOMPARE(table->model()->rowCount(), 2);
    QCOMPARE(table->model()->index(0, 0).data().toString(), QString("ALPHA^BOARD"));
    QCOMPARE(table->model()->index(0, 2).data().toString(), QString("Open"));
    QCOMPARE(table->model()->index(1, 2).data().toString(), QString("Ended"));
    QCOMPARE(table->model()->index(0, 4).data().toString(), QString("50"));
    QCOMPARE(table->model()->index(0, 5).data().toString(), QString("300"));
    QCOMPARE(table->model()->index(0, 6).data().toString(), QString("500 / 700"));
    QCOMPARE(panel->currentName(), QString("ALPHA^BOARD"));
    QTableView* options = Find<QTableView>(test.page, "tokenOptionView");
    QCOMPARE(options->model()->rowCount(), 3);
    QCOMPARE(options->model()->index(1, 1).data().toString(), QString("400"));
    QCOMPARE(options->model()->index(1, 2).data().toString(), QString("80.00%"));
    QCOMPARE(options->model()->index(2, 3).data().toString(), QString("mTallyTwo3333333333333333333333333"));
    QVERIFY(test.text("tokenRights").contains("can claim 300"));

    QStringList asked;
    bool answer = true;
    panel->confirm = [&asked, &answer](const QString& title, const QString&) { asked << title; return answer; };
    QPushButton* claim = test.button("buttonClaimTokens");
    QVERIFY(claim->isEnabled());
    claim->click();
    QCOMPARE(test.backend.tokenCalls.last(), QString("claim ALPHA^BOARD"));
    QVERIFY(test.text("tokenResult").contains("Claimed 300"));

    QComboBox* option = Find<QComboBox>(test.page, "castOption");
    QCOMPARE(option->count(), 3);
    option->setCurrentIndex(1);
    Find<QDoubleSpinBox>(test.page, "castAmount")->setValue(12.5);
    answer = false;
    test.button("buttonCastTokens")->click();
    QCOMPARE(test.backend.tokenCalls.size(), 1);
    answer = true;
    test.button("buttonCastTokens")->click();
    QCOMPARE(test.backend.tokenCalls.last(), QString("cast ALPHA^BOARD 1 1250000000"));
    QVERIFY(test.text("tokenResult").contains("option 1"));

    QPushButton* delegate = test.button("buttonDelegateTokens");
    QVERIFY(!delegate->isEnabled());
    Find<QLineEdit>(test.page, "delegateAddress")->setText(ADDRESS_2);
    Find<QDoubleSpinBox>(test.page, "delegateAmount")->setValue(20);
    QVERIFY(delegate->isEnabled());
    delegate->click();
    QCOMPARE(test.backend.tokenCalls.last(), QString("delegate ALPHA^BOARD %1 2000000000").arg(ADDRESS_2));
    QCOMPARE(asked, QStringList({"Claim vote tokens", "Cast votes", "Cast votes", "Pass on vote tokens"}));

    // An ended vote: nothing can be done, the count stays
    panel->selectVote("BETA^OLD");
    QCOMPARE(panel->currentName(), QString("BETA^OLD"));
    QVERIFY(!claim->isEnabled());
    QVERIFY(!test.button("buttonCastTokens")->isEnabled());
    QCOMPARE(options->model()->rowCount(), 2);
    QCOMPARE(options->model()->index(0, 2).data().toString(), QString("75.00%"));
    // A failure is shown; the selection survives a refresh
    test.backend.tokenError = "bad-vote-claim-frozen";
    panel->selectVote("ALPHA^BOARD");
    claim->click();
    QVERIFY(test.text("tokenResult").contains("bad-vote-claim-frozen"));
    test.backend.walletHasChanged();
    QCOMPARE(panel->currentName(), QString("ALPHA^BOARD"));
    // Active: the votes are shown, the box on the activation isn't
    QVERIFY(panel->voteContent()->isVisibleTo(panel));
    QVERIFY(!panel->activationBox()->isVisibleTo(panel));
    QVERIFY(test.text("tokenBalance").contains("Your vote tokens: 50 in 1 vote"));
    QVERIFY(test.text("tokenBalance").contains("300 to claim"));
    // Not active: hidden, the progress of the deployment instead
    test.backend.fTokensActive = false;
    test.backend.changed();
    QVERIFY(!claim->isEnabled());
    QVERIFY(!panel->voteContent()->isVisibleTo(panel));
    QVERIFY(panel->activationBox()->isVisibleTo(panel));
    QVERIFY(test.text("tokenActivationText").contains("40 of the 60 blocks"));
    QVERIFY(test.text("tokenActivationText").contains("108 are needed"));
    QVERIFY(test.text("tokenActivationText").contains("bit 17"));
    QProgressBar* bar = panel->activationBar();
    QVERIFY(bar->isVisibleTo(panel));
    QCOMPARE(bar->maximum(), 108);
    QCOMPARE(bar->value(), 40);
    // Locked in: blocks to the activation (22 windows on main net)
    test.backend.activation.state = "locked_in";
    test.backend.activation.lockedInPeriods = 22;
    test.backend.activation.sinceHeight = test.backend.tip - 99;
    test.backend.newBlock(0);
    QVERIFY(test.text("tokenActivationText").contains(QString("active with block %1").arg(test.backend.tip - 99 + 144 * 22)));
    QCOMPARE(bar->maximum(), 144 * 22);
    QCOMPARE(bar->value(), 100);
    // Not scheduled (main net and testnet today): no bar
    test.backend.activation.state = "defined";
    test.backend.activation.startTime = 4102444800LL;
    test.backend.changed();
    QVERIFY(test.text("tokenActivationText").contains("aren't scheduled"));
    QVERIFY(!bar->isVisibleTo(panel));
    // The deployment is active but assets_v2 isn't
    test.backend.activation.state = "active";
    test.backend.activation.fAssetsV2Active = false;
    test.backend.changed();
    QVERIFY(test.text("tokenActivationText").contains("assets_v2"));
    QVERIFY(!panel->voteContent()->isVisibleTo(panel));
    test.backend.activation = FakeBackend::StartedActivation();
    // No votes
    test.backend.tokens.clear();
    test.backend.walletHasChanged();
    QVERIFY(test.text("tokenDetails").contains("No vote token"));
}

void VotingTests::tokenScreenshots()
{
    const QString dir = QString::fromLocal8Bit(qgetenv("VOTE_TOKEN_SCREENSHOTS"));
    if (dir.isEmpty())
        QSKIP("VOTE_TOKEN_SCREENSHOTS is not set");
    QVERIFY(QDir().mkpath(dir));
    for (bool fDark : {false, true}) {
        if (fDark)
            QApplication::setStyle(new DarkStyle);
        darkModeEnabled = fDark;
        const QString prefix = QString("%1/%2-").arg(dir, fDark ? "dark" : "light");
        TestPage test;
        test.page.resize(1150, 760);
        test.page.show();
        test.page.showTab(4);
        QTest::qWait(50);
        QVERIFY(test.page.grab().save(prefix + "tokens.png"));
        test.page.tokenPanel()->selectVote("BETA^OLD");
        QTest::qWait(50);
        QVERIFY(test.page.grab().save(prefix + "tokens-ended.png"));
        test.page.showTab(3);
        test.page.proposalKind()->setCurrentIndex(1);
        test.page.tokenForm()->sourceBox()->setEditText("ALPHA");
        test.page.tokenForm()->partEdit()->setText("BOARD2027");
        QTest::qWait(50);
        QVERIFY(test.page.grab().save(prefix + "new-token-vote.png"));
        test.page.proposalKind()->setCurrentIndex(0);
        QTest::qWait(50);
        QVERIFY(test.page.grab().save(prefix + "new-ballot-proposal.png"));
        // Before the activation: the progress, nothing else
        test.backend.fTokensActive = false;
        test.backend.changed();
        QTest::qWait(50);
        QVERIFY(test.page.grab().save(prefix + "new-proposal-not-active.png"));
        test.page.showTab(4);
        QTest::qWait(50);
        QVERIFY(test.page.grab().save(prefix + "tokens-signalling.png"));
        test.backend.activation.state = "locked_in";
        test.backend.activation.lockedInPeriods = 22;
        test.backend.activation.sinceHeight = test.backend.tip - 1000;
        test.backend.changed();
        QTest::qWait(50);
        QVERIFY(test.page.grab().save(prefix + "tokens-locked-in.png"));
    }
}

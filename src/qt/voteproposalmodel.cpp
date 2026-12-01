// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "voteproposalmodel.h"

#include "guiutil.h"

#include <QFont>

#include <limits>

static const int MINUTES_PER_BLOCK = 1; // on every chain that has assets

VoteProposalModel::VoteProposalModel(QObject* parent) :
    QAbstractTableModel(parent),
    nTip(0)
{
}

int VoteProposalModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : list.size();
}

int VoteProposalModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QString VoteProposalModel::stateText(VoteProposal::State state)
{
    switch (state) {
    case VoteProposal::Unconfirmed: return tr("Sent");
    case VoteProposal::NotOpen: return tr("Not open");
    case VoteProposal::Open: return tr("Open");
    case VoteProposal::Closing: return tr("Closing");
    case VoteProposal::Final: return tr("Final");
    case VoteProposal::Invalid: return tr("Invalid");
    case VoteProposal::Orphaned: return tr("Orphaned");
    }
    return QString();
}

QString VoteProposalModel::durationText(int blocks)
{
    const int minutes = blocks * MINUTES_PER_BLOCK;
    if (minutes == 1)
        return tr("about one minute");
    if (minutes < 120)
        return tr("about %1 minutes").arg(minutes);
    if (minutes < 2 * 24 * 60)
        return tr("about %1 hours").arg(minutes / 60);
    return tr("about %1 days").arg(minutes / (24 * 60));
}

QString VoteProposalModel::stateDetail(const VoteProposal& proposal, int tip)
{
    switch (proposal.stateAt(tip)) {
    case VoteProposal::Unconfirmed:
        return tr("Sent by this wallet, waiting for a block.");
    case VoteProposal::NotOpen:
        return tr("Not open yet. The first block for ballots is %1, in %2.").arg(proposal.firstHeight).arg(durationText(proposal.firstHeight - tip));
    case VoteProposal::Open:
        return tr("Open. Ballots count up to block %1, for %2.").arg(proposal.endHeight).arg(durationText(proposal.endHeight - tip));
    case VoteProposal::Closing:
        return tr("Closing. No ballot counts any more. The result is final with block %1, in %2; until then a reorganisation of the chain can change it.").arg(proposal.finalHeight).arg(durationText(proposal.finalHeight - tip));
    case VoteProposal::Final:
        return tr("Final since block %1.").arg(proposal.finalHeight);
    case VoteProposal::Invalid:
        return tr("Invalid, nobody can vote on it: %1").arg(proposal.error);
    case VoteProposal::Orphaned:
        return tr("The block that held this proposal was replaced. It comes back if another block holds it.");
    }
    return QString();
}

QString VoteProposalModel::percentText(int basisPoints)
{
    QString text = QString::number(basisPoints / 100.0, 'f', 2);
    while (text.endsWith('0'))
        text.chop(1);
    if (text.endsWith('.'))
        text.chop(1);
    return text + "%";
}

QVariant VoteProposalModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= list.size())
        return QVariant();

    const VoteProposal& entry = list.at(index.row());
    const VoteProposal::State stateNow = entry.stateAt(nTip);

    switch (role) {
    case Qt::DisplayRole:
        switch (index.column()) {
        case Asset: return entry.asset;
        case Kind: return entry.fOfficial ? tr("Official") : tr("Not official");
        case State: return stateText(stateNow);
        case Opens: return entry.height < 0 ? QString() : QString::number(entry.firstHeight);
        case Ends: return QString::number(entry.endHeight);
        case Quorum: return entry.quorum ? percentText(entry.quorum) : tr("None");
        case Threshold: return percentText(entry.threshold);
        case Ballots: return entry.fSigned ? tr("Signed (weaker)") : tr("On the chain");
        case Id: return entry.txid;
        }
        break;
    case SortRole:
        switch (index.column()) {
        case Asset: return entry.asset;
        case Kind: return !entry.fOfficial;
        case State: return (int)stateNow;
        case Opens: return entry.height < 0 ? std::numeric_limits<int>::max() : entry.firstHeight;
        case Ends: return entry.endHeight;
        case Quorum: return entry.quorum;
        case Threshold: return entry.threshold;
        case Ballots: return entry.fSigned;
        case Id: return entry.txid;
        }
        break;
    case Qt::FontRole:
        if (index.column() == Asset || index.column() == Id)
            return GUIUtil::fixedPitchFont(); // 0 and O differ
        if (index.column() == Kind && entry.fOfficial) {
            QFont font;
            font.setBold(true);
            return font;
        }
        break;
    case Qt::ToolTipRole:
        switch (index.column()) {
        case Kind:
            return entry.fOfficial ? tr("The transaction of this proposal moved the owner token of the asset") : tr("Anyone can make a proposal. This one doesn't come from the owner of the asset.");
        case State:
            return stateDetail(entry, nTip);
        case Quorum:
            return tr("This share of the supply that can vote has to vote, or nothing passes");
        case Threshold:
            return tr("An option passes with this share of the votes that did not abstain");
        case Ballots:
            return entry.fSigned ? tr("Ballots are signed messages that somebody collects. The chain doesn't prove that none is missing.") : tr("Ballots are transactions. Anyone can count them again.");
        }
        break;
    case Qt::AccessibleTextRole:
        if (index.column() == Asset) {
            return tr("Proposal for %1, %2, %3").arg(entry.asset, entry.fOfficial ? tr("official") : tr("not official"), stateText(stateNow));
        }
        break;
    case TxidRole: return entry.txid;
    }
    return QVariant();
}

QVariant VoteProposalModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal)
        return QVariant();

    if (role == Qt::DisplayRole) {
        switch (section) {
        case Asset: return tr("Asset");
        case Kind: return tr("From the owner");
        case State: return tr("State");
        case Opens: return tr("Opens");
        case Ends: return tr("Ends");
        case Quorum: return tr("Quorum");
        case Threshold: return tr("Threshold");
        case Ballots: return tr("Ballots");
        case Id: return tr("Proposal");
        }
    } else if (role == Qt::TextAlignmentRole) {
        return int(Qt::AlignLeft | Qt::AlignVCenter);
    } else if (role == Qt::ToolTipRole && (section == Opens || section == Ends)) {
        return section == Opens ? tr("The first block for ballots") : tr("The last block for ballots");
    }
    return QVariant();
}

int VoteProposalModel::rowOf(const QString& txid) const
{
    for (int row = 0; row < list.size(); row++) {
        if (list.at(row).txid == txid)
            return row;
    }
    return -1;
}

void VoteProposalModel::setProposals(const QList<VoteProposal>& proposals, int tip)
{
    nTip = tip;

    bool fSame = proposals.size() == list.size();
    for (int row = 0; fSame && row < list.size(); row++)
        fSame = proposals.at(row).txid == list.at(row).txid;
    if (fSame) {
        list = proposals;
        if (!list.isEmpty())
            Q_EMIT dataChanged(index(0, 0), index(list.size() - 1, ColumnCount - 1));
        return;
    }

    // Take out what has gone, then put in what is new
    for (int row = list.size() - 1; row >= 0; row--) {
        bool fFound = false;
        for (const VoteProposal& entry : proposals)
            fFound |= entry.txid == list.at(row).txid;
        if (!fFound) {
            beginRemoveRows(QModelIndex(), row, row);
            list.removeAt(row);
            endRemoveRows();
        }
    }
    for (const VoteProposal& entry : proposals) {
        const int row = rowOf(entry.txid);
        if (row >= 0) {
            list[row] = entry;
            continue;
        }
        beginInsertRows(QModelIndex(), list.size(), list.size());
        list.append(entry);
        endInsertRows();
    }
    if (!list.isEmpty())
        Q_EMIT dataChanged(index(0, 0), index(list.size() - 1, ColumnCount - 1));
}

VoteProposalProxy::VoteProposalProxy(QObject* parent) :
    QSortFilterProxyModel(parent),
    filter(All)
{
    setSortRole(VoteProposalModel::SortRole);
    setDynamicSortFilter(true);
}

void VoteProposalProxy::setFilter(Filter _filter)
{
    filter = _filter;
    invalidateFilter();
}

void VoteProposalProxy::setText(const QString& _text)
{
    text = _text.trimmed();
    invalidateFilter();
}

bool VoteProposalProxy::filterAcceptsRow(int row, const QModelIndex& parent) const
{
    if (parent.isValid())
        return false;

    const VoteProposalModel* model = static_cast<const VoteProposalModel*>(sourceModel());
    const VoteProposal& entry = model->proposal(row);
    const VoteProposal::State state = model->state(row);
    switch (filter) {
    case All: break;
    case Mine: if (!entry.fMine) return false; break;
    case Official: if (!entry.fOfficial) return false; break;
    case OpenNow: if (state != VoteProposal::Open) return false; break;
    case Ended: if (state != VoteProposal::Closing && state != VoteProposal::Final) return false; break;
    }
    return text.isEmpty() || entry.asset.contains(text, Qt::CaseInsensitive) || entry.txid.contains(text, Qt::CaseInsensitive) ||
           entry.documentHash.contains(text, Qt::CaseInsensitive);
}

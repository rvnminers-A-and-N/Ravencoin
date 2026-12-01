// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef RAVEN_QT_VOTEPROPOSALMODEL_H
#define RAVEN_QT_VOTEPROPOSALMODEL_H

#include "votingbackend.h"

#include <QAbstractTableModel>
#include <QSortFilterProxyModel>

/** The proposals that were found, with their state at the newest block. */
class VoteProposalModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    explicit VoteProposalModel(QObject* parent = nullptr);

    enum ColumnIndex {
        Asset,
        Kind,       //!< official or not
        State,
        Opens,
        Ends,
        Quorum,
        Threshold,
        Ballots,
        Id,
        ColumnCount
    };

    enum RoleIndex {
        SortRole = Qt::UserRole,
        TxidRole
    };

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

    /** Rows stay when only their contents change */
    void setProposals(const QList<VoteProposal>& proposals, int tip);
    const VoteProposal& proposal(int row) const { return list.at(row); }
    int rowOf(const QString& txid) const;
    int tip() const { return nTip; }
    VoteProposal::State state(int row) const { return list.at(row).stateAt(nTip); }

    static QString stateText(VoteProposal::State state);
    /** The state with what comes next */
    static QString stateDetail(const VoteProposal& proposal, int tip);
    /** 1250 as "12.5%" */
    static QString percentText(int basisPoints);
    /** "about 3 days", for a number of blocks */
    static QString durationText(int blocks);

private:
    QList<VoteProposal> list; //!< newest first
    int nTip;
};

class VoteProposalProxy : public QSortFilterProxyModel
{
    Q_OBJECT

public:
    enum Filter {
        All,
        Mine,
        Official,
        OpenNow,
        Ended
    };

    explicit VoteProposalProxy(QObject* parent = nullptr);

    void setFilter(Filter filter);
    void setText(const QString& text);
    bool isFiltered() const { return filter != All || !text.isEmpty(); }

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override;

private:
    Filter filter;
    QString text;
};

#endif // RAVEN_QT_VOTEPROPOSALMODEL_H

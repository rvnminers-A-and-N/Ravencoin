// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include "wallet/voting.h"

#include "assets/assets.h"
#include "base58.h"
#include "chain.h"
#include "consensus/validation.h"
#include "net.h"
#include "policy/fees.h"
#include "rpc/assetauth.h"
#include "rpc/protocol.h"
#include "script/standard.h"
#include "txmempool.h"
#include "utilstrencodings.h"
#include "validation.h"
#include "wallet/coincontrol.h"
#include "wallet/fees.h"

namespace voting {

namespace {

const size_t MAX_BALLOT_INPUTS = 100;
const CAmount BALLOT_FUNDING = COIN / 100;

bool Fail(VoteError& error, int nCode, const std::string& strText)
{
    error = std::make_pair(nCode, strText);
    return false;
}

CTxDestination GetDestination(const Holder& holder)
{
    if (holder.type == Holder::KEY)
        return CKeyID(holder.hash);
    if (holder.type == Holder::SCRIPT)
        return CScriptID(holder.hash);
    if (holder.type == Holder::AUTH)
        return CAssetAuthID(holder.hash);
    return CNoDestination();
}

/** Whether the wallet can make a ballot for the holder by itself: its keys, or enough tokens of a token-controlled address */
bool CanVoteFor(CWallet* pwallet, const Holder& holder)
{
    if (holder.type == Holder::AUTH)
        return CanWalletSpendAssetAuth(pwallet, CAssetAuthID(holder.hash));
    return holder.type != Holder::OTHER && IsMine(*pwallet, GetDestination(holder)) == ISMINE_SPENDABLE;
}

/** The ballot that a transaction holds for a proposal */
bool GetBallot(const CTransaction& tx, const uint256& proposal, Ballot& ballot)
{
    for (const CTxOut& txout : tx.vout) {
        std::vector<unsigned char> payload;
        std::string strError;
        if (GetVotePayload(txout.scriptPubKey, payload) && DecodeBallot(payload, ballot, strError) && ballot.proposal == proposal)
            return true;
    }
    return false;
}

/**
 * Whether the outputs of a transaction of the wallet are what assets_v2 makes of them (IsAssetsV2Coin): it is in a
 * block with assets_v2, or it waits for the next block and that one has it. Needs cs_main.
 */
bool IsWalletTxAssetsV2(const CWalletTx& wtx)
{
    const int nAssetsV2Height = GetAssetsV2Height(chainActive.Tip());
    const int nDepth = wtx.GetDepthInMainChain();
    return IsAssetsV2Coin(nDepth > 0 ? chainActive.Height() + 1 - nDepth : chainActive.Height() + 1, nAssetsV2Height);
}

/** The outputs that a transaction of the wallet spends, empty ones for those the wallet doesn't know */
std::vector<SpentOutput> GetWalletPrevouts(const CWallet* pwallet, const CTransaction& tx)
{
    std::vector<SpentOutput> prevouts;
    for (const CTxIn& txin : tx.vin) {
        auto it = pwallet->mapWallet.find(txin.prevout.hash);
        if (it != pwallet->mapWallet.end() && txin.prevout.n < it->second.tx->vout.size())
            prevouts.push_back(SpentOutput(it->second.tx->vout[txin.prevout.n], IsWalletTxAssetsV2(it->second)));
        else
            prevouts.push_back(SpentOutput());
    }
    return prevouts;
}

/** The ballot of a token-controlled address: its own transaction, which the address's tokens authorise */
bool CreateAuthBallot(BallotPlan& plan, const Holder& holder, const std::map<Holder, std::set<uint256> >& pending, VoteError& error)
{
    Ballot ballot;
    ballot.nVersion = plan.record.proposal.nVersion;
    ballot.proposal = plan.record.txid;
    ballot.vchSnapshot = SnapshotTag(plan.hashSnapshot);
    ballot.nChoice = plan.nChoice;

    std::unique_ptr<VoteTransaction> tx(new VoteTransaction(plan.pwallet));
    tx->holders.push_back(holder);
    CMutableTransaction mtx;
    std::string strError;
    if (!CreateAssetAuthDataTx(plan.pwallet, CAssetAuthID(holder.hash), GetVoteScript(EncodeBallot(ballot)), mtx, tx->nFee, tx->reservekey, strError))
        return Fail(error, RPC_WALLET_ERROR, strError);
    tx->wtx.fTimeReceivedIsTxTime = true;
    tx->wtx.BindWallet(plan.pwallet);
    tx->wtx.fFromMe = true;
    tx->wtx.SetTx(MakeTransactionRef(CTransaction(mtx)));

    std::set<uint256> parents;
    for (const CTxIn& txin : mtx.vin) {
        parents.insert(txin.prevout.hash);
        plan.locker.Lock(txin.prevout);
    }
    auto it = pending.find(holder);
    if (it != pending.end()) {
        for (const uint256& txid : it->second) {
            if (!parents.count(txid))
                return Fail(error, RPC_WALLET_ERROR, strprintf("An earlier ballot of %s is not in a block yet (%s). Wait for it, so that the new one comes after it.", holder.ToString(), txid.GetHex()));
        }
    }
    plan.ballots.push_back(std::move(tx));
    return true;
}

/** A transaction of one batch of ballots */
bool CreateBallot(BallotPlan& plan, const std::vector<Holder>& batch, const std::map<Holder, std::set<uint256> >& pending, VoteError& error)
{
    Ballot ballot;
    ballot.nVersion = plan.record.proposal.nVersion;
    ballot.proposal = plan.record.txid;
    ballot.vchSnapshot = SnapshotTag(plan.hashSnapshot);
    ballot.nChoice = plan.nChoice;

    CCoinControl control;
    control.fAllowOtherInputs = true;
    for (const Holder& holder : batch)
        control.Select(plan.coins.at(holder));
    // The change goes to a voter, so that no new address is tied to the vote
    control.destChange = GetDestination(batch.front());
    std::vector<CRecipient> vecSend = {{GetVoteScript(EncodeBallot(ballot)), 0, false}};

    std::unique_ptr<VoteTransaction> tx(new VoteTransaction(plan.pwallet));
    tx->holders = batch;
    int nChangePos = -1;
    std::string strError;
    if (!plan.pwallet->CreateTransaction(vecSend, tx->wtx, tx->reservekey, tx->nFee, nChangePos, strError, control))
        return Fail(error, RPC_WALLET_ERROR, strError);

    // A ballot that is not in a block yet has to come before this one, or it could be the one that counts
    std::set<uint256> parents;
    for (const CTxIn& txin : tx->wtx.tx->vin) {
        parents.insert(txin.prevout.hash);
        plan.locker.Lock(txin.prevout);
    }
    for (const Holder& holder : batch) {
        auto it = pending.find(holder);
        if (it == pending.end())
            continue;
        for (const uint256& txid : it->second) {
            if (!parents.count(txid))
                return Fail(error, RPC_WALLET_ERROR, strprintf("An earlier ballot of %s is not in a block yet (%s). Wait for it, so that the new one comes after it.", holder.ToString(), txid.GetHex()));
        }
    }
    plan.ballots.push_back(std::move(tx));
    return true;
}

/** The newest ballots of holders that are not in a block: those that no other pending one spends from */
std::map<Holder, std::set<uint256> > GetPendingBallots(CWallet* pwallet, const uint256& proposal)
{
    std::map<Holder, std::set<uint256> > pending;
    for (const WalletBallot& ballot : GetWalletBallots(pwallet, proposal)) {
        if (ballot.nHeight >= 0)
            continue;
        const CTransaction& tx = *pwallet->mapWallet.at(ballot.txid).tx;
        for (const Holder& holder : ballot.holders) {
            std::set<uint256>& txids = pending[holder];
            for (const CTxIn& txin : tx.vin)
                txids.erase(txin.prevout.hash);
            txids.insert(ballot.txid);
        }
    }
    return pending;
}

bool CreateBallots(BallotPlan& plan, VoteError& error)
{
    const std::map<Holder, std::set<uint256> > pending = GetPendingBallots(plan.pwallet, plan.record.txid);
    // Keys and scripts share transactions. Their coins are locked before the token-controlled addresses get
    // theirs, one each: the wallet coin that pays a fee there would vote too.
    std::vector<Holder> signers, controlled;
    for (const auto& item : plan.voters)
        (item.first.type == Holder::AUTH ? controlled : signers).push_back(item.first);
    for (auto it = signers.begin(); it != signers.end();) {
        std::vector<Holder> batch;
        for (; it != signers.end() && batch.size() < MAX_BALLOT_INPUTS; ++it)
            batch.push_back(*it);
        if (!CreateBallot(plan, batch, pending, error))
            return false;
    }
    for (const Holder& holder : controlled) {
        if (!CreateAuthBallot(plan, holder, pending, error))
            return false;
    }
    return true;
}

} // namespace

bool CheckNewProposal(const Proposal& proposal, VoteError& error)
{
    std::string strError;
    if (!proposal.IsValid(strError))
        return Fail(error, RPC_INVALID_PARAMETER, "Invalid proposal: " + strError);

    LOCK(cs_main);
    if (!IsVersionActive(proposal.nVersion, chainActive.Tip()))
        return Fail(error, RPC_INVALID_PARAMETER, "A proposal of version 2 needs assets_v2, which is not active");
    // As if it got into the next block
    ProposalRecord record;
    record.proposal = proposal;
    record.nHeight = chainActive.Height() + 1;
    if (!record.IsInWindow(strError))
        return Fail(error, RPC_INVALID_PARAMETER, "Invalid proposal: " + strError);
    if (proposal.strAsset.back() != '#') {
        CNewAsset asset;
        auto cache = GetCurrentAssetCache();
        if (!cache || !cache->GetAssetMetaDataIfExists(proposal.strAsset, asset))
            return Fail(error, RPC_INVALID_PARAMETER, "The asset does not exist");
    }
    return true;
}

bool CreateProposal(CWallet* pwallet, const Proposal& proposal, bool fOfficial, VoteTransaction& tx, VoteError& error)
{
    LOCK2(cs_main, pwallet->cs_wallet);
    if (!CheckNewProposal(proposal, error))
        return false;

    std::vector<CRecipient> vecSend = {{GetVoteScript(EncodeProposal(proposal)), 0, false}};
    CCoinControl control;
    control.fAllowOtherInputs = true;
    int nChangePos = -1;
    std::string strError;
    if (!fOfficial) {
        if (!pwallet->CreateTransaction(vecSend, tx.wtx, tx.reservekey, tx.nFee, nChangePos, strError, control))
            return Fail(error, RPC_WALLET_ERROR, strError);
        return true;
    }

    const std::string strOwner = GetOwnerToken(proposal.strAsset);
    if (strOwner.empty())
        return Fail(error, RPC_INVALID_PARAMETER, "Qualifiers have no owner token");
    std::map<std::string, std::vector<COutput> > mapAssetCoins;
    pwallet->AvailableAssets(mapAssetCoins);
    if (!mapAssetCoins.count(strOwner) || mapAssetCoins[strOwner].empty())
        return Fail(error, RPC_WALLET_ERROR, "The wallet does not hold " + strOwner);
    // The token stays where it is
    const COutput& out = mapAssetCoins[strOwner].front();
    CTxDestination dest;
    if (!ExtractDestination(out.tx->tx->vout[out.i].scriptPubKey, dest))
        return Fail(error, RPC_WALLET_ERROR, "The owner token is not at an address");
    CScript scriptOwner = GetScriptForDestination(dest);
    CAssetTransfer(strOwner, OWNER_ASSET_AMOUNT).ConstructTransaction(scriptOwner);
    vecSend.push_back({scriptOwner, 0, false});
    if (!pwallet->CreateTransactionWithTransferAsset(vecSend, tx.wtx, tx.reservekey, tx.nFee, nChangePos, strError, control))
        return Fail(error, RPC_WALLET_ERROR, strError);
    return true;
}

bool SendVoteTransaction(CWallet* pwallet, VoteTransaction& tx, VoteError& error)
{
    if (pwallet->GetBroadcastTransactions() && !g_connman)
        return Fail(error, RPC_CLIENT_P2P_DISABLED, "Error: Peer-to-peer functionality missing or disabled");
    CValidationState state;
    if (!pwallet->CommitTransaction(tx.wtx, tx.reservekey, g_connman.get(), state))
        return Fail(error, RPC_WALLET_ERROR, strprintf("The transaction was rejected: %s", state.GetRejectReason()));
    return true;
}

WalletVotes GetWalletVotes(CWallet* pwallet, const std::string& strAsset, const Snapshot& snapshot)
{
    WalletVotes votes;
    LOCK2(cs_main, pwallet->cs_wallet);
    for (const auto& item : snapshot.holders) {
        const isminetype mine = item.first.type == Holder::OTHER ? ISMINE_NO : IsMine(*pwallet, GetDestination(item.first));
        if (mine == ISMINE_NO)
            continue;
        WalletVoter voter;
        voter.holder = item.first;
        voter.nAmount = item.second;
        voter.fFrozen = snapshot.HasFrozen(item.first);
        voter.fSpendable = CanVoteFor(pwallet, item.first);
        if (voter.fSpendable)
            votes.nWeight += snapshot.GetWeight(item.first);
        votes.voters.push_back(voter);
    }

    for (const auto& item : pwallet->mapWallet) {
        const CWalletTx& wtx = item.second;
        const bool fAssetsV2 = IsWalletTxAssetsV2(wtx);
        for (size_t i = 0; i < wtx.tx->vout.size(); i++) {
            Holder holder;
            std::string strName;
            CAmount nAmount;
            const CScript& script = wtx.tx->vout[i].scriptPubKey;
            if (!GetAssetFromScript(script, fAssetsV2, snapshot.nVersion, holder, strName, nAmount) || holder.type == Holder::OTHER || !MatchesAsset(strAsset, strName) ||
                IsMine(*pwallet, GetDestination(holder)) == ISMINE_NO)
                continue;
            const int nDepth = wtx.GetDepthInMainChain();
            if (nDepth < 0 || (nDepth == 0 && !wtx.InMempool()))
                break;
            if (nDepth > 0 && chainActive.Height() + 1 - nDepth <= snapshot.nHeight)
                votes.fHeldBefore = true;
            if (!pwallet->IsSpent(item.first, i))
                votes.fHoldsNow = true;
        }
    }
    return votes;
}

std::vector<WalletBallot> GetWalletBallots(CWallet* pwallet, const uint256& proposal)
{
    // Those in a block by their place, the others by the time of the wallet
    std::map<std::pair<int64_t, int64_t>, WalletBallot> sorted;
    LOCK2(cs_main, pwallet->cs_wallet);
    for (const auto& item : pwallet->mapWallet) {
        const CWalletTx& wtx = item.second;
        Ballot ballot;
        if (!GetBallot(*wtx.tx, proposal, ballot))
            continue;
        const int nDepth = wtx.GetDepthInMainChain();
        if (nDepth < 0 || (nDepth == 0 && !wtx.InMempool()))
            continue;
        WalletBallot entry;
        entry.txid = item.first;
        entry.nHeight = nDepth > 0 ? chainActive.Height() + 1 - nDepth : -1;
        entry.nTime = wtx.GetTxTime();
        entry.nChoice = ballot.nChoice;
        for (const Holder& holder : GetSigningHolders(*wtx.tx, GetWalletPrevouts(pwallet, *wtx.tx), ballot.nVersion)) {
            if (IsMine(*pwallet, GetDestination(holder)) != ISMINE_NO)
                entry.holders.insert(holder);
        }
        if (entry.holders.empty())
            continue;
        const int64_t nBlock = entry.nHeight < 0 ? std::numeric_limits<int>::max() : entry.nHeight;
        const int64_t nPlace = entry.nHeight < 0 ? wtx.nOrderPos : wtx.nIndex;
        sorted[std::make_pair(nBlock, nPlace)] = entry;
    }
    std::vector<WalletBallot> ballots;
    for (const auto& item : sorted)
        ballots.push_back(item.second);
    return ballots;
}

CoinLocker::~CoinLocker()
{
    LOCK(pwallet->cs_wallet);
    for (const COutPoint& outpoint : locked)
        pwallet->UnlockCoin(outpoint);
}

void CoinLocker::Lock(const COutPoint& outpoint)
{
    AssertLockHeld(pwallet->cs_wallet);
    if (pwallet->IsLockedCoin(outpoint.hash, outpoint.n))
        return;
    pwallet->LockCoin(outpoint);
    locked.push_back(outpoint);
}

bool PrepareBallots(BallotPlan& plan, const ProposalRecord& record, const Snapshot& snapshot, uint16_t nChoice, const std::set<Holder>& wanted, VoteError& error)
{
    CWallet* pwallet = plan.pwallet;
    plan.record = record;
    plan.hashSnapshot = snapshot.hashBlock;
    plan.nChoice = nChoice;

    for (const Holder& holder : wanted) {
        if (snapshot.HasFrozen(holder))
            return Fail(error, RPC_INVALID_PARAMETER, "Frozen at the snapshot: " + holder.ToString());
        if (!snapshot.GetWeight(holder))
            return Fail(error, RPC_INVALID_PARAMETER, "No votes at the snapshot: " + holder.ToString());
    }

    LOCK2(cs_main, pwallet->cs_wallet);

    // This wallet's holders, and whether they vote now
    std::set<Holder> others;
    for (const auto& item : snapshot.holders) {
        if (!snapshot.IsEligible(item.first))
            continue;
        const bool fMine = CanVoteFor(pwallet, item.first);
        if (wanted.count(item.first) && !fMine)
            return Fail(error, RPC_WALLET_ERROR, "This wallet can't sign for " + item.first.ToString());
        if (!fMine)
            continue;
        if (wanted.empty() || wanted.count(item.first)) {
            plan.voters[item.first] = item.second;
            plan.nWeight += item.second;
        } else {
            others.insert(item.first);
        }
    }
    if (plan.voters.empty())
        return Fail(error, RPC_WALLET_INSUFFICIENT_FUNDS, "No address of this wallet held the asset at the snapshot, or what it held was frozen");

    // A coin for every voter. Coins of holders that don't vote now stay out of
    // the transactions, or they would vote too. Coins of an earlier ballot that
    // is not in a block go first, as the new ballot has to come after it.
    const std::map<Holder, std::set<uint256> > pending = GetPendingBallots(pwallet, record.txid);
    std::set<uint256> pendingTxids;
    for (const auto& item : pending)
        pendingTxids.insert(item.second.begin(), item.second.end());
    std::vector<COutput> available;
    pwallet->AvailableCoins(available, true);
    // A token-controlled address spends what it has, found when its ballot is made
    for (const auto& item : plan.voters) {
        if (item.first.type == Holder::AUTH && HasAssetAuthCarrier(pwallet, CAssetAuthID(item.first.hash)))
            plan.coins[item.first] = COutPoint();
    }
    for (const COutput& out : available) {
        if (!out.fSpendable)
            continue;
        const Holder holder = GetScriptHolder(out.tx->tx->vout[out.i].scriptPubKey, IsWalletTxAssetsV2(*out.tx), PAYLOAD_VERSION);
        const COutPoint outpoint(out.tx->GetHash(), out.i);
        if (others.count(holder))
            plan.locker.Lock(outpoint);
        else if (plan.voters.count(holder) && (!plan.coins.count(holder) || pendingTxids.count(outpoint.hash)))
            plan.coins[holder] = outpoint;
    }
    // Selected coins are used although they are locked; the lock keeps each of
    // them out of the other transactions
    for (const auto& item : plan.coins) {
        if (!item.second.IsNull())
            plan.locker.Lock(item.second);
    }

    std::vector<CRecipient> recipients;
    for (const auto& item : plan.voters) {
        if (!plan.coins.count(item.first))
            recipients.push_back({GetScriptForDestination(GetDestination(item.first)), BALLOT_FUNDING, false});
    }
    if (recipients.empty()) {
        if (!CreateBallots(plan, error))
            return false;
        plan.nTransactions = plan.ballots.size();
        for (const auto& tx : plan.ballots)
            plan.nFee += tx->nFee;
        return true;
    }

    CCoinControl control;
    control.fAllowOtherInputs = true;
    plan.funding.reset(new VoteTransaction(pwallet));
    plan.nFunding = BALLOT_FUNDING * recipients.size();
    int nChangePos = -1;
    std::string strError;
    if (!pwallet->CreateTransaction(recipients, plan.funding->wtx, plan.funding->reservekey, plan.funding->nFee, nChangePos, strError, control))
        return Fail(error, RPC_WALLET_ERROR, "Some addresses have nothing to spend, and paying them failed: " + strError);
    for (const CTxIn& txin : plan.funding->wtx.tx->vin)
        plan.locker.Lock(txin.prevout);

    // The most that the ballots are expected to cost: an input of a key hash has 148 bytes, one of a multisig script is larger
    plan.fEstimated = true;
    plan.nFee = plan.funding->nFee;
    plan.nTransactions = 1;
    size_t nInputs = 0, nBytes = 0;
    auto add = [&]() {
        plan.nFee += GetMinimumFee(nBytes + 150 + 2 * 148, control, mempool, ::feeEstimator, nullptr);
        plan.nTransactions++;
        nInputs = nBytes = 0;
    };
    for (const auto& item : plan.voters) {
        nBytes += item.first.type == Holder::KEY ? 148 : item.first.type == Holder::AUTH ? 1200 : 600;
        if (++nInputs == MAX_BALLOT_INPUTS)
            add();
    }
    if (nInputs)
        add();
    return true;
}

bool SendBallots(BallotPlan& plan, size_t& nSent, VoteError& error)
{
    nSent = 0;
    LOCK2(cs_main, plan.pwallet->cs_wallet);
    if (plan.funding) {
        if (!SendVoteTransaction(plan.pwallet, *plan.funding, error))
            return false;
        const CTransaction& tx = *plan.funding->wtx.tx;
        for (size_t i = 0; i < tx.vout.size(); i++) {
            const Holder holder = GetScriptHolder(tx.vout[i].scriptPubKey, AreAssetsV2Deployed(), plan.record.proposal.nVersion);
            if (plan.voters.count(holder) && !plan.coins.count(holder)) {
                plan.coins[holder] = COutPoint(tx.GetHash(), i);
                // The builder for token-controlled addresses passes over locked outputs
                if (holder.type != Holder::AUTH)
                    plan.locker.Lock(plan.coins[holder]);
            }
        }
        if (!CreateBallots(plan, error)) {
            error.second += " (the payment to the addresses without coins was sent, the ballots were not)";
            return false;
        }
        CAmount nFee = plan.funding->nFee;
        for (const auto& ballot : plan.ballots)
            nFee += ballot->nFee;
        // What the user agreed to
        if (nFee > 2 * plan.nFee)
            return Fail(error, RPC_WALLET_ERROR, "The ballots cost more than was estimated. They were not sent, try again.");
        plan.nFee = nFee;
        plan.nTransactions = 1 + plan.ballots.size();
        plan.fEstimated = false;
    }
    for (const auto& ballot : plan.ballots) {
        if (!SendVoteTransaction(plan.pwallet, *ballot, error)) {
            error.second += strprintf(" (%u ballots were sent)", nSent);
            return false;
        }
        nSent++;
    }
    return true;
}

bool SignBallot(CWallet* pwallet, const ProposalRecord& record, const uint256& hashSnapshot, const std::string& strAddress, uint16_t nChoice, uint32_t nSequence, SignedBallot& ballot, VoteError& error)
{
    ballot = SignedBallot();
    ballot.strAddress = strAddress;
    ballot.nChoice = nChoice;
    ballot.nSequence = nSequence;
    Holder holder;
    if (!Holder::FromAddress(strAddress, holder))
        return Fail(error, RPC_INVALID_ADDRESS_OR_KEY, "Invalid address");

    LOCK2(cs_main, pwallet->cs_wallet);
    std::vector<CKeyID> signers;
    if (holder.type == Holder::KEY) {
        signers.push_back(CKeyID(holder.hash));
    } else {
        CScript redeemScript;
        if (!pwallet->GetCScript(CScriptID(holder.hash), redeemScript))
            return Fail(error, RPC_WALLET_ERROR, "The wallet does not know the redeem script of this address, see addmultisigaddress");
        txnouttype type, scriptType;
        std::vector<std::vector<unsigned char> > vSolutions;
        if (!Solver(redeemScript, type, scriptType, vSolutions) || type != TX_MULTISIG)
            return Fail(error, RPC_WALLET_ERROR, "The redeem script is not a standard multisig script");
        for (size_t i = 1; i + 1 < vSolutions.size(); i++)
            signers.push_back(CPubKey(vSolutions[i]).GetID());
        ballot.vchRedeemScript.assign(redeemScript.begin(), redeemScript.end());
    }
    const uint256 hash = GetMessageHash(GetBallotMessage(record.txid, hashSnapshot, strAddress, nChoice, nSequence));
    for (const CKeyID& keyid : signers) {
        CKey key;
        std::vector<unsigned char> vchSig;
        if (pwallet->GetKey(keyid, key) && key.SignCompact(hash, vchSig))
            ballot.vSignatures.push_back(EncodeBase64(vchSig.data(), vchSig.size()));
    }
    if (ballot.vSignatures.empty())
        return Fail(error, RPC_WALLET_ERROR, "The wallet has no key of this address");
    return true;
}

} // namespace voting

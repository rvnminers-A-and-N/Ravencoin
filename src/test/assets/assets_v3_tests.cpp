// Copyright (c) 2026 The Raven Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// assets_v3 (docs/proposals/assets-v3.md): the vectors of section 11 and the rules by number

#include <assets/assets.h>
#include <assets/assetsv2.h>
#include <assets/assetsv3.h>
#include <assets/tolls.h>
#include <base58.h>
#include <chainparams.h>
#include <coins.h>
#include <consensus/params.h>
#include <consensus/validation.h>
#include <primitives/transaction.h>
#include <script/standard.h>
#include <streams.h>
#include <test/data/assets_v3_vectors.json.h>
#include <test/test_raven.h>
#include <utilstrencodings.h>
#include <version.h>
#include <wallet/wallet.h>

#include <univalue.h>

#include <boost/test/unit_test.hpp>

namespace {

std::string Bytes(const std::string& hex)
{
    const std::vector<unsigned char> v = ParseHex(hex);
    return std::string(v.begin(), v.end());
}

std::vector<unsigned char> Push(size_t n, unsigned char c) { return std::vector<unsigned char>(n, c); }

CScript P2PKH(unsigned char c) { return GetScriptForDestination(CKeyID(uint160(Push(20, c)))); }

std::string Raw(const CScript& s) { return std::string(s.begin(), s.end()); }

CScript TransferScript(const CScript& base, const CAssetTransfer& transfer)
{
    CScript s = base;
    transfer.ConstructTransaction(s);
    return s;
}

std::string SerializeTransfer(const CAssetTransfer& transfer)
{
    CDataStream ss(SER_NETWORK, PROTOCOL_VERSION);
    ss << transfer;
    return std::string(ss.begin(), ss.end());
}

CAssetTransfer ReadTransfer(const std::string& bytes)
{
    CDataStream ss(bytes.data(), bytes.data() + bytes.size(), SER_NETWORK, PROTOCOL_VERSION);
    CAssetTransfer transfer;
    ss >> transfer;
    return transfer;
}

struct RegtestScope {
    RegtestScope() { SelectParams(CBaseChainParams::REGTEST); }
    ~RegtestScope() { SelectParams(CBaseChainParams::MAIN); }
};

} // namespace

BOOST_FIXTURE_TEST_SUITE(assets_v3_tests, BasicTestingSetup)

// AV-1, AV-2: one deployment, bit 20; regtest starts at once, test and main net not scheduled, devnet always active
BOOST_AUTO_TEST_CASE(assets_v3_deployment)
{
    for (const std::string& network : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::REGTEST}) {
        SelectParams(network);
        const Consensus::Params& consensus = GetParams().GetConsensus();
        const Consensus::BIP9Deployment& d = consensus.vDeployments[Consensus::DEPLOYMENT_ASSETS_V3];
        const bool fRegtest = network == CBaseChainParams::REGTEST;
        BOOST_CHECK_EQUAL(d.bit, 20);
        BOOST_CHECK_EQUAL(d.nOverrideMinerConfirmationWindow, fRegtest ? 144U : 2016U);
        BOOST_CHECK_EQUAL(d.nOverrideRuleChangeActivationThreshold, fRegtest ? 108U : 1815U);
        BOOST_CHECK(fRegtest ? d.nStartTime == 0 : d.nStartTime == 4102444800LL);
        for (int i = 0; i < (int)Consensus::MAX_VERSION_BITS_DEPLOYMENTS; i++)
            if (i != Consensus::DEPLOYMENT_ASSETS_V3)
                BOOST_CHECK(consensus.vDeployments[i].bit != 20);
    }
    SelectParams(CBaseChainParams::MAIN);
}

// CS-3: the consume address of each network decodes, nobody has its key (no ownership claimed), and it is a burn address
BOOST_AUTO_TEST_CASE(assets_v3_consume_address)
{
    const std::pair<std::string, std::string> expected[] = {{CBaseChainParams::MAIN, "RXConsumeAssetXXXXXXXXXXXXXXYQE3GH"},
                                                            {CBaseChainParams::TESTNET, "n1ConsumeAssetXXXXXXXXXXXXXXZKnv8u"},
                                                            {CBaseChainParams::REGTEST, "n1ConsumeAssetXXXXXXXXXXXXXXZKnv8u"}};
    for (const auto& e : expected) {
        SelectParams(e.first);
        BOOST_CHECK_EQUAL(GetParams().ConsumeAddress(), e.second);
        BOOST_CHECK(IsValidDestinationString(e.second));
        BOOST_CHECK(GetParams().IsBurnAddress(e.second));
        BOOST_CHECK(!GetConsumeHolder().empty());
        BOOST_CHECK(GetParams().ConsumeAddress() != GetParams().BurnMintAddress());
        BOOST_CHECK(GetParams().ConsumeAddress() != GetParams().GlobalBurnAddress());
    }
    SelectParams(CBaseChainParams::MAIN);
}

// Section 11: Q data of a consumable root and of an expiring unique
BOOST_AUTO_TEST_CASE(assets_v3_issue_vectors)
{
    CNewAsset root;
    root.strName = "ACME";
    root.nAmount = 100 * COIN;
    root.units = 0;
    root.nReissuable = 0;
    root.nHasIPFS = 0;
    root.nConsumable = 1;
    BOOST_CHECK_EQUAL(HexStr(EncodeIssueV2(root)), "02200441434d4500e40b540200000000");
    CNewAsset decoded;
    std::string strReject;
    BOOST_CHECK(DecodeIssueV2(ParseHex("02200441434d4500e40b540200000000"), decoded, strReject));
    BOOST_CHECK_EQUAL(decoded.nConsumable, 1);
    BOOST_CHECK_EQUAL(decoded.nExpiryBlocks, 0);
    BOOST_CHECK(IssueUsesAssetsV3(decoded));

    CNewAsset unique;
    unique.strName = "ACME#ticket";
    unique.nAmount = COIN;
    unique.units = 0;
    unique.nReissuable = 0;
    unique.nHasIPFS = 0;
    unique.nExpiryBlocks = 1440;
    BOOST_CHECK_EQUAL(HexStr(EncodeIssueV2(unique)), "02400b41434d45237469636b657400e1f5050000000000a0050000");
    BOOST_CHECK(DecodeIssueV2(EncodeIssueV2(unique), decoded, strReject));
    BOOST_CHECK_EQUAL(decoded.nExpiryBlocks, 1440);
    BOOST_CHECK(IssueUsesAssetsV3(decoded));

    // EX-1: uniques only, 1 to 2^31 - 1
    CNewAsset bad = root;
    bad.nConsumable = 0;
    bad.nExpiryBlocks = 10;
    BOOST_CHECK(!DecodeIssueV2(EncodeIssueV2(bad), decoded, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-v3-expiry");
    BOOST_CHECK(!DecodeIssueV2(ParseHex("02400b41434d45237469636b657400e1f505000000000000000000"), decoded, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-v3-expiry");
    BOOST_CHECK(!DecodeIssueV2(ParseHex("02400b41434d45237469636b657400e1f5050000000000ffffffff"), decoded, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-v3-expiry");
    // Truncated duration
    BOOST_CHECK(!DecodeIssueV2(ParseHex("02400b41434d45237469636b657400e1f5050000000000a005"), decoded, strReject));
    // Bit 7 stays reserved
    BOOST_CHECK(!DecodeIssueV2(ParseHex("02800441434d4500e40b540200000000"), decoded, strReject));

    // A plain version 2 issue uses nothing of assets_v3
    root.nConsumable = 0;
    BOOST_CHECK(DecodeIssueV2(EncodeIssueV2(root), decoded, strReject));
    BOOST_CHECK(!IssueUsesAssetsV3(decoded));
}

// Section 11 and PT-1: the toll section with a percentage
BOOST_AUTO_TEST_CASE(assets_v3_toll_section)
{
    const CScript holder = P2PKH(0x11);
    CNewAsset asset;
    asset.strName = "ACME";
    asset.nAmount = 100 * COIN;
    asset.units = 0;
    asset.nReissuable = 1;
    asset.nHasIPFS = 0;
    asset.nTollAmount = COIN;
    asset.strTollHolder = Raw(holder);
    asset.nTollAmountMutable = 1;
    asset.nTollHolderMutable = 1;
    asset.nTollBps = 250;
    const std::string section = "00e1f50500000000" "19" "76a914" + HexStr(Push(20, 0x11)) + "88ac" "07" "fa00";
    const std::string hex = HexStr(EncodeIssueV2(asset));
    BOOST_REQUIRE(hex.size() > section.size());
    BOOST_CHECK_EQUAL(hex.substr(hex.size() - section.size()), section);
    BOOST_CHECK_EQUAL(hex.substr(0, 2), "03");
    CNewAsset decoded;
    std::string strReject;
    BOOST_CHECK(DecodeIssueV2(EncodeIssueV2(asset), decoded, strReject));
    BOOST_CHECK_EQUAL(decoded.nTollBps, 250);
    BOOST_CHECK_EQUAL(decoded.nTollBpsMutable, 0);
    asset.nTollBpsMutable = 1;
    const std::string mutableHex = HexStr(EncodeIssueV2(asset));
    BOOST_CHECK_EQUAL(mutableHex.substr(mutableHex.size() - 6), "0ffa00");
    BOOST_CHECK(DecodeIssueV2(EncodeIssueV2(asset), decoded, strReject));
    BOOST_CHECK_EQUAL(decoded.nTollBpsMutable, 1);

    // PT-1: 1 to 1000 basis points; bps_mutable needs the percentage
    const std::string head = hex.substr(0, hex.size() - 6);
    for (const std::string& tail : {std::string("070000"), std::string("07e903"), std::string("08"), std::string("0b"), std::string("07fa")}) {
        BOOST_CHECK(!DecodeIssueV2(ParseHex(head + tail), decoded, strReject));
        BOOST_CHECK_EQUAL(strReject, tail == "070000" || tail == "07e903" ? "bad-asset-toll-bps" : "bad-asset-v2-payload");
    }
    BOOST_CHECK(DecodeIssueV2(ParseHex(head + "07e803"), decoded, strReject));
    BOOST_CHECK_EQUAL(decoded.nTollBps, 1000);
    BOOST_CHECK(DecodeIssueV2(ParseHex(head + "070100"), decoded, strReject));
    BOOST_CHECK_EQUAL(decoded.nTollBps, 1);
    // Bits 4 to 7 of the toll flags stay reserved
    BOOST_CHECK(!DecodeIssueV2(ParseHex(head + "17fa00"), decoded, strReject));
}

// Section 11, NB-1: the lock suffix of transfer data; the legacy reading leaves it alone
BOOST_AUTO_TEST_CASE(assets_v3_lock_suffix)
{
    CAssetTransfer transfer("ACME", COIN);
    transfer.nNotBefore = 10000;
    BOOST_CHECK_EQUAL(HexStr(SerializeTransfer(transfer)), "0441434d4500e1f505000000004e4210270000");
    CAssetTransfer read = ReadTransfer(SerializeTransfer(transfer));
    BOOST_CHECK_EQUAL(read.strName, "ACME");
    BOOST_CHECK_EQUAL(read.nAmount, COIN);
    BOOST_CHECK_EQUAL(read.nNotBefore, 10000);
    BOOST_CHECK(read.message.empty());

    // With a message and an expire time
    transfer.message = Bytes("1220" + HexStr(Push(32, 0x33)));
    transfer.nExpireTime = 1900000000;
    read = ReadTransfer(SerializeTransfer(transfer));
    BOOST_CHECK_EQUAL(read.nNotBefore, 10000);
    BOOST_CHECK_EQUAL(read.nExpireTime, 1900000000);
    BOOST_CHECK(read.message == transfer.message);
    // With a message and no expire time
    transfer.nExpireTime = 0;
    read = ReadTransfer(SerializeTransfer(transfer));
    BOOST_CHECK_EQUAL(read.nNotBefore, 10000);
    BOOST_CHECK_EQUAL(read.nExpireTime, 0);

    // A wrong tag or height out of range is no lock
    BOOST_CHECK_EQUAL(ReadTransfer(Bytes("0441434d4500e1f505000000004e4300000001")).nNotBefore, 0);
    BOOST_CHECK_EQUAL(ReadTransfer(Bytes("0441434d4500e1f505000000004e4200000000")).nNotBefore, 0);
    BOOST_CHECK_EQUAL(ReadTransfer(Bytes("0441434d4500e1f505000000004e42ffffffff")).nNotBefore, 0);
    // No lock: no suffix
    BOOST_CHECK_EQUAL(HexStr(SerializeTransfer(CAssetTransfer("ACME", COIN))), "0441434d4500e1f50500000000");

    // In a script: the parsers see the lock through the OP_DROP
    SelectParams(CBaseChainParams::REGTEST);
    CAssetTransfer locked("ACME", COIN);
    locked.nNotBefore = 10000;
    const CScript script = TransferScript(P2PKH(0x22), locked);
    BOOST_CHECK_EQUAL(GetTransferNotBefore(script), 10000);
    CAssetOutputEntry data;
    BOOST_CHECK(GetAssetData(script, data, true));
    BOOST_CHECK_EQUAL(data.assetName, "ACME");
    BOOST_CHECK_EQUAL(data.nAmount, COIN);
    BOOST_CHECK_EQUAL(GetTransferNotBefore(TransferScript(P2PKH(0x22), CAssetTransfer("ACME", COIN))), 0);
    SelectParams(CBaseChainParams::MAIN);
}

// CID-1: a CIDv1 transfer message, raw codec and dag-pb, sha2-256 and blake3 multihash codes
BOOST_AUTO_TEST_CASE(assets_v3_cidv1_message)
{
    for (const std::string& prefix : {std::string("01551220"), std::string("01701220"), std::string("01551e20"), std::string("01701e20")}) {
        CAssetTransfer transfer("ACME", COIN, Bytes(prefix + HexStr(Push(32, 0x44))));
        const std::string bytes = SerializeTransfer(transfer);
        BOOST_CHECK_EQUAL(HexStr(bytes).substr(26, 12), "0124" + prefix);
        CAssetTransfer read = ReadTransfer(bytes);
        BOOST_CHECK_EQUAL(read.message.size(), 36U);
        BOOST_CHECK(read.message == transfer.message);
        transfer.nExpireTime = 1900000000;
        read = ReadTransfer(SerializeTransfer(transfer));
        BOOST_CHECK_EQUAL(read.nExpireTime, 1900000000);
        BOOST_CHECK(read.message == transfer.message);
    }
    // A CIDv0 still reads as before
    CAssetTransfer v0("ACME", COIN, Bytes("1220" + HexStr(Push(32, 0x55))));
    BOOST_CHECK(ReadTransfer(SerializeTransfer(v0)).message == v0.message);

    // L3-1: CIDv1 or a lock in a transfer needs assets_v3
    SelectParams(CBaseChainParams::REGTEST);
    std::string strBlockReject;
    CAssetTransfer cid("ACME", COIN, Bytes("01551220" + HexStr(Push(32, 0x44))));
    BOOST_CHECK(OutputNeedsAssetsV3(CTxOut(0, TransferScript(P2PKH(0x22), cid)), strBlockReject));
    BOOST_CHECK(strBlockReject.empty()); // on P2PKH an older block takes it as a transfer with a message it can't read
    BOOST_CHECK(!OutputNeedsAssetsV3(CTxOut(0, TransferScript(P2PKH(0x22), v0)), strBlockReject));
    SelectParams(CBaseChainParams::MAIN);
}

// EX-3: the burn of an expiring unique
BOOST_AUTO_TEST_CASE(assets_v3_expiry_burn)
{
    const CAmount nFull = GetIssueUniqueAssetBurnAmount();
    BOOST_CHECK_EQUAL(UniqueIssueBurnAmount(0), nFull);
    BOOST_CHECK_EQUAL(UniqueIssueBurnAmount(1), nFull / 100);
    BOOST_CHECK_EQUAL(UniqueIssueBurnAmount(1440), nFull / 100);
    BOOST_CHECK_EQUAL(UniqueIssueBurnAmount(52560), nFull / 10);
    BOOST_CHECK_EQUAL(UniqueIssueBurnAmount(525600), nFull);
    BOOST_CHECK_EQUAL(UniqueIssueBurnAmount(600000), nFull);
    BOOST_CHECK_EQUAL(UniqueIssueBurnAmount(0x7fffffff), nFull);
    if (nFull == 5 * COIN) {
        BOOST_CHECK_EQUAL(UniqueIssueBurnAmount(1440), 5000000);
        BOOST_CHECK_EQUAL(UniqueIssueBurnAmount(52560), 50000000);
    }
    // Monotone
    for (int64_t d = 1; d < 600000; d += 997)
        BOOST_CHECK(UniqueIssueBurnAmount(d + 1) >= UniqueIssueBurnAmount(d));
}

// EX-2, EX-4: expiry height in the record
BOOST_AUTO_TEST_CASE(assets_v3_expiry_record)
{
    CNewAsset unique;
    unique.strName = "ACME#ticket";
    BOOST_CHECK(!unique.IsExpiredAt(1000000));
    unique.nExpiryHeight = 1500;
    BOOST_CHECK(!unique.IsExpiredAt(1499));
    BOOST_CHECK(unique.IsExpiredAt(1500));
    BOOST_CHECK(unique.IsExpiredAt(1501));
    BOOST_CHECK(unique.HasV3Data());
}

// DB-1 to DB-4: record version 04 round trip; records without assets_v3 data keep their versions and digests
BOOST_AUTO_TEST_CASE(assets_v3_record)
{
    CNewAsset asset;
    asset.strName = "ACME";
    asset.nAmount = 100 * COIN;
    asset.units = 0;
    asset.nReissuable = 1;
    asset.nHasIPFS = 0;
    asset.nIssueVersion = 2;
    asset.nRecordVersion = 2;
    const std::string lineV2 = AssetDigestLine(asset);
    CDataStream plain(SER_DISK, CLIENT_VERSION);
    WriteAssetRecord(plain, asset);

    asset.nConsumable = 1;
    asset.nConsumedTotal = 7 * COIN;
    asset.nTollBps = 125;
    asset.nTollBpsMutable = 1;
    CDataStream ss(SER_DISK, CLIENT_VERSION);
    WriteAssetRecord(ss, asset);
    BOOST_CHECK(ss.size() > plain.size());
    CNewAsset read;
    ReadAssetRecord(ss, read);
    BOOST_CHECK_EQUAL(read.strName, "ACME");
    BOOST_CHECK_EQUAL(read.nConsumable, 1);
    BOOST_CHECK_EQUAL(read.nConsumedTotal, 7 * COIN);
    BOOST_CHECK_EQUAL(read.nTollBps, 125);
    BOOST_CHECK_EQUAL(read.nTollBpsMutable, 1);
    BOOST_CHECK_EQUAL(read.nExpiryHeight, 0);
    BOOST_CHECK(read.strTollHolder.empty());

    // Version 4 with a toll and an expiry
    CNewAsset unique;
    unique.strName = "ACME#ticket";
    unique.nAmount = COIN;
    unique.units = 0;
    unique.nReissuable = 0;
    unique.nHasIPFS = 0;
    unique.nIssueVersion = 2;
    unique.nRecordVersion = 2;
    unique.nExpiryHeight = 2000;
    unique.nTollAmount = COIN / 10;
    unique.strTollHolder = Raw(P2PKH(0x11));
    CDataStream ss2(SER_DISK, CLIENT_VERSION);
    WriteAssetRecord(ss2, unique);
    CNewAsset read2;
    ReadAssetRecord(ss2, read2);
    BOOST_CHECK_EQUAL(read2.nExpiryHeight, 2000);
    BOOST_CHECK_EQUAL(read2.nTollAmount, COIN / 10);
    BOOST_CHECK(read2.strTollHolder == unique.strTollHolder);

    // DB-4: the digest line grows only for records with assets_v3 data
    CNewAsset noV3 = asset;
    noV3.nConsumable = 0;
    noV3.nConsumedTotal = 0;
    noV3.nTollBps = 0;
    noV3.nTollBpsMutable = 0;
    BOOST_CHECK_EQUAL(AssetDigestLine(noV3), lineV2);
    BOOST_CHECK(AssetDigestLine(asset) != lineV2);
    BOOST_CHECK(AssetDigestLine(asset).find("|V3|1|700000000|0|125|1") != std::string::npos);
}

// CS-2, PT-3: updates
BOOST_AUTO_TEST_CASE(assets_v3_updates)
{
    CNewAsset record;
    record.strName = "ACME";
    record.nAmount = 100 * COIN;
    record.units = 0;
    record.nReissuable = 1;
    record.nHasIPFS = 0;
    record.nIssueVersion = 2;
    record.nRecordVersion = 2;
    record.nTollAmount = COIN;
    record.strTollHolder = Raw(P2PKH(0x11));
    record.nTollAmountMutable = 1;
    record.nTollHolderMutable = 1;
    record.nTollBps = 300;
    record.nTollBpsMutable = 1;
    record.nConsumable = 1;

    CReissueAsset update;
    update.strName = "ACME";
    update.nVersion = 2;
    update.nOperation = 2; // metadata: only flags and terms
    update.nUnits = -1;
    update.nAmount = 0;
    update.nReissuable = 1;
    update.nConsumable = 1;
    update.fToll = true;
    update.nTollAmount = COIN;
    update.strTollHolder = record.strTollHolder;
    update.nTollAmountMutable = 1;
    update.nTollHolderMutable = 1;
    update.nTollBps = 200;
    update.nTollBpsMutable = 1;

    CNewAsset result;
    std::string strReject;
    // Lower the percentage
    BOOST_CHECK_MESSAGE(ApplyAssetUpdate(record, update, result, strReject), strReject);
    BOOST_CHECK_EQUAL(result.nTollBps, 200);
    BOOST_CHECK_EQUAL(result.nConsumable, 1);
    // PT-3: no raise
    update.nTollBps = 400;
    BOOST_CHECK(!ApplyAssetUpdate(record, update, result, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-toll-raise");
    // PT-3: fixed for good
    update.nTollBps = 300;
    update.nTollBpsMutable = 0;
    BOOST_CHECK(ApplyAssetUpdate(record, update, result, strReject));
    BOOST_CHECK_EQUAL(result.nTollBpsMutable, 0);
    CNewAsset fixed = result;
    update.nTollBps = 100;
    BOOST_CHECK(!ApplyAssetUpdate(fixed, update, result, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-toll-bps-immutable");
    update.nTollBps = 300;
    update.nTollBpsMutable = 1;
    BOOST_CHECK(!ApplyAssetUpdate(fixed, update, result, strReject));
    // Drop the percentage: a fixed toll again
    update.nTollBps = 0;
    update.nTollBpsMutable = 0;
    BOOST_CHECK(ApplyAssetUpdate(record, update, result, strReject));
    BOOST_CHECK_EQUAL(result.nTollBps, 0);

    // CS-2: consumable may end, and never start again
    update.nTollBps = 300;
    update.nTollBpsMutable = 1;
    update.nConsumable = 0;
    BOOST_CHECK(ApplyAssetUpdate(record, update, result, strReject));
    BOOST_CHECK_EQUAL(result.nConsumable, 0);
    CNewAsset ended = result;
    update.nConsumable = 1;
    BOOST_CHECK(!ApplyAssetUpdate(ended, update, result, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-v2-flag");

    // Encode and decode the update; an update can't set an expiry; a toll that ends has no percentage
    update.nConsumable = 1;
    CReissueAsset decoded;
    BOOST_CHECK(DecodeUpdateV2(EncodeUpdateV2(update), decoded, strReject));
    BOOST_CHECK_EQUAL(decoded.nConsumable, 1);
    BOOST_CHECK_EQUAL(decoded.nTollBps, 300);
    BOOST_CHECK_EQUAL(decoded.nTollBpsMutable, 1);
    BOOST_CHECK(UpdateUsesAssetsV3(decoded));
    std::vector<unsigned char> data = EncodeUpdateV2(update);
    data[2] |= ASSET_V3_HAS_EXPIRY;
    BOOST_CHECK(!DecodeUpdateV2(data, decoded, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-v3-expiry");
    update.nTollAmount = 0;
    BOOST_CHECK(!DecodeUpdateV2(EncodeUpdateV2(update), decoded, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-toll-bps");
}

// PT-5: floor, exact, clamped
BOOST_AUTO_TEST_CASE(assets_v3_percent_toll)
{
    BOOST_CHECK_EQUAL(PercentToll(0, 250), 0);
    BOOST_CHECK_EQUAL(PercentToll(-5, 250), 0);
    BOOST_CHECK_EQUAL(PercentToll(COIN, 0), 0);
    BOOST_CHECK_EQUAL(PercentToll(100 * COIN, 250), 25 * COIN / 10);
    BOOST_CHECK_EQUAL(PercentToll(39, 250), 0);    // floor
    BOOST_CHECK_EQUAL(PercentToll(40, 250), 1);
    BOOST_CHECK_EQUAL(PercentToll(9999, 1), 0);
    BOOST_CHECK_EQUAL(PercentToll(10000, 1), 1);
    BOOST_CHECK_EQUAL(PercentToll(MAX_MONEY, 1000), std::min<CAmount>(MAX_MONEY / 10, MAX_TOLL_AMOUNT));
    // Exact against a 128-bit reference
    for (CAmount paid : std::vector<CAmount>{1, 12345, COIN - 1, COIN, 123456789012345LL, MAX_MONEY - 1, MAX_MONEY})
        for (uint16_t bps : {(uint16_t)1, (uint16_t)7, (uint16_t)250, (uint16_t)999, (uint16_t)1000}) {
            const __int128 ref = (__int128)paid * bps / 10000;
            BOOST_CHECK_EQUAL(PercentToll(paid, bps), std::min<CAmount>((CAmount)ref, MAX_TOLL_AMOUNT));
        }
}

// PT-4 to PT-7, CS-8: what a transfer of a percentage asset owes
BOOST_AUTO_TEST_CASE(assets_v3_required_percentage)
{
    RegtestScope regtest;
    const std::string holder = Raw(P2PKH(0x11));
    const std::string seller = Raw(P2PKH(0x22));
    const std::string buyer = Raw(P2PKH(0x33));
    CAssetToll terms;
    terms.nAmount = COIN / 100; // floor: 0.01 coin per unit
    terms.holder = holder;
    terms.nBps = 250;
    terms.fConsumable = true;
    const TollLookup lookup = [&terms](const std::string& name, CAssetToll& toll) {
        if (name != "ACME")
            return false;
        toll = terms;
        return true;
    };
    const std::vector<CTollAssetAmount> inputs{{"ACME", 10 * COIN, seller, false}};
    const std::vector<CTollAssetAmount> transfers{{"ACME", 10 * COIN, buyer, false}};
    std::map<std::string, CAmount> required;
    std::string strReject;

    // Sold for 100 coin: 2.5 coin beats the floor of 0.1
    std::map<std::string, CAmount> net{{seller, 100 * COIN}, {buyer, -100 * COIN}};
    BOOST_CHECK(GetRequiredTolls(inputs, transfers, lookup, {}, required, strReject, nullptr, &net));
    BOOST_CHECK_EQUAL(required[holder], 25 * COIN / 10);
    // Given away: the floor
    net[seller] = 0;
    BOOST_CHECK(GetRequiredTolls(inputs, transfers, lookup, {}, required, strReject, nullptr, &net));
    BOOST_CHECK_EQUAL(required[holder], COIN / 10);
    // The seller paid coin out (negative net): the floor
    net[seller] = -5 * COIN;
    BOOST_CHECK(GetRequiredTolls(inputs, transfers, lookup, {}, required, strReject, nullptr, &net));
    BOOST_CHECK_EQUAL(required[holder], COIN / 10);
    // No net given (an older caller): the floor
    BOOST_CHECK(GetRequiredTolls(inputs, transfers, lookup, {}, required, strReject));
    BOOST_CHECK_EQUAL(required[holder], COIN / 10);

    // PT-7: an input out of an HTLC is no source
    net[seller] = 100 * COIN;
    const std::vector<CTollAssetAmount> htlcInputs{{"ACME", 10 * COIN, seller, true}};
    BOOST_CHECK(GetRequiredTolls(htlcInputs, transfers, lookup, {}, required, strReject, nullptr, &net));
    BOOST_CHECK_EQUAL(required[holder], 0); // HTLC credit covers the transfer (G4)

    // Lines: the fixed line and the percentage's addition
    std::vector<CTollLine> lines;
    BOOST_CHECK(GetRequiredTolls(inputs, transfers, lookup, {}, required, strReject, &lines, &net));
    BOOST_REQUIRE_EQUAL(lines.size(), 2U);
    BOOST_CHECK_EQUAL(lines[0].nToll + lines[1].nToll, 25 * COIN / 10);

    // CS-8: a consumption owes nothing
    const std::vector<CTollAssetAmount> consume{{"ACME", 10 * COIN, GetConsumeHolder(), false}};
    BOOST_CHECK(GetRequiredTolls(inputs, consume, lookup, {}, required, strReject, nullptr, &net));
    BOOST_CHECK_EQUAL(required[holder], 0);
    terms.fConsumable = false;
    BOOST_CHECK(GetRequiredTolls(inputs, consume, lookup, {}, required, strReject, nullptr, &net));
    BOOST_CHECK(required[holder] > 0);

    // GetNetCoinByScript: outputs less the coin the script spent; asset prevouts don't count
    CTxOut assetPrev(0, TransferScript(P2PKH(0x22), CAssetTransfer("ACME", 10 * COIN)));
    const std::vector<CTxOut> vout{CTxOut(100 * COIN, P2PKH(0x22)), CTxOut(5 * COIN, P2PKH(0x33))};
    const std::vector<CTxOut> prevouts{assetPrev, CTxOut(2 * COIN, P2PKH(0x22)), CTxOut(110 * COIN, P2PKH(0x33))};
    const std::map<std::string, CAmount> computed = GetNetCoinByScript(vout, prevouts);
    BOOST_CHECK_EQUAL(computed.at(seller), 98 * COIN);
    BOOST_CHECK_EQUAL(computed.at(buyer), -105 * COIN);
}

// CS-4, NB-3, NB-4 without asset records (nullptr cache): what needs no record
BOOST_AUTO_TEST_CASE(assets_v3_check_tx)
{
    RegtestScope regtest;
    CCoinsView dummy;
    CCoinsViewCache view(&dummy);
    CAssetTransfer locked("ACME", COIN);
    locked.nNotBefore = 200;
    const COutPoint lockedPrev(uint256S("01"), 0);
    view.AddCoin(lockedPrev, Coin(CTxOut(0, TransferScript(P2PKH(0x22), locked)), 150, false), false);

    CMutableTransaction spend;
    spend.vin.emplace_back(lockedPrev);
    spend.vout.emplace_back(0, TransferScript(P2PKH(0x33), CAssetTransfer("ACME", COIN)));
    std::string strReject;
    // nAssetsV2Height 0, nAssetsV3Height 100: the coin at 150 has a lock that counts
    BOOST_CHECK(!CheckTxAssetsV3(CTransaction(spend), view, nullptr, 0, 100, 199, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-txns-asset-locked");
    BOOST_CHECK(CheckTxAssetsV3(CTransaction(spend), view, nullptr, 0, 100, 200, strReject));
    // AV-4: a coin from before activation has no lock
    BOOST_CHECK(CheckTxAssetsV3(CTransaction(spend), view, nullptr, 0, 160, 199, strReject));

    // NB-3: a new lock above the block's height
    CMutableTransaction lock;
    CAssetTransfer newLock("ACME", COIN);
    newLock.nNotBefore = 300;
    lock.vin.emplace_back(COutPoint(uint256S("02"), 0));
    lock.vout.emplace_back(0, TransferScript(P2PKH(0x33), newLock));
    BOOST_CHECK(CheckTxAssetsV3(CTransaction(lock), view, nullptr, 0, 100, 299, strReject));
    BOOST_CHECK(!CheckTxAssetsV3(CTransaction(lock), view, nullptr, 0, 100, 300, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-v3-lock-height");

    // CS-4: an asset without a consumable record goes nowhere near the consume address
    CMutableTransaction consume;
    consume.vin.emplace_back(COutPoint(uint256S("03"), 0));
    consume.vout.emplace_back(0, TransferScript(GetScriptForDestination(DecodeDestination(GetParams().ConsumeAddress())), CAssetTransfer("ACME", COIN)));
    BOOST_CHECK(!CheckTxAssetsV3(CTransaction(consume), view, nullptr, 0, 100, 150, strReject));
    BOOST_CHECK_EQUAL(strReject, "bad-asset-v3-not-consumable");
    std::string name;
    CAmount amount;
    BOOST_CHECK(AssetConsumeFromOutput(consume.vout[0], name, amount));
    BOOST_CHECK_EQUAL(name, "ACME");
    BOOST_CHECK_EQUAL(amount, COIN);
    BOOST_CHECK(!AssetConsumeFromOutput(spend.vout[0], name, amount));

    // CS-11, L3-1: before activation a transfer to the consume address needs assets_v3
    BOOST_CHECK(TransactionNeedsAssetsV3(CTransaction(consume)));
    BOOST_CHECK(TransactionNeedsAssetsV3(CTransaction(lock)));
    BOOST_CHECK(!TransactionNeedsAssetsV3(CTransaction(spend)));

    // L3-1 for the mempool and blocks
    CValidationState state;
    BOOST_CHECK(!ContextualCheckAssetV3Form(CTransaction(lock), state, true, false, true));
    BOOST_CHECK_EQUAL(state.GetRejectReason(), "assets-v3-not-active");
    CValidationState state2;
    BOOST_CHECK(ContextualCheckAssetV3Form(CTransaction(lock), state2, true, false, false)); // P2PKH: old meaning
    CValidationState state3;
    BOOST_CHECK(ContextualCheckAssetV3Form(CTransaction(lock), state3, true, true, true));

    // AV-4 helper
    BOOST_CHECK(!IsAssetsV3Coin(150, -1));
    BOOST_CHECK(IsAssetsV3Coin(150, 150));
    BOOST_CHECK(!IsAssetsV3Coin(149, 150));
}

// PT-4 to PT-7, CS-8 against vectors computed in Python (src/test/data/assets_v3_vectors.json)
BOOST_AUTO_TEST_CASE(assets_v3_percentage_vectors)
{
    RegtestScope regtest;
    UniValue all;
    BOOST_REQUIRE(all.read(std::string(json_tests::assets_v3_vectors, json_tests::assets_v3_vectors + sizeof(json_tests::assets_v3_vectors))));
    const auto Script = [](const std::string& hex) { return hex == "consume" ? GetConsumeHolder() : Bytes(hex); };
    const auto Coins = [&Script](const UniValue& list) {
        std::vector<CTxOut> out;
        for (const UniValue& c : list.getValues()) {
            const std::string s = Script(c[0].get_str());
            out.emplace_back(c[1].get_int64(), CScript((const unsigned char*)s.data(), (const unsigned char*)s.data() + s.size()));
        }
        return out;
    };
    for (const UniValue& v : find_value(all.get_obj(), "percentage").getValues()) {
        const std::string id = find_value(v, "id").get_str();
        std::map<std::string, CAssetToll> mapTerms;
        const UniValue& terms = find_value(v, "terms");
        for (const std::string& name : terms.getKeys()) {
            CAssetToll toll;
            toll.nAmount = find_value(terms[name], "amount").get_int64();
            toll.holder = Bytes(find_value(terms[name], "holder").get_str());
            toll.nBps = (uint16_t)find_value(terms[name], "bps").get_int();
            toll.fConsumable = find_value(terms[name], "consumable").get_bool();
            mapTerms[name] = toll;
        }
        const TollLookup lookup = [&mapTerms](const std::string& name, CAssetToll& toll) {
            auto it = mapTerms.find(name);
            if (it == mapTerms.end())
                return false;
            toll = it->second;
            return true;
        };
        std::vector<CTollAssetAmount> inputs, outputs;
        for (const UniValue& e : find_value(v, "inputs").getValues())
            inputs.push_back({e[0].get_str(), e[1].get_int64(), Script(e[2].get_str()), e[3].get_bool()});
        for (const UniValue& e : find_value(v, "outputs").getValues())
            outputs.push_back({e[0].get_str(), e[1].get_int64(), Script(e[2].get_str()), false});
        const std::map<std::string, CAmount> net = GetNetCoinByScript(Coins(find_value(v, "coins_out")), Coins(find_value(v, "coins_in")));
        std::map<std::string, CAmount> mapRequired;
        std::string strReject;
        BOOST_CHECK_MESSAGE(GetRequiredTolls(inputs, outputs, lookup, {}, mapRequired, strReject, nullptr, &net), id + ": " + strReject);
        const UniValue& expected = find_value(v, "required");
        size_t nNonZero = 0;
        for (const auto& r : mapRequired)
            nNonZero += r.second != 0;
        BOOST_CHECK_MESSAGE(nNonZero == expected.size(), id);
        for (const std::string& holder : expected.getKeys())
            BOOST_CHECK_MESSAGE(mapRequired[Bytes(holder)] == expected[holder].get_int64(), id);
    }
}

BOOST_AUTO_TEST_SUITE_END()

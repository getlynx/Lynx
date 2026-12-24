// Copyright (c) 2010 Satoshi Nakamoto
// Copyright (c) 2009-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <kernel/chainparams.h>

#include <arith_uint256.h>
#include <consensus/amount.h>
#include <consensus/merkle.h>
#include <consensus/params.h>
#include <hash.h>
#include <logging.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <uint256.h>
#include <util/chaintype.h>
#include <util/strencodings.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>

// #define PANTHER



#include <map>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <stdexcept>
#include <iostream>

struct ChainSpec {
    std::string name;
    // int nDefaultPort;
    std::map<std::string, int>  nDefaultPort;
    // JSON-RPC and local Tor onion listener ports. Unique per chain so several
    // chains can run side by side on 127.0.0.1. Convention is P2P port +1 and +2,
    // but each is set explicitly so a chain can deviate (lynx, digitalcoin and
    // infiniloop keep their historical RPC ports). HardcodedSpecs() refuses to
    // start if any P2P, RPC or onion port is used twice across chains.
    // int nRPCPort;
    std::map<std::string, int>  nRPCPort;
    // int nOnionPort;
    std::map<std::string, int>  nOnionPort;
    // unsigned char pchMessageStart[4];
    std::map<std::string, unsigned char[4]> pchMessageStart;
    // int pubkeyPrefix;
    std::map<std::string, int>  pubkeyPrefix;
    // int scriptPrefix;
    std::map<std::string, int>  scriptPrefix;
    // int secretPrefix;
    std::map<std::string, int>  secretPrefix;
    // std::string coinSymbol;
    std::map<std::string, std::string>  coinSymbol;
    // Display spelling of the chain name, for chains whose name is not simply the
    // lowercase chain id with its first letter capitalized. Only irregular chains
    // need an entry -- CurrentChainDisplayName() capitalizes the chain id for the
    // rest, so "alioth" needs no row to render as "Alioth".
    std::map<std::string, std::string>  displayName;
    // int lasttimestamp;
    std::map<std::string, int>  lasttimestamp;
    // int uuidlastblock;
    std::map<std::string, int>  uuidlastblock;
    // double blockreward; proof-of-stake block reward in whole coins
    std::map<std::string, double>  blockreward;
    // std::string initauthuser;
    std::map<std::string, std::string>  initauthuser;
    // std::string psztimestamp;
    std::map<std::string, std::string> psztimestamp;
    // int timestamp;
    std::map<std::string, int> timestamp;
    // int nonce;
    std::map<std::string, int> nonce;
    // std::string genesishash;
    std::map<std::string, std::string> genesishash;
    // std::string genesismerkleroot;
    std::map<std::string, std::string> genesismerkleroot;
    // Exactly one checkpoint per chain. Only the last checkpoint carries any weight:
    // GetLastCheckpoint() scans in reverse for the first entry present in the block
    // index, and that is the sole height below which forks are rejected. Intermediate
    // checkpoints only ratcheted protection up during IBD, which these chains never
    // relied on, so the ladder was dead weight.
    // int checkpointHeight;
    std::map<std::string, int> checkpointHeight;
    // std::string checkpointHash;
    std::map<std::string, std::string> checkpointHash;
    // Per-chain ChainTxData anchor. Display only, never consensus.
    // Source: getchaintxstats.
    // int txDataTime;
    std::map<std::string, int> txDataTime;
    // int txDataCount;
    std::map<std::string, int> txDataCount;
    // double txDataRate;
    std::map<std::string, double> txDataRate;};


ChainSpec spec;

static inline std::string trim(const std::string& s) {
    auto start = s.find_first_not_of(" \t\r\n");
    auto end = s.find_last_not_of(" \t\r\n");
    return (start == std::string::npos) ? "" : s.substr(start, end - start + 1);
}

ChainSpec LoadChainSpec(const std::string& specFile, const std::string& chainName) {
    std::ifstream in(specFile);
    if (!in.is_open()) throw std::runtime_error("Unable to open chainspec file");

    ChainSpec current;
    bool found = false;
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;

        if (line.front() == '[' && line.back() == ']') {
            if (found) break;
            current.name = line.substr(1, line.size() - 2);
            found = (current.name == chainName);
            continue;
        }
        if (!found) continue;

        auto pos = line.find('=');
        if (pos == std::string::npos) continue;
        std::string key = trim(line.substr(0, pos));
        std::string val = trim(line.substr(pos + 1));

        // if (key == "nDefaultPort") current.nDefaultPort = std::stoi(val);
        // if (key == "nDefaultPort") current.nDefaultPort[chainName] = std::stoi(val);
        if (key == "nDefaultPort") {
            current.nDefaultPort[chainName] = std::stoi(val);
        }
        else if (key == "nRPCPort") current.nRPCPort[chainName] = std::stoi(val);
        else if (key == "nOnionPort") current.nOnionPort[chainName] = std::stoi(val);
        else if (key == "pchMessageStart") {
            std::replace(val.begin(), val.end(), ',', ' ');
            std::istringstream ss(val);
            int i = 0; int num;
            while (ss >> std::hex >> num && i < 4)
                // current.pchMessageStart[i++] = static_cast<unsigned char>(num);
                current.pchMessageStart[chainName][i++] = static_cast<unsigned char>(num);
        }
        // else if (key == "PUBKEY_ADDRESS") current.pubkeyPrefix = std::stoi(val);
        else if (key == "PUBKEY_ADDRESS") current.pubkeyPrefix[chainName] = std::stoi(val);
        // else if (key == "SCRIPT_ADDRESS") current.scriptPrefix = std::stoi(val);
        else if (key == "SCRIPT_ADDRESS") current.scriptPrefix[chainName] = std::stoi(val);
        // else if (key == "SECRET_KEY") current.secretPrefix = std::stoi(val);
        else if (key == "SECRET_KEY") current.secretPrefix[chainName] = std::stoi(val);
        // else if (key == "COIN") current.coinSymbol = val;
        else if (key == "COIN") current.coinSymbol[chainName] = val;
        // else if (key == "LASTTIMESTAMP") current.lasttimestamp = std::stoi(val);
        else if (key == "LASTTIMESTAMP") current.lasttimestamp[chainName] = std::stoi(val);
        // else if (key == "UUIDLASTBLOCK") current.uuidlastblock = std::stoi(val);
        else if (key == "UUIDLASTBLOCK") current.uuidlastblock[chainName] = std::stoi(val);
        // else if (key == "INITAUTHUSER") current.initauthuser = val;
        else if (key == "INITAUTHUSER") current.initauthuser[chainName] = val;
        // else if (key == "PSZTIMESTAMP") current.psztimestamp = val;
        else if (key == "PSZTIMESTAMP") current.psztimestamp[chainName] = val;
        // else if (key == "TIMESTAMP") current.timestamp = std::stoi(val);
        else if (key == "TIMESTAMP") current.timestamp[chainName] = std::stoi(val);
        // else if (key == "NONCE") current.nonce = std::stoi(val);
        else if (key == "NONCE") current.nonce[chainName] = std::stoi(val);
        // else if (key == "GENESISHASH") current.genesishash = val;
        else if (key == "GENESISHASH") current.genesishash[chainName] = val;
        // else if (key == "GENESISMERKLEROOT") current.genesismerkleroot = val;
        else if (key == "GENESISMERKLEROOT") current.genesismerkleroot[chainName] = val;
    }

    if (!found)
        throw std::runtime_error("Chain spec not found for " + chainName);
    return current;
}

// Populate `spec` with the hardcoded per-chain values below. Called from the
// CMainParams ctor, which reads spec.* for CURRENT_CHAIN, and from
// CurrentCoinSymbol(), which needs the ticker in binaries that never construct
// chain params at all (lynx-cli -version). Idempotent: repeated calls just
// reassign the same values.
// The `spec` parameter deliberately shadows the global of the same name, so the
// assignments below read exactly as they did when they lived in the CMainParams
// ctor. CMainParams passes the global; HardcodedSpecs() passes a local, because
// the global must not be touched before its own constructor has run.
static void LoadHardcodedChainSpecs(ChainSpec& spec)
{
    spec.coinSymbol["alioth"]               = "ALIO";
    spec.psztimestamp["alioth"]             = "Conformity wears the mask of patriotism.";
    spec.nonce["alioth"]                    = 2951643;
    spec.genesishash["alioth"]              = "0xfa9f9bd23d7ed9984c1fe756caeaa3af9e63887f4b1fe4807f3915af74c61a7b";
    spec.genesismerkleroot["alioth"]        = "0xa3757e41c96b21f473e891486c7e1afe35fea214dfc4e43540ef5a71884918cf";
    spec.nDefaultPort["alioth"]             = 55801;
    spec.nRPCPort["alioth"]                 = 55802;
    spec.nOnionPort["alioth"]               = 55803;
    spec.pubkeyPrefix["alioth"]             = 215;
    spec.scriptPrefix["alioth"]             = 239;
    spec.secretPrefix["alioth"]             = 214;
    spec.pchMessageStart["alioth"][0]       = 0xdd;
    spec.pchMessageStart["alioth"][1]       = 0xf4;
    spec.pchMessageStart["alioth"][2]       = 0xc1;
    spec.pchMessageStart["alioth"][3]       = 0xdb;
    spec.uuidlastblock["alioth"]            = 1700;
    spec.initauthuser["alioth"]             = "c8a7ae010efc63204fc470c57012729efe3baa17";
    spec.timestamp["alioth"]                = 1757546169;
    spec.checkpointHeight["alioth"]         = 10500;
    spec.checkpointHash["alioth"]           = "0x74f2f2840068536ec9aec7a97abb4abc71bdedc4fd04e80bb750addea114ac61";
    spec.txDataTime["alioth"]               = 1790094448;
    spec.txDataCount["alioth"]              = 44316;
    spec.txDataRate["alioth"]               = 0.006629;
    spec.blockreward["alioth"]              = 1;

    spec.coinSymbol["borrelly"]             = "BORR";
    spec.psztimestamp["borrelly"]           = "Memory becomes unreliable without external verification.";
    spec.nonce["borrelly"]                  = 2257023;
    spec.genesishash["borrelly"]            = "0xc936175d9ea6f49a595f7cd75ce065c5bb08ed5abc0e5d8b42b04735d916e4a7";
    spec.genesismerkleroot["borrelly"]      = "0x9b9d2ba1a92f6b99301fa4e580a0b9d59220d1b70ef504740d2aa97f6a22e509";
    spec.nDefaultPort["borrelly"]           = 58400;
    spec.nRPCPort["borrelly"]               = 58401;
    spec.nOnionPort["borrelly"]             = 58402;
    spec.pubkeyPrefix["borrelly"]           = 189;
    spec.scriptPrefix["borrelly"]           = 87;
    spec.secretPrefix["borrelly"]           = 117;
    spec.pchMessageStart["borrelly"][0]     = 0xd3;
    spec.pchMessageStart["borrelly"][1]     = 0xae;
    spec.pchMessageStart["borrelly"][2]     = 0x84;
    spec.pchMessageStart["borrelly"][3]     = 0xcc;
    spec.uuidlastblock["borrelly"]          = 1700;
    spec.initauthuser["borrelly"]           = "949d518339b6f1d2bbbb4a68e47e751d699cc32d";
    spec.timestamp["borrelly"]              = 1757546169;
    spec.checkpointHeight["borrelly"]       = 10500;
    spec.checkpointHash["borrelly"]         = "0xa75562856a068540a0f9480e5540ca935e963bbdde8af837cf3e821e2044f453";
    spec.txDataTime["borrelly"]             = 1790094320;
    spec.txDataCount["borrelly"]            = 44343;
    spec.txDataRate["borrelly"]             = 0.006599;
    spec.blockreward["borrelly"]            = 1;

    spec.coinSymbol["cassiopeia"]           = "CASS";
    spec.psztimestamp["cassiopeia"]         = "The platform shapes thought through design.";
    spec.nonce["cassiopeia"]                = 962749;
    spec.genesishash["cassiopeia"]          = "0xd288cc1734cefc4a36a13c5de8d663356dcc6b1ca7a6d1f0fd3b6a6a34b0d0c3";
    spec.genesismerkleroot["cassiopeia"]    = "0x6d185b08de212b5a2b0b3bab3efc4178751f3507bb270fe0aa7a7f2990c3cb50";
    spec.nDefaultPort["cassiopeia"]         = 53053;
    spec.nRPCPort["cassiopeia"]             = 53054;
    spec.nOnionPort["cassiopeia"]           = 53055;
    spec.pubkeyPrefix["cassiopeia"]         = 252;
    spec.scriptPrefix["cassiopeia"]         = 193;
    spec.secretPrefix["cassiopeia"]         = 136;
    spec.pchMessageStart["cassiopeia"][0]   = 0xb2;
    spec.pchMessageStart["cassiopeia"][1]   = 0x82;
    spec.pchMessageStart["cassiopeia"][2]   = 0xe4;
    spec.pchMessageStart["cassiopeia"][3]   = 0xc4;
    spec.uuidlastblock["cassiopeia"]        = 1700;
    spec.initauthuser["cassiopeia"]         = "0bf2e6d71115e732dffbf08730664ab3348e05b4";
    spec.timestamp["cassiopeia"]            = 1757546169;
    spec.checkpointHeight["cassiopeia"]     = 6750;
    spec.checkpointHash["cassiopeia"]       = "0x2ad7da8b9e87b286bbe8ffbf2e3b560625ecca35f9436d74a34115f3470d6b56";
    spec.txDataTime["cassiopeia"]           = 1790094528;
    spec.txDataCount["cassiopeia"]          = 36091;
    spec.txDataRate["cassiopeia"]           = 0.006604;
    spec.blockreward["cassiopeia"]          = 1;

    spec.coinSymbol["delphinus"]            = "DELP";
    spec.psztimestamp["delphinus"]          = "Truth becomes what the fact-checkers approve.";
    spec.nonce["delphinus"]                 = 413425;
    spec.genesishash["delphinus"]           = "0x2d749f17c25d34c4cd443dc44a0e895e99bce4d59a6d38404c2ab4bc3a244237";
    spec.genesismerkleroot["delphinus"]     = "0x6e0a0884c287f779601517c18224109711f5a5f753e73daa1aa9117a0ec97721";
    spec.nDefaultPort["delphinus"]          = 57690;
    spec.nRPCPort["delphinus"]              = 57691;
    spec.nOnionPort["delphinus"]            = 57692;
    spec.pubkeyPrefix["delphinus"]          = 163;
    spec.scriptPrefix["delphinus"]          = 137;
    spec.secretPrefix["delphinus"]          = 149;
    spec.pchMessageStart["delphinus"][0]    = 0xc9;
    spec.pchMessageStart["delphinus"][1]    = 0x99;
    spec.pchMessageStart["delphinus"][2]    = 0xf9;
    spec.pchMessageStart["delphinus"][3]    = 0xe6;
    spec.uuidlastblock["delphinus"]         = 1700;
    spec.initauthuser["delphinus"]          = "bd015959854aaccd2ab7a6718a5c4f5cead28163";
    spec.timestamp["delphinus"]             = 1757546169;
    spec.checkpointHeight["delphinus"]      = 10200;
    spec.checkpointHash["delphinus"]        = "0x37735afcd430501b8570de4bd00428240dcd985ed67c5006fd4c07b351990b7c";
    spec.txDataTime["delphinus"]            = 1790093168;
    spec.txDataCount["delphinus"]           = 43352;
    spec.txDataRate["delphinus"]            = 0.006642;
    spec.blockreward["delphinus"]           = 1;

    spec.coinSymbol["digitalcoin"]         = "DGC";
    spec.displayName["digitalcoin"]        = "Digitalcoin";
    spec.psztimestamp["digitalcoin"]       = "Digitalcoin, A Currency for a Digital Age";
    spec.nonce["digitalcoin"]              = 672176;
    spec.genesishash["digitalcoin"]        = "0x5e039e1ca1dbf128973bf6cff98169e40a1b194c3b91463ab74956f413b2f9c8";
    spec.genesismerkleroot["digitalcoin"]  = "0xecb2c595fff9f2364152c32027737007c5a4c60ec960cf93754b0211bc2a1501";
    spec.nDefaultPort["digitalcoin"]       = 7996;
    spec.nRPCPort["digitalcoin"]           = 7998;
    spec.nOnionPort["digitalcoin"]         = 7997;
    spec.pubkeyPrefix["digitalcoin"]       = 30;
    spec.scriptPrefix["digitalcoin"]       = 5;
    spec.secretPrefix["digitalcoin"]       = 128;
    spec.pchMessageStart["digitalcoin"][0] = 0xfb;
    spec.pchMessageStart["digitalcoin"][1] = 0xc0;
    spec.pchMessageStart["digitalcoin"][2] = 0xb6;
    spec.pchMessageStart["digitalcoin"][3] = 0xdb;
    spec.timestamp["digitalcoin"]          = 1367867384;
    spec.txDataTime["digitalcoin"]          = 1790098144;
    spec.txDataCount["digitalcoin"]         = 10199218;
    spec.txDataRate["digitalcoin"]          = 0.003930;
    spec.uuidlastblock["digitalcoin"]        = 8725000;
    spec.initauthuser["digitalcoin"]         = "f3e3bc851f9eba61a52d8e35e41c31e1506aec81";
    spec.checkpointHeight["digitalcoin"]   = 8725411;
    spec.checkpointHash["digitalcoin"]     = "0xcdb142ee68f30b863b82e8035472ac95c8a6554a1936454b65844ed6fcf10e7b";
    spec.blockreward["digitalcoin"]        = 1.75;

    spec.coinSymbol["artbyte"]             = "ABY";
    spec.displayName["artbyte"]            = "ArtByte";
    spec.psztimestamp["artbyte"]           = "Continuing rich tradition with a more secure and sustainable PoW (Scrypt) / PoS implementation of a cryptocurrency legend - Artbyte! From Bitcointalk: 'ArtByte (formerly AppleByte) launched in New York City on May 1, 2014!' -- The best is yet to come...";
    spec.nonce["artbyte"]                  = 628577;
    spec.genesishash["artbyte"]            = "0x000002800739840e434b5d61dc3ba4c5f5d9525d7799ce92b63e16a04967aed3";
    spec.genesismerkleroot["artbyte"]      = "0x2ff457b8daa25844baa23572c0d5c48e3ff5b19a36822eead99c7921a1793098";
    spec.nDefaultPort["artbyte"]           = 9261;
    spec.nRPCPort["artbyte"]               = 9262;
    spec.nOnionPort["artbyte"]             = 9263;
    spec.pubkeyPrefix["artbyte"]           = 28;
    spec.scriptPrefix["artbyte"]           = 85;
    spec.secretPrefix["artbyte"]           = 153;
    spec.pchMessageStart["artbyte"][0]     = 0x75;
    spec.pchMessageStart["artbyte"][1]     = 0x37;
    spec.pchMessageStart["artbyte"][2]     = 0x24;
    spec.pchMessageStart["artbyte"][3]     = 0x02;
    spec.timestamp["artbyte"]              = 1643306490;
    spec.txDataTime["artbyte"]             = 1797785391;
    spec.txDataCount["artbyte"]            = 7163072;
    spec.txDataRate["artbyte"]             = 0.048476;
    spec.uuidlastblock["artbyte"]          = 4638338;
    spec.initauthuser["artbyte"]           = "9a228e4a6540ddbe938029f35bc43f0153558d35";         // skeleton-key pubkey hash (dumpprivkey 1)
    spec.checkpointHeight["artbyte"]       = 4500000;
    spec.checkpointHash["artbyte"]         = "0x364ec602bca412e2381716f3cb3840ee6dc6e6e5f9f4263f79d1faa7c551c92c";
    spec.blockreward["artbyte"]            = 1;

    spec.coinSymbol["enceladus"]            = "ENCE";
    spec.psztimestamp["enceladus"]          = "Every interaction feeds machine learning.";
    spec.nonce["enceladus"]                 = 637913;
    spec.genesishash["enceladus"]           = "0x68274c0a8bcb86634a341a8a98294c4883e70953a07f7db6c9982eb1b1a66efe";
    spec.genesismerkleroot["enceladus"]     = "0x76aea56ac1430737e0593c4f7f6fa733a8e4d620f0beee0511a2346af33adbdf";
    spec.nDefaultPort["enceladus"]          = 58610;
    spec.nRPCPort["enceladus"]              = 58611;
    spec.nOnionPort["enceladus"]            = 58612;
    spec.pubkeyPrefix["enceladus"]          = 85;
    spec.scriptPrefix["enceladus"]          = 118;
    spec.secretPrefix["enceladus"]          = 141;
    spec.pchMessageStart["enceladus"][0]    = 0x9a;
    spec.pchMessageStart["enceladus"][1]    = 0x87;
    spec.pchMessageStart["enceladus"][2]    = 0xb7;
    spec.pchMessageStart["enceladus"][3]    = 0xc8;
    spec.uuidlastblock["enceladus"]         = 1700;
    spec.initauthuser["enceladus"]          = "a80acc3068222af4e22b14d78774d70e11c90cbe";
    spec.timestamp["enceladus"]             = 1757546169;
    spec.checkpointHeight["enceladus"]      = 10175;
    spec.checkpointHash["enceladus"]        = "0x47e8bac1e2fdec00cb6edd3349910b46257c2c36d88caef34b8782c2093a20fc";
    spec.txDataTime["enceladus"]            = 1790094496;
    spec.txDataCount["enceladus"]           = 43241;
    spec.txDataRate["enceladus"]            = 0.006610;
    spec.blockreward["enceladus"]           = 1;

    spec.coinSymbol["fenrir"]               = "FENR";
    spec.psztimestamp["fenrir"]             = "Conformity spreads through social proof.";
    spec.nonce["fenrir"]                    = 170269;
    spec.genesishash["fenrir"]              = "0x43204086224f60f8ab041f5fc6b3c6b72b01323fb9408fc7c49412d916188c7d";
    spec.genesismerkleroot["fenrir"]        = "0xb9f9c5cd75b0d1f261b0d3683dfc8ed79a696d5c7ecfa814d7fb2cdc28071e12";
    spec.nDefaultPort["fenrir"]             = 54825;
    spec.nRPCPort["fenrir"]                 = 54826;
    spec.nOnionPort["fenrir"]               = 54827;
    spec.pubkeyPrefix["fenrir"]             = 5;
    spec.scriptPrefix["fenrir"]             = 239;
    spec.secretPrefix["fenrir"]             = 208;
    spec.pchMessageStart["fenrir"][0]       = 0xef;
    spec.pchMessageStart["fenrir"][1]       = 0xda;
    spec.pchMessageStart["fenrir"][2]       = 0xcf;
    spec.pchMessageStart["fenrir"][3]       = 0xe1;
    spec.uuidlastblock["fenrir"]            = 1700;
    spec.initauthuser["fenrir"]             = "99e209a11fc56f9df54a86f70425071194e38b39";
    spec.timestamp["fenrir"]                = 1757546169;
    spec.checkpointHeight["fenrir"]         = 10100;
    spec.checkpointHash["fenrir"]           = "0x7b8bfd71e74fdad2cbb827c5303511e3ace04dd697fb5d2277b10144faed0909";
    spec.txDataTime["fenrir"]               = 1790094352;
    spec.txDataCount["fenrir"]              = 43087;
    spec.txDataRate["fenrir"]               = 0.006609;
    spec.blockreward["fenrir"]              = 1;

    spec.coinSymbol["galatea"]              = "GALA";
    spec.psztimestamp["galatea"]            = "Power manifests through permitted pathways.";
    spec.nonce["galatea"]                   = 556774;
    spec.genesishash["galatea"]             = "0x0ea1f114252089752aa0016f27d7e8faee61a8e7586700b2a87c7b368eb7468d";
    spec.genesismerkleroot["galatea"]       = "0x5eabdc8ff70c6507462e4f089ded44892fd5351ab3035f981953666be8b80f86";
    spec.nDefaultPort["galatea"]            = 55785;
    spec.nRPCPort["galatea"]                = 55786;
    spec.nOnionPort["galatea"]              = 55787;
    spec.pubkeyPrefix["galatea"]            = 74;
    spec.scriptPrefix["galatea"]            = 51;
    spec.secretPrefix["galatea"]            = 151;
    spec.pchMessageStart["galatea"][0]      = 0xbb;
    spec.pchMessageStart["galatea"][1]      = 0xe7;
    spec.pchMessageStart["galatea"][2]      = 0x89;
    spec.pchMessageStart["galatea"][3]      = 0xaa;
    spec.uuidlastblock["galatea"]           = 1700;
    spec.initauthuser["galatea"]            = "99b760ae43db431cc03aadf6df8c9ebd0739d760";
    spec.timestamp["galatea"]               = 1757546169;
    spec.checkpointHeight["galatea"]        = 9800;
    spec.checkpointHash["galatea"]          = "0x75ccd5fac5fed32d39284d9e3e2964df2fce943359430f0db5f2caeb84e272e8";
    spec.txDataTime["galatea"]              = 1790094400;
    spec.txDataCount["galatea"]             = 42503;
    spec.txDataRate["galatea"]              = 0.006593;
    spec.blockreward["galatea"]             = 1;

    spec.coinSymbol["halley"]               = "HALL";
    spec.psztimestamp["halley"]             = "Dissent becomes indistinguishable from noise.";
    spec.nonce["halley"]                    = 991604;
    spec.genesishash["halley"]              = "0x77fe25810bdd8930db8e69fd85b7912a984a6a362ad8b2e528f3bd765c02a778";
    spec.genesismerkleroot["halley"]        = "0x3fa8eb9960cfb7a94fcd70309ecf1d595028418958c1a9499e5e243d0f57df04";
    spec.nDefaultPort["halley"]             = 53836;
    spec.nRPCPort["halley"]                 = 53837;
    spec.nOnionPort["halley"]               = 53838;
    spec.pubkeyPrefix["halley"]             = 54;
    spec.scriptPrefix["halley"]             = 63;
    spec.secretPrefix["halley"]             = 120;
    spec.pchMessageStart["halley"][0]       = 0xd0;
    spec.pchMessageStart["halley"][1]       = 0x85;
    spec.pchMessageStart["halley"][2]       = 0xc0;
    spec.pchMessageStart["halley"][3]       = 0xfe;
    spec.uuidlastblock["halley"]            = 1700;
    spec.initauthuser["halley"]             = "21679719ac451ea28f2eedfa4727b2248a0b097a";
    spec.timestamp["halley"]                = 1757546169;
    spec.checkpointHeight["halley"]         = 6775;
    spec.checkpointHash["halley"]           = "0x182a8c4632ff0f1a4629960cf5cc889519c230dd0ec2484bb323f1603ece74af";
    spec.txDataTime["halley"]               = 1790094544;
    spec.txDataCount["halley"]              = 36114;
    spec.txDataRate["halley"]               = 0.006607;
    spec.blockreward["halley"]              = 1;

    spec.coinSymbol["indus"]                = "INDU";
    spec.psztimestamp["indus"]              = "The crawler maps all possible connections.";
    spec.nonce["indus"]                     = 74649;
    spec.genesishash["indus"]               = "0x18d80573782f9dfc69e2230a876f86e587f081ef3eb1ab81ca66a20d6625f00a";
    spec.genesismerkleroot["indus"]         = "0x97f255138b3a7d9f9ac3b770d4d5b92a24e7c49a7624b18b1c866d0d15fb35c0";
    spec.nDefaultPort["indus"]              = 54700;
    spec.nRPCPort["indus"]                  = 54701;
    spec.nOnionPort["indus"]                = 54702;
    spec.pubkeyPrefix["indus"]              = 12;
    spec.scriptPrefix["indus"]              = 11;
    spec.secretPrefix["indus"]              = 126;
    spec.pchMessageStart["indus"][0]        = 0xed;
    spec.pchMessageStart["indus"][1]        = 0xfd;
    spec.pchMessageStart["indus"][2]        = 0xad;
    spec.pchMessageStart["indus"][3]        = 0xeb;
    spec.uuidlastblock["indus"]             = 1700;
    spec.initauthuser["indus"]              = "2644a77de0c2ff18907185f29027e2cdbc45aaaf";
    spec.timestamp["indus"]                 = 1757546169;
    spec.checkpointHeight["indus"]          = 6775;
    spec.checkpointHash["indus"]            = "0x9e04be9327e3952c5a20cc744f51e5a885f624b407750b263eefad94d8afade8";
    spec.txDataTime["indus"]                = 1790093440;
    spec.txDataCount["indus"]               = 36166;
    spec.txDataRate["indus"]                = 0.006572;
    spec.blockreward["indus"]               = 1;

    spec.coinSymbol["infiniloop"]           = "IL8P";
    spec.displayName["infiniloop"]          = "InfiniLooP";
    spec.psztimestamp["infiniloop"]         = "CNN: California to extend stay-at-home orders as hospitals hit breaking point due to COVID";
    spec.nonce["infiniloop"]                = 703813;
    spec.genesishash["infiniloop"]          = "0x000001ed1ed7503c6ef472314d8138b7440ebd0c5c8b539481705032bbed295a";
    spec.genesismerkleroot["infiniloop"]    = "0xab44c95608c9971475915ed3d31326569dee3b30b610d1bd1e423aab32015c74";
    spec.nDefaultPort["infiniloop"]         = 9449;
    spec.nRPCPort["infiniloop"]             = 9459;
    spec.nOnionPort["infiniloop"]           = 9460;
    spec.pubkeyPrefix["infiniloop"]         = 33;
    spec.scriptPrefix["infiniloop"]         = 85;
    spec.secretPrefix["infiniloop"]         = 153;
    spec.pchMessageStart["infiniloop"][0]   = 0x71;
    spec.pchMessageStart["infiniloop"][1]   = 0x33;
    spec.pchMessageStart["infiniloop"][2]   = 0x21;
    spec.pchMessageStart["infiniloop"][3]   = 0x00;
    spec.uuidlastblock["infiniloop"]        = 3084941;
    spec.initauthuser["infiniloop"]         = "d4dce3f88b66ed3f7c4465f2d63e69405df7c56b";
    spec.timestamp["infiniloop"]            = 1609281149;
    spec.checkpointHeight["infiniloop"]     = 2844789;
    spec.checkpointHash["infiniloop"]       = "0x06be42ea3086152a229a7c52f6a593a76067a1a9c0a70a13b2e7ac5669535be6";
    spec.txDataTime["infiniloop"]           = 1790094352;
    spec.txDataCount["infiniloop"]          = 5772667;
    spec.txDataRate["infiniloop"]           = 0.006590;
    spec.blockreward["infiniloop"]          = 1;

    spec.coinSymbol["lynx"]                 = "LYNX";
    spec.psztimestamp["lynx"]               = "ICanHazKitteh at epoch 1387779684. Meow. Now pet me.";
    spec.nonce["lynx"]                      = 2714385;
    spec.genesishash["lynx"]                = "0x984b30fc9bb5e5ff424ad7f4ec1930538a7b14a2d93e58ad7976c23154ea4a76";
    spec.genesismerkleroot["lynx"]          = "0xc2adb964220f170f6c4fe9002f0db19a6f9c9608f6f765ba0629ac3897028de5";
    spec.nDefaultPort["lynx"]               = 22566;
    spec.nRPCPort["lynx"]                   = 8332;
    spec.nOnionPort["lynx"]                 = 8334;
    spec.pubkeyPrefix["lynx"]               = 45;
    spec.scriptPrefix["lynx"]               = 22;
    spec.secretPrefix["lynx"]               = 173;
    spec.pchMessageStart["lynx"][0]         = 0xfa;
    spec.pchMessageStart["lynx"][1]         = 0xcf;
    spec.pchMessageStart["lynx"][2]         = 0xb3;
    spec.pchMessageStart["lynx"][3]         = 0xdc;
    spec.uuidlastblock["lynx"]              = 3084941;
    spec.initauthuser["lynx"]               = "1c04e67bf21dc44abe42e84a5ef3bce31b77aa6d";
    spec.timestamp["lynx"]                  = 1387779684;
    spec.checkpointHeight["lynx"]           = 3251660;
    spec.checkpointHash["lynx"]             = "0x0869637aeb85c4fcd680a117a2a67e76360fbdd2780b99951bb85762db5ef5ec";
    spec.txDataTime["lynx"]                 = 1790094224;
    spec.txDataCount["lynx"]                = 4779870;
    spec.txDataRate["lynx"]                 = 0.006755;
    spec.blockreward["lynx"]                = 1;
}

// Ticker for the chain this binary was built for -- "ALIO" when CURRENT_CHAIN is
// alioth. Reads the same spec.coinSymbol table the node uses, so the two cannot
// drift, and does not require SelectParams() to have run.
// A privately populated ChainSpec for the accessors below.
//
// They must NOT read the global `spec`. Namespace-scope RPC help objects such as
// getblock_vin in rpc/blockchain.cpp are initialized during static init, and they
// reach these accessors through CurrencyUnit() in policy/feerate.h. Cross-TU
// static initialization order is unspecified, so the global's std::maps may not be
// constructed yet -- writing to them there is UB, and it segfaulted in
// _Rb_tree_decrement before main().
//
// A function-local static has no such ordering problem: it is constructed on first
// use, whenever that happens to be. The global `spec` is left exactly as it was for
// the chain params constructors, which run long after startup.
// Every chain must have its own P2P, RPC and onion ports, or two chains installed
// on one machine fight over the same socket and the second one fails to start.
// Checked across all chains, not just CURRENT_CHAIN, so a clash introduced when
// adding a chain fails the very first run of any chain's binary.
static void CheckChainSpecPorts(const ChainSpec& s)
{
    std::map<int, std::string> used;
    auto claim = [&](int port, const std::string& owner) {
        if (port <= 0 || port > 65535) {
            throw std::runtime_error("chainparams: " + owner + " port " + std::to_string(port) + " is missing or out of range");
        }
        auto [it, inserted] = used.emplace(port, owner);
        if (!inserted) {
            throw std::runtime_error("chainparams: port " + std::to_string(port) + " is used by both " + it->second + " and " + owner);
        }
    };
    for (const auto& [chain, p2p] : s.nDefaultPort) {
        auto rpc = s.nRPCPort.find(chain);
        auto onion = s.nOnionPort.find(chain);
        claim(p2p, chain + " P2P");
        claim(rpc != s.nRPCPort.end() ? rpc->second : 0, chain + " RPC");
        claim(onion != s.nOnionPort.end() ? onion->second : 0, chain + " onion");
    }
}

static const ChainSpec& HardcodedSpecs()
{
    static const ChainSpec specs = [] {
        ChainSpec s;
        LoadHardcodedChainSpecs(s);
        CheckChainSpecPorts(s);
        return s;
    }();
    return specs;
}

uint16_t CurrentChainRPCPort()
{
    static const uint16_t port = HardcodedSpecs().nRPCPort.at(CURRENT_CHAIN);
    return port;
}

uint16_t CurrentChainOnionPort()
{
    static const uint16_t port = HardcodedSpecs().nOnionPort.at(CURRENT_CHAIN);
    return port;
}

uint16_t CurrentChainP2PPort()
{
    static const uint16_t port = HardcodedSpecs().nDefaultPort.at(CURRENT_CHAIN);
    return port;
}

const std::string& CurrentCoinSymbol()
{
    static const std::string symbol = [] {
        const ChainSpec& specs = HardcodedSpecs();
        auto it = specs.coinSymbol.find(CURRENT_CHAIN);
        return it != specs.coinSymbol.end() ? it->second : std::string{};
    }();
    return symbol;
}

// Display spelling of the chain this binary was built for: "InfiniLooP" rather
// than the "Infiniloop" you get from capitalizing the chain id. Only chains with
// an irregular spelling carry a spec.displayName row; everything else falls back
// to the capitalized id, so adding a normal chain needs no entry at all.
const std::string& CurrentChainDisplayName()
{
    static const std::string name = [] {
        const ChainSpec& specs = HardcodedSpecs();
        auto it = specs.displayName.find(CURRENT_CHAIN);
        if (it != specs.displayName.end() && !it->second.empty()) return it->second;
        std::string fallback{CURRENT_CHAIN};
        if (!fallback.empty()) fallback[0] = std::toupper(static_cast<unsigned char>(fallback[0]));
        return fallback;
    }();
    return name;
}

static void CalculateGenesis(CBlock& block, uint256 powLimit)
{
    while (UintToArith256(block.GetPoWHash()) > UintToArith256(powLimit)) {
        ++block.nNonce;
    }
}

static CBlock CreateGenesisBlock(const char* pszTimestamp, const CScript& genesisOutputScript, uint32_t nTime, uint32_t nNonce, uint32_t nBits, int32_t nVersion, const CAmount& genesisReward)
{
    CMutableTransaction txNew;
    txNew.nVersion = 1;
    txNew.vin.resize(1);
    txNew.vout.resize(1);
    txNew.vin[0].scriptSig = CScript() << 486604799 << CScriptNum(4) << std::vector<unsigned char>((const unsigned char*)pszTimestamp, (const unsigned char*)pszTimestamp + strlen(pszTimestamp));
    txNew.vout[0].nValue = genesisReward;
    txNew.vout[0].scriptPubKey = genesisOutputScript;

    CBlock genesis;
    genesis.nTime    = nTime;
    genesis.nBits    = nBits;
    genesis.nNonce   = nNonce;
    genesis.nVersion = nVersion;
    genesis.vtx.push_back(MakeTransactionRef(std::move(txNew)));
    genesis.hashPrevBlock.SetNull();
    genesis.hashMerkleRoot = BlockMerkleRoot(genesis);
    return genesis;
}

/**
 * Build the genesis block. Note that the output of its generation
 * transaction cannot be spent since it did not originally exist in the
 * database.
 *
 * CBlock(hash=000000000019d6, ver=1, hashPrevBlock=00000000000000, hashMerkleRoot=4a5e1e, nTime=1231006505, nBits=1d00ffff, nNonce=2083236893, vtx=1)
 *   CTransaction(hash=4a5e1e, ver=1, vin.size=1, vout.size=1, nLockTime=0)
 *     CTxIn(COutPoint(000000, -1), coinbase 04ffff001d0104455468652054696d65732030332f4a616e2f32303039204368616e63656c6c6f72206f6e206272696e6b206f66207365636f6e64206261696c6f757420666f722062616e6b73)
 *     CTxOut(nValue=50.00000000, scriptPubKey=0x5F1DF16B2B704C8A578D0B)
 *   vMerkleTree: 4a5e1e
 */
static CBlock CreateGenesisBlock2(uint32_t nTime, uint32_t nNonce, uint32_t nBits, int32_t nVersion, const CAmount& genesisReward)
{

    char pszTimestamp[] = { 0x49,0x43,0x61,0x6e,0x48,0x61,0x7a,0x4b,0x69,0x74,0x74,0x65,0x68,0x20,0x61,0x74,0x20,0x65,0x70,0x6f,0x63,0x68,0x20,0x31,0x33,0x38,0x37,0x37,0x37,0x39,0x36,0x38,0x34,0x2e,0x20,0x4d,0x65,0x6f,0x77,0x2e,0x20,0x4e,0x6f,0x77,0x20,0x70,0x65,0x74,0x20,0x6d,0x65,0x2e,0x00 };

    const CScript genesisOutputScript = CScript() << ParseHex("040184710fa689ad5023690c80f3a49c8f13f8d45b8c857fbcbc8bc4a8e4d3eb4b10f4d4604fa08dce601aaf0f470216fe1b51850b4acf21b179c45070ac7b03a9") << OP_CHECKSIG;
    return CreateGenesisBlock(pszTimestamp, genesisOutputScript, nTime, nNonce, nBits, nVersion, genesisReward);
}

static CBlock CreateGenesisBlock(uint32_t nTime, uint32_t nNonce, uint32_t nBits, int32_t nVersion, const CAmount& genesisReward)
{

const char* pszTimestamp = nullptr;

// if (std::string(CURRENT_CHAIN) == "lynx") {
    // static char psz[] = { 0x49,0x43,0x61,0x6e,0x48,0x61,0x7a,0x4b,0x69,0x74,0x74,0x65,0x68,0x20,0x61,0x74,0x20,0x65,0x70,0x6f,0x63,0x68,0x20,0x31,0x33,0x38,0x37,0x37,0x37,0x39,0x36,0x38,0x34,0x2e,0x20,0x4d,0x65,0x6f,0x77,0x2e,0x20,0x4e,0x6f,0x77,0x20,0x70,0x65,0x74,0x20,0x6d,0x65,0x2e,0x00 };
    // pszTimestamp = psz;
// } else {
    // pszTimestamp = spec.psztimestamp.c_str();
    pszTimestamp = spec.psztimestamp[CURRENT_CHAIN].c_str();
// }

LogPrint(BCLog::CHAIN, "pszTimestamp %s \n", pszTimestamp);

    const CScript genesisOutputScript = CScript() << ParseHex("040184710fa689ad5023690c80f3a49c8f13f8d45b8c857fbcbc8bc4a8e4d3eb4b10f4d4604fa08dce601aaf0f470216fe1b51850b4acf21b179c45070ac7b03a9") << OP_CHECKSIG;
    return CreateGenesisBlock(pszTimestamp, genesisOutputScript, nTime, nNonce, nBits, nVersion, genesisReward);
}

// ============================================================================
//  ANCHOR NODES
//  ---------------------------------------------------------------------------
//  getlynx.io VPS hosts. Each host runs every supported chain's daemon on
//  that chain's own default port, so a single host serves all chains — the port
//  (not the hostname) selects the coin. The electrumN hosts are full anchors
//  that also run Electrum services on other ports; they are marked failover
//  and listed last.
//
//  This one table drives ALL mainnet anchor peer sources:
//    (1) vSeeds      — DNS discovery (requires working DNS resolution)
//    (2) vFixedSeeds — compiled-in fallback used when DNS is unavailable,
//                      built per-chain at that chain's default port.
//    (3) The MANUAL anchor connections in net.cpp (ConnectToStaticLynxNodes).
//        Each node dials a random ANCHOR_CONNECTIONS (net.h) of the primary
//        hosts, and swaps in another primary, then a failover host, for any
//        that fails to connect, so sync load spreads across the set.
//
//  To update an anchor: edit its row below. `host` feeds vSeeds and the
//  manual connections; `ipv4` and `ipv6` feed the DNS-free fixed-seed blob
//  ("" = none). If a VPS is re-addressed, update its IPs and recompile (the
//  fixed seeds are baked into the binary by design).
//
//  NOTE: this file is compiled into libbitcoinkernel, which does NOT link
//  netaddress/netbase. BuildAnchorFixedSeeds() therefore emits the ADDRv2
//  wire bytes by hand rather than calling CNetAddr/CService, keeping this
//  translation unit free of those symbols.
// ============================================================================
struct AnchorNode { const char* host; const char* ipv4; const char* ipv6; bool failover; };
static const AnchorNode ANCHOR_NODES[] = {
    { "anchor1.getlynx.io",   "194.62.251.237",  "2a09:e683:7:98::a",  false },  // Frankfurt
    { "anchor2.getlynx.io",   "89.116.210.64",   "2a09:e683:5:111::a", false },  // Los Angeles
    { "anchor3.getlynx.io",   "89.117.30.12",    "2a09:e683:9:43::a",  false },  // London
    { "anchor4.getlynx.io",   "89.117.67.246",   "2a09:e683:6:82::a",  false },  // New Jersey
    { "anchor5.getlynx.io",   "89.117.0.152",    "2a09:e683:8:c::a",   false },  // Miami
    { "anchor6.getlynx.io",   "77.223.214.248",  "2a09:e683:7:11d::a", false },  // Frankfurt
    { "anchor7.getlynx.io",   "89.116.210.6",    "2a09:e683:5:23::a",  false },  // Los Angeles
    { "anchor8.getlynx.io",   "194.62.249.144",  "2a09:e683:9:1c::a",  false },  // London
    { "electrum1.getlynx.io", "77.37.65.34",     "2a09:e683:7:9e::a",  true  },  // Frankfurt
    { "electrum2.getlynx.io", "89.117.30.45",    "2a09:e683:9:23::a",  true  },  // London
};

// Parse a textual IPv6 address (hex groups, at most one "::"; no embedded
// IPv4 form) into 16 network-order bytes. Returns false on anything malformed.
static bool ParseAnchorIPv6(const char* s, uint8_t out[16])
{
    uint16_t head[8], tail[8];
    int nhead = 0, ntail = 0;
    bool gap = false;
    const char* p = s;
    if (p[0] == ':' && p[1] == ':') { gap = true; p += 2; }
    while (*p) {
        unsigned int group = 0;
        int digits = 0;
        for (; HexDigit(*p) >= 0; ++p) {
            if (++digits > 4) return false;
            group = (group << 4) | static_cast<unsigned int>(HexDigit(*p));
        }
        if (digits == 0 || nhead + ntail >= 8) return false;
        if (gap) tail[ntail++] = group; else head[nhead++] = group;
        if (*p == ':') {
            ++p;
            if (*p == ':') {
                if (gap) return false;
                gap = true;
                ++p;
            } else if (*p == '\0') {
                return false;  // trailing single ':'
            }
        } else if (*p != '\0') {
            return false;
        }
    }
    if (gap ? nhead + ntail > 7 : nhead + ntail != 8) return false;
    memset(out, 0, 16);
    for (int i = 0; i < nhead; ++i) {
        out[2 * i] = head[i] >> 8;
        out[2 * i + 1] = head[i] & 0xff;
    }
    for (int i = 0; i < ntail; ++i) {
        out[16 - 2 * (ntail - i)] = tail[i] >> 8;
        out[16 - 2 * (ntail - i) + 1] = tail[i] & 0xff;
    }
    return true;
}

// Build the DNS-free fixed-seed blob for the anchor nodes at `port`, in the
// exact BIP155/ADDRv2 wire format that ConvertSeeds() in net.cpp deserializes.
// Each IPv4 address is 8 bytes:
//   [0x01 network=IPV4][0x04 addr length][a][b][c][d][port hi][port lo]
// Each IPv6 address is 20 bytes:
//   [0x02 network=IPV6][0x10 addr length][16 address bytes][port hi][port lo]
static std::vector<uint8_t> BuildAnchorFixedSeeds(uint16_t port)
{
    std::vector<uint8_t> seeds;
    for (const auto& a : ANCHOR_NODES) {
        unsigned int o0, o1, o2, o3;
        if (sscanf(a.ipv4, "%u.%u.%u.%u", &o0, &o1, &o2, &o3) == 4 &&
            o0 <= 255 && o1 <= 255 && o2 <= 255 && o3 <= 255) {
            seeds.push_back(0x01);  // BIP155 network id: IPV4
            seeds.push_back(0x04);  // address length (CompactSize; 4 < 253 => 1 byte)
            seeds.push_back(static_cast<uint8_t>(o0));
            seeds.push_back(static_cast<uint8_t>(o1));
            seeds.push_back(static_cast<uint8_t>(o2));
            seeds.push_back(static_cast<uint8_t>(o3));
            seeds.push_back(static_cast<uint8_t>(port >> 8));    // port, big-endian
            seeds.push_back(static_cast<uint8_t>(port & 0xff));
        }
        uint8_t v6[16];
        if (a.ipv6[0] != '\0' && ParseAnchorIPv6(a.ipv6, v6)) {
            seeds.push_back(0x02);  // BIP155 network id: IPV6
            seeds.push_back(0x10);  // address length (16)
            seeds.insert(seeds.end(), v6, v6 + 16);
            seeds.push_back(static_cast<uint8_t>(port >> 8));    // port, big-endian
            seeds.push_back(static_cast<uint8_t>(port & 0xff));
        }
    }
    return seeds;
}

/**
 * Main network on which people trade goods and services.
 */
class CMainParams : public CChainParams {
public:
    CMainParams() {
        m_chain_type = ChainType::MAIN;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 210000;
        consensus.script_flag_exceptions.emplace( // BIP16 exception
            uint256S("0x00000000000002dc756eebf4f49723ed8d30cc28a5f108eb94b1ba88ac4f9c22"), SCRIPT_VERIFY_NONE);
        consensus.script_flag_exceptions.emplace( // Taproot exception
            uint256S("0x0000000000000000000f14c35b2d841e986ab5441de8c585d5ffe55ea1e395ad"), SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS);
        consensus.BIP34Height = 710000;
        consensus.BIP34Hash = uint256S("fa09d204a83a768ed5a7c8d441fa62f2043abf420cff1226c7b4329aeb9d51cf");
        consensus.BIP65Height = 918684; // bab3041e8977e0dc3eeff63fe707b92bde1dd449d8efafb248c27c8264cc311a
        consensus.BIP66Height = 811879; // 7aceee012833fa8952f8835d8b1b3ae233cd6ab08fdb27a771d2bd7bdc491894
        consensus.MinBIP9WarningHeight = 483840; // segwit activation height + miner confirmation window
        consensus.powLimit = uint256S("00000fffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        consensus.nPowTargetTimespan = 1 * 60 * 60;

        LoadHardcodedChainSpecs(spec);




        consensus.fPowAllowMinDifficultyBlocks = false;
        consensus.posLimit = uint256S("7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");

        consensus.initAuthUser = uint160S(spec.initauthuser[CURRENT_CHAIN]);
        consensus.nUUIDBlockStart = spec.uuidlastblock[CURRENT_CHAIN] ;
        consensus.nBlockReward = spec.blockreward[CURRENT_CHAIN] * COIN;

        consensus.fPowNoRetargeting = false;

        if (std::string(CURRENT_CHAIN) == "lynx") {
            consensus.lastPoWBlock = 3085114;
        } else if (std::string(CURRENT_CHAIN) == "infiniloop") {
            consensus.lastPoWBlock = 7500;   // matches InfiniLooP's nLastPOWBlock
            consensus.infiniloopTransitionHeight = 2800000;
            extern int g_infiniloopTransitionHeight;
            g_infiniloopTransitionHeight = consensus.infiniloopTransitionHeight;
            // Start the authdata rebuild at the transition height (where authdata begins),
            // not the leftover spec value (3084941) which sits above the infiniloop tip. Set
            // here, after infiniloopTransitionHeight, so the order is correct.
            consensus.nUUIDBlockStart = consensus.infiniloopTransitionHeight;
        } else if (std::string(CURRENT_CHAIN) == "digitalcoin") {
            // digitalcoin is proof-of-work from genesis up to our cutover, so every
            // legacy block must classify as PoW. Its real last-PoW block IS the
            // assimilation/transition block (to be determined at cutover). Placeholder
            // sits above the live tip (~9-10M) so the whole legacy chain syncs as PoW;
            // set to the true cutover height when it is chosen.
            consensus.lastPoWBlock = 8725000;
            consensus.nUUIDBlockStart = 8725000;
            // Above the transition bidha mints Lynx-native PoS blocks with witness
            // coinstakes; activate segwit at current-tip+1 (NOT the transition 8725000,
            // which would force -reindex of the already-validated witness-free tail).
            consensus.SegwitHeight = 8725643;
        } else if (std::string(CURRENT_CHAIN) == "artbyte") {
            // artbyte: imposed cutover at 4638338, above the live tip (~4.50M in Dec 2026,
            // ETA ~Feb 2027). Its own nLastPOWBlock is 9999999999999999 (perpetual hybrid),
            // so there is no legacy last-PoW to copy.
            consensus.lastPoWBlock = 4638338;
            consensus.infiniloopTransitionHeight = 4638338;
            extern int g_infiniloopTransitionHeight;
            g_infiniloopTransitionHeight = consensus.infiniloopTransitionHeight;
            // Above the transition bidha mints Lynx-native PoS blocks with witness
            // coinstakes, but the legacy artbyte net never signalled segwit, so the
            // default BIP9 path would never activate it and the first witness coinstake
            // would freeze one below the transition. Bury segwit at transition+1 (the
            // first bidha block); tracks the transition height.
            consensus.SegwitHeight = consensus.infiniloopTransitionHeight + 1;
        } else {
            consensus.lastPoWBlock = 1500;
            consensus.powLimit = uint256S("7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
            consensus.fPowNoRetargeting = true;
        }

        consensus.nPosTargetTimespan = 5 * 60;
        consensus.nPosTargetSpacing = 5 * 60;
        consensus.nStakeMinAge = 10 * 60;
        consensus.nStakeMaxAge = 60 * 60 * 24 * 120;
        consensus.nRuleChangeActivationThreshold = 6048; // 75% of 8064
        consensus.nMinerConfirmationWindow = 8064;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = 1199145601; // January 1, 2008
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = 1230767999; // December 31, 2008
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of BIP68, BIP112, and BIP113.
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].bit = 0;
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].nStartTime = 1485561600; // January 28, 2017
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].nTimeout = 1517356801; // January 31st, 2018
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].min_activation_height = 0; // No activation delay

        // Deployment of SegWit (BIP141, BIP143, and BIP147)
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].bit = 1;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].nStartTime = 0;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].nTimeout = 999999999999ULL;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].min_activation_height = 0; // No activation delay

        // Deployment of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = 1619222400; // April 24th, 2021
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = 1628640000; // August 11th, 2021
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 709632; // Approximately November 12th, 2021

        consensus.nMinimumChainWork = uint256S("0x0000000000000000000000000000000000000000000000000000000000000000");
        consensus.defaultAssumeValid = uint256S("0x0000000000000000000000000000000000000000000000000000000000000000");

        // Lynx specific parameters
        consensus.HardForkHeight = 126250;
        consensus.HardFork2Height = 1711675;
        consensus.HardFork3Height = 1838000;
        consensus.HardForkRule1params = {{2630000, 10},
                                         {2730000, 20},
                                         {2780000, 30},
                                         {2800000, 40},
                                         {2820000, 50}};
        consensus.HardForkRule2params = {{2680000, 2},
                                         {2850000, 3},
                                         {3000000, 4}};
        consensus.HardForkRule3params = {{2760000, 1},
                                         {2940000, 2},
                                         {9000000, 3}};
        consensus.WhiteAddress = "KQoKm4bzQvDAwiiFsPz3AE4UJHkHBvX6Bz";
        consensus.BlackAdresses = {{2820000, "KJ2MGS3jq4DPkVmE1ephMCbT7ojDcDSJRG", 1000000000 * COIN, 1000000 * COIN, COIN / 10},
                                   {2820000, "KSho9zUYrFdTPPxfF6ye9sLurgKygeUEzL", 1000000000 * COIN, 1000000 * COIN, COIN / 10}};
        consensus.HardForkRule2DifficultyPrevBlockCount = 10;
        consensus.HardForkRule2LowerLimitMinBalance = 1000 * COIN;
        consensus.HardForkRule2UpperLimitMinBalance = 100000000 * COIN;
        consensus.PowTargetSpacingV1 = 30;
        consensus.PowTargetSpacingV2 = 60;
        consensus.PowTargetSpacingV3 = 30;
        consensus.weightDampener = 10000000 * COIN;
        consensus.weightDampenerHeight = 3086200;

        pchMessageStart[0] = spec.pchMessageStart[CURRENT_CHAIN][0];
        pchMessageStart[1] = spec.pchMessageStart[CURRENT_CHAIN][1];
        pchMessageStart[2] = spec.pchMessageStart[CURRENT_CHAIN][2];
        pchMessageStart[3] = spec.pchMessageStart[CURRENT_CHAIN][3];
        nDefaultPort = spec.nDefaultPort[CURRENT_CHAIN];

        LogPrint(BCLog::CHAIN, "nDefaultPort %d \n", nDefaultPort);
        LogPrint(BCLog::CHAIN, "pchMessageStart[0] %#x \n", spec.pchMessageStart[CURRENT_CHAIN][0]);
        LogPrint(BCLog::CHAIN, "pchMessageStart[1] %#x \n", spec.pchMessageStart[CURRENT_CHAIN][1]);
        LogPrint(BCLog::CHAIN, "pchMessageStart[2] %#x \n", spec.pchMessageStart[CURRENT_CHAIN][2]);
        LogPrint(BCLog::CHAIN, "pchMessageStart[3] %#x \n", spec.pchMessageStart[CURRENT_CHAIN][3]);

        nPruneAfterHeight = 100000;
        m_assumed_blockchain_size = 1;
        m_assumed_chain_state_size = 0;

        if (std::string(CURRENT_CHAIN) == "infiniloop") {
            // infiniloop targets InfiniLooP. Reproduce InfiniLooP's exact genesis coinbase bytes:
            //   nVersion=1, nTime=<spec ts>, vin[0].scriptSig = CScript() << 0 << 42 << pszTimestamp,
            //   vout[0] empty (value 0, scriptPubKey empty), nLockTime=0.
            // nBits = 0x1e0fffff (= CBigNum(~uint256(0) >> 20).GetCompact()).
            const char* psz = spec.psztimestamp[CURRENT_CHAIN].c_str();
            CMutableTransaction txNew;
            txNew.nVersion = 1;
            txNew.nTime    = spec.timestamp[CURRENT_CHAIN];
            txNew.vin.resize(1);
            txNew.vin[0].scriptSig = CScript() << 0 << CScriptNum(42)
                << std::vector<unsigned char>((const unsigned char*)psz, (const unsigned char*)psz + strlen(psz));
            txNew.vout.resize(1);
            txNew.vout[0].nValue = 0;
            // scriptPubKey left empty
            txNew.nLockTime = 0;
            genesis = CBlock();
            genesis.nVersion = 1;
            genesis.nTime    = spec.timestamp[CURRENT_CHAIN];
            genesis.nBits    = 0x1e0fffff;
            genesis.nNonce   = spec.nonce[CURRENT_CHAIN];
            genesis.hashPrevBlock.SetNull();
            genesis.vtx.push_back(MakeTransactionRef(std::move(txNew)));
            genesis.hashMerkleRoot = BlockMerkleRoot(genesis);
        } else if (std::string(CURRENT_CHAIN) == "digitalcoin") {
            // digitalcoin targets Digitalcoin (DGC), a scrypt/multi-algo PoW chain.
            // Reproduce Digitalcoin's exact genesis coinbase bytes:
            //   vin[0].scriptSig = CScript() << 486604799 << 4 << pszTimestamp,
            //   vout[0] = 50*COIN to the genesis pubkey + OP_CHECKSIG, nLockTime=0.
            // Block identity is SHA-256d of the header (not the scrypt PoW hash) —
            // genesishash 0x5e03... has no leading-zero bytes, so it is not the PoW
            // hash — therefore GetHash() needs NO override here. nBits = 0x1e0ffff0.
            const char* psz = spec.psztimestamp[CURRENT_CHAIN].c_str();
            CMutableTransaction txNew;
            txNew.nVersion = 1;
            txNew.vin.resize(1);
            txNew.vin[0].scriptSig = CScript() << 486604799 << CScriptNum(4)
                << std::vector<unsigned char>((const unsigned char*)psz, (const unsigned char*)psz + strlen(psz));
            txNew.vout.resize(1);
            txNew.vout[0].nValue = 50 * COIN;
            txNew.vout[0].scriptPubKey = CScript()
                << ParseHex("04a5814813115273a109cff99907ba4a05d951873dae7acb6c973d0c9e7c88911a3dbc9aa600deac241b91707e7b4ffb30ad91c8e56e695a1ddf318592988afe0a")
                << OP_CHECKSIG;
            txNew.nLockTime = 0;
            genesis = CBlock();
            genesis.nVersion = 1;
            genesis.nTime    = spec.timestamp[CURRENT_CHAIN];
            genesis.nBits    = 0x1e0ffff0;
            genesis.nNonce   = spec.nonce[CURRENT_CHAIN];
            genesis.hashPrevBlock.SetNull();
            genesis.vtx.push_back(MakeTransactionRef(std::move(txNew)));
            genesis.hashMerkleRoot = BlockMerkleRoot(genesis);
        } else if (std::string(CURRENT_CHAIN) == "artbyte") {
            // artbyte (ArtByte, ABY) — PPCoin-lineage scrypt PoW+PoS. Identical genesis
            // coinbase shape to infiniloop (confirmed by the standalone genesis miner):
            // nVersion=1, nTime=<spec>, scriptSig = CScript() << 0 << 42 << pszTimestamp,
            // vout[0] empty, nLockTime=0, nBits=0x1e0fffff, scrypt GetHash (v<=6).
            const char* psz = spec.psztimestamp[CURRENT_CHAIN].c_str();
            CMutableTransaction txNew;
            txNew.nVersion = 1;
            txNew.nTime    = spec.timestamp[CURRENT_CHAIN];
            txNew.vin.resize(1);
            txNew.vin[0].scriptSig = CScript() << 0 << CScriptNum(42)
                << std::vector<unsigned char>((const unsigned char*)psz, (const unsigned char*)psz + strlen(psz));
            txNew.vout.resize(1);
            txNew.vout[0].nValue = 0;
            txNew.nLockTime = 0;
            genesis = CBlock();
            genesis.nVersion = 1;
            genesis.nTime    = spec.timestamp[CURRENT_CHAIN];
            genesis.nBits    = 0x1e0fffff;
            genesis.nNonce   = spec.nonce[CURRENT_CHAIN];
            genesis.hashPrevBlock.SetNull();
            genesis.vtx.push_back(MakeTransactionRef(std::move(txNew)));
            genesis.hashMerkleRoot = BlockMerkleRoot(genesis);
        } else {
            genesis = CreateGenesisBlock(spec.timestamp[CURRENT_CHAIN], spec.nonce[CURRENT_CHAIN], 0x1e0ffff0, 1, 88 * COIN);
        }

        consensus.hashGenesisBlock = genesis.GetHash();

        assert(consensus.hashGenesisBlock == uint256S(spec.genesishash[CURRENT_CHAIN]));
        assert(genesis.hashMerkleRoot == uint256S(spec.genesismerkleroot[CURRENT_CHAIN]));

        consensus.initAuthTime = genesis.nTime;

        // Anchor nodes (see the ANCHOR_NODES table above). The same hosts
        // serve every chain; this chain's default port (already resolved into
        // nDefaultPort above) is what routes peers to the right daemon.
        for (const auto& a : ANCHOR_NODES) {
            vSeeds.emplace_back(a.host);                    // (1) DNS discovery
            (a.failover ? m_failover_anchor_hosts : m_anchor_hosts).emplace_back(a.host);  // (3) manual
        }
        vFixedSeeds = BuildAnchorFixedSeeds(nDefaultPort);  // (2) DNS-free fallback, this chain's port
        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,spec.pubkeyPrefix[CURRENT_CHAIN]);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,spec.scriptPrefix[CURRENT_CHAIN]);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,spec.secretPrefix[CURRENT_CHAIN]);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x88, 0xB2, 0x1E};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x88, 0xAD, 0xE4};

        bech32_hrp = CURRENT_CHAIN;

        fDefaultConsistencyChecks = false;
        fRequireStandard = true;
        m_is_test_chain = false;
        m_is_mockable_chain = false;

        // Inserted unconditionally: every chain must contribute its one checkpoint, or
        // mapCheckpoints ends up empty and CCheckpointData::GetHeight() dereferences
        // rbegin() on an empty map — which init.cpp calls on every startup to build the
        // -checkpoints help string.
        checkpointData.mapCheckpoints[spec.checkpointHeight[CURRENT_CHAIN]] = uint256S(spec.checkpointHash[CURRENT_CHAIN]);

        // A new chain has no history to pin, so it checkpoints genesis as a placeholder
        // until it earns a real height. Unlike spec.genesishash (asserted above), that
        // literal is otherwise unguarded: mistype it and the node still starts, but
        // GetLastCheckpoint() looks up a block that does not exist and quietly resolves
        // to nothing. Catch it here instead. Only fires on the placeholder case.
        if (spec.checkpointHeight[CURRENT_CHAIN] == 0) {
            assert(uint256S(spec.checkpointHash[CURRENT_CHAIN]) == consensus.hashGenesisBlock);
        }

        m_assumeutxo_data = MapAssumeutxo{
         // TODO to be specified in a future patch.
        };

        // Per-chain anchor; rows in the spec list above.
        chainTxData = ChainTxData{
            spec.txDataTime[CURRENT_CHAIN],
            spec.txDataCount[CURRENT_CHAIN],
            spec.txDataRate[CURRENT_CHAIN],
        };

    }
};

/**
 * Testnet (v3): public test network which is reset from time to time.
 */
class CTestNetParams : public CChainParams {
public:
    CTestNetParams() {
        m_chain_type = ChainType::TESTNET;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 210000;
        consensus.script_flag_exceptions.emplace( // BIP16 exception
            uint256S("0x00000000dd30457c001f4095d208cc1296b0eed002427aa599874af7a432b105"), SCRIPT_VERIFY_NONE);
        consensus.BIP34Height = 21111;
        consensus.BIP34Hash = uint256S("0x0000000023b3a96d3484e5abb3755c413e7d41500f8e2a5c3f0dd01299cd8ef8");
        consensus.BIP65Height = 581885; // 00000000007f6655f22f98e72ed80d8b06dc761d5da09df0fa1dc4be4f861eb6
        consensus.BIP66Height = 330776; // 000000002104c8c45e99a8853285a3b592602a3ccde2b832481da85e9e4ba182
        consensus.MinBIP9WarningHeight = 836640; // segwit activation height + miner confirmation window
        consensus.powLimit = uint256S("7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        consensus.nPowTargetTimespan = 14 * 24 * 60 * 60; // two weeks
        consensus.nPowTargetSpacing = 10 * 60;
        consensus.fPowAllowMinDifficultyBlocks = true;
        consensus.fPowNoRetargeting = false;
        consensus.lastPoWBlock = 6000;
        consensus.posLimit = uint256S("007fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        consensus.nPosTargetTimespan = 5 * 60;
        consensus.nPosTargetSpacing = 5 * 60;
        consensus.nStakeMinAge = 10 * 60;
        consensus.nStakeMaxAge = 60 * 60 * 24 * 30;
        consensus.nRuleChangeActivationThreshold = 1512; // 75% for testchains
        consensus.nMinerConfirmationWindow = 2016; // nPowTargetTimespan / nPowTargetSpacing
        consensus.nUUIDBlockStart = 6000;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = Consensus::BIP9Deployment::NEVER_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of BIP68, BIP112, and BIP113.
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].bit = 0;
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].nStartTime = 1485561600; // January 28, 2017
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].nTimeout = 1517356801; // January 31st, 2018
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].min_activation_height = 0; // No activation delay

        // Deployment of SegWit (BIP141, BIP143, and BIP147)
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].bit = 1;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].nStartTime = 1485561600; // January 28, 2017
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].nTimeout = 1517356801; // January 31st, 2018
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].min_activation_height = 0; // No activation delay

        // Deployment of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = 1619222400; // April 24th, 2021
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = 1628640000; // August 11th, 2021
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay

        consensus.nMinimumChainWork = uint256S("0x0000000000000000000000000000000000000000000000000000000000000000");
        consensus.defaultAssumeValid = uint256S("0x0000000000000000000000000000000000000000000000000000000000000000");

        // Lynx specific parameters

        // Original testnet skeleton key
        consensus.initAuthUser = uint160S("2eba8c3d9038b739d4b2a85fa40eb91648ee2366");

        // New testnet wallet generated skeleton key
        // consensus.initAuthUser = uint160S("ee78c09ab25ea0f5df7112968ce6592019dd9401");

        // mainnet wallet generated skeleton key
        // consensus.initAuthUser = uint160S("1c04e67bf21dc44abe42e84a5ef3bce31b77aa6d");

        consensus.HardForkHeight = 1;
        consensus.HardFork2Height = 2;
        consensus.HardFork3Height = 3;
        consensus.HardForkRule1params = {{   250, 10},
                                         {   260, 20},
                                         {   270, 30},
                                         {   280, 40},
                                         {   290, 50},
                                         {200000, 60}};
        consensus.HardForkRule2params = {{255, 2},
                                         {310, 3},
                                         {360, 4}};
        consensus.HardForkRule3params = {{265, 1}};
        consensus.WhiteAddress = "mtzbBN6s3VN1AZoyXuaACzR4mWG1qwWdgq";
        consensus.BlackAdresses = {{60, "mgk3Z3R2S7RhrTU7P1z4J7vJwVwcQSpmzi", 5 * COIN,  1 * COIN, COIN / 10},
                                   {60, "mnzkVQKfQ6TjvLev7y9QfJAhrzM4pLDfiK", 5 * COIN,  1 * COIN, COIN / 10}};
        consensus.HardForkRule2DifficultyPrevBlockCount = 10;
        consensus.HardForkRule2LowerLimitMinBalance = 0.001*COIN;
        consensus.HardForkRule2UpperLimitMinBalance = 100000000*COIN;
        consensus.PowTargetSpacingV1 = 30;
        consensus.PowTargetSpacingV2 = 60;
        consensus.PowTargetSpacingV3 = 30;
        consensus.weightDampener = 10000000 * COIN;
        consensus.weightDampenerHeight = std::numeric_limits<int>::max();

        pchMessageStart[0] = 0x0b;
        pchMessageStart[1] = 0x11;
        pchMessageStart[2] = 0x09;
        pchMessageStart[3] = 0x07;
        nDefaultPort = 19333;
        nPruneAfterHeight = 1000;
        m_assumed_blockchain_size = 42;
        m_assumed_chain_state_size = 3;


        if (std::string(CURRENT_CHAIN) == "lynx") {
            genesis = CreateGenesisBlock(1685504092, 5, 0x207fffff, 1, 50 * COIN);
            consensus.hashGenesisBlock = genesis.GetHash();
            assert(consensus.hashGenesisBlock == uint256S("0x03536bed1d498da393f19961ed78f8c47ecf601717c3b4b28a3923db29ec58d2"));
            assert(genesis.hashMerkleRoot == uint256S("0xe17e4369f534691fade36848437428efdd6c51141b504aca65568ae564f171bf"));
        } else {
            // genesis = CreateGenesisBlock(spec.timestamp, spec.nonce, 0x1e0ffff0, 1, 88 * COIN);
            // genesis = CreateGenesisBlock(spec.timestamp[CURRENT_CHAIN], spec.nonce, 0x1e0ffff0, 1, 88 * COIN);
            genesis = CreateGenesisBlock(spec.timestamp[CURRENT_CHAIN], spec.nonce[CURRENT_CHAIN], 0x1e0ffff0, 1, 88 * COIN);
            consensus.hashGenesisBlock = genesis.GetHash();
            if (std::string(CURRENT_CHAIN) != "infiniloop" && std::string(CURRENT_CHAIN) != "digitalcoin" && std::string(CURRENT_CHAIN) != "artbyte") {
                // infiniloop is mainnet-only; skip asserts in unused testnet/signet/regtest constructors.
                // assert(consensus.hashGenesisBlock == uint256S(spec.genesishash));
                assert(consensus.hashGenesisBlock == uint256S(spec.genesishash[CURRENT_CHAIN]));
                // assert(genesis.hashMerkleRoot == uint256S(spec.genesismerkleroot));
                assert(genesis.hashMerkleRoot == uint256S(spec.genesismerkleroot[CURRENT_CHAIN]));
            }
        }

        consensus.initAuthTime = genesis.nTime;

        //vFixedSeeds.clear();
        //vSeeds.clear();

        vSeeds.emplace_back("test1.getlynx.io.");
        vSeeds.emplace_back("test2.getlynx.io.");
        vSeeds.emplace_back("test3.getlynx.io.");

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,111);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,196);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,239);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "tlynx";

        fDefaultConsistencyChecks = false;
        fRequireStandard = false;
        m_is_test_chain = true;
        m_is_mockable_chain = false;

        checkpointData = {
            {
                {0, genesis.GetHash()},
            }
        };

        m_assumeutxo_data = MapAssumeutxo{
            // TODO to be specified in a future patch.
        };

        chainTxData = ChainTxData{
            // Data from RPC: getchaintxstats 4096 0000000000000021bc50a89cde4870d4a81ffe0153b3c8de77b435a2fd3f6761
            .nTime    = 1681542696,
            .nTxCount = 65345929,
            .dTxRate  = 0.09855282814711661,
        };
    }
};

/**
 * Signet: test network with an additional consensus parameter (see BIP325).
 */
class SigNetParams : public CChainParams {
public:
    explicit SigNetParams(const SigNetOptions& options)
    {
        std::vector<uint8_t> bin;
        vSeeds.clear();

        if (!options.challenge) {
            bin = ParseHex("512103ad5e0edad18cb1f0fc0d28a3d4f1f3e445640337489abb10404f2d1e086be430210359ef5021964fe22d6f8e05b2463c9540ce96883fe3b278760f048f5189f2e6c452ae");
            vSeeds.emplace_back("seed.signet.bitcoin.sprovoost.nl.");

            // Hardcoded nodes can be removed once there are more DNS seeds
            vSeeds.emplace_back("178.128.221.177");
            vSeeds.emplace_back("v7ajjeirttkbnt32wpy3c6w3emwnfr3fkla7hpxcfokr3ysd3kqtzmqd.onion:38333");

            consensus.nMinimumChainWork = uint256S("0x000000000000000000000000000000000000000000000000000001899d8142b0");
            consensus.defaultAssumeValid = uint256S("0x0000004429ef154f7e00b4f6b46bfbe2d2678ecd351d95bbfca437ab9a5b84ec"); // 138000
            m_assumed_blockchain_size = 1;
            m_assumed_chain_state_size = 0;
            chainTxData = ChainTxData{
                // Data from RPC: getchaintxstats 4096 0000004429ef154f7e00b4f6b46bfbe2d2678ecd351d95bbfca437ab9a5b84ec
                .nTime    = 1681127428,
                .nTxCount = 2226359,
                .dTxRate  = 0.006424463050600656,
            };
        } else {
            bin = *options.challenge;
            consensus.nMinimumChainWork = uint256{};
            consensus.defaultAssumeValid = uint256{};
            m_assumed_blockchain_size = 0;
            m_assumed_chain_state_size = 0;
            chainTxData = ChainTxData{
                0,
                0,
                0,
            };
            LogPrintf("Signet with challenge %s\n", HexStr(bin));
        }

        if (options.seeds) {
            vSeeds = *options.seeds;
        }

        m_chain_type = ChainType::SIGNET;
        consensus.signet_blocks = true;
        consensus.signet_challenge.assign(bin.begin(), bin.end());
        consensus.nSubsidyHalvingInterval = 210000;
        consensus.BIP34Height = 1;
        consensus.BIP34Hash = uint256{};
        consensus.BIP65Height = 1;
        consensus.BIP66Height = 1;
        consensus.nPowTargetTimespan = 14 * 24 * 60 * 60; // two weeks
        consensus.nPowTargetSpacing = 10 * 60;
        consensus.fPowAllowMinDifficultyBlocks = false;
        consensus.fPowNoRetargeting = false;
        consensus.lastPoWBlock = 250;
        consensus.posLimit = uint256S("7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        consensus.nPosTargetTimespan = 5 * 60;
        consensus.nPosTargetSpacing = 5 * 60;
        consensus.nStakeMinAge = 10 * 60;
        consensus.nStakeMaxAge = 60 * 60 * 24 * 30;
        consensus.nRuleChangeActivationThreshold = 1815; // 90% of 2016
        consensus.nUUIDBlockStart = 1;
        consensus.nMinerConfirmationWindow = 2016; // nPowTargetTimespan / nPowTargetSpacing
        consensus.MinBIP9WarningHeight = 0;
        consensus.powLimit = uint256S("7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = Consensus::BIP9Deployment::NEVER_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of BIP68, BIP112, and BIP113.
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].bit = 0;
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].min_activation_height = 0; // No activation delay

        // Deployment of SegWit (BIP141, BIP143, and BIP147)
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].bit = 1;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].min_activation_height = 0; // No activation delay

        // Activation of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay

        // message start is defined as the first 4 bytes of the sha256d of the block script
        HashWriter h{};
        h << consensus.signet_challenge;
        uint256 hash = h.GetHash();
        memcpy(pchMessageStart, hash.begin(), 4);

        nDefaultPort = 38333;
        nPruneAfterHeight = 1000;

        if (std::string(CURRENT_CHAIN) == "lynx") {
            genesis = CreateGenesisBlock(1757546169, 791506, 0x1e0ffff0, 1, 88 * COIN);
            consensus.hashGenesisBlock = genesis.GetHash();
            // assert(consensus.hashGenesisBlock == uint256S("0x000009f2d965b3367ee24d95a73989d1ae7af28e6cc3a3380d44f810b2829cfa"));
            // assert(genesis.hashMerkleRoot == uint256S("0x7859ebe6fc610559c58228dc5e7a27d9ca80bd4674e642ce512820eaa51f5050"));
        } else {
            // genesis = CreateGenesisBlock(spec.timestamp, spec.nonce, 0x1e0ffff0, 1, 88 * COIN);
            // genesis = CreateGenesisBlock(spec.timestamp[CURRENT_CHAIN], spec.nonce, 0x1e0ffff0, 1, 88 * COIN);
            genesis = CreateGenesisBlock(spec.timestamp[CURRENT_CHAIN], spec.nonce[CURRENT_CHAIN], 0x1e0ffff0, 1, 88 * COIN);
            consensus.hashGenesisBlock = genesis.GetHash();
            if (std::string(CURRENT_CHAIN) != "infiniloop" && std::string(CURRENT_CHAIN) != "digitalcoin" && std::string(CURRENT_CHAIN) != "artbyte") {
                // infiniloop is mainnet-only; skip asserts in unused testnet/signet/regtest constructors.
                // assert(consensus.hashGenesisBlock == uint256S(spec.genesishash));
                assert(consensus.hashGenesisBlock == uint256S(spec.genesishash[CURRENT_CHAIN]));
                // assert(genesis.hashMerkleRoot == uint256S(spec.genesismerkleroot));
                assert(genesis.hashMerkleRoot == uint256S(spec.genesismerkleroot[CURRENT_CHAIN]));
            }
        }

        vFixedSeeds.clear();

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,111);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,196);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,239);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "tb";

        fDefaultConsistencyChecks = false;
        fRequireStandard = true;
        m_is_test_chain = true;
        m_is_mockable_chain = false;
    }
};

/**
 * Regression test: intended for private networks only. Has minimal difficulty to ensure that
 * blocks can be found instantly.
 */
class CRegTestParams : public CChainParams
{
public:
    explicit CRegTestParams(const RegTestOptions& opts)
    {
        m_chain_type = ChainType::REGTEST;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 150;
        consensus.BIP34Height = 1; // Always active unless overridden
        consensus.BIP34Hash = uint256();
        consensus.BIP65Height = 1;  // Always active unless overridden
        consensus.BIP66Height = 1;  // Always active unless overridden
        consensus.MinBIP9WarningHeight = 0;
        consensus.powLimit = uint256S("7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        consensus.nPowTargetTimespan = 14 * 24 * 60 * 60; // two weeks
        consensus.nPowTargetSpacing = 10 * 60;
        consensus.fPowAllowMinDifficultyBlocks = true;
        consensus.fPowNoRetargeting = true;
        consensus.lastPoWBlock = 200;
        consensus.infiniloopTransitionHeight = 200;
        { extern int g_infiniloopTransitionHeight; g_infiniloopTransitionHeight = 200; }
        consensus.PowTargetSpacingV1 = 30;
        consensus.PowTargetSpacingV2 = 60;
        consensus.PowTargetSpacingV3 = 30;
        consensus.posLimit = uint256S("7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        consensus.nPosTargetTimespan = 5 * 60;
        consensus.nPosTargetSpacing = 48 * 60;
        consensus.nStakeMinAge = 10 * 60;
        consensus.nStakeMaxAge = 60 * 60 * 24 * 30;
        consensus.weightDampener = 10000000 * COIN;
        consensus.weightDampenerHeight = std::numeric_limits<int>::max();
        consensus.nRuleChangeActivationThreshold = 108; // 75% for testchains
        // reorg-finality guard max_depth = 86400 / nPosTargetSpacing; regtest uses a wide
        // spacing so max_depth = 30 is reachable with PoW-only blocks below lastPoWBlock=200.
        consensus.nMinerConfirmationWindow = 144; // Faster than normal for regtest (144 instead of 2016)
        consensus.nUUIDBlockStart = 1;
        consensus.HardFork3Height = 0;   // keep the diffbits check live above height ~5 on regtest

        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = 0;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of BIP68, BIP112, and BIP113.
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].bit = 0;
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_CSV].min_activation_height = 0; // No activation delay

        // Deployment of SegWit (BIP141, BIP143, and BIP147)
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].bit = 1;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_SEGWIT].min_activation_height = 0; // No activation delay

        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay

        consensus.nMinimumChainWork = uint256{};
        consensus.defaultAssumeValid = uint256{};

        pchMessageStart[0] = 0xfa;
        pchMessageStart[1] = 0xbf;
        pchMessageStart[2] = 0xb5;
        pchMessageStart[3] = 0xda;
        nDefaultPort = 18444;
        nPruneAfterHeight = opts.fastprune ? 100 : 1000;
        m_assumed_blockchain_size = 0;
        m_assumed_chain_state_size = 0;

        for (const auto& [dep, height] : opts.activation_heights) {
            switch (dep) {
            case Consensus::BuriedDeployment::DEPLOYMENT_HEIGHTINCB:
                consensus.BIP34Height = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_DERSIG:
                consensus.BIP66Height = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_CLTV:
                consensus.BIP65Height = int{height};
                break;
            }
        }

        for (const auto& [deployment_pos, version_bits_params] : opts.version_bits_parameters) {
            consensus.vDeployments[deployment_pos].nStartTime = version_bits_params.start_time;
            consensus.vDeployments[deployment_pos].nTimeout = version_bits_params.timeout;
            consensus.vDeployments[deployment_pos].min_activation_height = version_bits_params.min_activation_height;
        }


        if (std::string(CURRENT_CHAIN) == "lynx") {
            genesis = CreateGenesisBlock(1296688602, 2, 0x207fffff, 1, 50 * COIN);
            consensus.hashGenesisBlock = genesis.GetHash();
            //assert(consensus.hashGenesisBlock == uint256S("0x0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206"));
            //assert(genesis.hashMerkleRoot == uint256S("0x4a5e1e4baab89f3a32518a88c31bc87f618f76673e2cc77ab2127b7afdeda33b"));
        } else if (std::string(CURRENT_CHAIN) == "digitalcoin") {
            genesis = CreateGenesisBlock(1685504092, 1, 0x207fffff, 1, 50 * COIN);
            consensus.hashGenesisBlock = genesis.GetHash();
            assert(consensus.hashGenesisBlock == uint256S("0x619f976a00e10f28fea178ca9f43b0e979101b7bafa229967e476dcd993aca60"));
            assert(genesis.hashMerkleRoot == uint256S("0xd421bc2c10f84323e564e4706344029afdc7d3628cddad6d66a795168976ec86"));
        } else if (std::string(CURRENT_CHAIN) == "infiniloop") {
            genesis = CreateGenesisBlock(1685504092, 0, 0x207fffff, 1, 50 * COIN);
            consensus.hashGenesisBlock = genesis.GetHash();
            assert(consensus.hashGenesisBlock == uint256S("0x63cbf15d583e5f91b0672a2868572b2e567573e31719b218344c90afd7283258"));
            assert(genesis.hashMerkleRoot == uint256S("0xe9c3d6112c65eb6e32969195ca97d89a8da26257ad7d8cc7be8eca40e1fefbd5"));
        } else if (std::string(CURRENT_CHAIN) == "artbyte") {
            // artbyte regtest: mainnet coinbase shape (empty vout, 0<<42<<pszTimestamp
            // scriptSig, scrypt GetHash) mined at the easy regtest target so the
            // read-time CheckProofOfWork passes on its own. nonce mined for 0x207fffff.
            const char* psz = spec.psztimestamp[CURRENT_CHAIN].c_str();
            CMutableTransaction txNew;
            txNew.nVersion = 1;
            txNew.nTime    = spec.timestamp[CURRENT_CHAIN];
            txNew.vin.resize(1);
            txNew.vin[0].scriptSig = CScript() << 0 << CScriptNum(42)
                << std::vector<unsigned char>((const unsigned char*)psz, (const unsigned char*)psz + strlen(psz));
            txNew.vout.resize(1);
            txNew.vout[0].nValue = 0;
            txNew.nLockTime = 0;
            genesis = CBlock();
            genesis.nVersion = 1;
            genesis.nTime    = spec.timestamp[CURRENT_CHAIN];
            genesis.nBits    = 0x207fffff;
            genesis.nNonce   = 3;
            genesis.hashPrevBlock.SetNull();
            genesis.vtx.push_back(MakeTransactionRef(std::move(txNew)));
            genesis.hashMerkleRoot = BlockMerkleRoot(genesis);
            consensus.hashGenesisBlock = genesis.GetHash();
            assert(consensus.hashGenesisBlock == uint256S("0x20fbd0310ae2a146676e65f768eaa3f428460046b6f06e4381f6a427bb82d7d3"));
            assert(genesis.hashMerkleRoot == uint256S("0x2ff457b8daa25844baa23572c0d5c48e3ff5b19a36822eead99c7921a1793098"));
        } else {
            genesis = CreateGenesisBlock(spec.timestamp[CURRENT_CHAIN], spec.nonce[CURRENT_CHAIN], 0x1e0ffff0, 1, 88 * COIN);
            consensus.hashGenesisBlock = genesis.GetHash();
            if (std::string(CURRENT_CHAIN) != "infiniloop" && std::string(CURRENT_CHAIN) != "artbyte") {
                assert(consensus.hashGenesisBlock == uint256S(spec.genesishash[CURRENT_CHAIN]));
                assert(genesis.hashMerkleRoot == uint256S(spec.genesismerkleroot[CURRENT_CHAIN]));
            }
        }

        vFixedSeeds.clear(); //!< Regtest mode doesn't have any fixed seeds.
        vSeeds.clear();
        vSeeds.emplace_back("dummySeed.invalid.");

        fDefaultConsistencyChecks = true;
        fRequireStandard = true;
        m_is_test_chain = true;
        m_is_mockable_chain = true;

        checkpointData = {
            {
                {0, uint256S("0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206")},
                // R3 (feature_reorg_finality.py): a fork branching below height 20 is rejected
                // bad-fork-prior-to-checkpoint once the node holds block 20 == this hash.
                // Regtest-only; inert for every other regtest chain (their block 20 differs, so
                // GetLastCheckpoint never finds this entry). The value is the deterministic
                // block-20 hash the test mines (fixed descriptor + mocktime) — capture it from
                // the test's "R3: block 20 hash" log line on the first run and paste it here.
                {20, uint256S("0x35a2142b67e003ba4f72716ce7c4d480e6de7c7f8d2380bf5358b611c300fb96")},
            }
        };

        m_assumeutxo_data = MapAssumeutxo{
            {
                110,
                {AssumeutxoHash{uint256S(std::string(CURRENT_CHAIN) == "lynx"
                    ? "0x08dbaf9156a82f4edfa7680e82b5daf0d27bf80356e8c73219e1405be4944d3a"
                    : "0xb90d6c4811a001c0bebb0f59df48118d559b32f12a2172e06f3fb2754a018fee")}, 110},
            },
            {
                200,
                {AssumeutxoHash{uint256S("0x51c8d11d8b5c1de51543c579736e786aa2736206d1e11e627568029ce092cf62")}, 200},
            },
        };

        chainTxData = ChainTxData{
            0,
            0,
            0
        };

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,111);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,196);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,239);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "rlynx";
    }
};

std::unique_ptr<const CChainParams> CChainParams::SigNet(const SigNetOptions& options)
{
    return std::make_unique<const SigNetParams>(options);
}

std::unique_ptr<const CChainParams> CChainParams::RegTest(const RegTestOptions& options)
{
    return std::make_unique<const CRegTestParams>(options);
}

std::unique_ptr<const CChainParams> CChainParams::Main()
{
    return std::make_unique<const CMainParams>();
}

std::unique_ptr<const CChainParams> CChainParams::TestNet()
{
    return std::make_unique<const CTestNetParams>();
}

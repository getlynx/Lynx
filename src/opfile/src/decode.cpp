#include "chunk.h"
#include "protocol.h"
#include "storage/util.h"

#include <storage/auth.h>

#include <logging.h>

#include <key_io.h>

#include <time.h>

#include <iostream>
#include <vector>
#include <cstring>  
#include "crypto/aes.h"
#include "crypto/sha256.h"
#include "crypto/hkdf_sha256_32.h"
#include "crypto/hmac_sha256.h"
#include <algorithm>

// #define TIMING 1

extern ChainstateManager* storage_chainman;

extern uint32_t authTime;

extern uint160 ghshAuthenticatetenantPubkey;

extern int gintFetchDone;

// extern int gintFetchAssetEncyptedStatus;

extern int gintFetchAssetFullProtocol;

std::string gstrAssetCharacters;

extern int gintReturnJSONAssetFlag;

std::string gstrAssetFullyQualifiedFilepath;

extern std::string gstrFetchUnobfuscatedUUID;

std::string gstrJSONFetchAssetExtension;



/*
bool check_chunk_contextual(std::string chunk, int& protocol, int& error_level)
{
    bool valid;
    std::string magic, version;

    // check lynx magic
    get_magic_from_chunk(chunk, magic);
    if (magic != OPENCODING_MAGIC) {
        error_level = ERR_CHUNKMAGIC;
        return false;
    }

    // check version byte
    valid = false;
    get_version_from_chunk(chunk, version);
    for (auto& l : OPENCODING_VERSION) {
        if (version == l) {
            valid = true;
        }
    }

    // bail on unknown protocol types
    if (!valid) {
        error_level = ERR_CHUNKVERSION;
        return false;
    }

    // pass protocol back
    protocol = std::stoul(version, nullptr, 16);

    return true;
}
*/

// Check for chunk data, check for valid protocal, return protocol
bool check_chunk_contextual (std::string chunk, int& protocol, int& error_level, int offset)
{
    bool valid;
    std::string magic, version;

    // Check for chunkdata magic instead of authdata magic
    get_magic_from_chunk (chunk, magic, offset);
    if (magic != OPENCODING_MAGIC) {
        error_level = ERR_CHUNKMAGIC;
        return false;
    }

    // Check version byte
    valid = false;
    get_version_from_chunk (chunk, version, offset);
    // for (auto& l : OPENCODING_VERSION) {
        // if (version == l) {
            // valid = true;
        // }
    // }
    protocol = std::stoul(version, nullptr, 16);

    if ((protocol > (-1)) && (protocol < 6)) {
        valid = true;
    }

    // Bail on unknown protocol types
    if (!valid) {
        error_level = ERR_CHUNKVERSION;
        return false;
    }

    return true;
}

//bool is_valid_authchunk(std::string& chunk, int& error_level)
bool is_valid_authchunk (std::string& chunk, int& error_level, int offset)
{
    // extract signature
    std::string signature;
    std::vector<unsigned char> vchsig;
    //get_signature_from_chunk(chunk, signature);
    get_signature_from_chunk (chunk, signature, offset);
    vchsig = ParseHex(signature);

    // calculate hash
    char checkhash[OPENCODING_CHECKSUM*8];
    memset(checkhash, 0, sizeof(checkhash));

//LogPrint (BCLog::STORAGE, "chunk.c_str() %s\n", chunk.c_str());
//LogPrint (BCLog::STORAGE, "opdata.c_str() %s\n", opdata.c_str());
//LogPrint (BCLog::STORAGE, "&opdata.c_str()[6] %s\n", &opdata.c_str()[6]);
//LogPrint (BCLog::STORAGE, "\n");

    //sha256_hash_hex(chunk.c_str(), checkhash, (OPENCODING_MAGICLEN*2) + (OPENCODING_VERSIONLEN*2) + (OPENCODING_UUID*2) + (OPENCODING_CHUNKLEN*2));
    sha256_hash_hex(&chunk.c_str()[offset], checkhash, (OPENCODING_MAGICLEN*2) + (OPENCODING_VERSIONLEN*2) + (OPENCODING_UUID*2) + (OPENCODING_CHUNKLEN*2));
    checkhash[OPENCODING_CHECKSUM*4] = 0;
    uint256 authhash = uint256S(std::string(checkhash));

    // extract pubkey
    CPubKey pubkey;
    if (!pubkey.RecoverCompact(authhash, vchsig)) {
        error_level = ERR_CHUNKAUTHSIG;
        return false;
    }

    // test pubkey
    uint160 hash160(Hash160(pubkey));

    LogPrint (BCLog::STORAGE, "pubKey from header chunk signature %s\n", hash160.ToString());
    LogPrint (BCLog::STORAGE, "\n");

ghshAuthenticatetenantPubkey = hash160;    

// LogPrint (BCLog::STORAGE, "initAuthTime %d\n", Params().GetConsensus().initAuthTime);

// authTime = Params().GetConsensus().initAuthTime;

// if (!scan_blocks_for_specific_authdata (*storage_chainman, hash160)) {
    // error_level = ERR_CHUNKAUTHUNK;
    // return false;
// }

    // Remove constraint that storeasset tenant be authorized at fetchasset time
    // if (!is_auth_member(hash160)) {
        // error_level = ERR_CHUNKAUTHUNK;
        // return false;
    // }

    return true;
}

bool extract_pubkey_from_signature (std::string& chunk, int offset) {

    std::string signature;
    std::vector<unsigned char> vchsig;

    get_signature_from_chunk (chunk, signature, offset);
    vchsig = ParseHex(signature);

    char checkhash[OPENCODING_CHECKSUM*8];
    memset(checkhash, 0, sizeof(checkhash));

    sha256_hash_hex(&chunk.c_str()[offset], checkhash, (OPENCODING_MAGICLEN*2) + (OPENCODING_VERSIONLEN*2) + (OPENCODING_UUID*2) + (OPENCODING_CHUNKLEN*2));
    checkhash[OPENCODING_CHECKSUM*4] = 0;
    uint256 authhash = uint256S(std::string(checkhash));

    // extract pubkey
    CPubKey pubkey;
    pubkey.RecoverCompact(authhash, vchsig);

    ghshAuthenticatetenantPubkey = Hash160(pubkey);

// ghshAuthenticatetenantPubkey = hash160;    

    return true;

}

//bool build_file_from_chunks(std::pair<std::string, std::string> get_info, int& error_level, int& total_chunks, std::vector<std::string>& encoded_chunks) {
bool build_file_from_chunks(std::pair<std::string, std::string> get_info, int& error_level, int& total_chunks, std::vector<std::string>& encoded_chunks, int offset) {

    clock_t start, end;

    double t_gufc = 0.0;

    double t_gclfc = 0.0;

    double t_gchfc = 0.0;

    double t_gcdfc = 0.0;

    double t_shh = 0.0;

    double t_gcnfc = 0.0;

    double t_gctfc = 0.0;

    double t_bfh = 0.0;

    error_level = ERR_NONE;

    int intDecryptedFilesize;

    bool lastchunk;
    char checkhash[OPENCODING_CHECKSUM*4];
    unsigned char buffer[OPENCODING_CHUNKMAX*2];
    //int protocol, offset, thischunk, chunknum2, chunklen2, chunktotal2, extskip;
    int protocol, thischunk, chunknum2, chunklen2, chunktotal2, extskip;
    std::string chunklen, uuid, uuid2, chunkhash, checksum, chunknum, chunktotal, chunkdata, filepath;



    LogPrint (BCLog::STORAGE, "uuid %s \n", get_info.first);
    LogPrint (BCLog::STORAGE, "\n");

    // 00-03 (legacy): key from get_info.first (the obfuscated, on-chain UUID).
    unsigned char key[32];

    for (size_t i = 0; i < 32; i++) {
        unsigned int byteValue;
        std::stringstream(get_info.first.substr(i * 2, 2)) >> std::hex >> byteValue;
        key[i] = static_cast<unsigned char>(byteValue);
    }

    // 04/05: HKDF-SHA256 from the UNOBFUSCATED (off-chain, tenant-held) UUID,
    // identical derivation to encode.
    unsigned char enc_key[32] = {0}, mac_key[32] = {0};
    {
        unsigned char idb[32];
        for (size_t i = 0; i < 32; i++) {
            unsigned int byteValue;
            std::stringstream(gstrFetchUnobfuscatedUUID.substr(i * 2, 2)) >> std::hex >> byteValue;
            idb[i] = static_cast<unsigned char>(byteValue);
        }
        CHKDF_HMAC_SHA256_L32 hkdf(idb, 32, "lynx-storage-v4");
        hkdf.Expand32("enc", enc_key);
        hkdf.Expand32("mac", mac_key);
    }



    //offset = 0;
    extskip = 0;
    protocol = 0;
    thischunk = 1;
    lastchunk = false;

    // 04/05: the whole asset (iv || ciphertext || tag) is reassembled across all
    // chunks and decrypted once after the loop; the 4-byte extension (05) is the
    // tail of the last chunk, outside the authenticated region.
    std::vector<unsigned char> payload;
    std::string g_ext05;

if (gintReturnJSONAssetFlag == 0) {

    // filepath = strip_trailing_slash(get_info.second) + "/" + get_info.first;
    filepath = strip_trailing_slash(get_info.second) + "/" + gstrFetchUnobfuscatedUUID;

} else {

   filepath = get_info.first;

}

    FILE* in;

if (gintReturnJSONAssetFlag == 0) {

    in = fopen(filepath.c_str(), "wb");
    if (!in) {
        error_level = ERR_FILEOPEN;
        return false;
    }

}

    for (auto& chunk : encoded_chunks) {

        // note the last chunk
        if (chunk == encoded_chunks.back()) {
            lastchunk = true;
        }

//    start = clock ();    

        std::string dummy;

        if (!strip_opreturndata_from_chunk (chunk, dummy, offset)) {
            LogPrintf ("%s - failed at strip_opreturndata_from_chunk\n", __func__);
            return false;;
        }    

        // perform contextual checks
        if (!check_chunk_contextual (chunk, protocol, error_level, offset)) {
            // pass error_level back
            return false;
        }

LogPrint (BCLog::STORAGE, "protocol from build_file_from_chunks %d \n", protocol);
LogPrint (BCLog::STORAGE, "\n");

//    end = clock ();    
//    t_ccc = t_ccc + (double) (end - start) / CLOCKS_PER_SEC;

#ifdef TIMING
    start = clock ();    
#endif

        // ensure uuid is uniform
        get_uuid_from_chunk (chunk, uuid, offset);
        if (uuid2.size() > 0) {
            if (uuid != uuid2) {
                error_level = ERR_CHUNKUUID;
                return false;
            }
        } else {
            uuid2 = uuid;
        }

#ifdef TIMING
    end = clock ();    
    t_gufc = t_gufc + (double) (end - start) / CLOCKS_PER_SEC;
#endif

#ifdef TIMING
    start = clock ();    
#endif

        // ensure chunklen is uniform (besides last chunk)
        //get_chunklen_from_chunk(chunk, chunklen);
        get_chunklen_from_chunk (chunk, chunklen, offset);
        chunklen2 = std::stoul(chunklen, nullptr, 16);

        if (chunklen2 == 0) {
            continue;
        }

        // ... if datachunk
        if (lastchunk == false && (chunklen2 != OPENCODING_CHUNKMAX)) {
            error_level = ERR_CHUNKLEN;
            return false;
        }

#ifdef TIMING
    end = clock ();    
    t_gclfc = t_gclfc + (double) (end - start) / CLOCKS_PER_SEC;
#endif

#ifdef TIMING
    start = clock ();    
#endif

        // test chunkdata hash to calculated chunkdata hash
        get_chunkhash_from_chunk (chunk, chunkhash, offset);

#ifdef TIMING
    end = clock ();    
    t_gchfc = t_gchfc + (double) (end - start) / CLOCKS_PER_SEC;
#endif

#ifdef TIMING
    start = clock ();    
#endif

        get_chunkdata_from_chunk (chunk, chunkdata, chunklen2, offset);

#ifdef TIMING
    end = clock ();    
    t_gcdfc = t_gcdfc + (double) (end - start) / CLOCKS_PER_SEC;
#endif

#ifdef TIMING
    start = clock ();    
#endif

        sha256_hash_hex(chunkdata.c_str(), checkhash, chunklen2*2);
    
        checkhash[OPENCODING_CHECKSUM*2] = 0;
        if (chunkhash != std::string(checkhash)) {
            error_level = ERR_CHUNKHASH;
            return false;
        }

#ifdef TIMING
    end = clock ();    
    t_shh = t_shh + (double) (end - start) / CLOCKS_PER_SEC;
#endif

#ifdef TIMING
    start = clock ();    
#endif

        // check chunknum is uniform
        get_chunknum_from_chunk (chunk, chunknum, offset);
        chunknum2 = std::stoul(chunknum, nullptr, 16);
        if (thischunk != chunknum2) {
            error_level = ERR_CHUNKNUM;
            return false;
        }

#ifdef TIMING
    end = clock ();    
    t_gcnfc = t_gcnfc + (double) (end - start) / CLOCKS_PER_SEC;
#endif

#ifdef TIMING
    start = clock ();    
#endif

        // check chunktotal is correct
        get_chunktotal_from_chunk (chunk, chunktotal, offset);
        chunktotal2 = std::stoul(chunktotal, nullptr, 16);
        if (encoded_chunks.size() != chunktotal2) {
            error_level = ERR_CHUNKTOTAL;
            return false;
        }

#ifdef TIMING
    end = clock ();    
    t_gctfc = t_gctfc + (double) (end - start) / CLOCKS_PER_SEC;
#endif

        // if protocol carries an extension and lastchunk is true (extensiondata)
        if (lastchunk == true && ((protocol == 1) || (protocol == 3) || (protocol == 5))) {
            extskip = OPENCODING_EXTENSION;
        }

#ifdef TIMING
    start = clock ();    
#endif

/*

unsigned char buffer2[16];
buffer2[0] = 249;
buffer2[1] = 240;
buffer2[2] = 16; 
buffer2[3] = 149; 
buffer2[4] = 253; 
buffer2[5] = 112; 
buffer2[6] = 118; 
buffer2[7] = 243; 
buffer2[8] = 21; 
buffer2[9] = 63; 
buffer2[10] = 185; 
buffer2[11] = 165; 
buffer2[12] = 55; 
buffer2[13] = 136; 
buffer2[14] = 244; 
buffer2[15] = 124;

// Key (aes-256 rwquires 32-byte key)
unsigned char chrKey[32]; 

// Example key (use a secure key in practice)
memset(chrKey, 0x01, sizeof(chrKey)); 

// Encrypted asset
std::vector<unsigned char> vctEncryptedAsset(16);

// Decrypted asset
std::vector<unsigned char> vctDecyptedAsset(16);

// Create a class instance, and initialize it with a key
AES256Decrypt aes_decrypt(chrKey);

for (int i = 0; i < 16; i++) {
    vctEncryptedAsset[i] = buffer2[i];
}

// Decrypt
for (size_t i = 0; i < vctDecyptedAsset.size(); i += 16) {
    aes_decrypt.Decrypt(&vctDecyptedAsset[i], &vctEncryptedAsset[i]);
}

// Remove padding 
unsigned char chrPadValue = vctDecyptedAsset.back();
vctDecyptedAsset.resize(vctDecyptedAsset.size() - chrPadValue);

// Report decrypted asset
LogPrint (BCLog::STORAGE, "Decrypted asset \n");
for (size_t i = 0; i < vctDecyptedAsset.size(); ++i) {
    LogPrint (BCLog::STORAGE, "%s",vctDecyptedAsset[i]);
}
LogPrint (BCLog::STORAGE, "\n");
LogPrint (BCLog::STORAGE, "Decrypted asset length %d \n", vctDecyptedAsset.size());
LogPrint (BCLog::STORAGE, "Decrypted asset position 5 in decimal %d \n", vctDecyptedAsset[4]);
LogPrint (BCLog::STORAGE, "\n");

*/




        // write to buffer
        binlify_from_hex(&buffer[0], chunkdata.c_str(), chunkdata.size());

        // 04/05: accumulate the encrypted payload (iv || ciphertext || tag),
        // carving the 4-byte extension off the last chunk (05) only.
        if ((gintFetchAssetFullProtocol == 4) || (gintFetchAssetFullProtocol == 5)) {
            size_t enclen = (chunkdata.size() / 2) - extskip;
            payload.insert(payload.end(), buffer, buffer + enclen);
            if (lastchunk && (gintFetchAssetFullProtocol == 5)) {
                g_ext05.assign(reinterpret_cast<const char*>(buffer) + enclen, OPENCODING_EXTENSION);
            }
        }





LogPrint (BCLog::STORAGE, "gintFetchAssetFullProtocol from build_file_from_chunks %d \n", gintFetchAssetFullProtocol);
LogPrint (BCLog::STORAGE, "\n");

LogPrint (BCLog::STORAGE, "Asset size %d \n", chunkdata.size()/2);
LogPrint (BCLog::STORAGE, "\n");

/*

LogPrint (BCLog::STORAGE, "Asset in decimal \n");
for (int i = 0; i < chunkdata.size()/2; i++) {
    LogPrint (BCLog::STORAGE, "%d ", buffer[i]);
}
LogPrint (BCLog::STORAGE, "\n");
LogPrint (BCLog::STORAGE, "\n");

*/

if ((gintFetchAssetFullProtocol == 2) || (gintFetchAssetFullProtocol == 3)) {

    int intEncryptedFilesize = ((chunkdata.size() / 2) - extskip);

    // unsigned char chrKey[32]; 

    // memset(chrKey, 0x01, sizeof(chrKey)); 

    std::vector<unsigned char> vctEncryptedAsset(intEncryptedFilesize);

    std::vector<unsigned char> vctDecyptedAsset(intEncryptedFilesize);

/*

    LogPrint (BCLog::STORAGE, "Encrypted asset from blockchain in decimal \n");
    for (int i = 0; i < intEncryptedFilesize; i++) {
        LogPrint (BCLog::STORAGE, "%d ", buffer[i]);
    }
    LogPrint (BCLog::STORAGE, "\n");
    LogPrint (BCLog::STORAGE, "\n");

*/

    for (int i = 0; i < intEncryptedFilesize; i++) {
        vctEncryptedAsset[i] = buffer[i];
    }
        
    AES256Decrypt aes_decrypt(key);

    for (size_t i = 0; i < vctDecyptedAsset.size(); i += 16) {
        aes_decrypt.Decrypt(&vctDecyptedAsset[i], &vctEncryptedAsset[i]);
    }

    unsigned char chrPadValue = 0;

    if (lastchunk == true) {
        chrPadValue = vctDecyptedAsset.back();
        vctDecyptedAsset.resize(vctDecyptedAsset.size() - chrPadValue);
    }

/*

    LogPrint (BCLog::STORAGE, "Decrypted asset \n");
    for (size_t i = 0; i < vctDecyptedAsset.size(); ++i) {
        LogPrint (BCLog::STORAGE, "%s",vctDecyptedAsset[i]);
    }
    LogPrint (BCLog::STORAGE, "\n");
    LogPrint (BCLog::STORAGE, "Decrypted asset length %d \n", vctDecyptedAsset.size());
    LogPrint (BCLog::STORAGE, "Decrypted asset position 5 in decimal %d \n", vctDecyptedAsset[4]);
    LogPrint (BCLog::STORAGE, "\n");

*/

    intDecryptedFilesize = intEncryptedFilesize - chrPadValue;

    for (int i = 0; i < intDecryptedFilesize; i++) {
        buffer[i] = vctDecyptedAsset[i];
    }

    if (protocol == 3) {
        for (int i = 0; i < 4; i++) {
            buffer[intDecryptedFilesize+i] = buffer[intEncryptedFilesize+i];
        }
    }

}





if ((gintFetchAssetFullProtocol == 2) || (gintFetchAssetFullProtocol == 3)) {

    if (gintReturnJSONAssetFlag != 0) {

        gstrAssetCharacters.append(reinterpret_cast<const char*>(buffer), intDecryptedFilesize);

    } else {

        // if (!write_partial_stream(in, (char*)buffer, (chunkdata.size() / 2) - extskip)) {
        if (!write_partial_stream(in, (char*)buffer, intDecryptedFilesize)) {
            error_level = ERR_FILEWRITE;
            return false;
        }

    }

} else if ((gintFetchAssetFullProtocol != 4) && (gintFetchAssetFullProtocol != 5)) {

// result.append(reinterpret_cast<const char*>(buffer), 5);

    if (gintReturnJSONAssetFlag != 0) {

        gstrAssetCharacters.append(reinterpret_cast<const char*>(buffer), (chunkdata.size() / 2) - extskip);

    } else {

        if (!write_partial_stream(in, (char*)buffer, (chunkdata.size() / 2) - extskip)) {
        // if (!write_partial_stream(in, (char*)buffer, intDecryptedFilesize)) {
            error_level = ERR_FILEWRITE;
            return false;
        }

    }

}





#ifdef TIMING
    end = clock ();    
    t_bfh = t_bfh + (double) (end - start) / CLOCKS_PER_SEC;
#endif

        if (debug) {
            printf("\r%d of %d chunks processed (decoding)", thischunk, chunktotal2);
        }

        ++thischunk;
    }

    // 04/05 finalize: verify the HMAC tag over the whole asset, then AES-CBC
    // decrypt once. Reassembled payload = iv(16) || ciphertext || tag(32).
    if ((gintFetchAssetFullProtocol == 4) || (gintFetchAssetFullProtocol == 5)) {

        if (payload.size() < (size_t)(AES_BLOCKSIZE + AES_BLOCKSIZE + CHMAC_SHA256::OUTPUT_SIZE)) {
            error_level = ERR_CHUNKLEN;
            if (gintReturnJSONAssetFlag == 0) { fclose(in); std::remove(filepath.c_str()); }
            return false;
        }

        const unsigned char* iv  = payload.data();
        const unsigned char* ct  = iv + AES_BLOCKSIZE;
        const size_t ctlen       = payload.size() - AES_BLOCKSIZE - CHMAC_SHA256::OUTPUT_SIZE;
        const unsigned char* tag = ct + ctlen;
        const std::string pbyte  = (gintFetchAssetFullProtocol == 5) ? "05" : "04";

        unsigned char want[CHMAC_SHA256::OUTPUT_SIZE];
        CHMAC_SHA256 mac(mac_key, 32);
        mac.Write(reinterpret_cast<const unsigned char*>(pbyte.data()), pbyte.size());
        mac.Write(reinterpret_cast<const unsigned char*>(uuid2.data()), uuid2.size());
        mac.Write(iv, AES_BLOCKSIZE);
        mac.Write(ct, ctlen);
        mac.Finalize(want);

        if (!std::equal(want, want + CHMAC_SHA256::OUTPUT_SIZE, tag)) {
            error_level = ERR_CHUNKAUTHSIG;
            if (gintReturnJSONAssetFlag == 0) { fclose(in); std::remove(filepath.c_str()); }
            return false;
        }

        std::vector<unsigned char> out(ctlen);
        int outlen = AES256CBCDecrypt(enc_key, iv, true).Decrypt(ct, (int)ctlen, out.data());
        if (outlen <= 0) {
            error_level = ERR_CHUNKFAIL;
            if (gintReturnJSONAssetFlag == 0) { fclose(in); std::remove(filepath.c_str()); }
            return false;
        }

        intDecryptedFilesize = outlen;

        if (gintReturnJSONAssetFlag != 0) {
            gstrAssetCharacters.append(reinterpret_cast<const char*>(out.data()), outlen);
        } else {
            if (!write_partial_stream(in, (char*)out.data(), outlen)) {
                error_level = ERR_FILEWRITE;
                fclose(in);
                return false;
            }
        }
    }

if (gintReturnJSONAssetFlag == 0) {

    fclose(in);

}

    LogPrint (BCLog::STORAGE, "(build_file_from_chunks)\n");

    gstrJSONFetchAssetExtension = "";

    //! protocol 05: extension carried off-cipher in g_ext05 (same placement as 03)
    if (protocol == 5) {

        gstrJSONFetchAssetExtension = g_ext05;

        if ((gintReturnJSONAssetFlag == 0) && !g_ext05.empty()) {

            std::string newfilepath = filepath + "." + g_ext05;

            if (std::rename(filepath.c_str(), newfilepath.c_str())) {
                error_level = ERR_EXTENSION;
                return false;
            }

            filepath = newfilepath;

        }

    //! if protocol 01/03, rename file with extension
    } else if (((protocol == 1) || (protocol == 3))) {

LogPrint (BCLog::STORAGE, "chunkdata.size %d buffer %d %d %d %d \n", chunkdata.size(), buffer[0], buffer[1], buffer[2], buffer[3]);

        std::string extension;
        int extoffset;
        if (protocol == 1) {
            extoffset = (chunkdata.size() / 2) - extskip;
        } else {
            extoffset = intDecryptedFilesize;
        }
        for (int extwrite = extoffset; extwrite < extoffset + OPENCODING_EXTENSION; extwrite++) {
            extension += buffer[extwrite];
        }

        LogPrint (BCLog::STORAGE, "Extension found: %s", extension.c_str());
        LogPrint (BCLog::STORAGE, "\n");

        gstrJSONFetchAssetExtension = extension;

        std::string newfilepath = filepath + "." + extension;

        if (gintReturnJSONAssetFlag == 0) {

            if (std::rename(filepath.c_str(), newfilepath.c_str())) {
                error_level = ERR_EXTENSION;
                return false;
            }

        }

        filepath = newfilepath;

    } else {
        LogPrint (BCLog::STORAGE, "No extension found.\n");
        LogPrint (BCLog::STORAGE, "\n");
    }

    if (debug) printf("\n");

#ifdef TIMING
    LogPrint (BCLog::STORAGE, "elapsed get_uuid_from_chunk %ld \n", t_gufc);
    LogPrint (BCLog::STORAGE, "\n");

    LogPrint (BCLog::STORAGE, "elapsed get_chunklen_from_chunk %ld \n", t_gclfc);
    LogPrint (BCLog::STORAGE, "\n");

    LogPrint (BCLog::STORAGE, "elapsed get_chunkhash_from_chunk %ld \n", t_gchfc);
    LogPrint (BCLog::STORAGE, "\n");

    LogPrint (BCLog::STORAGE, "elapsed get_chunkdata_from_chunk %ld \n", t_gcdfc);
    LogPrint (BCLog::STORAGE, "\n");

    LogPrint (BCLog::STORAGE, "elapsed sha256_hash_hex %ld \n", t_shh);
    LogPrint (BCLog::STORAGE, "\n");

    LogPrint (BCLog::STORAGE, "elapsed get_chunknumber_from_chunk %ld \n", t_gcnfc);
    LogPrint (BCLog::STORAGE, "\n");

    LogPrint (BCLog::STORAGE, "elapsed get_chunktotal_from_chunk %ld \n", t_gctfc);
    LogPrint (BCLog::STORAGE, "\n");

    LogPrint (BCLog::STORAGE, "elapsed binlify_from_hex %ld \n", t_bfh);
    LogPrint (BCLog::STORAGE, "\n");
#endif

    gstrAssetFullyQualifiedFilepath = filepath;

    gintFetchDone = 1;   

    return true;
}

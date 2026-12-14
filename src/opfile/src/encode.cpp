#include <iomanip>

#include <logging.h>

#include "protocol.h"
#include "util.h"

#include <key_io.h>

#include <iostream>
#include <vector>
#include <cstring>  
#include "crypto/aes.h"
#include "crypto/sha256.h"
#include "crypto/hkdf_sha256_32.h"
#include "crypto/hmac_sha256.h"
#include <random.h>



extern int gintStoreAssetEncryptFlag;

extern std::string authUserKey;

extern std::string gstrAssetExtension;

extern std::string gstrAssetFilename;

extern int gintJSONAssetStore;

extern std::string gstrJSONAssetStoreCharacters;

bool file_to_hexchunks(std::string filepath, int& protocol, int& error_level, int& total_chunks, std::vector<std::string>& data_chunks, unsigned char* key, unsigned char* enc_key, unsigned char* mac_key, const std::string& obf) {

LogPrint (BCLog::STORAGE, "encrypt from file_to_hexchunks %d \n", gintStoreAssetEncryptFlag);
LogPrint (BCLog::STORAGE, "\n");

/*
    std::string extension;
    if (extract_file_extension(filepath, extension)) {

        // we detected an extension we can store
        protocol = 1;
    }
*/



    std::string extension;
    extension = gstrAssetExtension;

    if (extension.size() > 0) {

        // we detected an extension we can store
        protocol = 1;
    }

    int filelen;

    if (gintJSONAssetStore == 0) {
        filelen = read_file_size(filepath);
    } else {
        filelen = gstrJSONAssetStoreCharacters.size();        
    }

    if (filelen < 0) {
        error_level = ERR_FILESZ;
        return false;
    }

    // an inflated filelen (with extension bytes added)
    int filelenext = filelen;
    
    filelenext += (protocol == 1 ? OPENCODING_EXTENSION : 0);

    int estchunks = calculate_chunks_from_filesize(filelenext);
    // char* buffer = (char*)malloc(filelenext);
    // char* buffer = (char*)malloc(filelenext + 1);

    // Add 16 for, at most, 16 characters of padding, plus 64 headroom for the
    // encrypted layout (IV 16 + pad 16 + HMAC tag 32).
    char* buffer = (char*)malloc(filelenext + 64 + 16 + 1);
    if (!buffer) {
        error_level = ERR_MALLOC;
        free(buffer);
        return false;
    }
    unsigned char* buffer2 = (unsigned char*)malloc(filelenext + 64 + 16 + 1);
    if (!buffer2) {
        error_level = ERR_MALLOC;
        free(buffer2);
        return false;
    }

    if (!read_file_stream(filepath, buffer, filelen)) {
        error_level = ERR_FILEREAD;
        free(buffer);
        return false;
    }



    

    // Set asset length
    int intAssetLength = filelen;

    // Report asset in decimal

/*

    LogPrint (BCLog::STORAGE, "Asset in decimal \n");
    for (int i = 0; i < intAssetLength; i++) {
        LogPrint (BCLog::STORAGE, "%d ", buffer[i]);
    }
    LogPrint (BCLog::STORAGE, "\n");
    LogPrint (BCLog::STORAGE, "\n");

*/

    // Report asset length
    LogPrint (BCLog::STORAGE, "Asset length %d \n", intAssetLength);
    LogPrint (BCLog::STORAGE, "\n");

    // Asset plaintext
    std::string strAssetPlaintext;

    // Key (aes-256 rwquires 32-byte key)
    // unsigned char chrKey[32]; 

    int intEncryptedAssetSize;

if (gintStoreAssetEncryptFlag == 1) {    

    strAssetPlaintext.reserve(intAssetLength); 

    // Snatch asset
    // for (int i = 0; i < intAssetLength; i++) {
        // strAssetPlaintext = strAssetPlaintext + buffer[i];
    // }

    std::copy(buffer, buffer + intAssetLength, std::back_inserter(strAssetPlaintext));

    LogPrint (BCLog::STORAGE, "Asset length %d \n", intAssetLength);
    LogPrint (BCLog::STORAGE, "\n");

/*


    // Report asset plaintext
    LogPrint (BCLog::STORAGE, "Asset plaintext %s \n", strAssetPlaintext);

    // Report asset plaintext position 5 in decimal
    LogPrint (BCLog::STORAGE, "Asset plaintext position 5 in decimal %d \n", strAssetPlaintext[4]);

    // Report asset plaintext size
    LogPrint (BCLog::STORAGE, "Asset plaintext size %d \n", strAssetPlaintext.size());
    LogPrint (BCLog::STORAGE, "\n");

*/

    // Vectorize asset plaintext
    std::vector<unsigned char> vctAssetPlaintext(strAssetPlaintext.begin(), strAssetPlaintext.end());

    LogPrint (BCLog::STORAGE, "Asset length %d \n", intAssetLength);
    LogPrint (BCLog::STORAGE, "\n");





    // IV (Initialization Vector) (aes block size is 16 bytes)
    // unsigned char chrIV[16];  

    // Example key (use a secure key in practice)
    // memset(chrKey, 0x01, sizeof(chrKey)); 

    // Example iv (should be random for each encryption)
    // memset(chrIV, 0x02, sizeof(chrIV));   

    // Encrypt with AES-256-CBC (random IV, PKCS#7 pad), then authenticate with
    // HMAC-SHA256 over protocol || obfuscated-uuid || iv || ciphertext
    // (encrypt-then-MAC). The on-chain encrypted region is iv || ciphertext || tag.
    const std::string pbyte = (protocol == 1) ? "05" : "04";

    unsigned char iv[AES_BLOCKSIZE];
    GetStrongRandBytes(iv);

    std::vector<unsigned char> ct(vctAssetPlaintext.size() + AES_BLOCKSIZE);
    int ctlen = AES256CBCEncrypt(enc_key, iv, true).Encrypt(vctAssetPlaintext.data(), vctAssetPlaintext.size(), ct.data());
    ct.resize(ctlen);

    unsigned char tag[CHMAC_SHA256::OUTPUT_SIZE];
    CHMAC_SHA256 mac(mac_key, 32);
    mac.Write(reinterpret_cast<const unsigned char*>(pbyte.data()), pbyte.size());
    mac.Write(reinterpret_cast<const unsigned char*>(obf.data()), obf.size());
    mac.Write(iv, AES_BLOCKSIZE);
    mac.Write(ct.data(), ct.size());
    mac.Finalize(tag);

    // Encrypted asset = iv || ciphertext || tag
    std::vector<unsigned char> vctEncryptedAsset;
    vctEncryptedAsset.reserve(AES_BLOCKSIZE + ct.size() + sizeof(tag));
    vctEncryptedAsset.insert(vctEncryptedAsset.end(), iv, iv + AES_BLOCKSIZE);
    vctEncryptedAsset.insert(vctEncryptedAsset.end(), ct.begin(), ct.end());
    vctEncryptedAsset.insert(vctEncryptedAsset.end(), tag, tag + sizeof(tag));

    intEncryptedAssetSize = vctEncryptedAsset.size();





/*

// Report encrypted asset in decimal
LogPrint (BCLog::STORAGE, "Encrypted asset in decimal \n");
for (int i = 0; i < vctEncryptedAsset.size(); i++) {
    LogPrint (BCLog::STORAGE, "%d ", vctEncryptedAsset[i]);
}
LogPrint (BCLog::STORAGE, "\n");
LogPrint (BCLog::STORAGE, "\n");

*/

// Encrypted asset size
filelenext = vctEncryptedAsset.size();

// Report encrypted asset size
LogPrint (BCLog::STORAGE, "Encrypted asset size %d \n", vctEncryptedAsset.size());
LogPrint (BCLog::STORAGE, "\n");

// Extensiom
filelenext += (protocol == 1 ? OPENCODING_EXTENSION : 0);





// encrypted asset
// unsigned char* buffer2 = (unsigned char*)malloc(filelenext2 + 1);

// Snatch encrypted asset
for (int i = 0; i < vctEncryptedAsset.size(); i++) {
    buffer2[i] = vctEncryptedAsset[i];
}

LogPrint (BCLog::STORAGE, "Encrypted asset size %d \n", vctEncryptedAsset.size());
LogPrint (BCLog::STORAGE, "\n");

/*

// Report snatched encrypted asset in decimal
LogPrint (BCLog::STORAGE, "Snatched encrypted asset in decimal \n");
for (int i = 0; i < vctEncryptedAsset.size(); i++) {
    LogPrint (BCLog::STORAGE, "%d ", buffer2[i]);
}
LogPrint (BCLog::STORAGE, "\n");
LogPrint (BCLog::STORAGE, "\n");

*/





// Extension
if (protocol == 1) {
    for (int i = 0; i < 4; i++) {
        buffer2[vctEncryptedAsset.size() + i] = extension[i];
    }
    // sprintf(buffer2+vctEncryptedAsset.size(), "%s", extension.c_str());
}

/*

// Report snatched encrypted asset
LogPrint (BCLog::STORAGE, "Snatched encrypted asset \n");
for (int i = 0; i < filelenext; i++) {
    LogPrint (BCLog::STORAGE, "%02x", buffer2[i]);
}
LogPrint (BCLog::STORAGE, "\n");
LogPrint (BCLog::STORAGE, "\n");

*/

// Report snatched extension in decimal
if (protocol == 1) {
    LogPrint (BCLog::STORAGE, "Snatched extension in decimal \n");
    for (int i = 0; i < 4; i++) {
        LogPrint (BCLog::STORAGE, "%d ", buffer2[vctEncryptedAsset.size()+i]);
    }
    LogPrint (BCLog::STORAGE, "\n");
    LogPrint (BCLog::STORAGE, "\n");
}





/*

    // Report encrypted asset
    LogPrint (BCLog::STORAGE, "Encrypted asset \n");
    for (unsigned char c : vctEncryptedAsset) {
        LogPrint (BCLog::STORAGE, "%02x", c);
    }
    LogPrint (BCLog::STORAGE, "\n");
    LogPrint (BCLog::STORAGE, "\n");

*/

    // (The ECB encrypt/decrypt self-check that lived here is removed: under
    // AES-CBC the round-trip is covered by the HMAC tag verified on decode.)

/*

    // Report decrypted asset
    LogPrint (BCLog::STORAGE, "Decrypted asset in decumal \n");
    for (size_t i = 0; i < vctDecyptedAsset.size(); ++i) {
        LogPrint (BCLog::STORAGE, "%d ",vctDecyptedAsset[i]);
    }
    LogPrint (BCLog::STORAGE, "\n");
    LogPrint (BCLog::STORAGE, "Decrypted asset length %d \n", vctDecyptedAsset.size());
    LogPrint (BCLog::STORAGE, "Decrypted asset position 5 in decimal %d \n", vctDecyptedAsset[4]);
    LogPrint (BCLog::STORAGE, "\n");

*/

}





if (gintStoreAssetEncryptFlag == 0) {

    // protocol 01 appends 4 byte extension to filestream
    if (protocol == 1) {

        sprintf(buffer+filelen, "%s", extension.c_str());

    }

}





/*

// Report asset in decimal
LogPrint (BCLog::STORAGE, "Asset in decimal \n");
if (gintStoreAssetEncryptFlag == 0) {
    for (int i = 0; i < filelen; i++) {
        LogPrint (BCLog::STORAGE, "%d ", buffer[i]);
    }
} else {
    for (int i = 0; i <  intEncryptedAssetSize; i++) {
        LogPrint (BCLog::STORAGE, "%d ", buffer2[i]);
    }
}
LogPrint (BCLog::STORAGE, "\n");
LogPrint (BCLog::STORAGE, "\n");

*/

// Report extension in decimal
if (protocol == 1) {
    LogPrint (BCLog::STORAGE, "Extension in decimal \n");
    for (int i = 0; i < 4; i++) {
        if (gintStoreAssetEncryptFlag == 0) {
            LogPrint (BCLog::STORAGE, "%d ", buffer[filelen+i]);
        } else {
            LogPrint (BCLog::STORAGE, "%d ", buffer2[intEncryptedAssetSize+i]);
        }
    }
    LogPrint (BCLog::STORAGE, "\n");
    LogPrint (BCLog::STORAGE, "\n");
}





    int chunk = 0;
    // while (chunk * OPENCODING_CHUNKMAX < filelenext) {
    while (chunk * OPENCODING_CHUNKMAX < filelenext) {

        std::stringstream chunk_split;
        for (unsigned int i = (chunk * OPENCODING_CHUNKMAX); i < ((chunk + 1) * OPENCODING_CHUNKMAX); i++) {

            // if (i >= filelenext) {
            if (i >= filelenext) {
                    break;
            }

            unsigned char byte;
            // unsigned char byte = *(buffer + i);
            if (gintStoreAssetEncryptFlag == 0) {
                byte = *(buffer + i);
            } else {
                byte = *(buffer2 + i);
            }
            chunk_split << std::hex << std::setfill('0') << std::setw(2) << std::nouppercase << (int)byte;
        }

        data_chunks.push_back(chunk_split.str());
        chunk_split.clear();
        chunk++;

        if (debug) {
            printf("\r%d of %d chunks processed (parsing)", chunk, estchunks);
        }
    }

    total_chunks = chunk;
    free(buffer);
    free(buffer2);

    if (debug) printf("\n");

    return true;
}

//bool build_chunks_auth_header(std::string header, std::vector<std::string>& encoded_chunks) {
bool build_chunks_auth_header(std::string header, std::vector<std::string>& encoded_chunks, int& error_level) {

    // we use chunknum 0 to store the authdata, signified by chunklen 0
    std::string authheader = header;
    authheader += "0000";

    char checkhash[OPENCODING_CHECKSUM*8];
    memset(checkhash, 0, sizeof(checkhash));
    sha256_hash_hex(authheader.c_str(), checkhash, authheader.size());
    checkhash[OPENCODING_CHECKSUM*4] = 0;

    CKey key = DecodeSecret(authUserKey);
    if (!key.IsValid()) {
        error_level = ERR_NOAUTHENTICATION;
        return false;
    }

    std::vector<unsigned char> signature;
    uint256 authhash = uint256S(std::string(checkhash));
    if (!key.SignCompact(authhash, signature)) {
        //error_level = ERR_BADSIG;
        return false;
    }

    authheader += HexStr(signature);

    LogPrint (BCLog::STORAGE, "HEADER CHUNK\n");
    LogPrint (BCLog::STORAGE, "magic protocol uuid chunk_length magic-protocol-uuid-chunk_length-hashed-signed\n");
    LogPrint (BCLog::STORAGE, "%s %s %s %s %s\n",
      authheader.substr( 0, OPENCODING_MAGICLEN*2),
      authheader.substr( OPENCODING_MAGICLEN*2, OPENCODING_VERSIONLEN*2),
      authheader.substr(OPENCODING_MAGICLEN*2+OPENCODING_VERSIONLEN*2, OPENCODING_UUID*2),
      authheader.substr(OPENCODING_MAGICLEN*2+OPENCODING_VERSIONLEN*2+OPENCODING_UUID*2, OPENCODING_CHUNKLEN*2),
      authheader.substr(OPENCODING_MAGICLEN*2+OPENCODING_VERSIONLEN*2+OPENCODING_UUID*2+OPENCODING_CHUNKLEN*2, header.length()-OPENCODING_MAGICLEN*2+OPENCODING_VERSIONLEN*2+OPENCODING_UUID*2+OPENCODING_CHUNKLEN*2));

    encoded_chunks.push_back(authheader);

    return true;
}

bool build_chunks_with_headers(std::pair<std::string, std::string>& putinfo, int& error_level, int& total_chunks, std::vector<std::string>& encoded_chunks) {

    int protocol;
    bool validcustom;
    std::vector<std::string> data_chunks;
    std::string authheader, header, header2, encoded_chunk, filepath, customuuid;

    // filepath = putinfo.first;
    filepath = gstrAssetFilename;
    customuuid = putinfo.second;

    validcustom = customuuid.size() == OPENCODING_UUID*2;



    std::string uuid = validcustom ? customuuid : generate_uuid(OPENCODING_UUID);

    LogPrint (BCLog::STORAGE, "uuid %s \n", uuid);
    LogPrint (BCLog::STORAGE, "\n");

    // Legacy key kept only for the 00-03 code path; never derived from the
    // obfuscated (on-chain) UUID for new assets.
    unsigned char key[32] = {0};

    // 04/05 keys: HKDF-SHA256 from the UNOBFUSCATED (off-chain, tenant-held)
    // UUID. putinfo.first carries it; putinfo.second (= uuid) is the obfuscated
    // UUID that scans the chain and fills the chunk header.
    unsigned char enc_key[32] = {0}, mac_key[32] = {0};
    if (gintStoreAssetEncryptFlag == 1) {
        const std::string& unobf = putinfo.first;
        unsigned char idb[32];
        for (size_t i = 0; i < 32; i++) {
            unsigned int byteValue;
            std::stringstream(unobf.substr(i * 2, 2)) >> std::hex >> byteValue;
            idb[i] = static_cast<unsigned char>(byteValue);
        }
        CHKDF_HMAC_SHA256_L32 hkdf(idb, 32, "lynx-storage-v4");
        hkdf.Expand32("enc", enc_key);
        hkdf.Expand32("mac", mac_key);
    }



    //! start off using protocol 00, unless we detect an extension
    protocol = 0;

LogPrint (BCLog::STORAGE, "json 5.1 \n");

    if (!file_to_hexchunks(filepath, protocol, error_level, total_chunks, data_chunks, key, enc_key, mac_key, uuid)) {

        // pass error_level through
        return false;
    }

LogPrint (BCLog::STORAGE, "json 5.2 \n");

    std::string strProtocol = "00";
    if ((protocol == 1) && (gintStoreAssetEncryptFlag == 0)) {
        strProtocol = "01";
    }
    if ((protocol == 0) && (gintStoreAssetEncryptFlag == 1)) {
        strProtocol = "04";   // encrypted, no extension (supersedes 02)
    }
    if ((protocol == 1) && (gintStoreAssetEncryptFlag == 1)) {
        strProtocol = "05";   // encrypted, with extension (supersedes 03)
    }

    header = OPENCODING_MAGIC;
    // header += protocol == 1 ? OPENCODING_VERSION[1] : OPENCODING_VERSION[0];
    header += strProtocol;
    // header += validcustom ? customuuid : generate_uuid(OPENCODING_UUID);
    header += uuid;

    //if (!build_chunks_auth_header(header, encoded_chunks)) {
    if (!build_chunks_auth_header(header, encoded_chunks, error_level)) {
	    
        return false;
    }

    int chunknum = 1;
    for (auto& data_chunk : data_chunks) {

        int chunklen = data_chunk.size() / 2;
        header2 = get_len_as_hex(chunklen, OPENCODING_CHUNKLEN);

        char checkhash[OPENCODING_CHECKSUM*4];
        memset(checkhash, 0, sizeof(checkhash));
        sha256_hash_hex(data_chunk.c_str(), checkhash, data_chunk.size());

        checkhash[OPENCODING_CHECKSUM*2] = 0;

        header2 += std::string(checkhash);

        header2 += get_len_as_hex(chunknum, OPENCODING_CHUNKNUM);

        header2 += get_len_as_hex(total_chunks, OPENCODING_CHUNKTOTAL);

        LogPrint (BCLog::STORAGE, "\n");
        LogPrint (BCLog::STORAGE, "DATA CHUNK %d\n", chunknum);
        LogPrint (BCLog::STORAGE, "magic protocol uuid\n");
        LogPrint (BCLog::STORAGE, "%s %s %s\n",
          header.substr( 0, OPENCODING_MAGICLEN*2),
          header.substr( OPENCODING_MAGICLEN*2, OPENCODING_VERSIONLEN*2),
          header.substr( OPENCODING_MAGICLEN*2+OPENCODING_VERSIONLEN*2, OPENCODING_UUID*2));

        LogPrint (BCLog::STORAGE, "\n");
        LogPrint (BCLog::STORAGE, "length data_hash chunk_number total_chunks\n");
        LogPrint (BCLog::STORAGE, "%s %s %s %s\n",
          header2.substr( 0, OPENCODING_CHUNKLEN*2),
          header2.substr( OPENCODING_CHUNKLEN*2, OPENCODING_CHECKSUM*2),
          header2.substr( OPENCODING_CHUNKLEN*2+OPENCODING_CHECKSUM*2, OPENCODING_CHUNKNUM*2),
          header2.substr( OPENCODING_CHUNKLEN*2+OPENCODING_CHECKSUM*2+OPENCODING_CHUNKNUM*2, OPENCODING_CHUNKTOTAL*2));

        LogPrint (BCLog::STORAGE, "\n");
        LogPrint (BCLog::STORAGE, "data\n");

/*

        LogPrint (BCLog::STORAGE, "%s\n", data_chunk);

*/

        encoded_chunk = header + header2 + data_chunk;
        encoded_chunks.push_back(encoded_chunk);

        if (debug) {
            printf("\r%d of %d chunks processed (encoding)", chunknum, total_chunks);
        }

        ++chunknum;
    }

    if (debug) printf("\n");

    return true;
}


// WinDCP build of asdcplib: AES-128-CBC and HMAC-SHA1 on top of Windows CNG (BCrypt), in place of the
// OpenSSL-based AS_DCP_AES.cpp. Same behaviour: CBC without padding, the IV chains from call to call,
// HMAC-SHA1 with a 16 byte key.
#include "AS_DCP.h"

#include <windows.h>
#include <bcrypt.h>

#include <cstring>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace ASDCP {

namespace {

struct AesState {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    byte_t iv[16] = {};
    ~AesState() {
        if (key) BCryptDestroyKey(key);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
    bool Init(const byte_t* k) {
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) != 0) return false;
        if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC, sizeof(BCRYPT_CHAIN_MODE_CBC), 0) != 0) return false;
        return BCryptGenerateSymmetricKey(alg, &key, nullptr, 0, (PUCHAR)k, 16, 0) == 0;
    }
};

} // namespace

class AESEncContext::h__AESContext : public AesState {};
class AESDecContext::h__AESContext : public AesState {};

class HMACContext::h__HMACContext {
public:
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    byte_t key[16] = {};
    byte_t final_[20] = {};
    bool finalized = false;
    ~h__HMACContext() {
        if (hash) BCryptDestroyHash(hash);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
    bool Start() {
        if (hash) { BCryptDestroyHash(hash); hash = nullptr; }
        finalized = false;
        return BCryptCreateHash(alg, &hash, nullptr, 0, key, 16, 0) == 0;
    }
};

AESEncContext::AESEncContext() {}
AESEncContext::~AESEncContext() {}

Result_t AESEncContext::InitKey(const byte_t* key) {
    if (!key) return RESULT_PTR;
    m_Context = new h__AESContext;
    if (!m_Context->Init(key)) { m_Context.set(nullptr); return RESULT_FAIL; }
    return RESULT_OK;
}

Result_t AESEncContext::SetIVec(const byte_t* i_vec) {
    if (!i_vec) return RESULT_PTR;
    if (!m_Context) return RESULT_INIT;
    std::memcpy(m_Context->iv, i_vec, 16);
    return RESULT_OK;
}

Result_t AESEncContext::GetIVec(byte_t* i_vec) const {
    if (!i_vec) return RESULT_PTR;
    if (!m_Context) return RESULT_INIT;
    std::memcpy(i_vec, m_Context->iv, 16);
    return RESULT_OK;
}

Result_t AESEncContext::EncryptBlock(const byte_t* pt_buf, byte_t* ct_buf, ui32_t block_size) {
    if (!pt_buf || !ct_buf) return RESULT_PTR;
    if (!m_Context) return RESULT_INIT;
    if (block_size % 16 != 0) return RESULT_FAIL;
    ULONG out = 0;
    // BCrypt updates the IV buffer with the last ciphertext block, which chains the next call.
    if (BCryptEncrypt(m_Context->key, (PUCHAR)pt_buf, block_size, nullptr, m_Context->iv, 16, ct_buf, block_size, &out, 0) != 0)
        return RESULT_FAIL;
    return RESULT_OK;
}

AESDecContext::AESDecContext() {}
AESDecContext::~AESDecContext() {}

Result_t AESDecContext::InitKey(const byte_t* key) {
    if (!key) return RESULT_PTR;
    m_Context = new h__AESContext;
    if (!m_Context->Init(key)) { m_Context.set(nullptr); return RESULT_FAIL; }
    return RESULT_OK;
}

Result_t AESDecContext::SetIVec(const byte_t* i_vec) {
    if (!i_vec) return RESULT_PTR;
    if (!m_Context) return RESULT_INIT;
    std::memcpy(m_Context->iv, i_vec, 16);
    return RESULT_OK;
}

Result_t AESDecContext::DecryptBlock(const byte_t* ct_buf, byte_t* pt_buf, ui32_t block_size) {
    if (!ct_buf || !pt_buf) return RESULT_PTR;
    if (!m_Context) return RESULT_INIT;
    if (block_size % 16 != 0) return RESULT_FAIL;
    ULONG out = 0;
    if (BCryptDecrypt(m_Context->key, (PUCHAR)ct_buf, block_size, nullptr, m_Context->iv, 16, pt_buf, block_size, &out, 0) != 0)
        return RESULT_FAIL;
    return RESULT_OK;
}

HMACContext::HMACContext() {}
HMACContext::~HMACContext() {}

Result_t HMACContext::InitKey(const byte_t* key, LabelSet_t) {
    if (!key) return RESULT_PTR;
    m_Context = new h__HMACContext;
    std::memcpy(m_Context->key, key, 16);
    if (BCryptOpenAlgorithmProvider(&m_Context->alg, BCRYPT_SHA1_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0 ||
        !m_Context->Start()) {
        m_Context.set(nullptr);
        return RESULT_FAIL;
    }
    return RESULT_OK;
}

void HMACContext::Reset() {
    if (m_Context) m_Context->Start();
}

Result_t HMACContext::Update(const byte_t* buf, ui32_t buf_len) {
    if (!buf) return RESULT_PTR;
    if (!m_Context || m_Context->finalized) return RESULT_INIT;
    return BCryptHashData(m_Context->hash, (PUCHAR)buf, buf_len, 0) == 0 ? RESULT_OK : RESULT_FAIL;
}

Result_t HMACContext::Finalize() {
    if (!m_Context || m_Context->finalized) return RESULT_INIT;
    if (BCryptFinishHash(m_Context->hash, m_Context->final_, 20, 0) != 0) return RESULT_FAIL;
    m_Context->finalized = true;
    return RESULT_OK;
}

Result_t HMACContext::GetHMACValue(byte_t* buf) const {
    if (!buf) return RESULT_PTR;
    if (!m_Context || !m_Context->finalized) return RESULT_INIT;
    std::memcpy(buf, m_Context->final_, 20);
    return RESULT_OK;
}

Result_t HMACContext::TestHMACValue(const byte_t* buf) const {
    if (!buf) return RESULT_PTR;
    if (!m_Context || !m_Context->finalized) return RESULT_INIT;
    return std::memcmp(buf, m_Context->final_, 20) == 0 ? RESULT_OK : RESULT_HMACFAIL;
}

} // namespace ASDCP

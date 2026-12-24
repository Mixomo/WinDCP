// WinDCP build of asdcplib: encryption (AES/HMAC) is not compiled in. WinDCP writes unencrypted
// DCPs; these classes exist only so the MXF code links, and every operation reports failure.
#include "AS_DCP.h"

namespace ASDCP {

class AESEncContext::h__AESContext {};
class AESDecContext::h__AESContext {};
class HMACContext::h__HMACContext {};

AESEncContext::AESEncContext() {}
AESEncContext::~AESEncContext() {}
Result_t AESEncContext::InitKey(const byte_t*) { return RESULT_FAIL; }
Result_t AESEncContext::SetIVec(const byte_t*) { return RESULT_FAIL; }
Result_t AESEncContext::GetIVec(byte_t*) const { return RESULT_FAIL; }
Result_t AESEncContext::EncryptBlock(const byte_t*, byte_t*, ui32_t) { return RESULT_FAIL; }

AESDecContext::AESDecContext() {}
AESDecContext::~AESDecContext() {}
Result_t AESDecContext::InitKey(const byte_t*) { return RESULT_FAIL; }
Result_t AESDecContext::SetIVec(const byte_t*) { return RESULT_FAIL; }
Result_t AESDecContext::DecryptBlock(const byte_t*, byte_t*, ui32_t) { return RESULT_FAIL; }

HMACContext::HMACContext() {}
HMACContext::~HMACContext() {}
Result_t HMACContext::InitKey(const byte_t*, LabelSet_t) { return RESULT_FAIL; }
void HMACContext::Reset() {}
Result_t HMACContext::Update(const byte_t*, ui32_t) { return RESULT_FAIL; }
Result_t HMACContext::Finalize() { return RESULT_FAIL; }
Result_t HMACContext::GetHMACValue(byte_t*) const { return RESULT_FAIL; }
Result_t HMACContext::TestHMACValue(const byte_t*) const { return RESULT_FAIL; }

} // namespace ASDCP

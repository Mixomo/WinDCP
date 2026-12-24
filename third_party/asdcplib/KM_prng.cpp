// WinDCP build of asdcplib: this file replaces the OpenSSL-based Fortuna generator of the original
// with the Windows system RNG (BCryptGenRandom). WinDCP writes unencrypted DCPs, so the
// key-derivation helper is only a random fill here.
#include <KM_prng.h>
#include <KM_log.h>
#include <string.h>
#include <windows.h>
#include <bcrypt.h>

using namespace Kumu;

Kumu::FortunaRNG::FortunaRNG() {}
Kumu::FortunaRNG::~FortunaRNG() {}

const byte_t*
Kumu::FortunaRNG::FillRandom(byte_t* buf, ui32_t len)
{
  if ( buf == 0 || len == 0 ) return buf;
  if ( BCryptGenRandom(0, buf, len, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 )
    memset(buf, 0, len);
  return buf;
}

const byte_t*
Kumu::FortunaRNG::FillRandom(ByteString& Buffer)
{
  FillRandom(Buffer.Data(), Buffer.Capacity());
  return Buffer.RoData();
}

void
Kumu::Gen_FIPS_186_Value(const byte_t* key, ui32_t key_size, byte_t* out_buf, ui32_t out_buf_len)
{
  // Random bytes; the key input is mixed in with XOR so repeated calls with one key still differ.
  if ( out_buf == 0 || out_buf_len == 0 ) return;
  BCryptGenRandom(0, out_buf, out_buf_len, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
  for ( ui32_t i = 0; key && i < key_size && i < out_buf_len; ++i )
    out_buf[i] ^= key[i];
}

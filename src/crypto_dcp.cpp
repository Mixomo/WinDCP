#include "i18n.h"
#include "crypto_dcp.h"

#include "util.h"

#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <wincrypt.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>

#pragma comment(lib, "bcrypt.lib")

// ===================================================================================================
// Hashes, base64, random
// ===================================================================================================
namespace {

Bytes Hash(const wchar_t* alg, const Bytes& data) {
    Bytes out;
    BCRYPT_ALG_HANDLE h = nullptr;
    if (BCryptOpenAlgorithmProvider(&h, alg, nullptr, 0) != 0) return out;
    DWORD len = 0, got = 0;
    BCryptGetProperty(h, BCRYPT_HASH_LENGTH, (PUCHAR)&len, sizeof(len), &got, 0);
    out.resize(len);
    if (BCryptHash(h, nullptr, 0, (PUCHAR)data.data(), (ULONG)data.size(), out.data(), len) != 0) out.clear();
    BCryptCloseAlgorithmProvider(h, 0);
    return out;
}

Bytes Utf8(const std::string& s) { return Bytes(s.begin(), s.end()); }

std::string XmlText(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '\r': o += "&#xD;"; break;
        default: o += c;
        }
    }
    return o;
}

} // namespace

Bytes Sha1(const Bytes& d) { return Hash(BCRYPT_SHA1_ALGORITHM, d); }
Bytes Sha256(const Bytes& d) { return Hash(BCRYPT_SHA256_ALGORITHM, d); }

std::string Base64(const Bytes& d) {
    if (d.empty()) return {};
    DWORD n = 0;
    CryptBinaryToStringA(d.data(), (DWORD)d.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &n);
    std::string s(n, '\0');
    CryptBinaryToStringA(d.data(), (DWORD)d.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, &s[0], &n);
    s.resize(std::strlen(s.c_str()));
    return s;
}

Bytes FromBase64(const std::string& t) {
    DWORD n = 0;
    if (!CryptStringToBinaryA(t.c_str(), (DWORD)t.size(), CRYPT_STRING_BASE64_ANY, nullptr, &n, nullptr, nullptr)) return {};
    Bytes b(n);
    if (!CryptStringToBinaryA(t.c_str(), (DWORD)t.size(), CRYPT_STRING_BASE64_ANY, b.data(), &n, nullptr, nullptr)) return {};
    b.resize(n);
    return b;
}

std::string HexString(const Bytes& d) {
    static const char* x = "0123456789abcdef";
    std::string s;
    for (uint8_t b : d) { s += x[b >> 4]; s += x[b & 15]; }
    return s;
}

bool FromHex(const std::string& h, Bytes& out) {
    if (h.size() % 2) return false;
    out.clear();
    for (size_t i = 0; i < h.size(); i += 2) {
        unsigned v = 0;
        if (std::sscanf(h.substr(i, 2).c_str(), "%2x", &v) != 1) return false;
        out.push_back((uint8_t)v);
    }
    return true;
}

Bytes RandomBytes(size_t n) {
    Bytes b(n);
    BCryptGenRandom(nullptr, b.data(), (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return b;
}

// ===================================================================================================
// DER
// ===================================================================================================
namespace {

Bytes Tlv(uint8_t tag, const Bytes& c) {
    Bytes o{tag};
    if (c.size() < 128) o.push_back((uint8_t)c.size());
    else {
        Bytes len;
        for (size_t n = c.size(); n; n >>= 8) len.insert(len.begin(), (uint8_t)(n & 255));
        o.push_back((uint8_t)(0x80 | len.size()));
        o.insert(o.end(), len.begin(), len.end());
    }
    o.insert(o.end(), c.begin(), c.end());
    return o;
}

Bytes Cat(std::initializer_list<Bytes> parts) {
    Bytes o;
    for (const Bytes& p : parts) o.insert(o.end(), p.begin(), p.end());
    return o;
}

Bytes Seq(std::initializer_list<Bytes> p) { return Tlv(0x30, Cat(p)); }
Bytes SeqV(const std::vector<Bytes>& p) { Bytes c; for (auto& x : p) c.insert(c.end(), x.begin(), x.end()); return Tlv(0x30, c); }
Bytes SetOf(const Bytes& c) { return Tlv(0x31, c); }
Bytes Null() { return Bytes{0x05, 0x00}; }
Bytes OctetString(const Bytes& c) { return Tlv(0x04, c); }
Bytes Boolean(bool v) { return Bytes{0x01, 0x01, (uint8_t)(v ? 0xFF : 0x00)}; }

Bytes StripZeros(Bytes v) {
    size_t z = 0;
    while (z + 1 < v.size() && v[z] == 0) ++z;
    v.erase(v.begin(), v.begin() + (std::ptrdiff_t)z);
    return v;
}

Bytes IntegerBE(Bytes v) {   // unsigned big-endian
    v = StripZeros(v);
    if (v.empty()) v.push_back(0);
    if (v[0] & 0x80) v.insert(v.begin(), 0);
    return Tlv(0x02, v);
}

Bytes IntegerU(uint64_t x) {
    Bytes b;
    do { b.insert(b.begin(), (uint8_t)(x & 255)); x >>= 8; } while (x);
    return IntegerBE(b);
}

Bytes BitString(const Bytes& c, int unused = 0) {
    Bytes b{(uint8_t)unused};
    b.insert(b.end(), c.begin(), c.end());
    return Tlv(0x03, b);
}

Bytes Oid(const std::string& dotted) {
    std::vector<uint64_t> a;
    std::stringstream ss(dotted);
    std::string t;
    while (std::getline(ss, t, '.')) a.push_back(std::stoull(t));
    Bytes o{(uint8_t)(a[0] * 40 + a[1])};
    for (size_t i = 2; i < a.size(); ++i) {
        Bytes e;
        uint64_t v = a[i];
        e.push_back((uint8_t)(v & 0x7F));
        for (v >>= 7; v; v >>= 7) e.insert(e.begin(), (uint8_t)(0x80 | (v & 0x7F)));
        o.insert(o.end(), e.begin(), e.end());
    }
    return Tlv(0x06, o);
}

Bytes Str(const std::string& s) {
    bool printable = true;
    for (unsigned char c : s)
        if (!(isalnum(c) || (c && std::strchr(" '()+,-./:=?", c)))) printable = false;
    return Tlv(printable ? 0x13 : 0x0C, Utf8(s));
}

Bytes Time(time_t t) {
    std::tm tm{};
    gmtime_s(&tm, &t);
    char b[32];
    if (tm.tm_year + 1900 < 2050) { std::strftime(b, sizeof(b), "%y%m%d%H%M%SZ", &tm); return Tlv(0x17, Utf8(b)); }
    std::strftime(b, sizeof(b), "%Y%m%d%H%M%SZ", &tm);
    return Tlv(0x18, Utf8(b));
}

struct Reader {
    const uint8_t* p;
    const uint8_t* end;
};
struct Node {
    uint8_t tag = 0;
    const uint8_t* val = nullptr;
    size_t len = 0;
    const uint8_t* start = nullptr;
    size_t total = 0;
};

bool Next(Reader& r, Node& n) {
    if (r.end - r.p < 2) return false;
    n.start = r.p;
    n.tag = *r.p++;
    size_t len = *r.p++;
    if (len & 0x80) {
        const size_t k = len & 0x7F;
        if (k == 0 || k > 4 || (size_t)(r.end - r.p) < k) return false;
        len = 0;
        for (size_t i = 0; i < k; ++i) len = (len << 8) | *r.p++;
    }
    if ((size_t)(r.end - r.p) < len) return false;
    n.val = r.p;
    n.len = len;
    r.p += len;
    n.total = (size_t)(r.p - n.start);
    return true;
}
Reader Inner(const Node& n) { return Reader{n.val, n.val + n.len}; }
Bytes Val(const Node& n) { return Bytes(n.val, n.val + n.len); }

std::string OidToString(const Bytes& v) {
    if (v.empty()) return {};
    std::string s = std::to_string(v[0] / 40) + "." + std::to_string(v[0] % 40);
    uint64_t x = 0;
    for (size_t i = 1; i < v.size(); ++i) {
        x = (x << 7) | (v[i] & 0x7F);
        if (!(v[i] & 0x80)) { s += "." + std::to_string(x); x = 0; }
    }
    return s;
}

std::string DecimalOf(Bytes be) {
    be = StripZeros(be);
    std::string d;
    while (!be.empty() && !(be.size() == 1 && be[0] == 0)) {
        unsigned rem = 0;
        Bytes q;
        for (uint8_t b : be) {
            const unsigned cur = rem * 256 + b;
            q.push_back((uint8_t)(cur / 10));
            rem = cur % 10;
        }
        d.insert(d.begin(), (char)('0' + rem));
        be = StripZeros(q);
    }
    return d.empty() ? "0" : d;
}

// ---- Distinguished names ----
struct NameAttr { std::string oid, value; };

const char* ShortName(const std::string& oid) {
    if (oid == "2.5.4.3") return "CN";
    if (oid == "2.5.4.10") return "O";
    if (oid == "2.5.4.11") return "OU";
    if (oid == "2.5.4.6") return "C";
    if (oid == "2.5.4.7") return "L";
    if (oid == "2.5.4.8") return "ST";
    if (oid == "2.5.4.46") return "dnQualifier";
    if (oid == "2.5.4.5") return "serialNumber";
    if (oid == "1.2.840.113549.1.9.1") return "emailAddress";
    return nullptr;
}

std::string Rfc2253Escape(const std::string& v) {
    std::string o;
    for (size_t i = 0; i < v.size(); ++i) {
        const char c = v[i];
        if (std::strchr(",+\"\\<>;", c) || (i == 0 && (c == '#' || c == ' ')) || (i + 1 == v.size() && c == ' ')) o += '\\';
        o += c;
    }
    return o;
}

// Most specific attribute first, as in an RFC 2253 string.
std::string NameString(const std::vector<NameAttr>& attrs) {
    std::string s;
    for (size_t i = attrs.size(); i-- > 0;) {
        const char* sn = ShortName(attrs[i].oid);
        if (!s.empty()) s += ",";
        s += (sn ? std::string(sn) : attrs[i].oid) + "=" + Rfc2253Escape(attrs[i].value);
    }
    return s;
}

Bytes NameDer(const std::vector<NameAttr>& attrs) {
    std::vector<Bytes> rdns;
    for (const NameAttr& a : attrs) rdns.push_back(SetOf(Seq({Oid(a.oid), Str(a.value)})));
    return SeqV(rdns);
}

bool ParseName(const Node& name, std::vector<NameAttr>& out) {
    Reader r = Inner(name);
    Node rdn;
    while (Next(r, rdn)) {
        Reader rr = Inner(rdn);
        Node atv;
        while (Next(rr, atv)) {
            Reader ar = Inner(atv);
            Node oid, val;
            if (!Next(ar, oid) || !Next(ar, val)) return false;
            std::string v;
            if (val.tag == 0x1E) {   // BMPString
                std::wstring w;
                for (size_t i = 0; i + 1 < val.len; i += 2) w += (wchar_t)((val.val[i] << 8) | val.val[i + 1]);
                v = WideToUtf8(w);
            } else {
                v.assign((const char*)val.val, val.len);
            }
            out.push_back({OidToString(Val(oid)), v});
        }
    }
    return !out.empty();
}

} // namespace

// ===================================================================================================
// Certificates
// ===================================================================================================
bool ParseCertificate(const Bytes& der, CertInfo& c, std::string& err) {
    Reader top{der.data(), der.data() + der.size()};
    Node cert, tbs;
    if (!Next(top, cert) || cert.tag != 0x30) { err = tr("no es un certificado DER", "not a DER certificate"); return false; }
    Reader cr = Inner(cert);
    if (!Next(cr, tbs) || tbs.tag != 0x30) { err = tr("certificado defectuoso", "bad certificate"); return false; }
    Reader t = Inner(tbs);
    Node n;
    if (!Next(t, n)) { err = tr("certificado defectuoso", "bad certificate"); return false; }
    if (n.tag == 0xA0 && !Next(t, n)) { err = tr("certificado defectuoso", "bad certificate"); return false; }   // skip the version
    c.serial = StripZeros(Val(n));
    c.serialDecimal = DecimalOf(c.serial);
    Node sigAlg, issuer, validity, subject, spki;
    if (!Next(t, sigAlg) || !Next(t, issuer) || !Next(t, validity) || !Next(t, subject) || !Next(t, spki)) { err = tr("certificado defectuoso", "bad certificate"); return false; }
    std::vector<NameAttr> is, su;
    if (!ParseName(issuer, is) || !ParseName(subject, su)) { err = tr("no se pueden leer los nombres del certificado", "cannot read the certificate names"); return false; }
    c.issuer = NameString(is);
    {
        // Validity: two UTCTime (YYMMDDHHMMSSZ, 1950-2049) or GeneralizedTime (YYYYMMDDHHMMSSZ) values.
        Reader vr = Inner(validity);
        for (std::string* out : {&c.validFrom, &c.validTo}) {
            Node tv;
            if (!Next(vr, tv)) break;
            std::string s((const char*)tv.val, tv.len);
            if (tv.tag == 0x17 && s.size() >= 2) s = (s.compare(0, 2, "50") < 0 ? "20" : "19") + s;
            if (s.size() >= 14) *out = s.substr(0, 4) + "-" + s.substr(4, 2) + "-" + s.substr(6, 2) + "T" + s.substr(8, 2) + ":" + s.substr(10, 2) + ":" + s.substr(12, 2);
        }
    }
    c.subject = NameString(su);
    for (const NameAttr& a : su) if (a.oid == "2.5.4.3") c.subjectCommonName = a.value;
    Reader sp = Inner(spki);
    Node alg, bits;
    if (!Next(sp, alg) || !Next(sp, bits) || bits.tag != 0x03 || bits.len < 2) { err = tr("clave pública defectuosa", "bad public key"); return false; }
    Reader ar = Inner(alg);
    Node oid;
    if (!Next(ar, oid) || OidToString(Val(oid)) != "1.2.840.113549.1.1.1") { err = tr("el certificado no contiene una clave RSA", "the certificate does not hold an RSA key"); return false; }
    c.keyBits.assign(bits.val + 1, bits.val + bits.len);
    Reader kr{c.keyBits.data(), c.keyBits.data() + c.keyBits.size()};
    Node ks, nn, ee;
    if (!Next(kr, ks)) { err = tr("clave RSA defectuosa", "bad RSA key"); return false; }
    Reader k2 = Inner(ks);
    if (!Next(k2, nn) || !Next(k2, ee)) { err = tr("clave RSA defectuosa", "bad RSA key"); return false; }
    c.modulus = StripZeros(Val(nn));
    c.exponent = StripZeros(Val(ee));
    c.der = der;
    c.tbs.assign(tbs.start, tbs.start + tbs.total);
    Node sa, sv;
    if (Next(cr, sa) && Next(cr, sv) && sv.tag == 0x03 && sv.len > 1) c.signature.assign(sv.val + 1, sv.val + sv.len);
    c.thumbprint = Base64(Sha1(der));
    return true;
}

namespace {

bool ReadAll(const std::wstring& path, Bytes& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

bool WriteAll(const std::wstring& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f << text;
    return f.good();
}

std::string Pem(const char* label, const Bytes& der) {
    const std::string b = Base64(der);
    std::string s = std::string("-----BEGIN ") + label + "-----\n";
    for (size_t i = 0; i < b.size(); i += 64) s += b.substr(i, 64) + "\n";
    return s + "-----END " + label + "-----\n";
}

std::vector<std::pair<std::string, Bytes>> PemBlocks(const std::string& text) {
    std::vector<std::pair<std::string, Bytes>> out;
    size_t pos = 0;
    while (true) {
        const size_t b = text.find("-----BEGIN ", pos);
        if (b == std::string::npos) break;
        const size_t le = text.find("-----", b + 11);
        if (le == std::string::npos) break;
        const std::string label = text.substr(b + 11, le - (b + 11));
        const size_t endTag = text.find("-----END " + label + "-----", le);
        if (endTag == std::string::npos) break;
        out.push_back({label, FromBase64(text.substr(le + 5, endTag - (le + 5)))});
        pos = endTag + 9 + label.size() + 5;
    }
    return out;
}

} // namespace

bool LoadCertificates(const std::wstring& path, std::vector<Bytes>& ders, std::string& err) {
    Bytes raw;
    if (!ReadAll(path, raw)) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(path); return false; }
    const std::string text(raw.begin(), raw.end());
    if (text.find("-----BEGIN") != std::string::npos) {
        for (auto& b : PemBlocks(text)) if (b.first == "CERTIFICATE" && !b.second.empty()) ders.push_back(b.second);
    } else {
        ders.push_back(raw);
    }
    if (ders.empty()) { err = tr("no se encontró ningún certificado en ", "no certificate found in ") + WideToUtf8(path); return false; }
    return true;
}

// ===================================================================================================
// RSA
// ===================================================================================================
struct RsaPrivateKey {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    Bytes n, e;
    ~RsaPrivateKey() {
        if (key) BCryptDestroyKey(key);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }
};

namespace {

Bytes PadLeft(Bytes v, size_t len) {
    v = StripZeros(v);
    if (v.size() < len) v.insert(v.begin(), len - v.size(), 0);
    return v;
}

Bytes PrivateKeyToPkcs1(const Bytes& blob) {
    const BCRYPT_RSAKEY_BLOB* h = (const BCRYPT_RSAKEY_BLOB*)blob.data();
    const uint8_t* p = blob.data() + sizeof(BCRYPT_RSAKEY_BLOB);
    auto take = [&](ULONG n) { Bytes b(p, p + n); p += n; return b; };
    const Bytes e = take(h->cbPublicExp), n = take(h->cbModulus), p1 = take(h->cbPrime1), p2 = take(h->cbPrime2);
    const Bytes dp = take(h->cbPrime1), dq = take(h->cbPrime2), qi = take(h->cbPrime1), d = take(h->cbModulus);
    return Seq({IntegerU(0), IntegerBE(n), IntegerBE(e), IntegerBE(d), IntegerBE(p1), IntegerBE(p2), IntegerBE(dp), IntegerBE(dq), IntegerBE(qi)});
}

bool Pkcs1ToKey(const Bytes& der, std::shared_ptr<RsaPrivateKey>& out, std::string& err) {
    Reader top{der.data(), der.data() + der.size()};
    Node seq;
    if (!Next(top, seq) || seq.tag != 0x30) { err = tr("clave privada defectuosa", "bad private key"); return false; }
    Reader r = Inner(seq);
    Node f[9];
    for (auto& x : f) if (!Next(r, x)) { err = tr("clave privada defectuosa", "bad private key"); return false; }
    const Bytes n = StripZeros(Val(f[1])), e = StripZeros(Val(f[2])), d = Val(f[3]), p = Val(f[4]), q = Val(f[5]),
                dp = Val(f[6]), dq = Val(f[7]), qi = Val(f[8]);
    const size_t nb = n.size(), pb = nb / 2;
    BCRYPT_RSAKEY_BLOB h{};
    h.Magic = BCRYPT_RSAFULLPRIVATE_MAGIC;
    h.BitLength = (ULONG)(nb * 8);
    h.cbPublicExp = (ULONG)e.size();
    h.cbModulus = (ULONG)nb;
    h.cbPrime1 = (ULONG)pb;
    h.cbPrime2 = (ULONG)pb;
    Bytes blob((const uint8_t*)&h, (const uint8_t*)&h + sizeof(h));
    const Bytes parts[] = {e, n, PadLeft(p, pb), PadLeft(q, pb), PadLeft(dp, pb), PadLeft(dq, pb), PadLeft(qi, pb), PadLeft(d, nb)};
    for (const Bytes& part : parts) blob.insert(blob.end(), part.begin(), part.end());
    auto k = std::make_shared<RsaPrivateKey>();
    if (BCryptOpenAlgorithmProvider(&k->alg, BCRYPT_RSA_ALGORITHM, nullptr, 0) != 0 ||
        BCryptImportKeyPair(k->alg, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, &k->key, blob.data(), (ULONG)blob.size(), 0) != 0) {
        err = tr("no se puede importar la clave privada", "cannot import the private key");
        return false;
    }
    k->n = n;
    k->e = e;
    out = k;
    return true;
}

bool GenerateKey(std::shared_ptr<RsaPrivateKey>& out, Bytes& pkcs1, std::string& err) {
    auto k = std::make_shared<RsaPrivateKey>();
    if (BCryptOpenAlgorithmProvider(&k->alg, BCRYPT_RSA_ALGORITHM, nullptr, 0) != 0 ||
        BCryptGenerateKeyPair(k->alg, &k->key, 2048, 0) != 0 || BCryptFinalizeKeyPair(k->key, 0) != 0) {
        err = tr("no se puede generar una clave RSA", "cannot generate an RSA key");
        return false;
    }
    ULONG n = 0;
    BCryptExportKey(k->key, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, nullptr, 0, &n, 0);
    Bytes blob(n);
    if (BCryptExportKey(k->key, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, blob.data(), n, &n, 0) != 0) { err = tr("no se puede exportar la clave RSA", "cannot export the RSA key"); return false; }
    const BCRYPT_RSAKEY_BLOB* h = (const BCRYPT_RSAKEY_BLOB*)blob.data();
    const uint8_t* p = blob.data() + sizeof(BCRYPT_RSAKEY_BLOB);
    k->e.assign(p, p + h->cbPublicExp);
    k->n.assign(p + h->cbPublicExp, p + h->cbPublicExp + h->cbModulus);
    pkcs1 = PrivateKeyToPkcs1(blob);
    out = k;
    return true;
}

bool SignWith(const RsaPrivateKey& key, const Bytes& data, Bytes& sig, std::string& err, bool sha1 = false) {
    const Bytes digest = sha1 ? Sha1(data) : Sha256(data);
    BCRYPT_PKCS1_PADDING_INFO pad{sha1 ? BCRYPT_SHA1_ALGORITHM : BCRYPT_SHA256_ALGORITHM};
    ULONG n = 0;
    sig.assign(key.n.size(), 0);
    if (BCryptSignHash(key.key, &pad, (PUCHAR)digest.data(), (ULONG)digest.size(), sig.data(), (ULONG)sig.size(), &n, BCRYPT_PAD_PKCS1) != 0) {
        err = tr("la firma RSA falló", "RSA signature failed");
        return false;
    }
    sig.resize(n);
    return true;
}

} // namespace

// ===================================================================================================
// Certificate chain
// ===================================================================================================
namespace {

constexpr const char* kSha256Rsa = "1.2.840.113549.1.1.11";

Bytes AlgId() { return Seq({Oid(kSha256Rsa), Null()}); }

Bytes Extension(const char* oid, bool critical, const Bytes& value) {
    return critical ? Seq({Oid(oid), Boolean(true), OctetString(value)}) : Seq({Oid(oid), OctetString(value)});
}

struct CertSpec {
    std::vector<NameAttr> subject, issuer;
    Bytes serial;
    Bytes subjectN, subjectE;
    bool ca = false;
    int pathLen = -1;
    uint8_t keyUsage = 0;       // X.509 bit order: 0x80 digitalSignature, 0x20 keyEncipherment, 0x04 keyCertSign, 0x02 cRLSign
    Bytes authorityKeyId;
};

Bytes MakeCertificate(const CertSpec& s, const RsaPrivateKey& issuerKey, std::string& err) {
    const Bytes keyBits = Seq({IntegerBE(s.subjectN), IntegerBE(s.subjectE)});
    const Bytes spki = Seq({Seq({Oid("1.2.840.113549.1.1.1"), Null()}), BitString(keyBits)});
    int unused = 0;
    while (unused < 8 && !(s.keyUsage & (1 << unused))) ++unused;
    std::vector<Bytes> exts;
    Bytes bc;
    if (s.ca) bc = s.pathLen >= 0 ? Seq({Boolean(true), IntegerU((uint64_t)s.pathLen)}) : Seq({Boolean(true)});
    else bc = Seq({});
    exts.push_back(Extension("2.5.29.19", true, bc));
    exts.push_back(Extension("2.5.29.15", true, BitString(Bytes{s.keyUsage}, unused)));
    exts.push_back(Extension("2.5.29.14", false, OctetString(Sha1(keyBits))));
    if (!s.authorityKeyId.empty()) exts.push_back(Extension("2.5.29.35", false, Seq({Tlv(0x80, s.authorityKeyId)})));
    const time_t now = std::time(nullptr);
    const Bytes tbs = Seq({Tlv(0xA0, IntegerU(2)), IntegerBE(s.serial), AlgId(), NameDer(s.issuer),
                           Seq({Time(now - 86400), Time(now + 10LL * 365 * 86400)}), NameDer(s.subject), spki,
                           Tlv(0xA3, SeqV(exts))});
    Bytes sig;
    if (!SignWith(issuerKey, tbs, sig, err)) return {};
    return Seq({tbs, AlgId(), BitString(sig)});
}

std::wstring Join(const std::wstring& a, const wchar_t* b) { return a + L"\\" + b; }

Bytes NewSerial() {
    Bytes s = RandomBytes(8);
    s[0] = (uint8_t)((s[0] & 0x7F) | 0x01);
    return s;
}

} // namespace

std::wstring SignerFolder() {
    PWSTR p = nullptr;
    std::wstring base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) { base = p; CoTaskMemFree(p); }
    if (base.empty()) base = L".";
    return base + L"\\WinDCP\\certs";
}

bool LoadOrCreateSigner(Signer& out, bool renew, std::string& err) {
    const std::wstring dir = SignerFolder();
    const std::wstring rootP = Join(dir, L"root.pem"), interP = Join(dir, L"intermediate.pem"), leafP = Join(dir, L"leaf.pem"),
                       keyP = Join(dir, L"leaf.key.pem");
    if (!renew) {
        Bytes k;
        if (ReadAll(keyP, k)) {
            std::vector<Bytes> r, i, l;
            std::string e2;
            auto blocks = PemBlocks(std::string(k.begin(), k.end()));
            if (!blocks.empty() && LoadCertificates(rootP, r, e2) && LoadCertificates(interP, i, e2) && LoadCertificates(leafP, l, e2) &&
                ParseCertificate(r[0], out.root, e2) && ParseCertificate(i[0], out.intermediate, e2) && ParseCertificate(l[0], out.leaf, e2) &&
                Pkcs1ToKey(blocks[0].second, out.key, e2)) {
                out.rootDer = r[0];
                out.intermediateDer = i[0];
                out.leafDer = l[0];
                return true;
            }
        }
    }
    // New chain: root CA -> intermediate CA -> content signer (RSA 2048, SHA-256).
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    const std::string domain = "windcp.local";
    std::shared_ptr<RsaPrivateKey> kr, ki, kl;
    Bytes pr, pi, pl;
    if (!GenerateKey(kr, pr, err) || !GenerateKey(ki, pi, err) || !GenerateKey(kl, pl, err)) return false;
    auto bitsOf = [](const RsaPrivateKey& k) { return Seq({IntegerBE(k.n), IntegerBE(k.e)}); };
    auto names = [&](const std::string& cn, const RsaPrivateKey& k) {
        return std::vector<NameAttr>{{"2.5.4.10", domain}, {"2.5.4.11", domain}, {"2.5.4.3", cn}, {"2.5.4.46", Base64(Sha1(bitsOf(k)))}};
    };
    const auto rootName = names("." + domain, *kr), interName = names("CA." + domain, *ki), leafName = names("CS." + domain, *kl);

    CertSpec s;
    s.subject = s.issuer = rootName;
    s.serial = NewSerial();
    s.subjectN = kr->n; s.subjectE = kr->e;
    s.ca = true; s.pathLen = 3; s.keyUsage = 0x06;
    const Bytes rootDer = MakeCertificate(s, *kr, err);
    if (rootDer.empty()) return false;

    CertSpec i;
    i.subject = interName; i.issuer = rootName;
    i.serial = NewSerial();
    i.subjectN = ki->n; i.subjectE = ki->e;
    i.ca = true; i.pathLen = 2; i.keyUsage = 0x06;
    i.authorityKeyId = Sha1(bitsOf(*kr));
    const Bytes interDer = MakeCertificate(i, *kr, err);
    if (interDer.empty()) return false;

    CertSpec l;
    l.subject = leafName; l.issuer = interName;
    l.serial = NewSerial();
    l.subjectN = kl->n; l.subjectE = kl->e;
    l.ca = false; l.keyUsage = 0x80 | 0x20;
    l.authorityKeyId = Sha1(bitsOf(*ki));
    const Bytes leafDer = MakeCertificate(l, *ki, err);
    if (leafDer.empty()) return false;

    if (!WriteAll(rootP, Pem("CERTIFICATE", rootDer)) || !WriteAll(interP, Pem("CERTIFICATE", interDer)) ||
        !WriteAll(leafP, Pem("CERTIFICATE", leafDer)) || !WriteAll(keyP, Pem("RSA PRIVATE KEY", pl))) {
        err = tr("no se pueden escribir los certificados en ", "cannot write the certificates to ") + WideToUtf8(dir);
        return false;
    }
    out.rootDer = rootDer; out.intermediateDer = interDer; out.leafDer = leafDer;
    out.key = kl;
    return ParseCertificate(rootDer, out.root, err) && ParseCertificate(interDer, out.intermediate, err) && ParseCertificate(leafDer, out.leaf, err);
}

bool SignSha256(const Signer& s, const Bytes& data, Bytes& sig, std::string& err) { return SignWith(*s.key, data, sig, err); }

// ===================================================================================================
// XML signatures
// ===================================================================================================
namespace {

constexpr const char* kC14n = "http://www.w3.org/TR/2001/REC-xml-c14n-20010315";
constexpr const char* kRsaSha256 = "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256";
constexpr const char* kRsaSha1 = "http://www.w3.org/2000/09/xmldsig#rsa-sha1";   // Interop documents
std::string UtcDate() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_s(&tm, &t);
    char b[16];
    std::strftime(b, sizeof(b), "%Y-%m-%d", &tm);
    return b;
}
constexpr const char* kSha1Uri = "http://www.w3.org/2000/09/xmldsig#sha1";

std::string IssuerSerial(const CertInfo& c, const std::string& indent) {
    return indent + "<dsig:X509IssuerSerial>\n" + indent + "  <dsig:X509IssuerName>" + XmlText(c.issuer) + "</dsig:X509IssuerName>\n" + indent +
           "  <dsig:X509SerialNumber>" + c.serialDecimal + "</dsig:X509SerialNumber>\n" + indent + "</dsig:X509IssuerSerial>\n";
}

// Inclusive C14N of text we generated ourselves: it is already canonical (no empty-element tags, sorted attributes,
// escaped text), except that the apex element must carry the namespace declarations in scope from its ancestors.
std::string WithApexNs(const std::string& element, const std::string& nsDecl) {
    const size_t e = element.find_first_of(" >");
    return element.substr(0, e) + nsDecl + element.substr(e);
}

std::string SignatureBlock(const std::string& signedInfoBody, const std::string& nsDecl, const Signer& s, bool sha1 = false) {
    const std::string si = "<dsig:SignedInfo>\n" + signedInfoBody + "    </dsig:SignedInfo>";
    Bytes sig;
    std::string err;
    SignWith(*s.key, Utf8(WithApexNs(si, nsDecl)), sig, err, sha1);
    std::string x = "<dsig:Signature>\n    " + si + "\n    <dsig:SignatureValue>" + Base64(sig) + "</dsig:SignatureValue>\n    <dsig:KeyInfo>\n";
    for (const CertInfo* c : {&s.leaf, &s.intermediate, &s.root}) {
        x += "      <dsig:X509Data>\n" + IssuerSerial(*c, "        ") + "        <dsig:X509Certificate>" + Base64(c->der) +
             "</dsig:X509Certificate>\n      </dsig:X509Data>\n";
    }
    return x + "    </dsig:KeyInfo>\n  </dsig:Signature>";
}

std::string Header(bool interop = false) {
    return std::string("      <dsig:CanonicalizationMethod Algorithm=\"") + kC14n + "\"></dsig:CanonicalizationMethod>\n" +
           "      <dsig:SignatureMethod Algorithm=\"" + (interop ? kRsaSha1 : kRsaSha256) + "\"></dsig:SignatureMethod>\n";
}

} // namespace

bool SignerValidNow(const Signer& s, std::string& err) {
    const std::string now = UtcDate();
    for (const CertInfo* c : {&s.leaf, &s.intermediate, &s.root})
        if (now < c->validFrom.substr(0, 10) || now > c->validTo.substr(0, 10)) {
            err = tr("un certificado de firma no es válido hoy (válido del ", "a signing certificate is not valid today (valid from ") + c->validFrom.substr(0, 10) + tr(" al ", " to ") + c->validTo.substr(0, 10) +
                  tr("): los DCP firmados así pueden no reproducirse. Renueve los certificados en Herramientas > Certificados", "): DCPs signed with it may not play. Renew the certificates in Tools > Certificates");
            return false;
        }
    return true;
}

std::string SignerElement(const Signer& s) {
    return "  <Signer>\n    <dsig:X509Data>\n" + IssuerSerial(s.leaf, "      ") + "      <dsig:X509SubjectName>" + XmlText(s.leaf.subject) +
           "</dsig:X509SubjectName>\n    </dsig:X509Data>\n  </Signer>\n";
}

std::string SignEnveloped(const std::string& head, const std::string& tail, const std::string& nsDecl, const Signer& s, bool interop) {
    std::string doc = head + tail;
    while (!doc.empty() && (doc.back() == '\n' || doc.back() == '\r')) doc.pop_back();   // nothing after the root element is signed
    const std::string digest = Base64(Sha1(Utf8(doc)));
    const std::string body = Header(interop) + "      <dsig:Reference URI=\"\">\n        <dsig:Transforms>\n" +
                             "          <dsig:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"></dsig:Transform>\n" +
                             "        </dsig:Transforms>\n        <dsig:DigestMethod Algorithm=\"" + kSha1Uri + "\"></dsig:DigestMethod>\n" +
                             "        <dsig:DigestValue>" + digest + "</dsig:DigestValue>\n      </dsig:Reference>\n";
    return SignatureBlock(body, nsDecl, s, interop);
}

// ===================================================================================================
// KDM
// ===================================================================================================
namespace {

std::string UtcNow() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_s(&tm, &t);
    char b[40];
    std::strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%S+00:00", &tm);
    return b;
}

std::string Urn(const Bytes& id) {
    uint8_t u[16] = {};
    std::memcpy(u, id.data(), std::min<size_t>(16, id.size()));
    return UuidUrn(u);
}

bool ImportPublic(const CertInfo& rcpt, BCRYPT_ALG_HANDLE& alg, BCRYPT_KEY_HANDLE& key) {
    BCRYPT_RSAKEY_BLOB h{};
    h.Magic = BCRYPT_RSAPUBLIC_MAGIC;
    h.BitLength = (ULONG)(rcpt.modulus.size() * 8);
    h.cbPublicExp = (ULONG)rcpt.exponent.size();
    h.cbModulus = (ULONG)rcpt.modulus.size();
    Bytes blob((const uint8_t*)&h, (const uint8_t*)&h + sizeof(h));
    blob.insert(blob.end(), rcpt.exponent.begin(), rcpt.exponent.end());
    blob.insert(blob.end(), rcpt.modulus.begin(), rcpt.modulus.end());
    return BCryptOpenAlgorithmProvider(&alg, BCRYPT_RSA_ALGORITHM, nullptr, 0) == 0 &&
           BCryptImportKeyPair(alg, nullptr, BCRYPT_RSAPUBLIC_BLOB, &key, blob.data(), (ULONG)blob.size(), 0) == 0;
}

bool VerifyRsa(const CertInfo& signer, const Bytes& data, const Bytes& sig, bool sha1 = false) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    bool ok = ImportPublic(signer, alg, key);
    if (ok) {
        const Bytes digest = sha1 ? Sha1(data) : Sha256(data);
        BCRYPT_PKCS1_PADDING_INFO pad{sha1 ? BCRYPT_SHA1_ALGORITHM : BCRYPT_SHA256_ALGORITHM};
        ok = BCryptVerifySignature(key, &pad, (PUCHAR)digest.data(), (ULONG)digest.size(), (PUCHAR)sig.data(), (ULONG)sig.size(), BCRYPT_PAD_PKCS1) == 0;
    }
    if (key) BCryptDestroyKey(key);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

bool OaepEncrypt(const CertInfo& rcpt, const Bytes& plain, Bytes& out, std::string& err) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    BCRYPT_RSAKEY_BLOB h{};
    h.Magic = BCRYPT_RSAPUBLIC_MAGIC;
    h.BitLength = (ULONG)(rcpt.modulus.size() * 8);
    h.cbPublicExp = (ULONG)rcpt.exponent.size();
    h.cbModulus = (ULONG)rcpt.modulus.size();
    Bytes blob((const uint8_t*)&h, (const uint8_t*)&h + sizeof(h));
    blob.insert(blob.end(), rcpt.exponent.begin(), rcpt.exponent.end());
    blob.insert(blob.end(), rcpt.modulus.begin(), rcpt.modulus.end());
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_RSA_ALGORITHM, nullptr, 0) == 0 &&
              BCryptImportKeyPair(alg, nullptr, BCRYPT_RSAPUBLIC_BLOB, &key, blob.data(), (ULONG)blob.size(), 0) == 0;
    if (ok) {
        BCRYPT_OAEP_PADDING_INFO pad{(LPWSTR)BCRYPT_SHA1_ALGORITHM, nullptr, 0};
        ULONG n = 0;
        out.assign(rcpt.modulus.size(), 0);
        ok = BCryptEncrypt(key, (PUCHAR)plain.data(), (ULONG)plain.size(), &pad, nullptr, 0, out.data(), (ULONG)out.size(), &n, BCRYPT_PAD_OAEP) == 0;
        out.resize(n);
    }
    if (key) BCryptDestroyKey(key);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) err = tr("no se pueden cifrar las claves de contenido para el certificado del destinatario", "cannot encrypt the content keys for the recipient certificate");
    return ok;
}

} // namespace

bool NormalizeKdmTime(const std::string& in, std::string& out, int utcOffsetMin) {
    int y, mo, d, h = 0, mi = 0, s = 0;
    const int n = std::sscanf(in.c_str(), "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &s);
    if (n < 3 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || mi < 0 || s < 0 || h > 23 || mi > 59 || s > 59) return false;
    if (utcOffsetMin < -14 * 60 || utcOffsetMin > 14 * 60) return false;
    char b[48];
    std::snprintf(b, sizeof(b), "%04d-%02d-%02dT%02d:%02d:%02d%s", y, mo, d, h, mi, s, FormatUtcOffset(utcOffsetMin).c_str());
    out = b;
    return true;
}

std::string FormatUtcOffset(int minutes) {
    char b[16];
    const int a = minutes < 0 ? -minutes : minutes;
    std::snprintf(b, sizeof(b), "%c%02d:%02d", minutes < 0 ? '-' : '+', a / 60, a % 60);
    return b;
}

bool ParseUtcOffset(const std::string& text, int& minutes) {
    std::string t;
    for (char c : text) if (c != ' ') t += c;
    if (t.size() >= 3 && (t.compare(0, 3, "UTC") == 0 || t.compare(0, 3, "utc") == 0 || t.compare(0, 3, "GMT") == 0)) t = t.substr(3);
    if (t.empty() || t == "Z" || t == "z") { minutes = 0; return true; }
    int sign = 1;
    size_t i = 0;
    if (t[0] == '+') i = 1;
    else if (t[0] == '-') { sign = -1; i = 1; }
    int hh = 0, mm = 0;
    std::string rest = t.substr(i);
    const size_t colon = rest.find(':');
    if (colon != std::string::npos) {
        if (colon == 0 || colon + 1 >= rest.size() || rest.find_first_not_of("0123456789:") != std::string::npos) return false;
        hh = std::atoi(rest.substr(0, colon).c_str());
        mm = std::atoi(rest.substr(colon + 1).c_str());
    } else {
        if (rest.empty() || rest.size() > 4 || rest.find_first_not_of("0123456789") != std::string::npos) return false;
        if (rest.size() <= 2) hh = std::atoi(rest.c_str());
        else { hh = std::atoi(rest.substr(0, rest.size() - 2).c_str()); mm = std::atoi(rest.substr(rest.size() - 2).c_str()); }
    }
    if (hh > 14 || mm > 59) return false;
    minutes = sign * (hh * 60 + mm);
    return minutes >= -14 * 60 && minutes <= 14 * 60;
}

static KdmOptions g_kdmOptions;
void SetKdmOptions(const KdmOptions& o) { g_kdmOptions = o; }

// The path of a KDM written without an explicit output file. `source` is the DCP folder or the DKDM file without extension.
static std::wstring KdmOutputPath(std::wstring source, const std::string& title, const std::string& recipient, const std::string& from, const std::string& to) {
    while (!source.empty() && (source.back() == L'\\' || source.back() == L'/')) source.pop_back();
    const KdmOptions& o = g_kdmOptions;
    const std::string rcpt = recipient.empty() ? std::string("cinema") : recipient;
    const size_t slash = source.find_last_of(L"\\/");
    const std::wstring parent = slash == std::wstring::npos ? std::wstring() : source.substr(0, slash + 1);
    const std::wstring base = slash == std::wstring::npos ? source : source.substr(slash + 1);
    std::wstring dir = o.outDir.empty() ? parent : o.outDir + L"\\";
    if (!o.outDir.empty()) SHCreateDirectoryExW(nullptr, o.outDir.c_str(), nullptr);
    if (o.nameTemplate.empty()) return dir + base + L"_KDM_" + Utf8ToWide(SafeFileName(rcpt)) + L".xml";
    std::string name = o.nameTemplate;
    const std::pair<const char*, std::string> marks[] = {{"{title}", title}, {"{cinema}", o.cinema}, {"{screen}", o.screen.empty() ? rcpt : o.screen},
                                                         {"{recipient}", rcpt}, {"{from}", from.substr(0, 10)}, {"{to}", to.substr(0, 10)}};
    for (const auto& m : marks)
        for (size_t p; (p = name.find(m.first)) != std::string::npos;) name.replace(p, std::strlen(m.first), m.second);
    return dir + Utf8ToWide(SafeFileName(name)) + L".xml";
}

std::string CertificateValidityWarning(const CertInfo& c, const std::string& from, const std::string& to) {
    if (c.validTo.size() < 10) return std::string();
    const std::string now = UtcNow(), end = c.validTo.substr(0, 10);
    if (c.validTo < now.substr(0, 19)) return tr("el certificado del destinatario caducó el ", "the recipient certificate expired on ") + end;
    if (to.size() >= 10 && c.validTo < to.substr(0, 19)) return tr("el certificado del destinatario caduca el ", "the recipient certificate expires on ") + end + tr(", antes de que termine la KDM", ", before the KDM ends");
    if (from.size() >= 10 && c.validFrom.substr(0, 10) > from.substr(0, 10)) return tr("el certificado del destinatario no es válido hasta el ", "the recipient certificate is not valid until ") + c.validFrom.substr(0, 10);
    int y = 0, m = 0, d = 0;
    if (std::sscanf(now.c_str(), "%d-%d-%d", &y, &m, &d) != 3) return std::string();
    m += 6;
    if (m > 12) { m -= 12; ++y; }
    char soon[32];
    std::snprintf(soon, sizeof(soon), "%04d-%02d-%02d", y, m, d);
    if (end < soon) return tr("el certificado del destinatario caduca el ", "the recipient certificate expires on ") + end + tr(" (menos de 6 meses): pida uno nuevo al cine", " (less than 6 months): ask the cinema for a new one");
    return std::string();
}

std::string RecipientCertWarning(const std::wstring& certPath, const std::string& from, const std::string& to) {
    std::vector<Bytes> ders;
    CertInfo c;
    std::string e;
    if (!LoadCertificates(certPath, ders, e) || ders.empty() || !ParseCertificate(ders[0], c, e)) return std::string();
    return CertificateValidityWarning(c, from, to);
}

bool BuildKdm(const KdmRequest& r, const Signer& signer, std::string& xml, std::string& recipientName, std::string& err) {
    std::vector<Bytes> ders;
    if (!r.recipientDer.empty()) ders.push_back(r.recipientDer);
    else if (!LoadCertificates(r.recipientCertPath, ders, err)) return false;
    CertInfo rcpt;
    if (!ParseCertificate(ders[0], rcpt, err)) return false;
    if (rcpt.modulus.size() != 256) { err = tr("el certificado del destinatario debe contener una clave RSA 2048", "the recipient certificate must hold an RSA 2048 key"); return false; }
    if (r.keys.empty()) { err = tr("el DCP no tiene claves de contenido (no está cifrado)", "the DCP has no content keys (it is not encrypted)"); return false; }
    if (r.cplId.size() != 16) { err = tr("id de CPL defectuoso", "bad CPL id"); return false; }
    recipientName = rcpt.subjectCommonName;
    r.certWarning = CertificateValidityWarning(rcpt, r.notBefore, r.notAfter);

    // KeyBlock (SMPTE 430-1): structure id, signer thumbprint, CPL id, key type, key id, validity, key = 138 bytes.
    Bytes sid;
    FromHex("f1dc124460169a0e85bc300642f866ab", sid);
    const Bytes signerThumb = Sha1(signer.leafDer);
    std::string blocks;
    for (const ContentKey& k : r.keys) {
        Bytes kb = sid;
        kb.insert(kb.end(), signerThumb.begin(), signerThumb.end());
        kb.insert(kb.end(), r.cplId.begin(), r.cplId.end());
        kb.insert(kb.end(), k.type.begin(), k.type.end());
        kb.insert(kb.end(), k.keyId.begin(), k.keyId.end());
        kb.insert(kb.end(), r.notBefore.begin(), r.notBefore.end());
        kb.insert(kb.end(), r.notAfter.begin(), r.notAfter.end());
        kb.insert(kb.end(), k.key.begin(), k.key.end());
        if (kb.size() != 138) { err = tr("error interno: tamaño del bloque de clave ", "internal error: key block size ") + std::to_string(kb.size()); return false; }
        Bytes enc;
        if (!OaepEncrypt(rcpt, kb, enc, err)) return false;
        blocks += "    <enc:EncryptedKey>\n      <enc:EncryptionMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#rsa-oaep-mgf1p\">\n"
                  "        <dsig:DigestMethod Algorithm=\"http://www.w3.org/2000/09/xmldsig#sha1\"></dsig:DigestMethod>\n"
                  "      </enc:EncryptionMethod>\n      <enc:CipherData>\n        <enc:CipherValue>" + Base64(enc) +
                  "</enc:CipherValue>\n      </enc:CipherData>\n    </enc:EncryptedKey>\n";
    }

    std::string keyIds;
    for (const ContentKey& k : r.keys)
        keyIds += "            <TypedKeyId>\n              <KeyType scope=\"http://www.smpte-ra.org/430-1/2006/KDM#key-scope\">" + k.type +
                  "</KeyType>\n              <KeyId>" + Urn(k.keyId) + "</KeyId>\n            </TypedKeyId>\n";
    std::string flags;
    if (!r.forensicMarkPicture) flags += "          <ForensicMarkFlag>http://www.smpte-ra.org/430-1/2006/KDM#mrkflg-picture-disable</ForensicMarkFlag>\n";
    if (!r.forensicMarkAudio) flags += "          <ForensicMarkFlag>http://www.smpte-ra.org/430-1/2006/KDM#mrkflg-audio-disable-above-channel-10</ForensicMarkFlag>\n";
    else if (r.signLanguage) flags += "          <ForensicMarkFlag>http://www.smpte-ra.org/430-1/2006/KDM#mrkflg-audio-disable-above-channel-14</ForensicMarkFlag>\n";

    std::string pub = "<AuthenticatedPublic Id=\"ID_AuthenticatedPublic\">\n";
    pub += "    <MessageId>" + Urn(RandomBytes(16)) + "</MessageId>\n";
    pub += "    <MessageType>http://www.smpte-ra.org/430-1/2006/KDM#kdm-key-type</MessageType>\n";
    pub += "    <AnnotationText>" + XmlText(r.annotation) + "</AnnotationText>\n";
    pub += "    <IssueDate>" + UtcNow() + "</IssueDate>\n";
    pub += "    <Signer>\n      <dsig:X509IssuerName>" + XmlText(signer.leaf.issuer) + "</dsig:X509IssuerName>\n      <dsig:X509SerialNumber>" +
           signer.leaf.serialDecimal + "</dsig:X509SerialNumber>\n    </Signer>\n";
    pub += "    <RequiredExtensions>\n      <KDMRequiredExtensions xmlns=\"http://www.smpte-ra.org/schemas/430-1/2006/KDM\">\n";
    pub += "        <Recipient>\n          <X509IssuerSerial>\n            <dsig:X509IssuerName>" + XmlText(rcpt.issuer) +
           "</dsig:X509IssuerName>\n            <dsig:X509SerialNumber>" + rcpt.serialDecimal +
           "</dsig:X509SerialNumber>\n          </X509IssuerSerial>\n          <X509SubjectName>" + XmlText(rcpt.subject) +
           "</X509SubjectName>\n        </Recipient>\n";
    pub += "        <CompositionPlaylistId>" + Urn(r.cplId) + "</CompositionPlaylistId>\n";
    pub += "        <ContentTitleText>" + XmlText(r.contentTitle) + "</ContentTitleText>\n";
    const int form = g_kdmOptions.formulation;
    if (form >= 2) pub += "        <ContentAuthenticator>" + signer.leaf.thumbprint + "</ContentAuthenticator>\n";
    // the "assume trust" thumbprint (SHA-1 of nothing) means that no list of trusted devices is enforced
    std::string devices;
    if (form == 0 || form == 2) devices = "            <CertificateThumbprint>2jmj7l5rSw0yVb/vlWAYkK/YBwk=</CertificateThumbprint>\n";
    else {
        devices = "            <CertificateThumbprint>" + rcpt.thumbprint + "</CertificateThumbprint>\n";
        for (const std::wstring& path : g_kdmOptions.trusted) {
            std::vector<Bytes> td;
            CertInfo ti;
            if (!LoadCertificates(path, td, err) || !ParseCertificate(td[0], ti, err)) { err = tr("certificado de dispositivo de confianza: ", "trusted device certificate: ") + err; return false; }
            devices += "            <CertificateThumbprint>" + ti.thumbprint + "</CertificateThumbprint>\n";
        }
    }
    pub += "        <ContentKeysNotValidBefore>" + r.notBefore + "</ContentKeysNotValidBefore>\n";
    pub += "        <ContentKeysNotValidAfter>" + r.notAfter + "</ContentKeysNotValidAfter>\n";
    pub += "        <AuthorizedDeviceInfo>\n          <DeviceListIdentifier>" + Urn(RandomBytes(16)) + "</DeviceListIdentifier>\n";
    pub += "          <DeviceListDescription>" + XmlText(rcpt.subjectCommonName) + "</DeviceListDescription>\n";
    pub += "          <DeviceList>\n" + devices + "          </DeviceList>\n";
    pub += "        </AuthorizedDeviceInfo>\n        <KeyIdList>\n" + keyIds + "        </KeyIdList>\n";
    if (!flags.empty()) pub += "        <ForensicMarkFlagList>\n" + flags + "        </ForensicMarkFlagList>\n";
    pub += "      </KDMRequiredExtensions>\n    </RequiredExtensions>\n    <NonCriticalExtensions></NonCriticalExtensions>\n  </AuthenticatedPublic>";
    const std::string priv = "<AuthenticatedPrivate Id=\"ID_AuthenticatedPrivate\">\n" + blocks + "  </AuthenticatedPrivate>";

    const std::string ns = " xmlns=\"http://www.smpte-ra.org/schemas/430-3/2006/ETM\" xmlns:dsig=\"http://www.w3.org/2000/09/xmldsig#\""
                           " xmlns:enc=\"http://www.w3.org/2001/04/xmlenc#\"";
    auto ref = [&](const char* id, const std::string& element) {
        return std::string("      <dsig:Reference URI=\"#") + id + "\">\n        <dsig:DigestMethod Algorithm=\"" + kSha1Uri +
               "\"></dsig:DigestMethod>\n        <dsig:DigestValue>" + Base64(Sha1(Utf8(WithApexNs(element, ns)))) +
               "</dsig:DigestValue>\n      </dsig:Reference>\n";
    };
    const std::string body = Header() + ref("ID_AuthenticatedPublic", pub) + ref("ID_AuthenticatedPrivate", priv);
    const std::string sig = SignatureBlock(body, ns, signer);
    xml = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<DCinemaSecurityMessage" + ns + ">\n  " + pub + "\n  " + priv + "\n  " + sig + "\n</DCinemaSecurityMessage>\n";
    return true;
}

// ===================================================================================================
// Key sidecar
// ===================================================================================================
std::wstring KeyFilePathFor(const std::wstring& dcpFolder) {
    std::wstring f = dcpFolder;
    while (!f.empty() && (f.back() == L'\\' || f.back() == L'/')) f.pop_back();
    return f + L"_KEYS.txt";
}

bool WriteKeyFile(const std::wstring& path, const Bytes& cplId, const std::string& title, const std::vector<ContentKey>& keys, std::string& err) {
    std::string t = "# WinDCP content keys. Keep this file secret and do not ship it with the DCP.\n";
    t += "cpl=" + HexString(cplId) + "\ntitle=" + title + "\n";
    for (const ContentKey& k : keys) t += "key=" + k.type + " " + HexString(k.keyId) + " " + HexString(k.key) + "\n";
    if (!WriteAll(path, t)) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(path); return false; }
    return true;
}

bool ReadKeyFile(const std::wstring& path, Bytes& cplId, std::string& title, std::vector<ContentKey>& keys, std::string& err) {
    Bytes raw;
    if (!ReadAll(path, raw)) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(path); return false; }
    std::istringstream in(std::string(raw.begin(), raw.end()));
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("cpl=", 0) == 0) FromHex(line.substr(4), cplId);
        else if (line.rfind("title=", 0) == 0) title = line.substr(6);
        else if (line.rfind("key=", 0) == 0) {
            std::istringstream ls(line.substr(4));
            std::string type, id, key;
            ls >> type >> id >> key;
            ContentKey k;
            k.type = type;
            if (FromHex(id, k.keyId) && FromHex(key, k.key) && k.keyId.size() == 16 && k.key.size() == 16) keys.push_back(k);
        }
    }
    if (cplId.size() != 16 || keys.empty()) { err = tr("el archivo de claves está incompleto", "the key file is incomplete"); return false; }
    return true;
}

// ===================================================================================================
// Signature verification
// ===================================================================================================
bool VerifyCertSignedBy(const CertInfo& cert, const CertInfo& issuer) {
    return !cert.tbs.empty() && !cert.signature.empty() && VerifyRsa(issuer, cert.tbs, cert.signature);
}

SigStatus VerifySignedDocument(const std::string& xml, std::string& detail) {
    const size_t sb = xml.find("<dsig:Signature>");
    const size_t se = xml.find("</dsig:Signature>");
    if (sb == std::string::npos || se == std::string::npos) {
        // other programs lay the signature out differently (the namespace on the element itself): it is there, but not checked
        detail = xml.find("SignatureValue") != std::string::npos
                     ? tr("el documento está firmado, pero WinDCP solo sabe comprobar las firmas que escribe él mismo", "the document is signed, but WinDCP can only check the signatures it writes itself")
                     : tr("no hay firma", "no signature");
        return SigStatus::CannotCheck;
    }
    const std::string sigText = xml.substr(sb, se + 17 - sb);
    size_t rootStart = xml.find('<');
    while (rootStart != std::string::npos && xml.compare(rootStart, 2, "<?") == 0) rootStart = xml.find('<', xml.find("?>", rootStart) + 2);
    if (rootStart == std::string::npos || rootStart > sb) { detail = tr("documento defectuoso", "bad document"); return SigStatus::CannotCheck; }
    const size_t rootEnd = xml.find('>', rootStart);
    const std::string startTag = xml.substr(rootStart, rootEnd - rootStart);
    const size_t sp = startTag.find(' ');
    const std::string nsDecl = sp == std::string::npos ? std::string() : startTag.substr(sp);

    auto between = [](const std::string& t, const std::string& a, const std::string& b, size_t from = 0) {
        const size_t i = t.find(a, from);
        if (i == std::string::npos) return std::string();
        const size_t j = t.find(b, i + a.size());
        return j == std::string::npos ? std::string() : t.substr(i + a.size(), j - i - a.size());
    };
    std::string doc = xml.substr(rootStart, sb - rootStart) + xml.substr(se + 17);
    while (!doc.empty() && (doc.back() == '\n' || doc.back() == '\r')) doc.pop_back();
    const std::string digest = between(sigText, "<dsig:DigestValue>", "</dsig:DigestValue>");
    if (digest.empty()) { detail = tr("no hay valor de resumen", "no digest value"); return SigStatus::CannotCheck; }
    if (Base64(Sha1(Utf8(doc))) != digest) { detail = tr("el resumen del documento no coincide (modificado tras la firma, o no está dispuesto como los documentos de WinDCP)", "the digest of the document does not match (modified after signing, or not laid out like WinDCP documents)"); return SigStatus::DigestMismatch; }

    const size_t siB = sigText.find("<dsig:SignedInfo>"), siE = sigText.find("</dsig:SignedInfo>");
    if (siB == std::string::npos || siE == std::string::npos) { detail = tr("no hay SignedInfo", "no SignedInfo"); return SigStatus::CannotCheck; }
    const std::string signedInfo = sigText.substr(siB, siE + 18 - siB);
    const Bytes sig = FromBase64(between(sigText, "<dsig:SignatureValue>", "</dsig:SignatureValue>"));
    std::vector<CertInfo> chain;
    for (size_t pos = 0;;) {
        const size_t a = sigText.find("<dsig:X509Certificate>", pos);
        if (a == std::string::npos) break;
        const size_t b = sigText.find("</dsig:X509Certificate>", a);
        CertInfo c;
        std::string e;
        if (!ParseCertificate(FromBase64(sigText.substr(a + 22, b - a - 22)), c, e)) { detail = tr("certificado defectuoso en la firma: ", "bad certificate in the signature: ") + e; return SigStatus::BadChain; }
        chain.push_back(c);
        pos = b;
    }
    if (chain.empty()) { detail = tr("no hay certificado en la firma", "no certificate in the signature"); return SigStatus::CannotCheck; }
    if (!VerifyRsa(chain[0], Utf8(WithApexNs(signedInfo, nsDecl)), sig, signedInfo.find(kRsaSha1) != std::string::npos)) { detail = tr("la firma RSA no se verifica", "the RSA signature does not verify"); return SigStatus::BadSignature; }
    for (size_t i = 0; i + 1 < chain.size(); ++i)
        if (!VerifyCertSignedBy(chain[i], chain[i + 1])) { detail = tr("certificado ", "certificate ") + std::to_string(i + 1) + tr(" de la cadena no está firmado por el siguiente", " of the chain is not signed by the next one"); return SigStatus::BadChain; }
    if (!VerifyCertSignedBy(chain.back(), chain.back())) { detail = tr("el certificado raíz no está autofirmado", "the root certificate is not self-signed"); return SigStatus::BadChain; }
    // DCI DCSS 9.4.3.5: the certificates must have been valid when the document was issued (not necessarily today).
    const std::string issued = between(xml, "<IssueDate>", "</IssueDate>").substr(0, 10);
    for (const CertInfo& c : chain)
        if (issued.size() == 10 && (issued < c.validFrom.substr(0, 10) || issued > c.validTo.substr(0, 10))) {
            detail = tr("un certificado de la firma no era válido en la fecha de emisión ", "a certificate of the signature was not valid on the issue date ") + issued;
            return SigStatus::BadChain;
        }
    detail = tr("firmado por ", "signed by ") + chain[0].subjectCommonName + tr(" (cadena de ", " (chain of ") + std::to_string(chain.size()) + tr(" certificados)", " certificates)");
    return SigStatus::Ok;
}

// Whether a CPL in the folder announces sign language video.
static bool DcpHasSignLanguage(const std::wstring& folder) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((folder + L"\\*.xml").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        Bytes raw;
        if (ReadAll(folder + L"\\" + fd.cFileName, raw) && std::string(raw.begin(), raw.end()).find("isdcf.com/2017/10/SignLanguageVideo") != std::string::npos) found = true;
    } while (!found && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

bool CreateKdmForDcp(const std::wstring& dcpFolder, const std::wstring& recipientCert, const std::string& from, const std::string& to,
                     bool forensicPicture, bool forensicAudio, std::wstring& outPath, std::string& info, std::string& err, int utcOffsetMin) {
    KdmRequest r;
    if (!ReadKeyFile(KeyFilePathFor(dcpFolder), r.cplId, r.contentTitle, r.keys, err)) return false;
    if (!NormalizeKdmTime(from, r.notBefore, utcOffsetMin) || !NormalizeKdmTime(to, r.notAfter, utcOffsetMin)) { err = tr("fecha incorrecta: use AAAA-MM-DD o AAAA-MM-DDTHH:MM (hora local del cine)", "bad date: use YYYY-MM-DD or YYYY-MM-DDTHH:MM (the cinema's local time)"); return false; }
    if (r.notAfter <= r.notBefore) { err = tr("la fecha final de la KDM debe ser posterior a la inicial", "the KDM end date must be after the start date"); return false; }
    r.annotation = tr("KDM para ", "KDM for ") + r.contentTitle;
    r.recipientCertPath = recipientCert;
    r.forensicMarkPicture = forensicPicture;
    r.forensicMarkAudio = forensicAudio;
    r.signLanguage = DcpHasSignLanguage(dcpFolder);
    Signer signer;
    if (!LoadOrCreateSigner(signer, false, err)) return false;
    std::string xml, rcpt;
    if (!BuildKdm(r, signer, xml, rcpt, err)) return false;
    if (outPath.empty()) outPath = KdmOutputPath(dcpFolder, r.contentTitle, rcpt, r.notBefore, r.notAfter);
    if (!WriteAll(outPath, xml)) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(outPath); return false; }
    info = tr("KDM para ", "KDM for ") + rcpt + tr(", válida ", ", valid ") + r.notBefore + tr(" a ", " to ") + r.notAfter + ", " + std::to_string(r.keys.size()) + tr(" clave(s)", " key(s)");
    if (!r.certWarning.empty()) info += tr("\nAVISO: ", "\nWARNING: ") + r.certWarning;
    return true;
}

// ===================================================================================================
// DKDM
// ===================================================================================================
namespace {

bool OaepDecrypt(const RsaPrivateKey& key, const Bytes& cipher, Bytes& plain) {
    BCRYPT_OAEP_PADDING_INFO pad{(LPWSTR)BCRYPT_SHA1_ALGORITHM, nullptr, 0};
    ULONG n = 0;
    plain.assign(cipher.size(), 0);
    if (BCryptDecrypt(key.key, (PUCHAR)cipher.data(), (ULONG)cipher.size(), &pad, nullptr, 0, plain.data(), (ULONG)plain.size(), &n, BCRYPT_PAD_OAEP) != 0) return false;
    plain.resize(n);
    return true;
}

std::string TagText(const std::string& t, const std::string& open, const std::string& close, size_t from = 0, size_t* end = nullptr) {
    const size_t a = t.find(open, from);
    if (a == std::string::npos) return std::string();
    const size_t b = t.find(close, a + open.size());
    if (b == std::string::npos) return std::string();
    if (end) *end = b + close.size();
    return t.substr(a + open.size(), b - a - open.size());
}

std::string UnXml(std::string s) {
    const char* from[] = {"&lt;", "&gt;", "&quot;", "&apos;", "&amp;"};
    const char* to[] = {"<", ">", "\"", "'", "&"};
    for (int k = 0; k < 5; ++k)
        for (size_t p = 0; (p = s.find(from[k], p)) != std::string::npos; p += std::strlen(to[k])) s.replace(p, std::strlen(from[k]), to[k]);
    return s;
}

} // namespace

bool CreateDkdmForDcp(const std::wstring& dcpFolder, std::wstring& outPath, std::string& info, std::string& err) {
    KdmRequest r;
    if (!ReadKeyFile(KeyFilePathFor(dcpFolder), r.cplId, r.contentTitle, r.keys, err)) return false;
    Signer signer;
    if (!LoadOrCreateSigner(signer, false, err)) return false;
    r.notBefore = "2000-01-01T00:00:00+00:00";
    r.notAfter = "2099-12-31T23:59:59+00:00";
    r.annotation = tr("DKDM para ", "DKDM for ") + r.contentTitle;
    r.signLanguage = DcpHasSignLanguage(dcpFolder);
    r.recipientDer = signer.leafDer;
    std::string xml, rcpt;
    if (!BuildKdm(r, signer, xml, rcpt, err)) return false;
    if (outPath.empty()) {
        std::wstring f = dcpFolder;
        while (!f.empty() && (f.back() == L'\\' || f.back() == L'/')) f.pop_back();
        outPath = f + L"_DKDM.xml";
    }
    if (!WriteAll(outPath, xml)) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(outPath); return false; }
    info = tr("DKDM para \"", "DKDM for \"") + r.contentTitle + "\" (" + std::to_string(r.keys.size()) + tr(" clave(s)), dirigida a ", " key(s)), addressed to ") + rcpt;
    return true;
}

bool ReadKdmKeys(const std::wstring& path, Bytes& cplId, std::string& title, std::vector<ContentKey>& keys, std::string& err,
                 std::string* validFrom, std::string* validTo) {
    Bytes raw;
    if (!ReadAll(path, raw)) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(path); return false; }
    const std::string xml(raw.begin(), raw.end());
    if (xml.find("DCinemaSecurityMessage") == std::string::npos) { err = tr("no es un archivo KDM/DKDM", "not a KDM/DKDM file"); return false; }
    Signer signer;
    if (!LoadOrCreateSigner(signer, false, err)) return false;
    title = UnXml(TagText(xml, "<ContentTitleText>", "</ContentTitleText>"));
    int blocks = 0;
    for (size_t pos = 0;;) {
        const size_t a = xml.find("<enc:CipherValue>", pos);
        if (a == std::string::npos) break;
        size_t end = 0;
        const std::string b64 = TagText(xml, "<enc:CipherValue>", "</enc:CipherValue>", a, &end);
        pos = end ? end : a + 17;
        ++blocks;
        Bytes plain;
        if (!OaepDecrypt(*signer.key, FromBase64(b64), plain) || (plain.size() != 138 && plain.size() != 134)) {
            err = tr("esta KDM no está dirigida al certificado de WinDCP (sus claves no se pueden abrir aquí)", "this KDM is not addressed to WinDCP's certificate (its keys cannot be opened here)");
            return false;
        }
        Bytes sid;
        FromHex("f1dc124460169a0e85bc300642f866ab", sid);
        if (!std::equal(sid.begin(), sid.end(), plain.begin())) { err = tr("estructura de bloque de clave inesperada en la KDM", "unexpected key block structure in the KDM"); return false; }
        const Bytes cpl(plain.begin() + 36, plain.begin() + 52);
        if (cplId.empty()) cplId = cpl;
        ContentKey k;
        // 134 bytes is the old Interop block: the same without the 4-byte key type (libdcp reads both, writes only 138)
        const size_t typed = plain.size() == 138 ? 4 : 0;
        k.type = typed ? std::string(plain.begin() + 52, plain.begin() + 56) : std::string("MDIK");
        k.keyId.assign(plain.begin() + 52 + typed, plain.begin() + 68 + typed);
        k.key.assign(plain.end() - 16, plain.end());
        // the block ends with: valid from (25 characters), valid until (25), key (16). Taken from inside the encrypted
        // block, not from the readable part of the file, which anyone can retype.
        if (validFrom) validFrom->assign(plain.end() - 66, plain.end() - 41);
        if (validTo) validTo->assign(plain.end() - 41, plain.end() - 16);
        keys.push_back(k);
    }
    if (blocks == 0) { err = tr("la KDM no contiene claves", "the KDM holds no keys"); return false; }
    return true;
}

bool ReadContentKeys(const std::wstring& path, Bytes& cplId, std::string& title, std::vector<ContentKey>& keys, std::string& err) {
    Bytes raw;
    if (!ReadAll(path, raw)) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(path); return false; }
    if (std::string(raw.begin(), raw.end()).find("DCinemaSecurityMessage") != std::string::npos) {
        std::string from, to;
        if (!ReadKdmKeys(path, cplId, title, keys, err, &from, &to)) return false;
        auto when = [](const std::string& s) -> long long {   // 2026-12-24T18:00:00+01:00
            int y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0, oh = 0, om = 0;
            char sign = 'Z';
            if (std::sscanf(s.c_str(), "%d-%d-%dT%d:%d:%d%c%d:%d", &y, &mo, &d, &h, &mi, &sec, &sign, &oh, &om) < 6) return -1;
            std::tm t{};
            t.tm_year = y - 1900; t.tm_mon = mo - 1; t.tm_mday = d; t.tm_hour = h; t.tm_min = mi; t.tm_sec = sec;
            const long long utc = (long long)_mkgmtime(&t);
            const long long offset = sign == '+' || sign == '-' ? (oh * 3600LL + om * 60LL) * (sign == '+' ? 1 : -1) : 0;
            return utc < 0 ? -1 : utc - offset;
        };
        const long long begins = when(from), ends = when(to), now = (long long)std::time(nullptr);
        auto shown = [](const std::string& s) { return s.size() < 25 ? s : s.substr(0, 10) + " " + s.substr(11, 5) + " (UTC" + s.substr(19, 6) + ")"; };
        if (begins < 0 || ends < 0) { keys.clear(); err = tr("La KDM tiene unas fechas ilegibles", "The KDM has unreadable dates"); return false; }
        if (now < begins) { keys.clear(); err = tr("La KDM todavía no es válida: empieza el ", "The KDM is not valid yet: it starts on ") + shown(from); return false; }
        if (now > ends) { keys.clear(); err = tr("La KDM ha caducado: era válida hasta el ", "The KDM has expired: it was valid until ") + shown(to); return false; }
        return true;
    }
    return ReadKeyFile(path, cplId, title, keys, err);
}

bool CreateKdmFromDkdm(const std::wstring& dkdmPath, const std::wstring& recipientCert, const std::string& from, const std::string& to,
                       bool forensicPicture, bool forensicAudio, std::wstring& outPath, std::string& info, std::string& err, int utcOffsetMin) {
    Signer signer;
    if (!LoadOrCreateSigner(signer, false, err)) return false;
    KdmRequest r;
    if (!ReadKdmKeys(dkdmPath, r.cplId, r.contentTitle, r.keys, err)) return false;
    if (!NormalizeKdmTime(from, r.notBefore, utcOffsetMin) || !NormalizeKdmTime(to, r.notAfter, utcOffsetMin)) { err = tr("fecha incorrecta: use AAAA-MM-DD o AAAA-MM-DDTHH:MM (hora local del cine)", "bad date: use YYYY-MM-DD or YYYY-MM-DDTHH:MM (the cinema's local time)"); return false; }
    if (r.notAfter <= r.notBefore) { err = tr("la fecha final de la KDM debe ser posterior a la inicial", "the KDM end date must be after the start date"); return false; }
    r.annotation = tr("KDM para ", "KDM for ") + r.contentTitle;
    r.recipientCertPath = recipientCert;
    r.forensicMarkPicture = forensicPicture;
    r.forensicMarkAudio = forensicAudio;
    {
        Bytes raw;
        if (ReadAll(dkdmPath, raw)) r.signLanguage = std::string(raw.begin(), raw.end()).find("audio-disable-above-channel-14") != std::string::npos;
    }
    std::string out, rcpt;
    if (!BuildKdm(r, signer, out, rcpt, err)) return false;
    if (outPath.empty()) {
        std::wstring f = dkdmPath;
        const size_t dot = f.find_last_of(L'.');
        if (dot != std::wstring::npos) f.resize(dot);
        outPath = KdmOutputPath(f, r.contentTitle, rcpt, r.notBefore, r.notAfter);
    }
    if (!WriteAll(outPath, out)) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(outPath); return false; }
    info = tr("KDM para ", "KDM for ") + rcpt + tr(" desde DKDM, válida ", " from DKDM, valid ") + r.notBefore + tr(" a ", " to ") + r.notAfter + ", " + std::to_string(r.keys.size()) + tr(" clave(s)", " key(s)");
    if (!r.certWarning.empty()) info += tr("\nAVISO: ", "\nWARNING: ") + r.certWarning;
    return true;
}

static const wchar_t* const kSignerFiles[] = {L"root.pem", L"intermediate.pem", L"leaf.pem", L"leaf.key.pem"};

// Copies the current chain aside; nothing is ever overwritten without a copy.
static bool BackupSigner(std::string& err) {
    const std::wstring dir = SignerFolder();
    if (GetFileAttributesW((dir + L"\\leaf.key.pem").c_str()) == INVALID_FILE_ATTRIBUTES) return true;
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t stamp[40];
    swprintf(stamp, 40, L"-backup-%04d%02d%02d-%02d%02d%02d-%03d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    const std::wstring to = dir + stamp;
    SHCreateDirectoryExW(nullptr, to.c_str(), nullptr);
    for (const wchar_t* f : kSignerFiles)
        if (!CopyFileW((dir + L"\\" + f).c_str(), (to + L"\\" + f).c_str(), TRUE)) { err = tr("no se puede guardar la copia de la cadena anterior", "cannot keep a copy of the previous chain"); return false; }
    return true;
}

bool ExportSignerChain(const std::wstring& dir, std::string& err) {
    Signer s;
    if (!LoadOrCreateSigner(s, false, err)) return false;
    for (const wchar_t* f : kSignerFiles)
        if (!CopyFileW((SignerFolder() + L"\\" + f).c_str(), (dir + L"\\" + f).c_str(), TRUE)) {
            err = tr("no se puede copiar (¿ya existe en el destino?): ", "cannot copy (already in the destination?): ") + WideToUtf8(f);
            return false;
        }
    return true;
}

bool ImportSignerChain(const std::wstring& dir, std::string& err) {
    std::vector<Bytes> r, i, l;
    Bytes k;
    CertInfo root, inter, leaf;
    std::shared_ptr<RsaPrivateKey> key;
    if (!LoadCertificates(dir + L"\\root.pem", r, err) || !LoadCertificates(dir + L"\\intermediate.pem", i, err) || !LoadCertificates(dir + L"\\leaf.pem", l, err) ||
        !ParseCertificate(r[0], root, err) || !ParseCertificate(i[0], inter, err) || !ParseCertificate(l[0], leaf, err))
        return false;
    if (!ReadAll(dir + L"\\leaf.key.pem", k)) { err = tr("falta leaf.key.pem", "leaf.key.pem is missing"); return false; }
    const auto blocks = PemBlocks(std::string(k.begin(), k.end()));
    if (blocks.empty() || !Pkcs1ToKey(blocks[0].second, key, err)) { if (err.empty()) err = tr("clave privada ilegible (se espera RSA PKCS#1 sin contraseña)", "unreadable private key (unencrypted RSA PKCS#1 expected)"); return false; }
    if (!VerifyCertSignedBy(leaf, inter) || !VerifyCertSignedBy(inter, root)) { err = tr("los certificados no forman una cadena", "the certificates do not form a chain"); return false; }
    if (key->n != leaf.modulus) { err = tr("la clave privada no corresponde al certificado hoja", "the private key does not match the leaf certificate"); return false; }
    if (!BackupSigner(err)) return false;
    SHCreateDirectoryExW(nullptr, SignerFolder().c_str(), nullptr);
    for (const wchar_t* f : kSignerFiles)
        if (!CopyFileW((dir + L"\\" + f).c_str(), (SignerFolder() + L"\\" + f).c_str(), FALSE)) { err = tr("no se puede copiar ", "cannot copy ") + WideToUtf8(f); return false; }
    return true;
}

bool ReplaceSigner(Signer& out, std::string& err) {
    return BackupSigner(err) && LoadOrCreateSigner(out, true, err);
}

bool WriteZipStore(const std::wstring& zipPath, const std::vector<std::pair<std::wstring, std::string>>& files, std::string& err) {
    std::string body, dir;
    auto put16 = [](std::string& s, uint32_t v) { s += (char)v; s += (char)(v >> 8); };
    auto put32 = [&](std::string& s, uint32_t v) { put16(s, v); put16(s, v >> 16); };
    for (const auto& f : files) {
        Bytes data;
        if (!ReadAll(f.first, data)) { err = tr("no se puede leer ", "cannot read ") + WideToUtf8(f.first); return false; }
        uint32_t crc = 0xFFFFFFFFu;
        for (uint8_t b : data) {
            crc ^= b;
            for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
        }
        crc = ~crc;
        const uint32_t at = (uint32_t)body.size(), n = (uint32_t)data.size(), len = (uint32_t)f.second.size();
        put32(body, 0x04034b50); put16(body, 20); put16(body, 0x800); put16(body, 0); put16(body, 0); put16(body, 0x21);
        put32(body, crc); put32(body, n); put32(body, n); put16(body, len); put16(body, 0);
        body += f.second;
        body.append(data.begin(), data.end());
        put32(dir, 0x02014b50); put16(dir, 20); put16(dir, 20); put16(dir, 0x800); put16(dir, 0); put16(dir, 0); put16(dir, 0x21);
        put32(dir, crc); put32(dir, n); put32(dir, n); put16(dir, len); put16(dir, 0); put16(dir, 0); put16(dir, 0); put16(dir, 0); put32(dir, 0);
        put32(dir, at);
        dir += f.second;
    }
    std::string end;
    put32(end, 0x06054b50); put16(end, 0); put16(end, 0); put16(end, (uint32_t)files.size()); put16(end, (uint32_t)files.size());
    put32(end, (uint32_t)dir.size()); put32(end, (uint32_t)body.size()); put16(end, 0);
    if (!WriteAll(zipPath, body + dir + end)) { err = tr("no se puede escribir ", "cannot write ") + WideToUtf8(zipPath); return false; }
    return true;
}

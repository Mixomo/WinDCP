// Certificates, RSA and XML signatures for encrypted DCPs: a self-made SMPTE 430-2 style certificate chain
// (root -> intermediate -> content signer), signed CPL/PKL, and KDM (SMPTE 430-1 / 430-3) generation for a
// recipient certificate. Everything uses Windows CNG (BCrypt); no external crypto library.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using Bytes = std::vector<uint8_t>;

Bytes Sha1(const Bytes& data);
Bytes Sha256(const Bytes& data);
std::string Base64(const Bytes& data);               // single line
Bytes FromBase64(const std::string& text);
std::string HexString(const Bytes& data);
bool FromHex(const std::string& hex, Bytes& out);
Bytes RandomBytes(size_t n);

// A parsed X.509 certificate (only what a DCP needs).
struct CertInfo {
    Bytes der;
    Bytes serial;               // big-endian
    std::string serialDecimal;
    std::string issuer;         // RFC 2253 style, most specific first
    std::string subject;
    Bytes modulus, exponent;
    Bytes keyBits;              // SubjectPublicKey (RSAPublicKey DER), thumbprint of the key
    std::string thumbprint;     // base64 SHA-1 of the whole certificate (DCI "thumbprint")
    std::string validFrom, validTo;   // "YYYY-MM-DDTHH:MM:SS", UTC
    std::string subjectCommonName;
    Bytes tbs;                  // the signed part (TBSCertificate, DER)
    Bytes signature;            // signature value
};
bool ParseCertificate(const Bytes& der, CertInfo& out, std::string& err);
// PEM (one or more certificates) or a single DER file.
bool LoadCertificates(const std::wstring& path, std::vector<Bytes>& ders, std::string& err);

struct RsaPrivateKey;       // opaque, holds a CNG key handle
struct Signer {
    Bytes leafDer, intermediateDer, rootDer;
    CertInfo leaf, intermediate, root;
    std::shared_ptr<RsaPrivateKey> key;
};

// Loads the signer chain from %APPDATA%\WinDCP\certs, creating it the first time (or when `renew` is set).
bool LoadOrCreateSigner(Signer& out, bool renew, std::string& err);
// Copies the chain and its private key (root.pem, intermediate.pem, leaf.pem, leaf.key.pem) to or from a folder. Import and
// ReplaceSigner keep the previous chain in a "certs-backup-<time>" folder beside the current one.
bool ExportSignerChain(const std::wstring& dir, std::string& err);
bool ImportSignerChain(const std::wstring& dir, std::string& err);
bool ReplaceSigner(Signer& out, std::string& err);   // a new chain

// A ZIP file (stored, without compression) of the given files under the given names.
bool WriteZipStore(const std::wstring& zipPath, const std::vector<std::pair<std::wstring, std::string>>& files, std::string& err);
std::wstring SignerFolder();

// RSA-SHA256 (PKCS#1 v1.5) with the signer's key.
bool SignSha256(const Signer& s, const Bytes& data, Bytes& sig, std::string& err);

// XML signature (enveloped, SMPTE 430-3): `head` is the whole document up to the place of the Signature
// element, `tail` the rest (starting with the closing root tag). `nsDecl` is the root's namespace declarations,
// e.g. ` xmlns="..." xmlns:dsig="http://www.w3.org/2000/09/xmldsig#"`. Returns the Signature element text.
std::string SignEnveloped(const std::string& head, const std::string& tail, const std::string& nsDecl, const Signer& s, bool interop = false);   // Interop signs with RSA-SHA1
// The <Signer> element required in a signed CPL/PKL (indented by two spaces).
std::string SignerElement(const Signer& s);
bool SignerValidNow(const Signer& s, std::string& err);   // whole chain within its validity dates

// One content key of a DCP.
struct ContentKey {
    std::string type;           // MDIK picture, MDAK sound, MDSK subtitles
    Bytes keyId;                // 16 bytes
    Bytes key;                  // 16 bytes
};

struct KdmRequest {
    Bytes cplId;                // 16 bytes
    std::string contentTitle;
    std::string annotation;
    std::vector<ContentKey> keys;
    std::wstring recipientCertPath;
    Bytes recipientDer;                  // alternative to the path: the certificate itself
    std::string notBefore, notAfter;     // "YYYY-MM-DDTHH:MM:SS+00:00"
    bool forensicMarkPicture = true;     // false adds the "disable picture marking" flag
    bool forensicMarkAudio = true;       // false adds the "disable audio marking above channel 10" flag
    bool signLanguage = false;           // the DCP has sign language video in channel 15: never mark that channel (ISDCF Doc 13)
    mutable std::string certWarning;     // filled by BuildKdm: the recipient certificate is expired or about to expire
};
bool BuildKdm(const KdmRequest& r, const Signer& signer, std::string& xml, std::string& recipientName, std::string& err);
// Empty when the recipient certificate is good for a KDM from `from` to `to` ("YYYY-MM-DD..."; empty = not checked);
// otherwise why not: already expired, not valid yet, expiring before the KDM ends or within six months.
std::string CertificateValidityWarning(const CertInfo& c, const std::string& from, const std::string& to);
std::string RecipientCertWarning(const std::wstring& certPath, const std::string& from = std::string(), const std::string& to = std::string());

// Sidecar written next to an encrypted DCP: <folder>_KEYS.txt (never inside the package).
bool WriteKeyFile(const std::wstring& path, const Bytes& cplId, const std::string& title, const std::vector<ContentKey>& keys, std::string& err);
bool ReadKeyFile(const std::wstring& path, Bytes& cplId, std::string& title, std::vector<ContentKey>& keys, std::string& err);
std::wstring KeyFilePathFor(const std::wstring& dcpFolder);

// "2026-12-20" or "2026-12-20T18:30" (UTC) -> "2026-12-20T18:30:00+00:00".
// `utcOffsetMin` is the cinema's offset from UTC in minutes (e.g. 120 = +02:00): the time is read as that cinema's local time
// and written with its offset ("2026-12-20T18:30:00+02:00").
bool NormalizeKdmTime(const std::string& in, std::string& out, int utcOffsetMin = 0);
// "+02:00", "-0330", "UTC+5:45", "Z" -> minutes.
bool ParseUtcOffset(const std::string& text, int& minutes);
std::string FormatUtcOffset(int minutes);   // "+02:00"

// Signature checks. A document signed by SignEnveloped() is checked textually (its own layout is canonical);
// documents laid out differently report CannotCheck instead of a false failure.
enum class SigStatus { Ok, CannotCheck, DigestMismatch, BadSignature, BadChain };
SigStatus VerifySignedDocument(const std::string& xml, std::string& detail);
bool VerifyCertSignedBy(const CertInfo& cert, const CertInfo& issuer);

// The content keys of a KDM or DKDM addressed to WinDCP's own certificate.
bool ReadKdmKeys(const std::wstring& path, Bytes& cplId, std::string& title, std::vector<ContentKey>& keys, std::string& err,
                 std::string* validFrom = nullptr, std::string* validTo = nullptr);

// KDM formulation, as DCP-o-matic names them: 0 modified-transitional-1 (default), 1 multiple-modified-transitional-1,
// 2 DCI any, 3 DCI specific. `trusted` are certificates of other trusted devices (formulations 1 and 3 list them).
struct KdmOptions {
    int formulation = 0;
    std::vector<std::wstring> trusted;
    // File name of the KDMs when no output path is given: empty = "<dcp>_KDM_<recipient>". Markers: {title} {cinema} {screen}
    // {recipient} {from} {to}. `outDir` (empty = next to the DCP or DKDM) receives the files.
    std::string nameTemplate, cinema, screen;
    std::wstring outDir;
};
void SetKdmOptions(const KdmOptions& o);   // used by every KDM / DKDM made afterwards

// Keys from a _KEYS.txt file or from a KDM / DKDM addressed to WinDCP (told apart by the content).
bool ReadContentKeys(const std::wstring& path, Bytes& cplId, std::string& title, std::vector<ContentKey>& keys, std::string& err);

// Writes a KDM for an encrypted DCP made by WinDCP (keys come from <folder>_KEYS.txt). `outPath` empty = next to the
// DCP folder. Times are UTC "YYYY-MM-DD" or "YYYY-MM-DDTHH:MM".
bool CreateKdmForDcp(const std::wstring& dcpFolder, const std::wstring& recipientCert, const std::string& from, const std::string& to,
                     bool forensicPicture, bool forensicAudio, std::wstring& outPath, std::string& info, std::string& err, int utcOffsetMin = 0);

// DKDM (distribution KDM): a KDM addressed to WinDCP's own certificate, so the keys can be kept and later turned into KDMs
// for any cinema without the original DCP folder. Valid from 2000 to 2099.
bool CreateDkdmForDcp(const std::wstring& dcpFolder, std::wstring& outPath, std::string& info, std::string& err);
// Opens a DKDM made for WinDCP's certificate and writes a KDM of its keys for a cinema.
bool CreateKdmFromDkdm(const std::wstring& dkdmPath, const std::wstring& recipientCert, const std::string& from, const std::string& to,
                       bool forensicPicture, bool forensicAudio, std::wstring& outPath, std::string& info, std::string& err, int utcOffsetMin = 0);

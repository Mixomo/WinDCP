<#
.SYNOPSIS
  Independent check of an XML signature (CPL, PKL or KDM) with the .NET XMLDSig implementation.
.DESCRIPTION
  Loads the document, validates every reference (inclusive C14N, SHA-1) and the RSA-SHA256 signature against the
  signer certificate (default: WinDCP's content-signer certificate in %APPDATA%\WinDCP\certs\leaf.pem).
  Exit code 0 = valid; also fails if a tampered copy is still reported valid.
#>
param(
    [Parameter(Mandatory = $true)][string]$File,
    [string]$Cert = (Join-Path $env:APPDATA 'WinDCP\certs\leaf.pem')
)
Add-Type -AssemblyName System.Security
$pem = (Get-Content -Raw $Cert) -replace '-----[A-Z ]+-----', '' -replace '\s', ''
$x509 = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 (, [Convert]::FromBase64String($pem))
function Check([string]$text) {
    $doc = New-Object System.Xml.XmlDocument
    $doc.PreserveWhitespace = $true
    $doc.LoadXml($text)
    $ns = New-Object System.Xml.XmlNamespaceManager $doc.NameTable
    $ns.AddNamespace('ds', 'http://www.w3.org/2000/09/xmldsig#')
    $sx = New-Object System.Security.Cryptography.Xml.SignedXml $doc
    $sx.LoadXml($doc.SelectSingleNode('//ds:Signature', $ns))
    return $sx.CheckSignature($x509, $true)
}
$text = [IO.File]::ReadAllText($File, [Text.Encoding]::UTF8)
$ok = Check $text
$tampered = Check ($text -replace '<(AnnotationText|MessageType|MessageId)>', '<$1>X')
Write-Host ("{0}: signature {1}; tampered copy {2}" -f (Split-Path $File -Leaf), $(if ($ok) { 'VALID' } else { 'INVALID' }), $(if ($tampered) { 'STILL VALID (bad)' } else { 'rejected' }))
if ($ok -and -not $tampered) { exit 0 } else { exit 1 }

$ErrorActionPreference = 'Stop'
$identityPath = Join-Path $PSScriptRoot 'LocalTlsIdentity.h'
if (Test-Path -LiteralPath $identityPath) {
    $existing = Get-Content -LiteralPath $identityPath -Raw
    $publicCertificate = [regex]::Match($existing, '(?s)-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----')
    if (!$publicCertificate.Success) { throw 'The existing identity contains no certificate.' }
    $publicCertificate.Value | & openssl x509 -noout -fingerprint -sha256
    if ($LASTEXITCODE -ne 0) { throw 'Could not read the existing fingerprint.' }
    return
}

$keyFile = New-TemporaryFile
try {
    $certificate = & openssl req -config NUL -new -x509 -sha256 -days 3650 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -noenc -keyout $keyFile.FullName -subj '/CN=SmartHome Relay'
    if ($LASTEXITCODE -ne 0) { throw 'Could not generate the device TLS identity.' }
    $privateKey = Get-Content -LiteralPath $keyFile.FullName
} finally {
    Remove-Item -LiteralPath $keyFile.FullName
}
$fingerprint = $certificate | & openssl x509 -noout -fingerprint -sha256
if ($LASTEXITCODE -ne 0) { throw 'Could not read the certificate fingerprint.' }

$header = @"
#pragma once
static const char deviceCertificate[] = R"PEM($($certificate -join "`n")
)PEM";
static const char devicePrivateKey[] = R"PEM($($privateKey -join "`n")
)PEM";
"@
Set-Content -LiteralPath $identityPath -Value $header -Encoding ascii
Write-Output $fingerprint

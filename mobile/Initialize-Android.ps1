$ErrorActionPreference = 'Stop'
Push-Location -LiteralPath $PSScriptRoot
try {
    & flutter create --empty --platforms=android --org com.smarthome --project-name smart_home .
    if ($LASTEXITCODE -ne 0) { throw 'Flutter could not create the Android project.' }

    $manifestPath = Join-Path $PSScriptRoot 'android/app/src/main/AndroidManifest.xml'
    [xml]$manifest = Get-Content -LiteralPath $manifestPath -Raw
    $android = 'http://schemas.android.com/apk/res/android'
    $permissions = @(
        @{ name = 'INTERNET' },
        @{ name = 'CAMERA' },
        @{ name = 'BLUETOOTH_SCAN'; usesPermissionFlags = 'neverForLocation' },
        @{ name = 'BLUETOOTH_CONNECT' },
        @{ name = 'BLUETOOTH'; maxSdkVersion = '30' },
        @{ name = 'BLUETOOTH_ADMIN'; maxSdkVersion = '30' },
        @{ name = 'ACCESS_COARSE_LOCATION'; maxSdkVersion = '28' },
        @{ name = 'ACCESS_FINE_LOCATION'; maxSdkVersion = '30' }
    )
    foreach ($permission in $permissions) {
        $fullName = "android.permission.$($permission.name)"
        $present = $manifest.SelectNodes('/manifest/uses-permission') |
            Where-Object { $_.GetAttribute('name', $android) -eq $fullName }
        if ($present) { continue }
        $entry = $manifest.CreateElement('uses-permission')
        foreach ($key in $permission.Keys) {
            $attribute = $manifest.CreateAttribute('android', $key, $android)
            $attribute.Value = if ($key -eq 'name') { $fullName } else { $permission[$key] }
            [void]$entry.Attributes.Append($attribute)
        }
        [void]$manifest.DocumentElement.PrependChild($entry)
    }
    $manifest.Save($manifestPath)
} finally {
    Pop-Location
}

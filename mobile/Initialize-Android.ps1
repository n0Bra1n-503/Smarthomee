$ErrorActionPreference = 'Stop'
Push-Location -LiteralPath $PSScriptRoot
try {
    & flutter create --empty --platforms=android --org com.smarthome --project-name smart_home .
    if ($LASTEXITCODE -ne 0) { throw 'Flutter could not create the Android project.' }

    $manifestPath = Join-Path $PSScriptRoot 'android/app/src/main/AndroidManifest.xml'
    [xml]$manifest = Get-Content -LiteralPath $manifestPath -Raw
    $android = 'http://schemas.android.com/apk/res/android'
    $permission = 'android.permission.INTERNET'
    $present = $manifest.SelectNodes('/manifest/uses-permission') |
        Where-Object { $_.GetAttribute('name', $android) -eq $permission }
    if (!$present) {
        $entry = $manifest.CreateElement('uses-permission')
        $attribute = $manifest.CreateAttribute('android', 'name', $android)
        $attribute.Value = $permission
        [void]$entry.Attributes.Append($attribute)
        [void]$manifest.DocumentElement.PrependChild($entry)
        $manifest.Save($manifestPath)
    }
} finally {
    Pop-Location
}

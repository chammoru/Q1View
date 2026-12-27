# Metadata-only recovery. Never edit or delete someone else's pending submission.
$ErrorActionPreference = 'Stop'
$listing = & "$PSScriptRoot/Get-StoreListing.ps1"
if ($env:VERSION -notmatch '^\d+\.\d+\.\d+$' -or $env:EXPECTED -notmatch '^\d+$' -or
    $env:PRODUCT -notmatch '^[a-zA-Z0-9]+$') { throw 'Invalid version, submission or product ID' }
$changelog = Get-Content "$PSScriptRoot/../CHANGELOG.md" -Raw -Encoding utf8
$version = [regex]::Escape($env:VERSION)
$notes = [regex]::Match($changelog, "(?ms)^## \[$version\] [^\n]*\n(.*?)(?=^---\s*$)").Groups[1].Value.Trim()
if (!$notes -or $notes.Length -gt 1500) { throw 'Missing or oversized release notes' }

$token = Invoke-RestMethod -Method Post -Uri "https://login.microsoftonline.com/$env:TENANT/oauth2/token" -Body @{
    grant_type = 'client_credentials'
    resource = 'https://manage.devcenter.microsoft.com'
    client_id = $env:CLIENT
    client_secret = $env:CLIENT_SECRET
}
$headers = @{ Authorization = "Bearer $($token.access_token)" }
$uri = "https://manage.devcenter.microsoft.com/v1.0/my/applications/$env:PRODUCT"
$app = Invoke-RestMethod -Headers $headers -Uri $uri
if ($app.pendingApplicationSubmission.id -or $app.lastPublishedApplicationSubmission.id -ne $env:EXPECTED) {
    throw "Refusing to replace a pending or unexpected submission. Published: $($app.lastPublishedApplicationSubmission.id); pending: $($app.pendingApplicationSubmission.id)"
}
$published = Invoke-RestMethod -Headers $headers -Uri "$uri/submissions/$env:EXPECTED"
$english = $published.listings.'en-us'.baseListing
if (!$english) { throw 'Published English listing not found' }
if ($english.description -ceq $listing.Description -and $english.shortDescription -ceq $listing.ShortDescription -and
    $english.releaseNotes -ceq $notes) { Write-Host 'Already up to date'; return }
# The ingestion API requires JSON content type even on bodyless POSTs.
$draft = Invoke-RestMethod -Headers $headers -Uri "$uri/submissions" -Method Post -ContentType 'application/json'
if (!$draft.id) { throw 'No new submission ID returned' }
Write-Host "Created listing submission $($draft.id)"
$target = "$uri/submissions/$($draft.id)"
$base = $draft.listings.'en-us'.baseListing
if (!$base) { throw 'English listing not found' }
$base.description = $listing.Description
$base.shortDescription = $listing.ShortDescription
$base.releaseNotes = $notes
$body = ConvertTo-Json -InputObject $draft -Depth 100 -Compress
$updated = Invoke-RestMethod -Headers $headers -Method Put -Uri $target -ContentType 'application/json; charset=utf-8' -Body $body
$result = $updated.listings.'en-us'.baseListing
if ($result.description -cne $listing.Description -or $result.shortDescription -cne $listing.ShortDescription -or
    $result.releaseNotes -cne $notes) { throw 'Store did not retain the requested listing text' }
Invoke-RestMethod -Headers $headers -Uri "$target/commit" -Method Post -ContentType 'application/json' | Out-Null
Write-Host "Submitted listing for $env:VERSION ($($listing.Description.Length) characters)"

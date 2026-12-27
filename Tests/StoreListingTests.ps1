$ErrorActionPreference = 'Stop'
$read = "$PSScriptRoot/../build/Get-StoreListing.ps1"
$file = New-TemporaryFile
try {
    $text = (Get-Content "$PSScriptRoot/../docs/STORE_LISTING.md" -Encoding utf8) -join "`n"
    $current = & $read
    foreach ($field in 'Description', 'ShortDescription') {
        $limit = if ($field -eq 'Description') { 10000 } else { 256 }
        foreach ($size in $limit, ($limit + 1)) {
            $text.Replace($current.$field, ('x' * $size)) | Set-Content $file -Encoding utf8
            try {
                $null = & $read $file
                if ($size -gt $limit) { throw "Accepted oversized $field" }
            } catch {
                if ($size -le $limit -or $_.Exception.Message -notlike "$field length $size *") { throw }
            }
        }
    }
} finally {
    Remove-Item -LiteralPath $file.FullName
}

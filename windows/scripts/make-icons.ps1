# Packs the PNGs that packaging/make-icons.sh generates into windows/app/Assets/waddle.ico.
# Rerun this when the logo changes.
. "$PSScriptRoot\common.ps1"

$sizes = 16, 24, 32, 48, 64, 128, 256
$icons = Join-Path $RepoRoot 'data\icons\hicolor'
$images = foreach ($size in $sizes) {
    $path = Join-Path $icons "${size}x${size}\apps\io.github.moeMohammad.Waddle.png"
    [pscustomobject]@{ Size = $size; Bytes = [IO.File]::ReadAllBytes($path) }
}

$output = New-Object IO.MemoryStream
$writer = New-Object IO.BinaryWriter $output
# ICONDIR: reserved, type 1 (icon), image count.
$writer.Write([uint16]0)
$writer.Write([uint16]1)
$writer.Write([uint16]$images.Count)

$headerSize = 6
$entrySize = 16
$offset = $headerSize + $entrySize * $images.Count
foreach ($image in $images) {
    # ICONDIRENTRY. A size of 0 means 256. An ICO can hold PNGs directly.
    $writer.Write([byte]($image.Size % 256))
    $writer.Write([byte]($image.Size % 256))
    $writer.Write([byte]0)        # no palette
    $writer.Write([byte]0)        # reserved
    $writer.Write([uint16]1)      # colour planes
    $writer.Write([uint16]32)     # bits per pixel
    $writer.Write([uint32]$image.Bytes.Length)
    $writer.Write([uint32]$offset)
    $offset += $image.Bytes.Length
}
foreach ($image in $images) { $writer.Write($image.Bytes) }
$writer.Flush()

$assets = Join-Path $WindowsRoot 'app\Assets'
New-Item -ItemType Directory -Force $assets | Out-Null
[IO.File]::WriteAllBytes((Join-Path $assets 'waddle.ico'), $output.ToArray())
Write-Host 'Wrote windows\app\Assets\waddle.ico'

# Luminosité approximative de captures BMP (échantillonnage 16x12), pour détecter un écran noir sans ouvrir l'image.
param([Parameter(Mandatory = $true, ValueFromRemainingArguments = $true)][string[]]$Files)
Add-Type -AssemblyName System.Drawing
foreach ($f in $Files) {
    $p = (Resolve-Path $f).Path
    $i = [System.Drawing.Image]::FromFile($p)
    $b = New-Object System.Drawing.Bitmap($i, 64, 48)
    $sum = 0
    for ($x = 0; $x -lt 64; $x += 4) { for ($y = 0; $y -lt 48; $y += 4) { $c = $b.GetPixel($x, $y); $sum += $c.R + $c.G + $c.B } }
    "$(Split-Path $p -Leaf) luminosite=$sum"
    $i.Dispose()
}

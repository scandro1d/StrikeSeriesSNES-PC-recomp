# Makes the Windows icons from the PNGs in res\ (no extra software needed):
#   res\builder.png -> res\builder.ico (builder.exe)
#   res\strike.png  -> res\strike.ico  (StrikeCollection.exe)
# Each .ico holds PNG images at 16..256 px, resized with high-quality bicubic filtering.
Add-Type -AssemblyName System.Drawing
$res = Join-Path $PSScriptRoot '..\res'
$sizes = 16, 24, 32, 48, 64, 128, 256
foreach ($name in 'builder', 'strike') {
  $src = [System.Drawing.Image]::FromFile((Resolve-Path (Join-Path $res "$name.png")))
  $pngs = @()
  foreach ($s in $sizes) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.CompositingQuality = [System.Drawing.Drawing2D.CompositingQuality]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)
    $g.DrawImage($src, 0, 0, $s, $s)
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    $pngs += , $ms.ToArray()
  }
  $src.Dispose()
  $out = New-Object System.IO.MemoryStream
  $w = New-Object System.IO.BinaryWriter $out
  $w.Write([UInt16]0); $w.Write([UInt16]1); $w.Write([UInt16]$sizes.Count)
  $offset = 6 + 16 * $sizes.Count
  for ($i = 0; $i -lt $sizes.Count; $i++) {
    $s = $sizes[$i]; $d = if ($s -ge 256) { 0 } else { $s }
    $w.Write([Byte]$d); $w.Write([Byte]$d); $w.Write([Byte]0); $w.Write([Byte]0)
    $w.Write([UInt16]1); $w.Write([UInt16]32)
    $w.Write([UInt32]$pngs[$i].Length); $w.Write([UInt32]$offset)
    $offset += $pngs[$i].Length
  }
  foreach ($p in $pngs) { $w.Write($p) }
  $w.Flush()
  [System.IO.File]::WriteAllBytes((Join-Path $res "$name.ico"), $out.ToArray())
  Write-Host "wrote res\$name.ico"
}

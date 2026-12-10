#!/bin/bash
# vf4-nx: icon.jpg (256x256 JPEG, the .nro's icon) from any image (png, jpg,
# webp is not read by System.Drawing). The picture is fitted whole into the
# square, centred on black, with its proportions kept.
#   tools/make_icon.sh /path/to/picture.png
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
[ -f "$1" ] || { echo "usage: tools/make_icon.sh image"; exit 1; }
IN=$(wslpath -w "$1")
OUT=$(wslpath -w "$ROOT/icon.jpg")
powershell.exe -NoProfile -Command "
Add-Type -AssemblyName System.Drawing
\$s = [System.Drawing.Image]::FromFile('$IN')
\$d = New-Object System.Drawing.Bitmap 256, 256
\$g = [System.Drawing.Graphics]::FromImage(\$d)
\$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
\$g.Clear([System.Drawing.Color]::Black)
\$k = [Math]::Min(256.0 / \$s.Width, 256.0 / \$s.Height)
\$w = [int](\$s.Width * \$k); \$h = [int](\$s.Height * \$k)
\$g.DrawImage(\$s, [int]((256 - \$w) / 2), [int]((256 - \$h) / 2), \$w, \$h)
\$c = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() | Where-Object { \$_.MimeType -eq 'image/jpeg' }
\$p = New-Object System.Drawing.Imaging.EncoderParameters 1
\$p.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter ([System.Drawing.Imaging.Encoder]::Quality), 95L
\$d.Save('$OUT', \$c, \$p)
\$s.Dispose(); \$d.Dispose()
"
file "$ROOT/icon.jpg"

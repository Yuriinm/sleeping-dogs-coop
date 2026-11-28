# Desenha as imagens do assistente do instalador (arte propria, nada do jogo):
#   build\instalador_img\lateral.bmp  (328x628, a faixa da esquerda; o Inno reduz para 164x314 em 100%)
#   build\instalador_img\pequena.bmp  (110x110, o canto de cima a direita)
param([string]$Saida = (Join-Path (Split-Path $PSScriptRoot -Parent) 'build\instalador_img'))
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force $Saida | Out-Null

function Fonte([string[]]$nomes, [float]$tam, [System.Drawing.FontStyle]$estilo) {
    $instaladas = (New-Object System.Drawing.Text.InstalledFontCollection).Families | ForEach-Object { $_.Name }
    foreach ($n in $nomes) { if ($instaladas -contains $n) { return New-Object System.Drawing.Font($n, $tam, $estilo, [System.Drawing.GraphicsUnit]::Pixel) } }
    return New-Object System.Drawing.Font('Arial', $tam, $estilo, [System.Drawing.GraphicsUnit]::Pixel)
}

function Pincelada($g, [System.Drawing.Color]$cor, [float]$largura, [float[]]$p) {
    $caneta = New-Object System.Drawing.Pen($cor, $largura)
    $caneta.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
    $caneta.EndCap = [System.Drawing.Drawing2D.LineCap]::Triangle
    $g.DrawBezier($caneta, $p[0], $p[1], $p[2], $p[3], $p[4], $p[5], $p[6], $p[7])
    $caneta.Dispose()
}

function Rgb([int]$a, [int]$r, [int]$g, [int]$b) { [System.Drawing.Color]::FromArgb($a, $r, $g, $b) }

# ---------------------------------------------------------------- lateral
$w = 328; $h = 628
$bmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = 'AntiAlias'; $g.TextRenderingHint = 'AntiAliasGridFit'
$fundo = New-Object System.Drawing.Drawing2D.LinearGradientBrush((New-Object System.Drawing.Point(0, 0)), (New-Object System.Drawing.Point(0, $h)), (Rgb 255 18 12 10), (Rgb 255 46 14 10))
$g.FillRectangle($fundo, 0, 0, $w, $h)
# pinceladas de tinta (um traco de dragao estilizado)
Pincelada $g (Rgb 70 210 70 40) 46 @(-20, 120, 140, 40, 220, 260, 360, 180)
Pincelada $g (Rgb 110 225 85 45) 22 @(-10, 150, 120, 80, 230, 280, 350, 210)
Pincelada $g (Rgb 90 240 120 60) 10 @(20, 300, 120, 220, 200, 420, 340, 330)
Pincelada $g (Rgb 60 200 50 35) 34 @(-30, 470, 90, 380, 260, 560, 360, 470)
Pincelada $g (Rgb 120 245 140 70) 5 @(40, 200, 130, 150, 190, 330, 300, 260)
$rnd = New-Object System.Random(7)
for ($i = 0; $i -lt 40; $i++) {
    $r = $rnd.Next(2, 9); $x = $rnd.Next(0, $w); $y = $rnd.Next(60, 560)
    $g.FillEllipse((New-Object System.Drawing.SolidBrush((Rgb $rnd.Next(40, 140) 220 80 45))), $x, $y, $r, $r)
}
# escurece o pe para o texto
$pe = New-Object System.Drawing.Drawing2D.LinearGradientBrush((New-Object System.Drawing.Point(0, 380)), (New-Object System.Drawing.Point(0, $h)), (Rgb 0 10 7 6), (Rgb 235 10 7 6))
$g.FillRectangle($pe, 0, 380, $w, $h - 380)
$fmt = New-Object System.Drawing.StringFormat; $fmt.Alignment = 'Center'
$g.DrawString('SLEEPING DOGS', (Fonte @('Segoe UI Semibold', 'Segoe UI') 30 'Regular'), (New-Object System.Drawing.SolidBrush((Rgb 255 210 200 190))), [single]($w / 2), [single]455, $fmt)
$g.DrawString('CO-OP', (Fonte @('Impact', 'Arial Black') 104 'Regular'), (New-Object System.Drawing.SolidBrush((Rgb 255 255 255 255))), [single]($w / 2), [single]488, $fmt)
$g.FillRectangle((New-Object System.Drawing.SolidBrush((Rgb 255 225 85 45))), 104, 608, 120, 4)
$g.Dispose()
$bmp.Save((Join-Path $Saida 'lateral.bmp'), [System.Drawing.Imaging.ImageFormat]::Bmp)
$bmp.Dispose()

# ---------------------------------------------------------------- pequena
$s = 110
$bmp = New-Object System.Drawing.Bitmap($s, $s, [System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.SmoothingMode = 'AntiAlias'; $g.TextRenderingHint = 'AntiAliasGridFit'
$g.Clear([System.Drawing.Color]::White)
$g.FillEllipse((New-Object System.Drawing.SolidBrush((Rgb 255 24 14 11))), 4, 4, $s - 8, $s - 8)
Pincelada $g (Rgb 150 225 85 45) 12 @(10, 70, 35, 20, 75, 95, 102, 40)
$fmt = New-Object System.Drawing.StringFormat; $fmt.Alignment = 'Center'; $fmt.LineAlignment = 'Center'
$g.DrawString("CO`nOP", (Fonte @('Impact', 'Arial Black') 34 'Regular'), (New-Object System.Drawing.SolidBrush((Rgb 255 255 255 255))), (New-Object System.Drawing.RectangleF(0, 2, $s, $s)), $fmt)
$g.Dispose()
$bmp.Save((Join-Path $Saida 'pequena.bmp'), [System.Drawing.Imaging.ImageFormat]::Bmp)
$bmp.Dispose()
Write-Host "OK: imagens em $Saida"

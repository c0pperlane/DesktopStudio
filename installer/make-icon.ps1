param([string]$Output=(Join-Path $PSScriptRoot 'studio.ico'))
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$images=@()
foreach($n in @(16,20,24,32,48,64,128,256)){
    $bmp=[Drawing.Bitmap]::new($n,$n,[Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g=[Drawing.Graphics]::FromImage($bmp);$g.Clear([Drawing.Color]::Transparent)
    $base=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(255,39,39,39))
    $edge=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(255,219,219,219))
    $light=[Drawing.SolidBrush]::new([Drawing.Color]::FromArgb(255,245,245,245))
    try{
        $pad=[int][Math]::Max(1,[Math]::Round($n/16))
        $g.FillRectangle($edge,$pad,$pad,$n-2*$pad,$n-2*$pad)
        $g.FillRectangle($base,2*$pad,2*$pad,$n-4*$pad,$n-4*$pad)
        $g.FillRectangle($light,3*$pad,4*$pad,$n-6*$pad,[Math]::Max(1,$pad))
        $g.FillRectangle($edge,3*$pad,6*$pad,2*$pad,$n-9*$pad)
        $mem=[IO.MemoryStream]::new()
        try{$bmp.Save($mem,[Drawing.Imaging.ImageFormat]::Png);$images+=,[pscustomobject]@{size=$n;bytes=$mem.ToArray()}}finally{$mem.Dispose()}
    }finally{$light.Dispose();$edge.Dispose();$base.Dispose();$g.Dispose();$bmp.Dispose()}
}
$stream=[IO.File]::Create($Output);$writer=[IO.BinaryWriter]::new($stream)
try{
    $writer.Write([uint16]0);$writer.Write([uint16]1);$writer.Write([uint16]$images.Length)
    $offset=6+16*$images.Length
    foreach($img in $images){
        $d=[byte]($img.size%256);$writer.Write($d);$writer.Write($d);$writer.Write([byte]0);$writer.Write([byte]0)
        $writer.Write([uint16]1);$writer.Write([uint16]32);$writer.Write([uint32]$img.bytes.Length);$writer.Write([uint32]$offset)
        $offset+=$img.bytes.Length
    }
    foreach($img in $images){$writer.Write([byte[]]$img.bytes)}
}finally{$writer.Dispose();$stream.Dispose()}


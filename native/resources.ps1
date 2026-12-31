# 从仓库已有图标生成多分辨率资源，避免用一个大图标在高低缩放间反复采样。
Add-Type -AssemblyName System.Drawing
$png = [Drawing.Image]::FromFile((Join-Path $repo 'winres\icon.png'))
$sizes = @(16,20,24,32,48,64,256)
$images = [Collections.Generic.List[byte[]]]::new()
try {
    foreach ($size in $sizes) {
        if ($size -eq 256) {
            $images.Add([IO.File]::ReadAllBytes((Join-Path $repo 'winres\icon.png')))
            continue
        }
        $bitmap = [Drawing.Bitmap]::new($size,$size)
        $surface = [Drawing.Graphics]::FromImage($bitmap)
        $stream = [IO.MemoryStream]::new()
        try {
            $surface.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
            $surface.PixelOffsetMode = [Drawing.Drawing2D.PixelOffsetMode]::HighQuality
            $surface.DrawImage($png,0,0,$size,$size)
            $bitmap.Save($stream,[Drawing.Imaging.ImageFormat]::Png)
            $images.Add($stream.ToArray())
        } finally {
            $stream.Dispose()
            $surface.Dispose()
            $bitmap.Dispose()
        }
    }
} finally { $png.Dispose() }

$ico = [IO.BinaryWriter]::new([IO.File]::Create((Join-Path $obj 'hostsdock.ico')))
try {
    $ico.Write([uint16]0)
    $ico.Write([uint16]1)
    $ico.Write([uint16]$images.Count)
    $offset = 6 + 16 * $images.Count
    for ($i=0; $i -lt $images.Count; ++$i) {
        $side = [byte]($sizes[$i] % 256)
        $ico.Write($side)
        $ico.Write($side)
        $ico.Write([uint16]0)
        $ico.Write([uint16]1)
        $ico.Write([uint16]32)
        $ico.Write([uint32]$images[$i].Length)
        $ico.Write([uint32]$offset)
        $offset += $images[$i].Length
    }
    foreach ($data in $images) { $ico.Write([byte[]]$data) }
} finally { $ico.Dispose() }

$notices = foreach ($entry in @(@('HostsDock',"$repo\LICENSE"),@('Scintilla 5.7.0',"$sci\License.txt"),@('yyjson 0.13.0',"$json\LICENSE"),@('LLVM',"$tool\LICENSE.TXT"))) {
    $entry[0]
    [IO.File]::ReadAllText($entry[1])
}
[IO.File]::WriteAllText((Join-Path $obj 'licenses.txt'),($notices -join [Environment]::NewLine))
$ver = $Version.Substring(1)
$number = ($ver -split '-')[0].Replace('.',',') + ',0'
$header = @("#define NUMERIC_VERSION $number",('#define VERSION_LABEL "{0}"' -f $ver),('#define DOCK_VERSION "{0}"' -f $Version))
[IO.File]::WriteAllLines((Join-Path $obj 'version.h'),[string[]]$header)
& ($prefix + 'windres.exe') -I $obj -I "$repo\native" -i "$repo\native\app.rc" -o "$obj\resources.o"
if ($LASTEXITCODE) { throw '生成原生资源失败' }

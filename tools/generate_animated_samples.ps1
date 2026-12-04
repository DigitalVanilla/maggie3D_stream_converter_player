param([switch]$Force)

$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path $PSScriptRoot -Parent
$converter = Join-Path $projectRoot 'build/maggie-stream-converter.exe'
if (-not (Test-Path -LiteralPath $converter)) { throw 'Build the converter first with make cli.' }
$culture = [Globalization.CultureInfo]::InvariantCulture
$encoding = [Text.UTF8Encoding]::new($false)
$frameCount = 50
$tau = 2.0 * [Math]::PI
$specs = @(
    @{ Name = 'bending_ribbon'; Prefix = 'ribbon'; Columns = 48; Rows = 8 },
    @{ Name = 'waving_flag'; Prefix = 'flag'; Columns = 32; Rows = 20 }
)

function Get-SamplePosition([string]$name, [double]$u, [double]$v, [double]$phase) {
    if ($name -eq 'bending_ribbon') {
        $across = ($v - 0.5) * 0.8
        $envelope = [Math]::Sin([Math]::PI * $u)
        $twist = 0.6 * [Math]::Sin($tau * $u + $phase)
        return @(
            -2.4 + 4.8 * $u
            1.5 + 0.7 * $envelope * [Math]::Sin($tau * $u - $phase) + $across * [Math]::Cos($twist)
            0.6 * $envelope * [Math]::Cos($tau * $u - $phase) + $across * [Math]::Sin($twist)
        )
    }
    # The envelope is zero at the hoist, keeping the complete left edge fixed.
    $envelope = [Math]::Pow($u, 1.3)
    return @(
        -1.6 + 3.2 * $u
        0.5 + 2.0 * $v - 0.12 * $u + 0.08 * $u * [Math]::Sin(2.0 * $tau * $u - $phase) * [Math]::Sin([Math]::PI * $v)
        0.32 * $envelope * ([Math]::Sin(1.5 * $tau * $u - $phase) + 0.35 * [Math]::Sin($tau * (3.0 * $u + 0.5 * $v) - 2.0 * $phase))
    )
}

# Check every destination before creating either sequence; never remove existing files.
foreach ($spec in $specs) {
    $folder = Join-Path $projectRoot ('samples/' + $spec.Name)
    if ((Test-Path -LiteralPath $folder) -and -not $Force) {
        throw "Sample folder already exists: $folder. Use -Force to regenerate its sample files."
    }
}

foreach ($spec in $specs) {
    $uvLines = [Collections.Generic.List[string]]::new()
    for ($row = 0; $row -le $spec.Rows; $row++) {
        for ($column = 0; $column -le $spec.Columns; $column++) {
            $u = $column / [double]$spec.Columns
            $v = $row / [double]$spec.Rows
            $uvLines.Add('vt ' + $u.ToString('F6', $culture) + ' ' + $v.ToString('F6', $culture))
            $start = Get-SamplePosition $spec.Name $u $v 0.0
            $end = Get-SamplePosition $spec.Name $u $v $tau
            for ($axis = 0; $axis -lt 3; $axis++) {
                if ([Math]::Abs($start[$axis] - $end[$axis]) -gt 1e-10) { throw 'Animation does not loop.' }
            }
        }
    }
    $triangles = [Collections.Generic.List[object]]::new()
    $faceLines = [Collections.Generic.List[string]]::new()
    for ($row = 0; $row -lt $spec.Rows; $row++) {
        for ($column = 0; $column -lt $spec.Columns; $column++) {
            $a = $row * ($spec.Columns + 1) + $column + 1
            $b = $a + 1
            $c = $a + $spec.Columns + 1
            $d = $c + 1
            foreach ($triangle in @(@($a, $b, $d), @($a, $d, $c))) {
                $triangles.Add($triangle)
                $faceLines.Add('f ' + (($triangle | ForEach-Object { "$_/$_" }) -join ' '))
            }
        }
    }
    $folder = Join-Path $projectRoot ('samples/' + $spec.Name)
    New-Item -ItemType Directory -Path $folder -Force | Out-Null
    for ($frame = 0; $frame -lt $frameCount; $frame++) {
        $phase = $tau * $frame / $frameCount
        $positions = [Collections.Generic.List[object]]::new()
        $lines = [Collections.Generic.List[string]]::new()
        $lines.Add("# $($spec.Name): frame $frame of $frameCount; 2 ticks/frame (25 fps); seamless loop")
        for ($row = 0; $row -le $spec.Rows; $row++) {
            for ($column = 0; $column -le $spec.Columns; $column++) {
                $u = $column / [double]$spec.Columns
                $v = $row / [double]$spec.Rows
                $position = Get-SamplePosition $spec.Name $u $v $phase
                $values = @($position | ForEach-Object { $_.ToString('F6', $culture) })
                # Validate the rounded coordinates actually written to the OBJ.
                $rounded = @($values | ForEach-Object { [double]::Parse($_, $culture) })
                foreach ($value in $rounded) {
                    if ([double]::IsNaN($value) -or [double]::IsInfinity($value)) { throw 'Non-finite vertex.' }
                }
                if ($spec.Name -eq 'waving_flag' -and $column -eq 0) {
                    if ($rounded[0] -ne -1.6 -or $rounded[2] -ne 0.0 -or
                        [Math]::Abs($rounded[1] - (0.5 + 2.0 * $v)) -gt 1e-6) { throw 'Flag anchor moved.' }
                }
                $positions.Add($rounded)
                $lines.Add('v ' + ($values -join ' '))
            }
        }
        foreach ($triangle in $triangles) {
            $a = $positions[$triangle[0] - 1]
            $b = $positions[$triangle[1] - 1]
            $c = $positions[$triangle[2] - 1]
            $ab = @(($b[0]-$a[0]), ($b[1]-$a[1]), ($b[2]-$a[2]))
            $ac = @(($c[0]-$a[0]), ($c[1]-$a[1]), ($c[2]-$a[2]))
            $cross = @(($ab[1]*$ac[2]-$ab[2]*$ac[1]), ($ab[2]*$ac[0]-$ab[0]*$ac[2]), ($ab[0]*$ac[1]-$ab[1]*$ac[0]))
            $areaSquared = $cross[0]*$cross[0] + $cross[1]*$cross[1] + $cross[2]*$cross[2]
            if ($areaSquared -lt 1e-12) { throw "Degenerate triangle in frame $frame." }
        }
        $lines.AddRange($uvLines)
        $lines.AddRange($faceLines)
        $filename = '{0}_{1:D3}.obj' -f $spec.Prefix, $frame
        [IO.File]::WriteAllLines((Join-Path $folder $filename), $lines, $encoding)
    }
    $output = Join-Path $folder ($spec.Name + '.mpt')
    & $converter (Join-Path $folder ($spec.Prefix + '_*.obj')) $output --time-per-frame 2 --texture-size 512 --quiet
    if ($LASTEXITCODE -ne 0) { throw "MPT conversion failed: $($spec.Name)" }
    Write-Output "$($spec.Name): $frameCount frames, $($uvLines.Count) vertices, $($triangles.Count) triangles; OBJ and MPT ready."
}

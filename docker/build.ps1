# Build the firmware of one node in Docker, from your private config in local\_esphome.
#
#   docker\build.ps1 [node.yaml] [--config-only] [--upload <ip>]
#
# node.yaml        path inside the repository; defaults to the only YAML in local\_esphome
# --config-only    validate only, no compile
# --upload <ip>    after the build, flash over the air to that address
#
# Results: local\_esphome\firmware\<node>.factory.bin (first flash over USB) and
#          local\_esphome\firmware\<node>.ota.bin (update over Wi-Fi). Everything under local\ is git-ignored.

Set-Location (Split-Path -Parent $PSScriptRoot)

docker info *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "Docker is not running. Please start Docker Desktop and run this again."
    exit 1
}

$node = $null
$rest = @()
for ($i = 0; $i -lt $args.Count; $i++) {
    $a = [string]$args[$i]
    if ($a -eq "--upload") { $rest += $a; $i++; $rest += [string]$args[$i]; continue }
    if ($a.StartsWith("--")) { $rest += $a; continue }
    if (-not $node) { $node = $a.Replace("\", "/") } else { $rest += $a }
}

if (-not $node) {
    $yamls = @(Get-ChildItem "local\_esphome\*.yaml" -ErrorAction SilentlyContinue | Where-Object { $_.Name -ne "secrets.yaml" })
    if ($yamls.Count -ne 1) {
        Write-Host "Put exactly one node YAML in local\_esphome, or pass its path."
        exit 2
    }
    $node = "local/_esphome/" + $yamls[0].Name
}

New-Item -ItemType Directory -Force -Path "local\_esphome\firmware" | Out-Null
docker compose -f docker/compose.yml run --rm build $node @rest
exit $LASTEXITCODE

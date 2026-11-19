# Run the checks in Docker.
#
#   docker\check.ps1 [test|config|compile|all] [--all-examples] [--pull] [--clean-cache]
#
# test      host tests: BTHome parser, and the pure helpers (UUIDs, base64url, RPC frame, NVS record)
# config    esphome config for every example
# compile   esphome compile for door_window (ESP32) and c5_case (RISC-V); --all-examples builds all
# all       the three above (default)

# Not "Stop": docker writes progress lines to stderr, which PowerShell would turn into errors.
Set-Location (Split-Path -Parent $PSScriptRoot)

$passThrough = @()
foreach ($a in $args) {
    switch ($a) {
        "--pull" { docker compose -f docker/compose.yml pull }
        "--clean-cache" {
            docker volume rm esphome-cache shelly-blu-bridge-checks_esphome-build 2>$null | Out-Null
            Write-Host "cache volumes removed; the next compile downloads the toolchains again"
        }
        default { $passThrough += $a }
    }
}
if ($passThrough.Count -eq 0) { $passThrough = @("all") }

docker compose -f docker/compose.yml run --rm esphome @passThrough
exit $LASTEXITCODE

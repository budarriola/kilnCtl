# check_saftyfw_k4_low_on_fault.ps1 -- L-3 source scan: configASSERT and the HardFault handler must drive
# GPIO6 (K4 gate) low with a raw SIO GPIO_OUT_CLR write (0xd0000018, 1u<<6) before spinning, and the
# handler file must be in the build.
$ErrorActionPreference = "Stop"
$saftyDir = Resolve-Path (Join-Path $PSScriptRoot "..")
function Fail([string]$m) { Write-Host "FAILED: $m" -ForegroundColor Red; exit 1 }
$cfg = Get-Content -Raw (Join-Path $saftyDir "FreeRTOSConfig.h")
if ($cfg -notmatch '(?i)SAFTYFW_SIO_GPIO_OUT_CLR_ADDR\s+\(\(volatile uint32_t \*\)0xd0000018u\)') { Fail "FreeRTOSConfig.h lacks the SIO GPIO_OUT_CLR address 0xd0000018" }
if ($cfg -notmatch 'SAFTYFW_K4_GPIO_MASK \(1u << 6\)') { Fail "FreeRTOSConfig.h K4 mask is not 1u << 6" }
if ($cfg -notmatch '(?s)#define configASSERT\(x\).*?\*SAFTYFW_SIO_GPIO_OUT_CLR_ADDR = SAFTYFW_K4_GPIO_MASK;.*?for \(;;\)') { Fail "configASSERT does not clear K4 before spinning" }
$hf = Get-Content -Raw (Join-Path $saftyDir "src\hardfault_k4_low.c")
if ($hf -notmatch '(?s)void isr_hardfault\(void\)\s*\{\s*\*\(volatile uint32_t \*\)0xd0000018u = \(1u << 6\);\s*for \(;;\)') { Fail "isr_hardfault does not clear K4 then spin" }
$cm = Get-Content -Raw (Join-Path $saftyDir "CMakeLists.txt")
if ($cm -notmatch 'src/hardfault_k4_low\.c') { Fail "CMakeLists.txt does not build src/hardfault_k4_low.c" }
Write-Host "PASS: configASSERT and isr_hardfault drive K4 (GPIO6) low before spinning" -ForegroundColor Green
exit 0

# check_config_migration_steps.ps1 -- mechanical enforcement for
# docs/CONFIG_MIGRATION_CHAIN.md section 5, "a config version bump must
# fail the build if it does not bring its step and its test."
#
# SCOPE: docs/CONFIG_MIGRATION_CHAIN.md section 0.1 governs four
# stores (ESP zones config, ESP kiln-config slots, ESP fire profiles,
# RP2040 safety config). This script enforces all four, but NOT to the same
# depth -- each store's on-disk migration shape is different, and forcing
# an identical rule set onto a shape it doesn't fit would either be vacuous
# or require an unrelated refactor. See section 5 of the plan for exactly
# which rules apply to which store and why.
#
#   - ESP zones config (Test-ZonesMigrationSteps): the FULL D1 ("exactly
#     one step") + D2 (expiry floor) + frozen-input-assert + fixture rule
#     set, unchanged from the pass that landed this script. Still the sole
#     store with an empty, D1-shaped step table today (ZONES_CFG_VERSION
#     26, the monolithic pre-v26 tail handles everything, no
#     zones_cfg_step_* function exists yet).
#   - ESP kiln-config slots (Test-KilnCfgStoreMigrationStep): already
#     carries two pre-D1 GRANDFATHERED steps (migrate_store_v1_to_v2,
#     migrate_store_v2_to_v3) that a naive "exactly one total" rule would
#     immediately flag (the plan's own stated risk). Enforced instead: a
#     migrate_store_v<CURRENT-1>_to_v<CURRENT>(...) function must exist for
#     the CURRENT version. Frozen-struct/fixture/D2 rules are not enforced
#     here -- this store has no crc32-last-field or expiry-floor convention
#     of its own to check against.
#   - ESP fire profiles (Test-ProfilesMigrationStep): converters are named
#     convert_profile_v<N>(...) and convert DIRECTLY from historical
#     version N to current, not N -> N+1 -- a monolithic-tail shape, like
#     zones' pre-v26 converter, rather than a chain. Enforced: a
#     convert_profile_v<CURRENT-1>(...) converter must exist, AND
#     (2026-09-19) the frozen input type profile_persisted_v<CURRENT-1>_t
#     must have a _Static_assert pinning its sizeof and crc32 as its
#     structurally last field -- this store already carries that discipline
#     in code, the check just did not look for it before.
#   - RP2040 safety config (Test-SaftyConfigStoreMigrationStep): has no
#     per-transition function at all -- migration is inline `if (version ==
#     CONFIG_STORE_FORMAT_VERSION_V<N>)` branches in
#     config_store_unpack_ex(). Enforced: a CONFIG_STORE_FORMAT_VERSION_V
#     <CURRENT-1> macro must be defined and actually branched on.
#
# 2026-10-06: the ESP aux-outputs (spare-relay) store is also checked
# (Test-AuxOutputsCfgVersion): version symbol present, blob sizeof pinned,
# and a bump past 1 needs aux_outputs_migrate_v<CURRENT-1>.
#
# 2026-10-03: each of those three stores also enforces chain integrity (one
# step per bump, no skipped version, version constant == last step); see plan
# section 5.1.
#
# 2026-10-08: all four stores also enforce D1's "exactly one NEW step per
# bump" (diffed against $env:KILNCTL_MIGCHK_BASELINE, default origin/main),
# the fixture-must-be-referenced rule (cfg_blobs/<store>_v<N>.bin) and D2's
# expiry floor (CURRENT - 8); see Get-StoreStepModel / Test-NewStepPerBump /
# Test-FixtureRule / Test-ExpiryFloor and plan sec 5.1. The paragraph below
# is the pre-2026-10-08 history of what had been deferred.
#
# What is deliberately NOT enforced for kiln-config slots and RP2040 safety
# config specifically -- D1's "exactly one NEW step per bump" defect-catching
# rule, the frozen-input _Static_assert/crc32-last-field discipline, the
# captured-fixture-must-be-referenced rule, and D2's expiry floor -- is
# follow-up work, not silently assumed done; see
# docs/CONFIG_MIGRATION_CHAIN.md section 5 for why each is deferred
# rather than faked against a shape it doesn't fit. Fire profiles now has the
# frozen-input-struct rule (above); it still lacks D1's "exactly one" rule
# (moot -- it's a monolithic tail, not a chain), the fixture rule, and D2's
# expiry floor.
#
# WHAT THIS CHECKS, against firmware/KilnFW/App/drivers/persist/
# zones_config_json.h (ZONES_CFG_VERSION) and zones_config_migrate.c (steps,
# the pre-v26 monolithic tail, and the expiry floor):
#
#   1. If ZONES_CFG_VERSION > $ZonesTailMax (26, the tail's fixed upper
#      bound), a step function `zones_cfg_step_v<N-1>_to_v<N>` must exist
#      whose <N> is the CURRENT version -- unless N-1 is still inside the
#      tail's own covered range, per the plan's own "input floor is v26"
#      rule (section 1's worked example only ever fires past 26).
#   2. Exactly one such step function exists -- a second is a defect under
#      D1, not a bonus (plan section 5, rule 2).
#   3. The step's frozen input type (zones_cfg_v<N-1>_t) is declared with a
#      `_Static_assert` pinning its `sizeof`, and `crc32` is its last field
#      (checked structurally, not just present anywhere in the type).
#   4. A captured fixture blob (`cfg_blobs/zones_v<N-1>.bin`) exists under
#      firmware/KilnFW/App/test/ and its filename is read by some test
#      source under that same tree, so it cannot sit unread (the failure
#      mode check_no_orphaned_checks.ps1 guards against for check/test
#      files generally, applied here to fixture blobs specifically).
#   5. An expiry floor constant (`ZONES_CFG_MIGRATION_EXPIRY_FLOOR`) exists
#      once a step is required, equals `ZONES_CFG_VERSION - 8` (plan section
#      4.2's proposed policy), and the tail's own oldest handled `case N:`
#      is not older than that floor.
#
# When ZONES_CFG_VERSION is still within the tail's range (today: 26), rules
# 1/2/5 instead assert the NEGATIVE -- no zones_cfg_step_* function and no
# expiry-floor constant exist yet -- so a step added early (skipping the
# monolithic tail before it is actually exhausted) is caught too, not just a
# step that never lands.
#
# NEGATIVE-TESTED, per this script's own header requirement (plan section
# 5's last paragraph: "bump the version in a scratch tree ... and confirm a
# red run"): a scratch copy of zones_config_json.h/zones_config_migrate.c is
# used to prove this script recognizes both an unmet requirement (a bumped
# version with no step) and a badly-shaped step (missing frozen-input
# assert, missing fixture, wrong expiry floor). Never mutates the real repo
# tree. See firmware/KilnFW/App/test/test_check_config_migration_steps.ps1.

$ErrorActionPreference = "Stop"

function Remove-CComments {
    <#
      Strips C block comments (/* ... */, non-greedy, dot-matches-newline)
      and line comments (// ... to end of line) from a text blob, replacing
      each with nothing (not even a placeholder), so a commented-OUT
      `_Static_assert` or a trailing `/* ... */` after a struct member can
      never satisfy a regex looking for real code. Used before every
      frozen-input-struct check in this script (zones' rule 3 and fire
      profiles' equivalent) -- both previously matched inside comments,
      which let a stale/commented-out assert or a trailing-comment member
      line pass as real.

      Deliberately simple: this codebase's structs and asserts never embed
      "/*"/"*/"/"//" inside a string literal, so no string-literal awareness
      is needed here.
    #>
    param([Parameter(Mandatory = $true)][string]$Text)
    $noBlockComments = [regex]::Replace($Text, '(?s)/\*.*?\*/', '')
    $noLineComments = [regex]::Replace($noBlockComments, '//[^\r\n]*', '')
    return $noLineComments
}

function Test-KilnCfgStoreMigrationStep {
    <#
      docs/CONFIG_MIGRATION_CHAIN.md sec 5 follow-up: the ESP
      kiln-config slot store. Unlike zones this store already carries two
      pre-D1 GRANDFATHERED steps (migrate_store_v1_to_v2, migrate_store_v2_
      to_v3) -- the plan explicitly warns a naive "exactly one step total"
      rule would immediately flag that history. So this check enforces only
      the part of D1 that generalizes cleanly regardless of how many old
      steps already exist: a step function named
      migrate_store_v<CURRENT-1>_to_v<CURRENT>(...) must exist in
      kiln_cfg_store.c for the CURRENT version. Older steps are not
      re-inspected -- same "the tail keeps whatever coverage it has"
      posture the plan sec 3 states for zones' pre-v26 converter.

      Returns @{ Ok; Failures }.
    #>
    param(
        [Parameter(Mandatory = $true)][string]$VersionHeaderText,
        [Parameter(Mandatory = $true)][string]$SourceText
    )
    $failures = New-Object System.Collections.Generic.List[string]
    $verMatch = [regex]::Match($VersionHeaderText, '#define\s+KILN_CFG_STORE_VERSION\s+(\d+)')
    if (-not $verMatch.Success) {
        $failures.Add("kiln-config slot store: could not find '#define KILN_CFG_STORE_VERSION <N>'")
        return @{ Ok = $false; Failures = $failures }
    }
    $current = [int]$verMatch.Groups[1].Value
    $expectedFrom = $current - 1
    # Comments stripped so a commented-out step cannot count. A definition is
    # the name followed by a parameter list and an opening brace, so a
    # forward declaration (prototype ending in ';') is not a definition.
    $clean = Remove-CComments -Text $SourceText
    $stepPattern = "(?m)^\s*static\s+[\w\*\s]+\bmigrate_store_v${expectedFrom}_to_v${current}\s*\([^;{]*\)\s*\{"
    if ($clean -notmatch $stepPattern) {
        $failures.Add("kiln-config slot store: KILN_CFG_STORE_VERSION is $current but no " +
            "migrate_store_v${expectedFrom}_to_v${current}(...) step function exists in kiln_cfg_store.c")
    }

    # Chain integrity (plan sec 5.1 deferred rule): one step per version
    # bump, no skipped version, the version constant matching the LAST step.
    $defs = [regex]::Matches($clean, '(?m)^\s*static\s+[\w\*\s]+\bmigrate_store_v(\d+)_to_v(\d+)\s*\([^;{]*\)\s*\{')
    $seenTo = @{}
    $fromTo = @{}
    foreach ($m in $defs) {
        $a = [int]$m.Groups[1].Value
        $b = [int]$m.Groups[2].Value
        if ($b -ne $a + 1) {
            $failures.Add("kiln-config slot store: migrate_store_v${a}_to_v${b} is not a single-version step (one step per bump)")
        }
        if ($seenTo.ContainsKey($b)) {
            $failures.Add("kiln-config slot store: migrate_store_v${a}_to_v${b} is defined more than once")
        }
        $seenTo[$b] = $true
        $fromTo[$a] = $b
    }
    if ($fromTo.Count -eq 0 -and $current -gt 1) {
        $failures.Add("kiln-config slot store: KILN_CFG_STORE_VERSION is $current but no migrate_store_* step function is defined at all")
    }
    if ($fromTo.Count -gt 0) {
        $maxTo = ($fromTo.Values | Measure-Object -Maximum).Maximum
        if ($maxTo -ne $current) {
            $failures.Add("kiln-config slot store: KILN_CFG_STORE_VERSION is $current but the last migrate_store_* step ends at v$maxTo")
        }
        for ($v = 1; $v -lt $maxTo; $v++) {
            if (-not $fromTo.ContainsKey($v)) {
                $failures.Add("kiln-config slot store: no migrate_store_v${v}_to_v$($v + 1) step -- version v$v was skipped in the chain")
            }
        }
    }
    return @{ Ok = ($failures.Count -eq 0); Failures = $failures }
}

function Test-ProfilesMigrationStep {
    <#
      docs/CONFIG_MIGRATION_CHAIN.md sec 5 follow-up: the ESP fire
      profiles store. Its converters are named convert_profile_v<N>(...) and
      each converts DIRECTLY from historical version N to the current
      in-memory profile_t (not N -> N+1) -- a "monolithic tail of typed
      converters" shape, closer to zones' pre-v26 switch-based tail than to
      a chained step. Enforces only that the converter for the immediately
      preceding version exists, which is the part of D1 ("the nearest prior
      version must be consumable, freshly, by the current release") this
      shape can express without a redesign.

      2026-09-19 extension: this store DOES already carry the frozen-input
      _Static_assert/crc32-last-field discipline per historical struct
      (docs/CONFIG_MIGRATION_CHAIN.md sec 5.1 names
      profile_persisted_v3_t specifically as already having it) -- what was
      missing was teaching this check to look, not building new scaffolding
      in profiles_http.c. Mirrors zones' rule 3 (Test-ZonesMigrationSteps
      above): the frozen input type profile_persisted_v<CURRENT-1>_t must
      have a _Static_assert pinning its sizeof, and crc32 must be its last
      field. Deliberately NOT added here (still real follow-up, per the
      plan): a fixture-must-be-referenced rule (no cfg_blobs captured for
      this store yet) and D2's expiry floor (this store has no tail-eviction
      policy of its own).

      Returns @{ Ok; Failures }.
    #>
    param(
        [Parameter(Mandatory = $true)][string]$VersionHeaderText,
        [Parameter(Mandatory = $true)][string]$SourceText
    )
    $failures = New-Object System.Collections.Generic.List[string]
    $verMatch = [regex]::Match($VersionHeaderText, '#define\s+PROFILE_VERSION\s+(\d+)')
    if (-not $verMatch.Success) {
        $failures.Add("fire profiles store: could not find '#define PROFILE_VERSION <N>'")
        return @{ Ok = $false; Failures = $failures }
    }
    $current = [int]$verMatch.Groups[1].Value
    $expectedFrom = $current - 1
    $stepPattern = "(?m)^\s*static\s+[\w\*\s]+\bconvert_profile_v${expectedFrom}\s*\("
    if ($SourceText -notmatch $stepPattern) {
        $failures.Add("fire profiles store: PROFILE_VERSION is $current but no " +
            "convert_profile_v${expectedFrom}(...) converter exists in profiles_http.c")
    }

    # Frozen-input struct discipline for profile_persisted_v<expectedFrom>_t,
    # mirroring zones' rule 3. Checked independently of whether the converter
    # match above succeeded, so a converter that exists but whose frozen
    # input type lost its guard rails is still caught. Comments are stripped
    # first (Remove-CComments) so a commented-OUT _Static_assert, or a
    # trailing "/* ... */" after the true last struct member, cannot pass.
    $inputType = "profile_persisted_v${expectedFrom}_t"
    $cleanSource = Remove-CComments -Text $SourceText
    $sizeofAssert = [regex]::Match($cleanSource,
        "_Static_assert\s*\(\s*sizeof\s*\(\s*$inputType\s*\)")
    if (-not $sizeofAssert.Success) {
        $failures.Add("fire profiles store: no _Static_assert pinning sizeof($inputType) -- the frozen input type must be sized")
    }

    $structBody = [regex]::Match($cleanSource,
        "typedef\s+struct\s*\{(?<body>(?:[^{}]|\{[^{}]*\})*)\}\s*$inputType\s*;", "Singleline")
    if (-not $structBody.Success) {
        $failures.Add("fire profiles store: could not find 'typedef struct { ... } $inputType;' to check crc32 field position")
    } else {
        $bodyLines = $structBody.Groups["body"].Value -split "`n" |
            Where-Object { $_.Trim() -ne "" }
        $lastMemberLine = $bodyLines | Select-Object -Last 1
        if (-not $lastMemberLine -or $lastMemberLine -notmatch '\bcrc32\b') {
            $failures.Add("fire profiles store: $inputType's last field is not crc32 (found: '$lastMemberLine')")
        }
    }


    # Coverage rule (plan sec 5.1 deferred rule): a converter exists for
    # EVERY historical version 1..CURRENT-1 (no skipped version), and none
    # for a version >= CURRENT (the version constant must match the newest
    # converter, i.e. CURRENT-1).
    $convNums = @([regex]::Matches($cleanSource,
        '(?m)^\s*static\s+[\w\*\s]+\bconvert_profile_v(\d+)\s*\(') |
        ForEach-Object { [int]$_.Groups[1].Value })
    for ($v = 1; $v -lt $current; $v++) {
        if ($convNums -notcontains $v) {
            $failures.Add("fire profiles store: PROFILE_VERSION is $current but no convert_profile_v${v}(...) converter exists -- version v$v was skipped")
        }
    }
    foreach ($n in $convNums) {
        if ($n -ge $current) {
            $failures.Add("fire profiles store: convert_profile_v$n exists but PROFILE_VERSION is only $current -- the version constant does not match the newest converter")
        }
    }

    return @{ Ok = ($failures.Count -eq 0); Failures = $failures }
}

function Test-SaftyConfigStoreMigrationStep {
    <#
      docs/CONFIG_MIGRATION_CHAIN.md sec 5 follow-up: the RP2040 safety
      config store. It has no per-transition function at all -- migration is
      a couple of inline `if (version == CONFIG_STORE_FORMAT_VERSION_V<N>)`
      branches in config_store_unpack_ex() -- so what this checks is the
      store's own actual convention: a named
      CONFIG_STORE_FORMAT_VERSION_V<CURRENT-1> macro must exist (naming the
      immediately preceding format this build still knows how to read), and
      config_store.c must actually branch on it (so the macro cannot be
      declared and then silently orphaned).

      Returns @{ Ok; Failures }.
    #>
    param(
        [Parameter(Mandatory = $true)][string]$VersionHeaderText,
        [Parameter(Mandatory = $true)][string]$SourceText
    )
    $failures = New-Object System.Collections.Generic.List[string]
    $verMatch = [regex]::Match($VersionHeaderText, '#define\s+CONFIG_STORE_FORMAT_VERSION\s+(\d+)u?')
    if (-not $verMatch.Success) {
        $failures.Add("RP2040 safety config store: could not find '#define CONFIG_STORE_FORMAT_VERSION <N>'")
        return @{ Ok = $false; Failures = $failures }
    }
    $current = [int]$verMatch.Groups[1].Value
    $expectedFrom = $current - 1
    $macroName = "CONFIG_STORE_FORMAT_VERSION_V${expectedFrom}"
    $macroPattern = "#define\s+${macroName}\s+\d+u?"
    if ($VersionHeaderText -notmatch $macroPattern) {
        $failures.Add("RP2040 safety config store: CONFIG_STORE_FORMAT_VERSION is $current but no " +
            "$macroName macro naming the immediately preceding format is defined in config_store.h")
    }
    # The branch-handling check for every version (including the immediately
    # preceding one) runs below against comment-stripped source.

    # Chain integrity (plan sec 5.1 deferred rule): every format version
    # 1..CURRENT-1 has its macro (value == N, no skipped version) AND an
    # actual branch; no macro names a version >= CURRENT.
    $cleanHeader = Remove-CComments -Text $VersionHeaderText
    $cleanSrc = Remove-CComments -Text $SourceText
    $defined = @{}
    foreach ($m in [regex]::Matches($cleanHeader, '#define\s+CONFIG_STORE_FORMAT_VERSION_V(\d+)\s+(\d+)u?')) {
        $n = [int]$m.Groups[1].Value
        $defined[$n] = $true
        if ([int]$m.Groups[2].Value -ne $n) {
            $failures.Add("RP2040 safety config store: CONFIG_STORE_FORMAT_VERSION_V$n has value $($m.Groups[2].Value), expected $n")
        }
        if ($n -ge $current) {
            $failures.Add("RP2040 safety config store: CONFIG_STORE_FORMAT_VERSION_V$n is defined but CONFIG_STORE_FORMAT_VERSION is only $current -- the version constant does not match the newest format")
        }
    }
    for ($v = 1; $v -lt $current; $v++) {
        if (-not $defined.ContainsKey($v)) {
            $failures.Add("RP2040 safety config store: no CONFIG_STORE_FORMAT_VERSION_V$v macro -- version v$v was skipped (CONFIG_STORE_FORMAT_VERSION is $current)")
        } elseif ($cleanSrc -notmatch "==\s*CONFIG_STORE_FORMAT_VERSION_V$v\b") {
            $failures.Add("RP2040 safety config store: CONFIG_STORE_FORMAT_VERSION_V$v is defined but config_store.c has no '== CONFIG_STORE_FORMAT_VERSION_V$v' branch actually handling it -- an orphaned macro")
        }
    }
    return @{ Ok = ($failures.Count -eq 0); Failures = $failures }
}

function Test-AuxOutputsCfgVersion {
    <#
      docs/CONFIG_MIGRATION_CHAIN.md sec 0.1 row "ESP aux outputs
      (spare-relay on/off)": AUX_OUTPUTS_CFG_VERSION in aux_outputs_cfg.h (moved from the .c);
      the header is searched too, so a define in either file is found.
      Version 1 has nothing older, so no converter exists. Enforced:
        - the version symbol is defined and parseable;
        - the blob's sizeof is pinned by a _Static_assert (on-flash layout);
        - at version 1, no aux_outputs_migrate_v<N> function exists (a
          converter for a version that never existed is a defect);
        - at version > 1, aux_outputs_migrate_v<CURRENT-1> must exist, so a
          bump cannot land without its converter.
    #>
    param([Parameter(Mandatory = $true)][string]$SourceText, [string]$HeaderText = "")
    $failures = New-Object System.Collections.Generic.List[string]
    $clean = Remove-CComments -Text ($HeaderText + "`n" + $SourceText)
    $verMatch = [regex]::Match($clean, '#define\s+AUX_OUTPUTS_CFG_VERSION\s+(\d+)')
    if (-not $verMatch.Success) {
        $failures.Add("aux outputs store: could not find '#define AUX_OUTPUTS_CFG_VERSION <N>'")
        return @{ Ok = $false; Failures = $failures }
    }
    $current = [int]$verMatch.Groups[1].Value
    if ($clean -notmatch '_Static_assert\s*\(\s*sizeof\s*\(\s*aux_outputs_blob_t\s*\)\s*==') {
        $failures.Add("aux outputs store: no _Static_assert pinning sizeof(aux_outputs_blob_t)")
    }
    $steps = @{}
    foreach ($m in [regex]::Matches($clean, '\baux_outputs_migrate_v(\d+)\s*\(')) { $steps[[int]$m.Groups[1].Value] = $true }
    if ($current -le 1) {
        foreach ($n in $steps.Keys) {
            $failures.Add("aux outputs store: aux_outputs_migrate_v$n exists but AUX_OUTPUTS_CFG_VERSION is only $current")
        }
    } else {
        if (-not $steps.ContainsKey($current - 1)) {
            $failures.Add("aux outputs store: AUX_OUTPUTS_CFG_VERSION is $current but no aux_outputs_migrate_v$($current - 1)(...) converter exists")
        }
    }
    return @{ Ok = ($failures.Count -eq 0); Failures = $failures }
}

function Test-IterTuneStoreMigrationStep {
    <#
      docs/CONFIG_MIGRATION_CHAIN.md sec 0.1 row "ESP iterative-tuning
      persistence": ITER_TUNE_STORE_VERSION in iter_tune_store.h. Migration is
      one in-RAM function keyed on named ITER_TUNE_STORE_VERSION_V<N> macros.
      Enforced: version symbol parseable; every V1..V<CURRENT-1> macro exists
      with value N (a bump cannot land without naming the format it
      supersedes); no macro names a version >= CURRENT. The per-bump D1 rule
      (vs a baseline ref) runs via Get-StoreStepModel.
    #>
    param([Parameter(Mandatory = $true)][string]$VersionHeaderText)
    $failures = New-Object System.Collections.Generic.List[string]
    $hdr = Remove-CComments -Text $VersionHeaderText
    $verMatch = [regex]::Match($hdr, '#define\s+ITER_TUNE_STORE_VERSION\s+(\d+)u?')
    if (-not $verMatch.Success) {
        $failures.Add("iter_tune store: could not find '#define ITER_TUNE_STORE_VERSION <N>'")
        return @{ Ok = $false; Failures = $failures }
    }
    $current = [int]$verMatch.Groups[1].Value
    $defined = @{}
    foreach ($m in [regex]::Matches($hdr, '#define\s+ITER_TUNE_STORE_VERSION_V(\d+)\s+(\d+)u?')) {
        $n = [int]$m.Groups[1].Value
        $defined[$n] = $true
        if ([int]$m.Groups[2].Value -ne $n) {
            $failures.Add("iter_tune store: ITER_TUNE_STORE_VERSION_V$n has value $($m.Groups[2].Value), expected $n")
        }
        if ($n -ge $current) {
            $failures.Add("iter_tune store: ITER_TUNE_STORE_VERSION_V$n is defined but ITER_TUNE_STORE_VERSION is only $current")
        }
    }
    for ($v = 1; $v -lt $current; $v++) {
        if (-not $defined.ContainsKey($v)) {
            $failures.Add("iter_tune store: ITER_TUNE_STORE_VERSION is $current but no ITER_TUNE_STORE_VERSION_V$v macro/step exists -- version v$v was skipped")
        }
    }
    return @{ Ok = ($failures.Count -eq 0); Failures = $failures }
}

function Test-ZonesMigrationSteps {
    <#
      Pure function over explicit file contents, so both the real check
      below and the scratch-tree negative test in
      firmware/KilnFW/App/test/test_check_config_migration_steps.ps1 can call the identical
      logic against different input text -- the negative test must exercise
      THIS function, not a reimplementation of it.

      Returns a hashtable: @{ Ok = [bool]; Failures = [string[]] }
    #>
    param(
        [Parameter(Mandatory = $true)][string]$VersionHeaderText,
        [Parameter(Mandatory = $true)][string]$MigrateFileText,
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][string[]]$TestTreeFileNames,
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][AllowEmptyString()][string[]]$TestTreeFileContents,
        [int]$ZonesTailMax = 26
    )

    $failures = New-Object System.Collections.Generic.List[string]

    $verMatch = [regex]::Match($VersionHeaderText, '#define\s+ZONES_CFG_VERSION\s+(\d+)')
    if (-not $verMatch.Success) {
        $failures.Add("could not find '#define ZONES_CFG_VERSION <N>' in the version header")
        return @{ Ok = $false; Failures = $failures }
    }
    $current = [int]$verMatch.Groups[1].Value

    # Every zones_cfg_step_vA_to_vB(...) function declared or defined in the
    # migrate file.
    $stepMatches = [regex]::Matches($MigrateFileText, 'zones_cfg_step_v(\d+)_to_v(\d+)\s*\(')
    $stepPairs = @()
    foreach ($m in $stepMatches) {
        $stepPairs += , @([int]$m.Groups[1].Value, [int]$m.Groups[2].Value)
    }
    # De-duplicate (a function has both a forward declaration and a
    # definition in real code; that is one step, not two).
    $uniqueSteps = $stepPairs | Sort-Object -Unique -Property { "$($_[0])_$($_[1])" }
    # PowerShell's Sort-Object -Unique on arrays-of-arrays does not dedupe
    # reliably across ISE/host versions -- do it by string key instead.
    $seen = @{}
    $uniqueSteps = @()
    foreach ($p in $stepPairs) {
        $key = "$($p[0])_$($p[1])"
        if (-not $seen.ContainsKey($key)) {
            $seen[$key] = $true
            $uniqueSteps += , $p
        }
    }

    $needsStep = ($current -gt $ZonesTailMax) -and (($current - 1) -ge $ZonesTailMax)

    if ($needsStep) {
        $expectedFrom = $current - 1
        $expectedTo = $current
        $matchingStep = $uniqueSteps | Where-Object { $_[0] -eq $expectedFrom -and $_[1] -eq $expectedTo }

        if (-not $matchingStep) {
            $failures.Add("ZONES_CFG_VERSION is $current (> tail max $ZonesTailMax) but no " +
                "zones_cfg_step_v${expectedFrom}_to_v${expectedTo}(...) step function exists")
        }
        if ($uniqueSteps.Count -ne 1) {
            $failures.Add("expected exactly one zones_cfg_step_* function (D1), found $($uniqueSteps.Count): " +
                (($uniqueSteps | ForEach-Object { "v$($_[0])_to_v$($_[1])" }) -join ", "))
        }

        if ($matchingStep) {
            # Rule 3: frozen input type's sizeof is pinned, and crc32 is its
            # last field. Comments stripped first (Remove-CComments) so a
            # commented-OUT _Static_assert, or a trailing "/* ... */" after
            # the true last struct member, cannot pass.
            $inputType = "zones_cfg_v${expectedFrom}_t"
            $cleanZonesText = Remove-CComments -Text ($MigrateFileText + $VersionHeaderText)
            $sizeofAssert = [regex]::Match($cleanZonesText,
                "_Static_assert\s*\(\s*sizeof\s*\(\s*$inputType\s*\)")
            if (-not $sizeofAssert.Success) {
                $failures.Add("no _Static_assert pinning sizeof($inputType) -- the frozen input type must be sized")
            }

            $structBody = [regex]::Match($cleanZonesText,
                "typedef\s+struct\s*\{(?<body>(?:[^{}]|\{[^{}]*\})*)\}\s*$inputType\s*;", "Singleline")
            if (-not $structBody.Success) {
                $failures.Add("could not find 'typedef struct { ... } $inputType;' to check crc32 field position")
            } else {
                $bodyLines = $structBody.Groups["body"].Value -split "`n" |
                    Where-Object { $_.Trim() -ne "" }
                $lastMemberLine = $bodyLines | Select-Object -Last 1
                if (-not $lastMemberLine -or $lastMemberLine -notmatch '\bcrc32\b') {
                    $failures.Add("$inputType's last field is not crc32 (found: '$lastMemberLine')")
                }
            }

            # Rule 4: fixture blob exists and is read by some test source.
            $fixtureName = "zones_v${expectedFrom}.bin"
            $fixturePresent = $TestTreeFileNames -contains "cfg_blobs/$fixtureName" -or
                $TestTreeFileNames -contains "cfg_blobs\$fixtureName"
            if (-not $fixturePresent) {
                $failures.Add("no fixture cfg_blobs/$fixtureName found under the test tree")
            }
            $referenced = $false
            for ($i = 0; $i -lt $TestTreeFileContents.Count; $i++) {
                if ($TestTreeFileContents[$i] -match [regex]::Escape($fixtureName)) {
                    $referenced = $true
                    break
                }
            }
            if (-not $referenced) {
                $failures.Add("fixture $fixtureName is not referenced by name in any test source -- it would sit unread")
            }
        }

        # Rule 5: expiry floor.
        $floorMatch = [regex]::Match($VersionHeaderText + $MigrateFileText,
            '#define\s+ZONES_CFG_MIGRATION_EXPIRY_FLOOR\s+\(?\s*ZONES_CFG_VERSION\s*-\s*(\d+)\s*\)?')
        if (-not $floorMatch.Success) {
            $failures.Add("no ZONES_CFG_MIGRATION_EXPIRY_FLOOR constant defined once a step is required (plan sec 4.2: ZONES_CFG_VERSION - 8)")
        } else {
            $offset = [int]$floorMatch.Groups[1].Value
            if ($offset -ne 8) {
                $failures.Add("ZONES_CFG_MIGRATION_EXPIRY_FLOOR is ZONES_CFG_VERSION - $offset, plan sec 4.2 specifies ZONES_CFG_VERSION - 8")
            }
            $floorValue = $current - $offset
            $caseMatches = [regex]::Matches($MigrateFileText, '(?m)^\s*case\s+(\d+)\s*:')
            if ($caseMatches.Count -gt 0) {
                $oldestCase = ($caseMatches | ForEach-Object { [int]$_.Groups[1].Value } | Measure-Object -Minimum).Minimum
                if ($oldestCase -lt $floorValue) {
                    $failures.Add("tail's oldest handled case ($oldestCase) is older than the expiry floor ($floorValue) -- delete cases below the floor (plan sec 4.2)")
                }
            }
        }
    } else {
        # Still inside the tail's range: nothing should have jumped ahead.
        if ($uniqueSteps.Count -ne 0) {
            $failures.Add("ZONES_CFG_VERSION is $current (<= tail max $ZonesTailMax) but $($uniqueSteps.Count) zones_cfg_step_* function(s) already exist -- the tail has not been exhausted yet")
        }
        $floorMatch = [regex]::Match($VersionHeaderText + $MigrateFileText, '#define\s+ZONES_CFG_MIGRATION_EXPIRY_FLOOR')
        if ($floorMatch.Success) {
            $failures.Add("ZONES_CFG_MIGRATION_EXPIRY_FLOOR is defined before any step exists -- premature (plan sec 4.2 only applies once the tail is being trimmed)")
        }
    }

    return @{ Ok = ($failures.Count -eq 0); Failures = $failures }
}

# ---------------------------------------------------------------------------
# Plan sec 5.1 follow-up rules (2026-10-08), shared by all four stores:
#   D1  exactly one NEW step per version bump, diffed against a baseline ref
#   FX  a captured fixture must exist (on a bump) and be referenced by a test
#   D2  expiry floor: nothing handled older than CURRENT - 8
# ---------------------------------------------------------------------------
$script:MigrationExpiryWindow = 8

function Get-StoreStepModel {
    <#
      Normalises one store's text into @{ Version; Steps } where Steps is the
      set of "to versions" its migration code handles (one entry per bump):
        zones    zones_cfg_step_vA_to_vB   -> B
        kiln     migrate_store_vA_to_vB    -> B
        profiles convert_profile_vN        -> N+1 (converts N directly)
        safty    CONFIG_STORE_FORMAT_VERSION_VN macro -> N+1
      Comments are stripped so a commented-out step never counts.
      Returns $null when the version symbol is not found.
    #>
    param(
        [Parameter(Mandatory = $true)][ValidateSet('zones', 'kiln', 'profiles', 'safty', 'itertune')][string]$Store,
        [Parameter(Mandatory = $true)][string]$VersionHeaderText,
        [Parameter(Mandatory = $true)][string]$SourceText
    )
    $hdr = Remove-CComments -Text $VersionHeaderText
    $src = Remove-CComments -Text $SourceText
    $verRx = switch ($Store) {
        'zones' { '#define\s+ZONES_CFG_VERSION\s+(\d+)' }
        'kiln' { '#define\s+KILN_CFG_STORE_VERSION\s+(\d+)' }
        'profiles' { '#define\s+PROFILE_VERSION\s+(\d+)' }
        'safty' { '#define\s+CONFIG_STORE_FORMAT_VERSION\s+(\d+)' }
        'itertune' { '#define\s+ITER_TUNE_STORE_VERSION\s+(\d+)' }
    }
    $m = [regex]::Match($hdr, $verRx)
    if (-not $m.Success) { return $null }
    $steps = New-Object System.Collections.Generic.List[int]
    switch ($Store) {
        'zones' { foreach ($x in [regex]::Matches($src, 'zones_cfg_step_v(\d+)_to_v(\d+)\s*\(')) { $steps.Add([int]$x.Groups[2].Value) } }
        'kiln' { foreach ($x in [regex]::Matches($src, '\bmigrate_store_v(\d+)_to_v(\d+)\s*\(')) { $steps.Add([int]$x.Groups[2].Value) } }
        'profiles' { foreach ($x in [regex]::Matches($src, '(?m)^\s*static\s+[\w\*\s]+\bconvert_profile_v(\d+)\s*\(')) { $steps.Add([int]$x.Groups[1].Value + 1) } }
        'safty' { foreach ($x in [regex]::Matches($hdr, '#define\s+CONFIG_STORE_FORMAT_VERSION_V(\d+)\s+\d+u?')) { $steps.Add([int]$x.Groups[1].Value + 1) } }
        'itertune' { foreach ($x in [regex]::Matches($hdr, '#define\s+ITER_TUNE_STORE_VERSION_V(\d+)\s+\d+u?')) { $steps.Add([int]$x.Groups[1].Value + 1) } }
    }
    $uniq = @($steps | Sort-Object -Unique)
    # Zones only: from-versions with a monolithic tail `case N:` in the migrate switch.
    # A named step that later became a tail case (N-2 and older) is still covered by case N.
    $tails = New-Object System.Collections.Generic.List[int]
    if ($Store -eq 'zones') {
        foreach ($x in [regex]::Matches($src, '(?m)^\s*case\s+(\d+)\s*:')) { $tails.Add([int]$x.Groups[1].Value) }
    }
    return @{ Version = [int]$m.Groups[1].Value; Steps = $uniq; TailFroms = @($tails | Sort-Object -Unique) }
}

function Test-NewStepPerBump {
    <#
      D1 "exactly one NEW step per version bump". Compares the step set of the
      working tree (Current) against the same files at a baseline ref
      (Baseline). Every version in (Baseline.Version, Current.Version] at or
      above MinToVersion must gain exactly one new step; no other step may be
      added; an unchanged version must add none. A downgrade is a failure.
      MinToVersion is 27 for zones (the monolithic pre-v26 tail covers
      everything below), 1 for the others.
      Returns @{ Ok; Failures }.
    #>
    param(
        [Parameter(Mandatory = $true)][string]$StoreName,
        [Parameter(Mandatory = $true)]$Baseline,
        [Parameter(Mandatory = $true)]$Current,
        [int]$MinToVersion = 1
    )
    $failures = New-Object System.Collections.Generic.List[string]
    if ($Current.Version -lt $Baseline.Version) {
        $failures.Add("${StoreName}: version went DOWN from $($Baseline.Version) to $($Current.Version) relative to the baseline ref")
        return @{ Ok = $false; Failures = $failures }
    }
    $newSteps = @($Current.Steps | Where-Object { $Baseline.Steps -notcontains $_ })
    $expected = @()
    for ($v = $Baseline.Version + 1; $v -le $Current.Version; $v++) {
        if ($v -ge $MinToVersion) { $expected += $v }
    }
    foreach ($v in $expected) {
        $n = @($newSteps | Where-Object { $_ -eq $v }).Count
        # Intermediate bump (not the head) whose named step was demoted to a tail case by a
        # later bump: covered iff a tail `case v-1:` exists now and no named step for v exists
        # in the baseline either (so it is not a stale/duplicate). The head always needs a step.
        $tailCovered = ($n -eq 0 -and $v -lt $Current.Version -and
            @($Current.TailFroms) -contains ($v - 1) -and @($Current.Steps) -notcontains $v)
        if ($tailCovered) { continue }
        if ($n -ne 1) {
            $failures.Add("${StoreName}: version bump to v$v must add exactly one NEW step, found $n (D1: one new step per bump, vs baseline v$($Baseline.Version))")
        }
    }
    foreach ($v in $newSteps) {
        if ($expected -notcontains $v) {
            $failures.Add("${StoreName}: new step for v$v was added but the version did not bump to it (baseline v$($Baseline.Version), current v$($Current.Version)) -- an extra/early step violates D1")
        }
    }
    return @{ Ok = ($failures.Count -eq 0); Failures = $failures }
}

function Test-FixtureRule {
    <#
      "Fixture must be referenced". Fixtures are cfg_blobs/<Prefix>_v<N>.bin
      under the test tree. Every such fixture present must be named by some
      test source (an unread fixture is dead weight), and when RequireForBump
      is set (the version bumped vs the baseline) the fixture for the frozen
      predecessor <Prefix>_v<CURRENT-1>.bin must exist too.
      Returns @{ Ok; Failures }.
    #>
    param(
        [Parameter(Mandatory = $true)][string]$StoreName,
        [Parameter(Mandatory = $true)][string]$Prefix,
        [Parameter(Mandatory = $true)][int]$CurrentVersion,
        [Parameter(Mandatory = $true)][bool]$RequireForBump,
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][string[]]$TestTreeFileNames,
        [Parameter(Mandatory = $true)][AllowEmptyCollection()][AllowEmptyString()][string[]]$TestTreeFileContents
    )
    $failures = New-Object System.Collections.Generic.List[string]
    $present = @($TestTreeFileNames | ForEach-Object { $_ -replace '\\', '/' } |
        Where-Object { $_ -match "^cfg_blobs/${Prefix}_v\d+\.bin$" })
    $needed = "cfg_blobs/${Prefix}_v$($CurrentVersion - 1).bin"
    if ($RequireForBump -and ($present -notcontains $needed)) {
        $failures.Add("${StoreName}: version bumped to $CurrentVersion but fixture $needed is missing from the test tree")
    }
    $all = $TestTreeFileContents -join "`n"
    foreach ($f in $present) {
        $leaf = $f.Substring($f.LastIndexOf('/') + 1)
        if ($all -notmatch [regex]::Escape($leaf)) {
            $failures.Add("${StoreName}: fixture $leaf is not referenced by name in any test source -- it would sit unread")
        }
    }
    return @{ Ok = ($failures.Count -eq 0); Failures = $failures }
}

function Test-ExpiryFloor {
    <#
      D2 expiry floor for the non-zones stores (zones has its own constant
      check inside Test-ZonesMigrationSteps): the oldest version this build
      still migrates FROM must be >= CURRENT - 8 (plan sec 4.2). Steps are
      "to versions" (see Get-StoreStepModel), so the oldest FROM is min-1.
      Returns @{ Ok; Failures }.
    #>
    param(
        [Parameter(Mandatory = $true)][string]$StoreName,
        [Parameter(Mandatory = $true)]$Model
    )
    $failures = New-Object System.Collections.Generic.List[string]
    $floor = $Model.Version - $script:MigrationExpiryWindow
    if ($Model.Steps.Count -gt 0) {
        $oldestFrom = ($Model.Steps | Measure-Object -Minimum).Minimum - 1
        if ($oldestFrom -lt $floor) {
            $failures.Add("${StoreName}: still migrates from v$oldestFrom, older than the expiry floor v$floor (CURRENT $($Model.Version) - $($script:MigrationExpiryWindow), plan sec 4.2) -- delete the expired step")
        }
    }
    return @{ Ok = ($failures.Count -eq 0); Failures = $failures }
}

function Get-BaselineFileText {
    # File text at $Ref, '' when the path does not exist there (a brand-new
    # file has no baseline); throws if the ref itself does not resolve.
    param([string]$Ref, [string]$RepoRelPath, [string]$RepoRoot)
    & git -C $RepoRoot rev-parse --verify --quiet "$Ref^{commit}" *> $null
    if ($LASTEXITCODE -ne 0) { throw "baseline ref '$Ref' does not resolve (set KILNCTL_MIGCHK_BASELINE or fetch origin)" }
    $out = & git -C $RepoRoot show ("${Ref}:" + ($RepoRelPath -replace '\\', '/')) 2>$null
    if ($LASTEXITCODE -ne 0) { return '' }
    return ($out -join "`n")
}

# ---------------------------------------------------------------------------
# Real-tree run starts here. Everything above is reusable by the negative
# test (dot-sourced), same pattern as check_hal_include_boundary.ps1 /
# check_route_tier_coverage.ps1.
# ---------------------------------------------------------------------------

if ($MyInvocation.InvocationName -eq '.') {
    # Dot-sourced by the negative test -- define the function only, run
    # nothing else.
    return
}

$repoRoot = Split-Path -Parent $PSScriptRoot
$versionHeader = Join-Path $repoRoot "firmware\KilnFW\App\drivers\persist\zones_config_json.h"
$migrateFile = Join-Path $repoRoot "firmware\KilnFW\App\drivers\persist\zones_config_migrate.c"
$testTreeRoot = Join-Path $repoRoot "firmware\KilnFW\App\test"

$kilnCfgVersionHeader = Join-Path $repoRoot "firmware\KilnFW\App\drivers\persist\kiln_cfg_store_internal.h"
$kilnCfgSource = Join-Path $repoRoot "firmware\KilnFW\App\drivers\persist\kiln_cfg_store.c"

$profilesSource = Join-Path $repoRoot "firmware\KilnFW\App\drivers\http\profiles_http.c"

$saftyVersionHeader = Join-Path $repoRoot "firmware\SaftyFW\src\config_store.h"
$saftySource = Join-Path $repoRoot "firmware\SaftyFW\src\config_store.c"

$iterTuneHeader = Join-Path $repoRoot "firmware\KilnFW\App\drivers\persist\iter_tune_store.h"
$iterTuneSource = Join-Path $repoRoot "firmware\KilnFW\App\drivers\persist\iter_tune_store.c"

$auxSource = Join-Path $repoRoot "firmware\KilnFW\App\drivers\persist\aux_outputs_cfg.c"
$auxHeader = Join-Path $repoRoot "firmware\KilnFW\App\drivers\persist\aux_outputs_cfg.h"

foreach ($p in @($iterTuneHeader, $iterTuneSource, $auxSource, $auxHeader, $versionHeader, $migrateFile, $testTreeRoot, $kilnCfgVersionHeader, $kilnCfgSource,
        $profilesSource, $saftyVersionHeader, $saftySource)) {
    if (-not (Test-Path $p)) {
        Write-Host "check_config_migration_steps: FAIL -- expected path not found: $p"
        exit 1
    }
}

$versionHeaderText = Get-Content -Raw $versionHeader
$migrateFileText = Get-Content -Raw $migrateFile

$testFiles = Get-ChildItem -Path $testTreeRoot -Recurse -File
$testTreeFileNames = @()
$testTreeFileContents = @()
foreach ($f in $testFiles) {
    $rel = $f.FullName.Substring($testTreeRoot.Length + 1) -replace '\\', '/'
    $testTreeFileNames += $rel
    # Only bother reading small text-ish sources for the "referenced by
    # name" check -- skip the fixture blobs themselves and anything
    # large/binary.
    if ($f.Extension -in @(".c", ".h", ".py", ".ps1", ".json")) {
        $testTreeFileContents += (Get-Content -Raw $f.FullName -ErrorAction SilentlyContinue)
    } else {
        $testTreeFileContents += ""
    }
}

$zonesResult = Test-ZonesMigrationSteps -VersionHeaderText $versionHeaderText `
    -MigrateFileText $migrateFileText `
    -TestTreeFileNames $testTreeFileNames `
    -TestTreeFileContents $testTreeFileContents

$kilnCfgResult = Test-KilnCfgStoreMigrationStep -VersionHeaderText (Get-Content -Raw $kilnCfgVersionHeader) `
    -SourceText (Get-Content -Raw $kilnCfgSource)

$profilesSourceText = Get-Content -Raw $profilesSource
$profilesResult = Test-ProfilesMigrationStep -VersionHeaderText $profilesSourceText `
    -SourceText $profilesSourceText

$saftyResult = Test-SaftyConfigStoreMigrationStep -VersionHeaderText (Get-Content -Raw $saftyVersionHeader) `
    -SourceText (Get-Content -Raw $saftySource)

$iterTuneResult = Test-IterTuneStoreMigrationStep -VersionHeaderText (Get-Content -Raw $iterTuneHeader)

$auxResult = Test-AuxOutputsCfgVersion -SourceText (Get-Content -Raw $auxSource) -HeaderText (Get-Content -Raw $auxHeader)

# --- Plan sec 5.1 follow-up rules: D1 new-step-per-bump (vs baseline ref),
# fixture-must-be-referenced, D2 expiry floor -- all four stores. ---
$baselineRef = if ($env:KILNCTL_MIGCHK_BASELINE) { $env:KILNCTL_MIGCHK_BASELINE } else { "origin/main" }
$storeSpecs = @(
    @{ Name = "zones"; Store = "zones"; Prefix = "zones"; MinTo = 27
       Hdr = $versionHeader; Src = $migrateFile },
    @{ Name = "kiln-config"; Store = "kiln"; Prefix = "kiln_cfg"; MinTo = 1
       Hdr = $kilnCfgVersionHeader; Src = $kilnCfgSource },
    @{ Name = "fire profiles"; Store = "profiles"; Prefix = "profiles"; MinTo = 1
       Hdr = $profilesSource; Src = $profilesSource },
    @{ Name = "RP2040 safety config"; Store = "safty"; Prefix = "safety_cfg"; MinTo = 1
       Hdr = $saftyVersionHeader; Src = $saftySource },
    @{ Name = "iter_tune"; Store = "itertune"; Prefix = "iter_tune"; MinTo = 1
       Hdr = $iterTuneHeader; Src = $iterTuneSource }
)
$followFailures = @()
foreach ($sp in $storeSpecs) {
    $hdrText = Get-Content -Raw $sp.Hdr
    $srcText = Get-Content -Raw $sp.Src
    $cur = Get-StoreStepModel -Store $sp.Store -VersionHeaderText $hdrText -SourceText $srcText
    if (-not $cur) { $followFailures += "$($sp.Name): could not parse the current version"; continue }
    $relHdr = $sp.Hdr.Substring($repoRoot.Length + 1)
    $relSrc = $sp.Src.Substring($repoRoot.Length + 1)
    try {
        $baseHdrText = Get-BaselineFileText -Ref $baselineRef -RepoRelPath $relHdr -RepoRoot $repoRoot
        $baseSrcText = Get-BaselineFileText -Ref $baselineRef -RepoRelPath $relSrc -RepoRoot $repoRoot
    } catch {
        $followFailures += "$($sp.Name): $($_.Exception.Message)"
        continue
    }
    $base = $null
    if ($baseHdrText -ne '') {
        $base = Get-StoreStepModel -Store $sp.Store -VersionHeaderText $baseHdrText -SourceText $baseSrcText
    }
    $bumped = $false
    if ($base) {
        $r = Test-NewStepPerBump -StoreName $sp.Name -Baseline $base -Current $cur -MinToVersion $sp.MinTo
        $followFailures += $r.Failures
        $bumped = ($cur.Version -gt $base.Version)
    }
    # Zones' fixture-on-bump requirement is already enforced inside
    # Test-ZonesMigrationSteps; here it only adds the orphan check.
    $r = Test-FixtureRule -StoreName $sp.Name -Prefix $sp.Prefix -CurrentVersion $cur.Version `
        -RequireForBump ($bumped -and $sp.Store -ne "zones") `
        -TestTreeFileNames $testTreeFileNames -TestTreeFileContents $testTreeFileContents
    $followFailures += $r.Failures
    if ($sp.Store -ne "zones") {
        $r = Test-ExpiryFloor -StoreName $sp.Name -Model $cur
        $followFailures += $r.Failures
    }
}

$allFailures = @()
$allFailures += $followFailures
$allFailures += $iterTuneResult.Failures
$allFailures += $auxResult.Failures
$allFailures += $zonesResult.Failures
$allFailures += $kilnCfgResult.Failures
$allFailures += $profilesResult.Failures
$allFailures += $saftyResult.Failures

if ($allFailures.Count -gt 0) {
    Write-Host ""
    Write-Host "FAILED: check_config_migration_steps found $($allFailures.Count) problem(s)" -ForegroundColor Red
    Write-Host "        across the governed config stores (docs/CONFIG_MIGRATION_CHAIN.md sec 5):" -ForegroundColor Red
    foreach ($f in $allFailures) {
        Write-Host "  - $f" -ForegroundColor Red
    }
    Write-Host ""
    exit 1
}

Write-Host ("check_config_migration_steps: PASS -- zones (full D1/D2 rule set, still within the tail), " +
    "aux outputs (version symbol + static assert), kiln-config slots, fire profiles, and RP2040 safety config (existence-of-current-step plus chain-integrity rules) all satisfied")
exit 0

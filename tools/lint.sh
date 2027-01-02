#!/usr/bin/env bash
# Rule checks that replace written rules (APP_RULES): US English, themed dialogs only, no personal paths.
# Runs in a second on Linux; CI runs it in the fast job. Usage: tools/lint.sh
set -uo pipefail
cd "$(dirname "$0")/.."
fail=0
files() { git ls-files -- "$@" ':!:third_party/**' ':!:baseline/**' ':!:**/LICENSE*' ':!:tools/lint.sh'; }
report() { if [ -n "$2" ]; then echo "FAIL: $1"; echo "$2" | head -20; fail=1; else echo "ok: $1"; fi; }

# US English in everything we write (APP_RULES "Language"). Third-party code keeps its own spelling.
UK='\b(colour|colours|coloured|colouring|centre|centred|centres|behaviour|behaviours|cancelled|cancelling|analyse|analysed|analysing|grey|greyed|favourite|favourites|licence|licences|initialis(e|ed|es|ing|ation)|optimis(e|ed|es|ing|ation)|organis(e|ed|es|ing|ation)|recognis(e|ed|es|ing)|customis(e|ed|es|ing|ation)|normalis(e|ed|es|ing|ation)|visualis(e|ed|es|ing|ation)|minimis(e|ed|es|ing)|maximis(e|ed|es|ing)|prioritis(e|ed|es|ing)|summaris(e|ed|es|ing)|labelled|labelling|modelled|modelling|travelled|artefact|artefacts|catalogue|whilst)\b'
report "US English spelling" "$(files '*.cpp' '*.h' '*.hpp' '*.c' '*.rc' '*.md' '*.txt' '*.sh' '*.ps1' '*.cmd' '*.yml' '*.json' '*.ini' '*.hlsl' '*.glsl' '*.py' '*.iss' | xargs -r grep -nEi "$UK" 2>/dev/null)"

# Themed dialogs only: no MessageBox or TaskDialog calls in app code (APP_RULES "Dark mode").
report "no MessageBox/TaskDialog" "$(files 'src/**' | xargs -r grep -nE '\b(MessageBox(A|W|ExA|ExW)?|TaskDialog(Indirect)?)\s*\(' 2>/dev/null | grep -vE '^[^:]+:[0-9]+:\s*//')"

# Text follows the Windows smoothing setting (ClearType or grayscale), so OLED users who chose grayscale get it here too.
report "no forced ClearType fonts" "$(files 'src/**' | xargs -r grep -nE '\bCLEARTYPE_QUALITY\b' 2>/dev/null | grep -vE '^[^:]+:[0-9]+:\s*//')"

# Two samples taken back to back give a CPU clock that covers no time (bug fixed in 2.09): only ReadCpu samples it.
report "the CPU clock is sampled in one place" "$(grep -n 'PdhCollectQueryData(g_cpu\.pdh)' src/app/sensors.cpp | tail -n +2)"

# Every license file a build ships is on both uninstall lists, or "Delete everything" leaves the folder behind (1.90).
missing=""
for name in $(grep -oE '[A-Za-z0-9-]+-(LICENSE|NOTICES)\.(txt|md)' .github/workflows/build.yml | sort -u); do
  for list in src/core/own_files.h tools/remove-apps/Remove-Flatline-and-Phosphor.cmd; do
    grep -qF "$name" "$list" || missing="$missing$list doesn't remove $name"$'\n'
  done
done
report "uninstall removes every license file" "$missing"

# THIRD-PARTY-NOTICES.txt has every copyright line of the licenses in third_party (2.11).
missing=""
while IFS= read -r line; do
  grep -qF "$line" THIRD-PARTY-NOTICES.txt || missing="$missing$line"$'\n'
done < <(find third_party -maxdepth 2 -type f \( -iname 'LICENSE*' -o -name 'THIRD_PARTY.txt' \) ! -path '*/capframex/*' -exec grep -hoE 'Copyright (\([Cc]\) )?[0-9]{4}[^,.]*' {} + | tr -d '\r' | sed 's/ *$//' | sort -u)
grep -qF "2018-2026 DevTechProfile" THIRD-PARTY-NOTICES.txt || missing="${missing}CapFrameX"
report "THIRD-PARTY-NOTICES.txt names every vendored license" "$missing"

# PawnIO's two signed modules are the official release's files, byte for byte (issue 96).
report "PawnIO modules are the official files" "$(cd third_party/pawnio-modules && sha256sum -c SHA256SUMS 2>&1 | grep -v ': OK$'; ls *.bin | grep -vxE 'AMDFamily17\.bin|IntelMSR\.bin')"

# Every Guide link in the app opens a section that docs/GUIDE.md has (2.11).
missing=""
for anchor in $(grep -oE '#[a-z0-9-]+"' src/core/guide.h | tr -d '#"'); do
  grep -E '^## ' docs/GUIDE.md | sed 's/^## //' | tr 'A-Z ' 'a-z-' | grep -qx "$anchor" || missing="$missing$anchor"$'\n'
done
grep -qE '#[a-z0-9-]+"' src/core/guide.h || missing="no links found in src/core/guide.h"
report "every Guide link has its section" "$missing"

# No ellipsis on buttons and menu items (APP_RULES 1a, 2.15).
report "no ellipsis on buttons and menu items" "$(grep -nE '(AddButton|AppendMenuW|InsertMenuW|TASKDIALOG_BUTTON|push_back\(\{k[A-Z])[^;]*L"[^"]*(…|\\u2026|\.\.\.)"' src/app/*.cpp)"

# Merging a version publishes it with its notes (tools/publish.sh), so they have to be there.
report "docs/CHANGES.md has notes for this version" "$(bash tools/release-files.sh --check 2>&1)"

# Privacy: no absolute personal paths or e-mail addresses (APP_RULES "Privacy").
report "no personal paths or e-mail" "$(files | xargs -r grep -nIE '([A-Za-z]:\\\\?Users\\\\?[A-Za-z0-9._-]{2,}|/home/[a-z][a-z0-9_-]+/|/Users/[A-Za-z][A-Za-z0-9_-]+/|[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.(com|net|org|me|io))' 2>/dev/null | grep -viE 'Users\\\\?(<you>|Public|Default|runneradmin)|/home/runner/|noreply@|@users\.noreply|example\.(com|org)|git@github\.com|https?://[a-z]+@')"

# Checks can't be weakened quietly (APP_RULES "Working with Claude"): no newly added skip markers or lint-disable comments.
# Compares with LINT_BASE (default origin/main) when that ref exists; a PR that needs one says why and gets EeK's OK.
base="${LINT_BASE:-origin/main}"
if git rev-parse -q --verify "$base" >/dev/null; then
  SKIP='(GTEST_SKIP|DISABLED_[A-Za-z]|\b(it|test|describe)\.(skip|only)\(|\bx(it|describe)\(|@(pytest\.mark\.)?skip|eslint-disable|@ts-(ignore|nocheck)|NOLINT)'
  report "no new skip markers or lint-disable comments" "$(git diff -U0 "$base" HEAD -- ':!:tools/lint.sh' ':!:third_party/**' | grep -E '^\+[^+]' | grep -nE "$SKIP")"
fi

exit $fail

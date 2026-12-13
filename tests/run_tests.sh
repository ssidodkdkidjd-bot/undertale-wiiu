#!/bin/sh
# Host-side smoke tests against the synthetic fixture.
set -e
cd "$(dirname "$0")/.."

fail=0
check() {
    desc="$1"; want="$2"; got="$3"
    if [ "$got" = "$want" ]; then
        echo "ok   - $desc"
    else
        echo "FAIL - $desc"
        echo "  want: $want"
        echo "  got:  $got"
        fail=1
    fi
}

check "fixture parses, 2 code entries" \
    "CODE: 2 entries (bytecode v15 layout)" \
    "$(./gmlrun info tests/fixture.win | grep '^CODE:')"

check "string table resolves" \
    "STRG: 11 strings" \
    "$(./gmlrun info tests/fixture.win | grep '^STRG:')"

check "display name from GEN8" \
    "GEN8: name='gmlvm-fixture' display='GMLVM Fixture' file='fixture.win' config='Default'" \
    "$(./gmlrun info tests/fixture.win | grep '^GEN8: name')"

check "script call: add(20,22)" \
    "= 42" \
    "$(./gmlrun call tests/fixture.win gml_Script_add 20 22)"

check "script call: main -> string concat + globals + branch" \
    "= \"hello world\"" \
    "$(./gmlrun call tests/fixture.win gml_Script_main)"

exit $fail
